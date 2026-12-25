/*
 * conf.c —— 配置层: 把 gateway.conf 读成 gateway_conf_t, 保存回去, 把标 "热" 的字段下发给各模块
 * 上游: main.c 的 main (conf_load、conf_apply_log、conf_dump);
 *       web.c 的 serve_config_post (conf_save、conf_apply_hot); 配置文件 gateway.conf
 * 下游: log.c 的 log_set_level、log_set_file; alarm.c 的 alarm_reload;
 *       cloud_ai.c 的 cloud_ai_reload; frame_grabber.c 的 frame_grabber_set_target_fps;
 *       stream_receiver.c 的 stream_receiver_set_segment_seconds
 * 数据: 配置文件是 key=value 文本, # 后面是注释; gateway_conf_t 归调用者所有, 这里只填或只读
 * 生命周期: 没有线程和锁; g_conf_path 在 conf_load 里写一次, 之后 conf_save 只读
 * 说明: 模块各自保存配置的副本, 热更新靠 conf_apply_hot 逐个下发; main.c 的那份主本启动后不再变
 */

#include "conf.h"
#include "log.h"
/* conf_apply_hot 要调用的四个模块 */
#include "alarm.h"
#include "cloud_ai.h"
#include "frame_grabber.h"
#include "stream_receiver.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* 去掉字符串首尾的空白字符, 原地修改, 返回新的起点; 只有本文件的 conf_load 和 conf_save 调用 */
static char *trim(char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    if (!*s) return s;
    char *end = s + strlen(s) - 1;
    while (end > s && isspace((unsigned char)*end)) { *end = 0; end--; }
    return s;
}

/* 从第一个 # 起截断, 当成行内注释; 不识别引号, 值里带 # 时 # 后面的部分在加载时就丢了.
 * conf_save 也用它找 key */
static void strip_comment(char *s)
{
    for (; *s; s++) {
        if (*s == '#') { *s = 0; break; }
    }
}

/* 把 val 拷进长度为 n 的字段, 超长就截断, 保证以 NUL 结尾; val 为 NULL 时置成空串 */
static void set_str(char *dst, size_t n, const char *val)
{
    if (!val) { if (n) dst[0] = 0; return; }
    size_t l = strlen(val);
    if (l >= n) l = n - 1;
    memcpy(dst, val, l);
    dst[l] = 0;
}

/* 最近一次 conf_load 成功打开的配置文件路径, conf_save 写回它; 没加载成功过时是空串 */
static char g_conf_path[256] = {0};
/* 当前没有被调用 */
const char *conf_get_path(void) { return g_conf_path; }

/*
 * 职责: 把配置文件读进 cfg: 先清零、填默认值, 再逐行用文件里的值覆盖
 * 调用: main.c 的 main, 启动时调用一次
 * 数据: cfg 整份重写. 成功返回 0; 文件打不开返回 -1, 这时 cfg 里只有默认值, 路径也不记录.
 *       数值项用 atoi、strtol、strtof 解析, 解析不出的值按 0 处理
 */
