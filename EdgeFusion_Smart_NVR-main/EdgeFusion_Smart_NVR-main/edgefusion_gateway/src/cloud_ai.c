/*
 * cloud_ai.c —— 输出端: 取 frame_grabber 的最新一张 JPEG 送云端大模型识别, 把识别结果发布成事件
 * 上游: main.c 的 main (cloud_ai_start、cloud_ai_stop); conf.c 的 conf_apply_hot (cloud_ai_reload);
 *       web.c 的 serve_status (cloud_ai_get_status)
 *       数据来自 frame_grabber.c 的 frame_grabber_get_jpeg
 * 下游: 云端的 OpenAI 兼容端点 (libcurl 发 HTTPS POST); event_bus.c 的 event_bus_publish
 * 数据: JPEG 是 frame_grabber_get_jpeg 给的拷贝, 用完在这里释放;
 *       请求体和响应体是 malloc 的中间结果, 用完即释放;
 *       事件是栈上的 event_t, 交给 event_bus_publish 入库
 * 生命周期: 线程由 cloud_ai_start 创建、cloud_ai_stop 等它结束;
 *           cloud_ai_reload 在启用状态翻转时先停再起
 * 说明: 配置副本 g_cfg 由 g_cfg_mtx 保护, 但云 AI 线程主循环里读 g_cfg 的地方都不持锁
 */

#include "cloud_ai.h"
#include "log.h"
#include "frame_grabber.h"
#include "event_bus.h"

#include <curl/curl.h>
#include <json-c/json.h>

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Base64 字母表, b64_encode 用 */
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* 把 src 的 len 个字节编成 Base64 文本 (长度不是 3 的倍数时用 = 补齐),
 * 返回 malloc 的以 NUL 结尾的字符串; 内存不够返回 NULL. 只有 process_one_frame 调用 */
static char *b64_encode(const uint8_t *src, int len)
{
    int out_len = 4 * ((len + 2) / 3) + 1;
    char *out = malloc(out_len);
    if (!out) return NULL;
    int o = 0;
    for (int i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)src[i] << 16;
        if (i + 1 < len) v |= (uint32_t)src[i + 1] << 8;
        if (i + 2 < len) v |= src[i + 2];
        out[o++] = B64[(v >> 18) & 0x3f];
        out[o++] = B64[(v >> 12) & 0x3f];
        out[o++] = (i + 1 < len) ? B64[(v >> 6) & 0x3f] : '=';
        out[o++] = (i + 2 < len) ? B64[v & 0x3f] : '=';
    }
    out[o] = 0;
    return out;
}

/* libcurl 的响应缓冲: write_cb 往 data 里追加, size 是已收到的字节数 */
struct resp_buf {
    char  *data;  /* malloc 的缓冲, 末尾带 NUL */
    size_t size;  /* data 里已有的字节数, 不含结尾的 NUL */
};

/* libcurl 的写回调 (经 CURLOPT_WRITEFUNCTION 注册): 把收到的一段数据追加到 user 指的缓冲里.
 * 返回本次收下的字节数; 内存不够时返回 0, 让 curl 报错 */
static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *user)
{
    struct resp_buf *r = (struct resp_buf *)user;
    size_t n = size * nmemb;
    char *nb = realloc(r->data, r->size + n + 1);
    if (!nb) return 0;
    r->data = nb;
    memcpy(r->data + r->size, ptr, n);
    r->size += n;
    r->data[r->size] = 0;
    return n;
}

/* 配置副本和保护它的锁. g_cfg_mtx 只在四个函数里持有: ai_thread 开头、cloud_ai_start、
 * cloud_ai_get_status、cloud_ai_reload */
static gateway_conf_t g_cfg;
static pthread_mutex_t g_cfg_mtx = PTHREAD_MUTEX_INITIALIZER;
static volatile bool  g_running = false;    /* 存活标志; 线程因未启用自行退出时它不会变 */
static pthread_t      g_tid;                /* 云 AI 线程句柄 */

/*
 * 职责: 按 OpenAI Chat Completions 的格式拼出请求体: 一条 user 消息, 里面一段文本 prompt 加一张图
 * 调用: 只有 process_one_frame, 每次上云调一次 (云 AI 线程上)
 * 数据: 请求体由 json-c 的对象拼出来, prompt 里的引号、换行由它转义, 不手工拼 JSON 字符串;
 *       图片先拼成 data URL (前缀加 b64_img 的 Base64 文本).
 *       返回 malloc 的 JSON 字符串, 调用者释放; 内存不够返回 NULL
 */