int conf_load(gateway_conf_t *cfg, const char *path)
{
    memset(cfg, 0, sizeof(*cfg));

    /* 1. 清零后填默认值; 没给默认值的字段保持 0 或空串 */
    cfg->rtsp_reconnect_s = 3;
    cfg->rtsp_timeout_us  = 5000000;
    strcpy(cfg->rtsp_transport, "tcp");
    cfg->rtsp_server_enable = 1;
    cfg->rtsp_server_port = 8554;
    cfg->segment_seconds  = 600;
    cfg->storage_min_free_mb = 500;
    strcpy(cfg->segment_prefix, "rec");
    cfg->ai_fps = 1;
    cfg->ai_enable = 1;   /* 默认就开着; token 为空时不会真的上云 */
    cfg->ai_frame_width = 640;
    cfg->ai_jpeg_quality = 70;
    cfg->ai_http_timeout_s = 30;
    cfg->ai_max_queue = 2;
    strcpy(cfg->anthropic_model, "deepseek-v4-pro[1m]");
    cfg->alarm_gpio_led = -1;
    cfg->alarm_gpio_buzzer = -1;
    strcpy(cfg->alarm_trigger_types, "person_detected,danger_alert");
    cfg->alarm_min_confidence = 0.6f;
    cfg->alarm_active_s = 3;
    strcpy(cfg->web_bind, "0.0.0.0");
    cfg->web_port = 8080;
    cfg->web_mjpeg_fps = 5;
    strcpy(cfg->web_root, "/mnt/extsd/gateway/web");
    cfg->mqtt_port = 1883;
    strcpy(cfg->mqtt_client_id, "edgefusion_gateway_imx6ull");
    strcpy(cfg->mqtt_topic, "edgefusion/events");
    strcpy(cfg->log_level, "info");

    /* 2. 打开文件: 打不开就返回 -1 */
    FILE *fp = fopen(path, "r");
    if (!fp) {
        LOG_ERR("无法打开配置文件: %s", path);
        return -1;
    }
    /* 记下路径: 之后 conf_save 写回的就是这个文件 */
    strncpy(g_conf_path, path, sizeof(g_conf_path) - 1);
    g_conf_path[sizeof(g_conf_path) - 1] = 0;

    /* 3. 逐行解析. fgets 每次最多读 1023 字节, 更长的行会被拆成两次读,
     *    后半行里没有等号, 会被跳过 */
    char line[1024];
    int lineno = 0;
    while (fgets(line, sizeof(line), fp)) {
        lineno++;
        strip_comment(line);
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *key = trim(line);
        char *val = trim(eq + 1);
        if (!*key) continue;

        if      (!strcmp(key, "rtsp_url"))            set_str(cfg->rtsp_url, sizeof(cfg->rtsp_url), val);
        else if (!strcmp(key, "rtsp_sub_url"))        set_str(cfg->rtsp_sub_url, sizeof(cfg->rtsp_sub_url), val);
        else if (!strcmp(key, "rtsp_timeout_us"))     cfg->rtsp_timeout_us = strtol(val, NULL, 10);
        else if (!strcmp(key, "rtsp_transport"))      set_str(cfg->rtsp_transport, sizeof(cfg->rtsp_transport), val);
        else if (!strcmp(key, "rtsp_reconnect_s"))    cfg->rtsp_reconnect_s = atoi(val);
        else if (!strcmp(key, "rtsp_server_enable"))  cfg->rtsp_server_enable = atoi(val);
        else if (!strcmp(key, "rtsp_server_port"))    cfg->rtsp_server_port = atoi(val);
        else if (!strcmp(key, "storage_dir"))         set_str(cfg->storage_dir, sizeof(cfg->storage_dir), val);
        else if (!strcmp(key, "segment_seconds"))     cfg->segment_seconds = atoi(val);
        else if (!strcmp(key, "storage_min_free_mb")) cfg->storage_min_free_mb = strtol(val, NULL, 10);
        else if (!strcmp(key, "segment_prefix"))      set_str(cfg->segment_prefix, sizeof(cfg->segment_prefix), val);
        else if (!strcmp(key, "sqlite_db_path"))      set_str(cfg->sqlite_db_path, sizeof(cfg->sqlite_db_path), val);
        else if (!strcmp(key, "ai_enable"))            cfg->ai_enable = atoi(val);
        else if (!strcmp(key, "ai_fps"))              cfg->ai_fps = atoi(val);
        else if (!strcmp(key, "ai_frame_width"))      cfg->ai_frame_width = atoi(val);
        else if (!strcmp(key, "ai_jpeg_quality"))     cfg->ai_jpeg_quality = atoi(val);
        else if (!strcmp(key, "ai_http_timeout_s"))   cfg->ai_http_timeout_s = atoi(val);
        else if (!strcmp(key, "ai_max_queue"))        cfg->ai_max_queue = atoi(val);
        else if (!strcmp(key, "anthropic_base_url"))  set_str(cfg->anthropic_base_url, sizeof(cfg->anthropic_base_url), val);
        else if (!strcmp(key, "anthropic_auth_token"))set_str(cfg->anthropic_auth_token, sizeof(cfg->anthropic_auth_token), val);
        else if (!strcmp(key, "anthropic_model"))     set_str(cfg->anthropic_model, sizeof(cfg->anthropic_model), val);
        else if (!strcmp(key, "ai_prompt"))           set_str(cfg->ai_prompt, sizeof(cfg->ai_prompt), val);
        else if (!strcmp(key, "alarm_gpio_led"))      cfg->alarm_gpio_led = atoi(val);
        else if (!strcmp(key, "alarm_gpio_buzzer"))   cfg->alarm_gpio_buzzer = atoi(val);
        else if (!strcmp(key, "alarm_trigger_types")) set_str(cfg->alarm_trigger_types, sizeof(cfg->alarm_trigger_types), val);
        else if (!strcmp(key, "alarm_min_confidence"))cfg->alarm_min_confidence = strtof(val, NULL);
        else if (!strcmp(key, "alarm_active_s"))      cfg->alarm_active_s = atoi(val);
        else if (!strcmp(key, "web_bind"))            set_str(cfg->web_bind, sizeof(cfg->web_bind), val);
        else if (!strcmp(key, "web_port"))            cfg->web_port = atoi(val);
        else if (!strcmp(key, "web_mjpeg_fps"))       cfg->web_mjpeg_fps = atoi(val);
        else if (!strcmp(key, "web_root"))            set_str(cfg->web_root, sizeof(cfg->web_root), val);
        else if (!strcmp(key, "mqtt_enable"))         cfg->mqtt_enable = atoi(val);
        else if (!strcmp(key, "mqtt_host"))           set_str(cfg->mqtt_host, sizeof(cfg->mqtt_host), val);
        else if (!strcmp(key, "mqtt_port"))           cfg->mqtt_port = atoi(val);
        else if (!strcmp(key, "mqtt_client_id"))      set_str(cfg->mqtt_client_id, sizeof(cfg->mqtt_client_id), val);
        else if (!strcmp(key, "mqtt_topic"))          set_str(cfg->mqtt_topic, sizeof(cfg->mqtt_topic), val);
        else if (!strcmp(key, "mqtt_user"))           set_str(cfg->mqtt_user, sizeof(cfg->mqtt_user), val);
        else if (!strcmp(key, "mqtt_pass"))           set_str(cfg->mqtt_pass, sizeof(cfg->mqtt_pass), val);
        else if (!strcmp(key, "log_level"))           set_str(cfg->log_level, sizeof(cfg->log_level), val);
        else if (!strcmp(key, "log_file"))            set_str(cfg->log_file, sizeof(cfg->log_file), val);
        /* 不认识的 key: 跳过, 不报错 */
    }
    fclose(fp);
    return 0;
}

/* 把 debug、info、warn、error 转成日志级别, 其他值一律按 info;
 * 由 conf_apply_log 和 conf_apply_hot 调用 */
static log_level_t parse_log_level(const char *s)
{
    if (!strcmp(s, "debug")) return LOG_DEBUG;
    if (!strcmp(s, "info"))  return LOG_INFO;
    if (!strcmp(s, "warn"))  return LOG_WARN;
    if (!strcmp(s, "error")) return LOG_ERROR;
    return LOG_INFO;
}

/* 按 cfg 里的 log_level 和 log_file 设置日志; 由 main.c 的 main 在启动时调用 */
void conf_apply_log(const gateway_conf_t *cfg)
{
    log_set_level(parse_log_level(cfg->log_level));
    log_set_file(cfg->log_file);
}

/* 把配置摘要打进日志, token 只打有没有设置; 由 main.c 的 main 在启动时调用 */
void conf_dump(const gateway_conf_t *cfg)
{
    LOG_INF("==== 配置摘要 ====");
    LOG_INF("RTSP 主码流   : %s", cfg->rtsp_url);
    LOG_INF("RTSP 子码流   : %s", cfg->rtsp_sub_url[0] ? cfg->rtsp_sub_url : "(空,用主码流降采样)");
    LOG_INF("RTSP 预览转发 : %s (端口 %d)", cfg->rtsp_server_enable ? "开" : "关", cfg->rtsp_server_port);
    LOG_INF("录像目录      : %s", cfg->storage_dir);
    LOG_INF("单段时长      : %d 秒", cfg->segment_seconds);
    LOG_INF("SQLite        : %s", cfg->sqlite_db_path);
    LOG_INF("AI 帧率       : %d fps, 缩放宽 %dpx, 启用=%s", cfg->ai_fps, cfg->ai_frame_width, cfg->ai_enable ? "是" : "否");
    LOG_INF("云端端点      : %s", cfg->anthropic_base_url);
    LOG_INF("云端模型      : %s", cfg->anthropic_model);
    LOG_INF("云端Token     : %s", cfg->anthropic_auth_token[0] ? "(已设置)" : "(未设置)");
    LOG_INF("报警 GPIO LED : %d, 蜂鸣器: %d", cfg->alarm_gpio_led, cfg->alarm_gpio_buzzer);
    LOG_INF("Web           : %s:%d", cfg->web_bind, cfg->web_port);
    LOG_INF("MQTT          : %s (enable=%d)", cfg->mqtt_host, cfg->mqtt_enable);
    LOG_INF("日志          : level=%s file=%s", cfg->log_level, cfg->log_file);
}