static char *build_request_body(const char *prompt, const char *model, const char *b64_img)
{
    struct json_object *root = json_object_new_object();
    json_object_object_add(root, "model", json_object_new_string(model));
    json_object_object_add(root, "max_tokens", json_object_new_int(300)); /* 回复的 token 上限 */

    struct json_object *content = json_object_new_array();
    struct json_object *txt_blk = json_object_new_object();
    json_object_object_add(txt_blk, "type", json_object_new_string("text"));
    json_object_object_add(txt_blk, "text", json_object_new_string(prompt));
    json_object_array_add(content, txt_blk);

    /* 图片内嵌成 data URL: 前缀加 Base64 文本, 云端不用再回来取图 */
    char *data_url = malloc(strlen(b64_img) + 32);
    if (!data_url) { json_object_put(root); return NULL; }
    sprintf(data_url, "data:image/jpeg;base64,%s", b64_img);

    struct json_object *img_blk = json_object_new_object();
    json_object_object_add(img_blk, "type", json_object_new_string("image_url"));
    struct json_object *iu = json_object_new_object();
    json_object_object_add(iu, "url", json_object_new_string(data_url));
    json_object_object_add(img_blk, "image_url", iu);
    json_object_array_add(content, img_blk);

    struct json_object *msg = json_object_new_object();
    json_object_object_add(msg, "role", json_object_new_string("user"));
    json_object_object_add(msg, "content", content);

    struct json_object *messages = json_object_new_array();
    json_object_array_add(messages, msg);
    json_object_object_add(root, "messages", messages);

    /* enable_thinking 是云端提供方的扩展参数, 不属于 OpenAI 的标准字段: 关掉思考过程,
     * 响应更快、少耗 token */
    json_object_object_add(root, "enable_thinking", json_object_new_boolean(0));

    free(data_url);
    const char *s = json_object_to_json_string(root);
    char *out = strdup(s);
    json_object_put(root);
    return out;
}

/* 从模型的文本输出里截出第一个左花括号到与它配对的右花括号之间的内容,
 * 前后的文字 (例如 Markdown 围栏) 都不要.
 * 返回 malloc 的子串, 找不到返回 NULL; 只有 process_one_frame 调用 */
static char *extract_json_object(const char *text)
{
    if (!text) return NULL;
    const char *p = strchr(text, '{');
    if (!p) return NULL;
    int depth = 0;
    const char *start = p;
    for (; *p; p++) {
        if (*p == '{') depth++;
        else if (*p == '}') {
            depth--;
            if (depth == 0) {
                size_t len = (size_t)(p - start) + 1;
                char *out = malloc(len + 1);
                if (out) { memcpy(out, start, len); out[len] = 0; }
                return out;
            }
        }
    }
    return NULL;
}

/* 把截出来的 JSON 文本解析成 event_t 的四个字段, 缺 event_type 时填 none.
 * 成功返回 0, 文本不是合法 JSON 时返回 -1; 只有 process_one_frame 调用.
 * 字段超长被截断时靠 ev 里原有的 0 结尾, 所以调用前要把 ev 清零 (process_one_frame 里有 memset) */
static int parse_event_json(const char *json_str, event_t *ev)
{
    struct json_object *root = json_tokener_parse(json_str);
    if (!root) return -1;
    struct json_object *o;
    if (json_object_object_get_ex(root, "event_type", &o) && json_object_is_type(o, json_type_string))
        strncpy(ev->event_type, json_object_get_string(o), sizeof(ev->event_type) - 1);
    if (json_object_object_get_ex(root, "confidence", &o))
        ev->confidence = (float)json_object_get_double(o);
    if (json_object_object_get_ex(root, "description", &o) && json_object_is_type(o, json_type_string))
        strncpy(ev->description, json_object_get_string(o), sizeof(ev->description) - 1);
    if (json_object_object_get_ex(root, "suggested_action", &o) && json_object_is_type(o, json_type_string))
        strncpy(ev->suggested_action, json_object_get_string(o), sizeof(ev->suggested_action) - 1);
    json_object_put(root);
    if (ev->event_type[0] == 0) strcpy(ev->event_type, "none");
    return 0;
}

/* 从 Chat Completions 的响应里取 choices[0].message.content: content 可以是字符串,
 * 也可以是内容块数组 (这时取第一个 type 为 text 的块). 返回 malloc 的文本, 取不到返回 NULL */