/* 把 cfg 里 key 对应的值格式化成字符串写进 out; key 是认识的配置项时返回 1, 否则返回 0.
 * 所有配置项都会写回, 包括明文的 anthropic_auth_token、mqtt_user、mqtt_pass.
 * 只有 conf_save 调用 */
static int format_value(const gateway_conf_t *cfg, const char *key, char *out, size_t cap)
{
    if      (!strcmp(key, "rtsp_url"))            { snprintf(out, cap, "%s", cfg->rtsp_url); return 1; }
    else if (!strcmp(key, "rtsp_sub_url"))        { snprintf(out, cap, "%s", cfg->rtsp_sub_url[0] ? cfg->rtsp_sub_url : ""); return 1; }
    else if (!strcmp(key, "rtsp_timeout_us"))     { snprintf(out, cap, "%ld", cfg->rtsp_timeout_us); return 1; }
    else if (!strcmp(key, "rtsp_transport"))      { snprintf(out, cap, "%s", cfg->rtsp_transport); return 1; }
    else if (!strcmp(key, "rtsp_reconnect_s"))    { snprintf(out, cap, "%d", cfg->rtsp_reconnect_s); return 1; }
    else if (!strcmp(key, "rtsp_server_enable"))  { snprintf(out, cap, "%d", cfg->rtsp_server_enable); return 1; }
    else if (!strcmp(key, "rtsp_server_port"))    { snprintf(out, cap, "%d", cfg->rtsp_server_port); return 1; }
    else if (!strcmp(key, "storage_dir"))         { snprintf(out, cap, "%s", cfg->storage_dir); return 1; }
    else if (!strcmp(key, "segment_seconds"))     { snprintf(out, cap, "%d", cfg->segment_seconds); return 1; }
    else if (!strcmp(key, "storage_min_free_mb")) { snprintf(out, cap, "%ld", cfg->storage_min_free_mb); return 1; }
    else if (!strcmp(key, "segment_prefix"))      { snprintf(out, cap, "%s", cfg->segment_prefix); return 1; }
    else if (!strcmp(key, "sqlite_db_path"))      { snprintf(out, cap, "%s", cfg->sqlite_db_path); return 1; }
    else if (!strcmp(key, "ai_enable"))           { snprintf(out, cap, "%d", cfg->ai_enable); return 1; }
    else if (!strcmp(key, "ai_fps"))              { snprintf(out, cap, "%d", cfg->ai_fps); return 1; }
    else if (!strcmp(key, "ai_frame_width"))      { snprintf(out, cap, "%d", cfg->ai_frame_width); return 1; }
    else if (!strcmp(key, "ai_jpeg_quality"))     { snprintf(out, cap, "%d", cfg->ai_jpeg_quality); return 1; }
    else if (!strcmp(key, "ai_http_timeout_s"))   { snprintf(out, cap, "%d", cfg->ai_http_timeout_s); return 1; }
    else if (!strcmp(key, "ai_max_queue"))        { snprintf(out, cap, "%d", cfg->ai_max_queue); return 1; }
    else if (!strcmp(key, "anthropic_base_url"))  { snprintf(out, cap, "%s", cfg->anthropic_base_url); return 1; }
    else if (!strcmp(key, "anthropic_auth_token")){ snprintf(out, cap, "%s", cfg->anthropic_auth_token); return 1; }
    else if (!strcmp(key, "anthropic_model"))     { snprintf(out, cap, "%s", cfg->anthropic_model); return 1; }
    else if (!strcmp(key, "ai_prompt"))           { snprintf(out, cap, "%s", cfg->ai_prompt); return 1; }
    else if (!strcmp(key, "alarm_gpio_led"))      { snprintf(out, cap, "%d", cfg->alarm_gpio_led); return 1; }
    else if (!strcmp(key, "alarm_gpio_buzzer"))   { snprintf(out, cap, "%d", cfg->alarm_gpio_buzzer); return 1; }
    else if (!strcmp(key, "alarm_trigger_types")) { snprintf(out, cap, "%s", cfg->alarm_trigger_types); return 1; }
    else if (!strcmp(key, "alarm_min_confidence")){ snprintf(out, cap, "%.6g", cfg->alarm_min_confidence); return 1; }
    else if (!strcmp(key, "alarm_active_s"))      { snprintf(out, cap, "%d", cfg->alarm_active_s); return 1; }
    else if (!strcmp(key, "web_bind"))            { snprintf(out, cap, "%s", cfg->web_bind); return 1; }
    else if (!strcmp(key, "web_port"))            { snprintf(out, cap, "%d", cfg->web_port); return 1; }
    else if (!strcmp(key, "web_mjpeg_fps"))       { snprintf(out, cap, "%d", cfg->web_mjpeg_fps); return 1; }
    else if (!strcmp(key, "web_root"))            { snprintf(out, cap, "%s", cfg->web_root); return 1; }
    else if (!strcmp(key, "mqtt_enable"))         { snprintf(out, cap, "%d", cfg->mqtt_enable); return 1; }
    else if (!strcmp(key, "mqtt_host"))           { snprintf(out, cap, "%s", cfg->mqtt_host); return 1; }
    else if (!strcmp(key, "mqtt_port"))           { snprintf(out, cap, "%d", cfg->mqtt_port); return 1; }
    else if (!strcmp(key, "mqtt_client_id"))      { snprintf(out, cap, "%s", cfg->mqtt_client_id); return 1; }
    else if (!strcmp(key, "mqtt_topic"))          { snprintf(out, cap, "%s", cfg->mqtt_topic); return 1; }
    else if (!strcmp(key, "mqtt_user"))           { snprintf(out, cap, "%s", cfg->mqtt_user); return 1; }
    else if (!strcmp(key, "mqtt_pass"))           { snprintf(out, cap, "%s", cfg->mqtt_pass); return 1; }
    else if (!strcmp(key, "log_level"))           { snprintf(out, cap, "%s", cfg->log_level); return 1; }
    else if (!strcmp(key, "log_file"))            { snprintf(out, cap, "%s", cfg->log_file); return 1; }
    return 0;
}