static char *parse_openai_response(const char *body)
{
    struct json_object *root = json_tokener_parse(body);
    if (!root) return NULL;
    char *text_out = NULL;
    struct json_object *choices;
    if (json_object_object_get_ex(root, "choices", &choices) && json_object_is_type(choices, json_type_array)) {
        struct json_object *choice = json_object_array_get_idx(choices, 0);
        struct json_object *message;
        if (choice && json_object_object_get_ex(choice, "message", &message)) {
            struct json_object *content;
            if (json_object_object_get_ex(message, "content", &content)) {
                if (json_object_is_type(content, json_type_string)) {
                    text_out = strdup(json_object_get_string(content));
                } else if (json_object_is_type(content, json_type_array)) {
                    /* 数组形式: 取第一个 type 为 text 的块的 text */
                    int n = json_object_array_length(content);
                    for (int i = 0; i < n; i++) {
                        struct json_object *blk = json_object_array_get_idx(content, i);
                        struct json_object *t, *txt;
                        if (json_object_object_get_ex(blk, "type", &t) &&
                            json_object_is_type(t, json_type_string) &&
                            strcmp(json_object_get_string(t), "text") == 0 &&
                            json_object_object_get_ex(blk, "text", &txt) &&
                            json_object_is_type(txt, json_type_string)) {
                            text_out = strdup(json_object_get_string(txt));
                            break;
                        }
                    }
                }
            }
        }
    }
    json_object_put(root);
    return text_out;
}

/*
 * 职责: 把请求体 POST 到云端并收回响应体, 阻塞到请求结束或超时
 * 调用: 只有 process_one_frame, 每次上云调一次 (云 AI 线程上)
 * 数据: body 只读; 成功返回 malloc 的响应文本 (调用者释放), 并把 HTTP 状态码写进 *http_code,
 *       失败返回 NULL. 读 g_cfg 的几个字段时不持 g_cfg_mtx
 */
static char *call_cloud(const char *body, long *http_code)
{
    CURL *curl = curl_easy_init();
    if (!curl) return NULL;

    /* 地址是 anthropic_base_url (形如 https://.../compatible-mode/v1) 再拼上 /chat/completions */
    char url[512];
    snprintf(url, sizeof(url), "%s/chat/completions", g_cfg.anthropic_base_url);

    struct curl_slist *hdrs = NULL;
    hdrs = curl_slist_append(hdrs, "Content-Type: application/json");
    char kh[256 + 64];
    snprintf(kh, sizeof(kh), "Authorization: Bearer %s", g_cfg.anthropic_auth_token);
    hdrs = curl_slist_append(hdrs, kh);

    struct resp_buf rbuf = {0};
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &rbuf);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, (long)g_cfg.ai_http_timeout_s);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    /* 板子的 buildroot 系统默认没有 CA 证书库, 这里显式指定 (部署脚本 deploy.sh 从主机推送) */
    curl_easy_setopt(curl, CURLOPT_CAINFO, "/etc/ssl/certs/ca-certificates.crt");

    CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    *http_code = code;
    curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);

    /* 传输没有完成 (连接失败、读超时等): 已经收到的部分响应不能用, 释放后返回 NULL */
    if (rc != CURLE_OK) {
        LOG_WRN("cloud_ai curl 失败: %s", curl_easy_strerror(rc));
        free(rbuf.data);
        return NULL;
    }
    return rbuf.data;
}

/*
 * 职责: 把一张 JPEG 走完整条云 AI 链路: 编码、拼请求体、上云、解析、发布
 * 调用: 只有 ai_thread, 每轮取到帧后调一次
 * 数据: jpeg 归调用者所有, 这里只读; 每一步的中间结果在本函数内释放. 没有识别出事件时不发布
 * 退出: 不循环; 任何一步失败都只放弃这一帧 (记日志后返回), 不影响下一轮
 */