/*
 * 职责: 把 cfg 写回 conf_load 用过的配置文件: 认识的 key 换成新值, 其他行原样保留
 * 调用: web.c 的 serve_config_post, 在 web 的连接线程上, 每次保存配置调一次
 * 数据: cfg 只读. 成功返回 0; 没有记录过路径、原文件打不开、临时文件建不了、rename 失败都返回 -1,
 *       这时原文件不变. 值原样写出, 不转义: 值里带 # 的部分下次加载时会被当成注释
 */
int conf_save(const gateway_conf_t *cfg)
{
    if (g_conf_path[0] == 0) { LOG_ERR("conf_save: 配置路径未知"); return -1; }
    FILE *fp = fopen(g_conf_path, "r");
    if (!fp) { LOG_ERR("conf_save: 打开失败 %s", g_conf_path); return -1; }

    char tmp_path[256];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", g_conf_path);
    FILE *tmp = fopen(tmp_path, "w");
    if (!tmp) { LOG_ERR("conf_save: 创建临时文件失败 %s", tmp_path); fclose(fp); return -1; }

    char line[2048];
    while (fgets(line, sizeof(line), fp)) {
        /* 1. 逐行处理原文件: 在副本上找出这一行的 key,
         *    是认识的 key 就写新值, 否则原样抄到临时文件 */
        char copy[2048];
        strncpy(copy, line, sizeof(copy) - 1);
        copy[sizeof(copy) - 1] = 0;
        strip_comment(copy);
        char *eq = strchr(copy, '=');
        if (eq) {
            *eq = 0;
            char *key = trim(copy);
            char valbuf[1024];
            if (key[0] && format_value(cfg, key, valbuf, sizeof(valbuf))) {
                /* 行尾注释 (第一个 # 起的部分) 跟在新值后面 */
                char *comment = strchr(line, '#');
                if (comment) {
                    fprintf(tmp, "%s = %s %s", key, valbuf, comment);
                    /* comment 一直指到行尾, 换行符也在里面, 所以这里不再加换行 */
                } else {
                    fprintf(tmp, "%s = %s\n", key, valbuf);
                }
                continue;
            }
        }
        /* 注释行、空行、不认识的 key: 原样写出 */
        fputs(line, tmp);
    }
    fclose(fp);
    /* 2. 把临时文件刷到磁盘 */
    fflush(tmp);
    fsync(fileno(tmp));
    fclose(tmp);

    /* 3. 用 rename 覆盖原文件: 先写完临时文件再整体替换, 不会留下只写了一半的配置文件 */
    if (rename(tmp_path, g_conf_path) != 0) {
        LOG_ERR("conf_save: rename 失败 %s -> %s", tmp_path, g_conf_path);
        unlink(tmp_path);
        return -1;
    }
    LOG_INF("配置已保存: %s", g_conf_path);
    return 0;
}

/*
 * 职责: 把标 "热" 的配置下发给各模块: 调各模块的更新函数, 由它们各抄各的字段, 之后立即生效
 * 调用: web.c 的 serve_config_post, 在 web 的连接线程上, 每次保存配置调一次
 * 数据: cfg 只读, 各模块各抄各的字段. 本函数没有返回值, 也不检查各模块的结果
 * 退出: 不循环; 会阻塞: cloud_ai_reload 在启用状态翻转时要等云 AI 线程从上云调用里返回
 */
void conf_apply_hot(const gateway_conf_t *cfg)
{
    log_set_level(parse_log_level(cfg->log_level));
    alarm_reload(cfg);
    cloud_ai_reload(cfg);
    frame_grabber_set_target_fps(cfg->web_mjpeg_fps);
    stream_receiver_set_segment_seconds(cfg->segment_seconds);
    LOG_INF("热重载已应用(log_level/alarm/ai/mjpeg_fps/segment_seconds)");
}