static void process_one_frame(uint8_t *jpeg, int sz)
{
    /* 1. 编码并拼请求体 */
    char *b64 = b64_encode(jpeg, sz);
    if (!b64) return;
    char *body = build_request_body(g_cfg.ai_prompt, g_cfg.anthropic_model, b64);
    free(b64);
    if (!body) return;

    /* 2. 上云 */
    long http_code = 0;
    char *resp = call_cloud(body, &http_code);
    free(body);
    if (!resp) return;

    if (http_code != 200) {
        LOG_WRN("cloud_ai HTTP %ld: %.200s", http_code, resp);
        free(resp);
        return;
    }

    /* 3. 取出模型的文本输出 */
    char *model_text = parse_openai_response(resp);
    free(resp);
    if (!model_text) { LOG_WRN("cloud_ai 响应无 choices[0].message.content"); return; }

    /* 4. 截出 JSON 并解析成事件 */
    char *json_str = extract_json_object(model_text);
    free(model_text);
    if (!json_str) { LOG_WRN("cloud_ai 模型输出未含 JSON"); return; }

    event_t ev;
    memset(&ev, 0, sizeof(ev));
    /* 5. 发布 */
    if (parse_event_json(json_str, &ev) == 0) {
        /* 只对真实事件入库: none 不存, 避免刷库; 快照用这一帧 */
        if (strcmp(ev.event_type, "none") != 0) {
            long id = event_bus_publish(&ev, jpeg, sz);
            LOG_INF("cloud_ai 检测事件 id=%ld type=%s conf=%.2f desc=%s", id, ev.event_type, ev.confidence, ev.description);
        } else {
            LOG_DBG("cloud_ai 无异常: %s", ev.description);
        }
    } else {
        LOG_WRN("cloud_ai JSON 解析失败: %.200s", json_str);
    }
    free(json_str);
}

/*
 * 职责: 云 AI 线程主循环: 每隔一段时间取最新一张 JPEG, 交给 process_one_frame
 * 调用: cloud_ai_start 用 pthread_create 启动; cloud_ai_reload 在启用状态翻转时先停再起,
 *       任何时刻最多只有一个
 * 数据: JPEG 是 frame_grabber_get_jpeg 返回的拷贝, 用完在这里 free
 * 退出: g_running 被 cloud_ai_stop 置 false 才返回; 取不到帧、识别失败都只跳过这一轮.
 *       另一种提前返回: 启动时发现没启用, 线程直接返回, 但 g_running 仍是 true
 */
static void *ai_thread(void *arg)
{
    (void)arg;
    /* 1. 检查启用条件: ai_enable 非 0 且 token 非空. 不满足就是纯本地模式, 不调云, 线程直接返回 */
    pthread_mutex_lock(&g_cfg_mtx);
    int ok = g_cfg.ai_enable && (g_cfg.anthropic_auth_token[0] != 0);
    pthread_mutex_unlock(&g_cfg_mtx);
    if (!ok) {
        LOG_WRN("cloud_ai: 未启用（ai_enable=0 或 token 为空），纯本地模式，不调云");
        return NULL;
    }
    LOG_INF("cloud_ai 线程启动: %s model=%s fps=%d", g_cfg.anthropic_base_url, g_cfg.anthropic_model, g_cfg.ai_fps);

    /* 2. 算轮询间隔: 1 秒 / ai_fps, ai_fps 不大于 0 时取 1 秒.
     *    已知缺陷: 只在这里算一次, 之后 ai_fps 被热更新也不会重算 */
    int interval_us = (g_cfg.ai_fps > 0) ? (1000000 / g_cfg.ai_fps) : 1000000;
    /* 3. 主循环: 取最新一帧, 识别, 再等一个间隔 */
    while (g_running) {
        uint8_t *jpeg = NULL;
        int sz = frame_grabber_get_jpeg(&jpeg);
        if (sz <= 0 || !jpeg) {
            if (jpeg) free(jpeg);
            usleep(interval_us);
            continue;
        }
        process_one_frame(jpeg, sz);
        free(jpeg);
        /* 识别本身可能耗时数秒; 这里的等待只是保证两轮之间至少隔一个间隔 */
        if (g_running) usleep(interval_us);
    }
    return NULL;
}

/*
 * 职责: 保存一份配置, 初始化 libcurl, 启动云 AI 线程
 * 调用: main.c 的 main (启动时); cloud_ai_reload (启用状态翻到启用时). 已在运行时重复调用直接返回 0
 * 数据: cfg 整份拷进 g_cfg (持 g_cfg_mtx); 成功返回 0, 线程创建失败返回 -1
 * 退出: 不阻塞; 线程创建失败时 g_running 被清回 false, 但已经做过的 libcurl 全局初始化没有清理
 */
int cloud_ai_start(const gateway_conf_t *cfg)
{
    if (g_running) return 0;
    pthread_mutex_lock(&g_cfg_mtx);
    g_cfg = *cfg;
    pthread_mutex_unlock(&g_cfg_mtx);
    /* libcurl 的全局初始化, 和 cloud_ai_stop 里的清理配对 */
    curl_global_init(CURL_GLOBAL_DEFAULT);
    g_running = true;
    if (pthread_create(&g_tid, NULL, ai_thread, NULL) != 0) {
        g_running = false;
        LOG_ERR("创建 cloud_ai 线程失败");
        return -1;
    }
    return 0;
}

/* 把状态快照填进 *st; 返回 0, st 为 NULL 时返回 -1.
 * 由 web.c 的 serve_status 在 web 的连接线程上调用 */
int cloud_ai_get_status(cloud_ai_status_t *st)
{
    if (!st) return -1;
    pthread_mutex_lock(&g_cfg_mtx);
    int enabled_cfg = g_cfg.ai_enable && (g_cfg.anthropic_auth_token[0] != 0);
    pthread_mutex_unlock(&g_cfg_mtx);
    st->running = g_running;
    /* enabled 要同时满足: 配置允许上云, 且线程没有被停掉 */
    st->enabled = enabled_cfg && st->running;
    return 0;
}

/*
 * 职责: 把可以热更新的字段抄进 g_cfg; 启用状态变了就停掉或重新启动线程
 * 调用: conf.c 的 conf_apply_hot, 运行在 web 的连接线程上, 每次保存配置调一次
 * 数据: 只更新 ai_enable、ai_fps、ai_http_timeout_s、ai_prompt、anthropic_model、
 *       anthropic_base_url, token 保持原值.
 *       运行中的线程每轮都会重读这些字段 (读时不持锁), 所以能生效;
 *       ai_fps 除外: 间隔只在 ai_thread 启动时算一次
 * 退出: 启用状态翻转时会调 cloud_ai_stop 和 cloud_ai_start, 本函数会阻塞到旧线程返回
 */
void cloud_ai_reload(const gateway_conf_t *cfg)
{
    pthread_mutex_lock(&g_cfg_mtx);
    int was_enabled = g_cfg.ai_enable && (g_cfg.anthropic_auth_token[0] != 0);
    /* token 不在这里更新, 沿用原来的值 */
    g_cfg.ai_enable = cfg->ai_enable;
    g_cfg.ai_fps = cfg->ai_fps;
    g_cfg.ai_http_timeout_s = cfg->ai_http_timeout_s;
    strncpy(g_cfg.ai_prompt, cfg->ai_prompt, sizeof(g_cfg.ai_prompt) - 1);
    g_cfg.ai_prompt[sizeof(g_cfg.ai_prompt) - 1] = 0;
    strncpy(g_cfg.anthropic_model, cfg->anthropic_model, sizeof(g_cfg.anthropic_model) - 1);
    g_cfg.anthropic_model[sizeof(g_cfg.anthropic_model) - 1] = 0;
    strncpy(g_cfg.anthropic_base_url, cfg->anthropic_base_url, sizeof(g_cfg.anthropic_base_url) - 1);
    g_cfg.anthropic_base_url[sizeof(g_cfg.anthropic_base_url) - 1] = 0;
    int now_enabled = g_cfg.ai_enable && (g_cfg.anthropic_auth_token[0] != 0);
    pthread_mutex_unlock(&g_cfg_mtx);

    /* 启用状态翻转时热启停线程. cloud_ai_stop 会等云 AI 线程返回并做 libcurl 的全局清理,
     * cloud_ai_start 再重新初始化. 本函数在 web 的连接线程上执行, 不持任何锁 (web.c 里没有锁),
     * 等云 AI 线程返回不会和它互相等 */
    if (!was_enabled && now_enabled) {
        LOG_INF("cloud_ai 开关已开启，启动线程");
        cloud_ai_stop();
        cloud_ai_start(cfg);
    } else if (was_enabled && !now_enabled) {
        LOG_INF("cloud_ai 开关已关闭，停止线程");
        cloud_ai_stop();
    } else {
        LOG_INF("cloud_ai 配置已热重载");
    }
}

/*
 * 职责: 通知云 AI 线程退出, 等它返回, 再做 libcurl 的全局清理
 * 调用: main.c 的 main (退出路径上); cloud_ai_reload (启用状态翻转时, 在 web 的连接线程上).
 *       没在运行时直接返回
 * 退出: 会阻塞到线程返回; 线程正在调云端时, 要等这次调用结束或超时 (ai_http_timeout_s 秒)
 */
void cloud_ai_stop(void)
{
    if (!g_running) return;
    g_running = false;
    pthread_join(g_tid, NULL);
    curl_global_cleanup();
    LOG_INF("cloud_ai 线程已停止");
}
