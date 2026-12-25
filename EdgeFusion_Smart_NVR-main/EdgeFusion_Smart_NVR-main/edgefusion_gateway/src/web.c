/*
 * web.c —— 输出端和控制端: 自写的小型 HTTP 服务, 提供预览、录像回放、事件查看和配置修改
 * 上游: main.c 的 main (web_start、web_stop); 网络: 浏览器发来的 HTTP 请求, 每个连接一个线程
 * 下游: frame_grabber.c 的 frame_grabber_get_jpeg (预览和抓图);
 *       stream_receiver.c 的 stream_receiver_get_status;
 *       rtsp_server.c 的 rtsp_server_client_count; cloud_ai.c 的 cloud_ai_get_status;
 *       event_bus.c 的 event_bus_count、event_bus_query_filtered、event_bus_get;
 *       conf.c 的 conf_save、conf_apply_hot (保存配置);
 *       文件: 录像目录、快照文件、web_root 下的静态文件
 * 数据: 每个响应的头部都带 Connection: close, 发完就断开. g_cfg 是本模块的配置副本,
 *       保存配置成功后才整份替换
 * 生命周期: 监听线程由 web_start 创建、web_stop 等它退出;
 *           每个连接的线程用 pthread_detach 分离, 没有人等它
 * 说明: 本模块没有锁. 已知缺陷: 一个连接线程整份替换 g_cfg 时,
 *       同时读 g_cfg 的连接线程读到的值不保证完整.
 *       一次请求只 recv 一遍请求头 (最多 4095 字节), 请求体按 Content-Length 补读
 */

#include "web.h"
#include "log.h"
#include "conf.h"
#include "frame_grabber.h"
#include "event_bus.h"
#include "stream_receiver.h"
#include "rtsp_server.h"
#include "cloud_ai.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* 全局状态. g_running 由 web_start 和 web_stop 改, 监听线程和 serve_mjpeg 的循环读;
 * g_listen_fd 由监听线程建、web_stop 关; g_tid 是监听线程.
 * g_bind、g_port、g_storage_dir、g_web_root 在 web_start 里抄一次, 之后只读;
 * g_cfg 是本模块的配置副本: web_start 抄一次, 之后 serve_config_post 在保存成功后整份替换 */
static volatile int g_running = 0;
static pthread_t    g_tid;
static int          g_listen_fd = -1;
static char         g_bind[64];
static int          g_port;
static char         g_storage_dir[256];
static char         g_web_root[256];
static gateway_conf_t g_cfg;

/* 原地解码: 加号变空格, 百分号加两位十六进制变成对应的字节.
 * 只有 handle_client_inner (解码路径) 和 serve_events (解码 type 参数) 用 */
static void url_decode(char *s)
{
    char *p = s;
    while (*s) {
        if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            int hi = (s[1] >= 'A') ? (s[1] & 0xDF) - 'A' + 10 : s[1] - '0';
            int lo = (s[2] >= 'A') ? (s[2] & 0xDF) - 'A' + 10 : s[2] - '0';
            *p++ = (char)((hi << 4) | lo);
            s += 3;
        } else if (*s == '+') {
            *p++ = ' '; s++;
        } else {
            *p++ = *s++;
        }
    }
    *p = 0;
}

/* 按文件扩展名取 Content-Type, 不认识的扩展名一律给 application/octet-stream.
 * 只有 serve_static 调用 */
static const char *mime_type(const char *path)
{
    const char *ext = strrchr(path, '.');
    if (!ext) return "application/octet-stream";
    if (!strcmp(ext, ".html") || !strcmp(ext, ".htm")) return "text/html; charset=utf-8";
    if (!strcmp(ext, ".css"))  return "text/css; charset=utf-8";
    if (!strcmp(ext, ".js"))   return "application/javascript; charset=utf-8";
    if (!strcmp(ext, ".json")) return "application/json; charset=utf-8";
    if (!strcmp(ext, ".png"))  return "image/png";
    if (!strcmp(ext, ".jpg") || !strcmp(ext, ".jpeg")) return "image/jpeg";
    if (!strcmp(ext, ".svg"))  return "image/svg+xml";
    if (!strcmp(ext, ".ico"))  return "image/x-icon";
    if (!strcmp(ext, ".woff2"))return "font/woff2";
    if (!strcmp(ext, ".woff")) return "font/woff";
    if (!strcmp(ext, ".mp4"))  return "video/mp4";
    return "application/octet-stream";
}

/* 把 s 转义成能放进 JSON 字符串的文本, 写进 dst (最多 cap 字节, 超出的部分丢掉), 返回写出的长度.
 * 只处理双引号、反斜杠、换行、回车、制表符这五种, 其余控制字符直接丢掉, 汉字原样拷贝.
 * 只有 serve_events 和 serve_event_detail 调用 */
static int json_escape(char *dst, size_t cap, const char *s)
{
    size_t o = 0;
    for (; *s && o + 2 < cap; s++) {
        switch (*s) {
            case '"':  if (o + 2 < cap) { dst[o++]='\\'; dst[o++]='"'; } break;
            case '\\': if (o + 2 < cap) { dst[o++]='\\'; dst[o++]='\\'; } break;
            case '\n': if (o + 2 < cap) { dst[o++]='\\'; dst[o++]='n'; } break;
            case '\r': if (o + 2 < cap) { dst[o++]='\\'; dst[o++]='r'; } break;
            case '\t': if (o + 2 < cap) { dst[o++]='\\'; dst[o++]='t'; } break;
            default:
                if ((unsigned char)*s < 0x20) {}
                else { dst[o++] = *s; }
        }
    }
    dst[o] = 0;
    return (int)o;
}

/* 发一个最小的 HTTP 响应: 状态行、Content-Type、Content-Length、Connection: close, 再发正文.
 * 认识的状态码只有 200、206、400、403、404、405, 别的一律按 500 发. send 的返回值不检查 */
static void send_http(int cfd, int code, const char *ctype, const char *body, int body_len)
{
    const char *status = (code == 200) ? "200 OK" :
                         (code == 206) ? "206 Partial Content" :
                         (code == 400) ? "400 Bad Request" :
                         (code == 403) ? "403 Forbidden" :
                         (code == 404) ? "404 Not Found" :
                         (code == 405) ? "405 Method Not Allowed" : "500 Internal Server Error";
    char hdr[512];
    int hlen;
    if (ctype) {
        hlen = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
            status, ctype, body_len);
    } else {
        hlen = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 %s\r\nContent-Length: %d\r\nConnection: close\r\n\r\n",
            status, body_len);
    }
    send(cfd, hdr, hlen, 0);
    if (body && body_len > 0) send(cfd, body, body_len, 0);
}

/* 按 JSON 类型发正文; 各处理函数都用它发 JSON 响应 */
static void send_json(int cfd, int code, const char *body, int len)
{
    send_http(cfd, code, "application/json; charset=utf-8", body, len);
}

/*
 * 职责: 把 web_root 下的一个静态文件发给客户端
 * 调用: handle_client_inner, GET 请求没匹配上其他路径时 (兜底)
 * 数据: 路径直接拼在 g_web_root 后面, 含 ".." 的回 403; 是目录时改发它下面的 index.html;
 *       打不开回 404. 整个文件按 32KB 一块循环发出, 不支持 Range
 */
static void serve_static(int cfd, const char *url_path)
{
    /* 根路径 "/" 默认返回 index.html */
    if (!strcmp(url_path, "/")) url_path = "/index.html";

    /* 防目录穿越攻击 */
    if (strstr(url_path, "..")) {
        const char *e = "HTTP/1.1 403 Forbidden\r\nConnection: close\r\n\r\n";
        send(cfd, e, strlen(e), 0);
        return;
    }

    char fpath[512];
    snprintf(fpath, sizeof(fpath), "%s%s", g_web_root, url_path);

    /* 若是目录则改走其下 index.html */
    struct stat st;
    if (stat(fpath, &st) == 0 && S_ISDIR(st.st_mode)) {
        size_t l = strlen(fpath);
        snprintf(fpath + l, sizeof(fpath) - l, "/index.html");
    }

    int fd = open(fpath, O_RDONLY);
    if (fd < 0) {
        const char *e = "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n";
        send(cfd, e, strlen(e), 0);
        return;
    }

    fstat(fd, &st);
    long total = (long)st.st_size;

    const char *mime = mime_type(fpath);
    char hdr[512];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %ld\r\n"
        "Cache-Control: max-age=3600\r\nConnection: close\r\n\r\n",
        mime, total);
    send(cfd, hdr, hlen, 0);

    char buf[32 * 1024];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        if (send(cfd, buf, n, 0) < 0) break;
    }
    close(fd);
}

/*
 * 职责: MJPEG 预览: 一次请求之后不停地把最新一帧 JPEG 推给浏览器, 直到连接断开或服务停止
 * 调用: handle_client_inner, GET /stream
 * 数据: 每一帧都是 frame_grabber_get_jpeg 给的拷贝, 发完就释放. 对内是轮询 frame_grabber 取最新帧,
 *       对浏览器是一次 GET 之后持续推. 发得慢只会拖住这个连接自己的线程
 * 退出: send 失败 (客户端断开)、g_running 被 web_stop 清零、连续 100 次 (约 10 秒) 取不到帧
 */
static void serve_mjpeg(int cfd)
{
    const char *header =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: multipart/x-mixed-replace; boundary=framebound\r\n"
        "Cache-Control: no-cache\r\n"
        "Connection: close\r\n\r\n";
    if (send(cfd, header, strlen(header), 0) < 0) return;

    int empty_count = 0;
    while (g_running) {
        uint8_t *jpeg = NULL;
        int sz = frame_grabber_get_jpeg(&jpeg);
        if (sz <= 0 || !jpeg) {
            if (jpeg) free(jpeg);
            usleep(100 * 1000);
            if (++empty_count > 100) break;
            continue;
        }
        empty_count = 0;

        char part_hdr[128];
        int hlen = snprintf(part_hdr, sizeof(part_hdr),
            "\r\n--framebound\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n\r\n", sz);
        if (send(cfd, part_hdr, hlen, 0) < 0) { free(jpeg); break; }
        if (send(cfd, jpeg, sz, 0) < 0) { free(jpeg); break; }
        send(cfd, "\r\n", 2, 0);
        free(jpeg);
        /* 已知缺陷: 这里的间隔写死 200 毫秒, 预览最高约 5 帧每秒,
         * web_mjpeg_fps 调到 5 以上不会让预览更快 */
        usleep(200 * 1000);
    }
}

/* 把 frame_grabber 里最新的一张 JPEG 发出去; 还没有帧时回 503.
 * 由 handle_client_inner 在 GET /api/snapshot 时调用 */
static void serve_snapshot_jpeg(int cfd)
{
    uint8_t *jpeg = NULL;
    int sz = frame_grabber_get_jpeg(&jpeg);
    if (sz <= 0 || !jpeg) {
        const char *e = "HTTP/1.1 503 Service Unavailable\r\n"
                        "Content-Type: text/plain\r\nConnection: close\r\n\r\n"
                        "No frame available";
        send(cfd, e, strlen(e), 0);
        return;
    }
    char hdr[256];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n"
        "Cache-Control: no-cache\r\nConnection: close\r\n\r\n", sz);
    send(cfd, hdr, hlen, 0);
    send(cfd, jpeg, sz, 0);
    free(jpeg);
}

/*
 * 职责: 把各模块的运行状态汇成一个 JSON 发出去
 * 调用: handle_client_inner, GET /api/status
 * 数据: 状态来自 stream_receiver_get_status、rtsp_server_client_count、
 *       cloud_ai_get_status、event_bus_count; 取不到状态的模块按未连接或未启用填.
 *       结果拼进 4096 字节的栈上缓冲
 */
static void serve_status(int cfd)
{
    char json[4096];
    int off = 0;

    stream_status_t ss;
    int have_stream = (stream_receiver_get_status(&ss) == 0);

    /* 录像状态不用另外查: stream_receiver_get_status 的结果里已经带了录像、当前段和码率 */

    int rtsp_clients = rtsp_server_client_count();

    cloud_ai_status_t ai;
    int have_ai = (cloud_ai_get_status(&ai) == 0);

    long total_events = event_bus_count(NULL);

    off += snprintf(json + off, sizeof(json) - off, "{");

    off += snprintf(json + off, sizeof(json) - off,
        "\"stream\":{");
    if (have_stream) {
        off += snprintf(json + off, sizeof(json) - off,
            "\"connected\":%s,\"width\":%d,\"height\":%d,\"fps\":%d,"
            "\"recording\":%s,\"cur_segment\":\"%s\",\"bitrate_kbps\":%d",
            ss.connected ? "true" : "false",
            ss.width, ss.height, ss.fps,
            ss.recording ? "true" : "false",
            ss.cur_segment, ss.bitrate_kbps);
    } else {
        off += snprintf(json + off, sizeof(json) - off,
            "\"connected\":false");
    }
    off += snprintf(json + off, sizeof(json) - off, "}");

    off += snprintf(json + off, sizeof(json) - off,
        ",\"rtsp_server\":{\"clients\":%d}", rtsp_clients);

    off += snprintf(json + off, sizeof(json) - off,
        ",\"cloud_ai\":{");
    if (have_ai) {
        off += snprintf(json + off, sizeof(json) - off,
            "\"enabled\":%s,\"running\":%s",
            ai.enabled ? "true" : "false",
            ai.running ? "true" : "false");
    } else {
        off += snprintf(json + off, sizeof(json) - off,
            "\"enabled\":false,\"running\":false");
    }
    off += snprintf(json + off, sizeof(json) - off, "}");

    off += snprintf(json + off, sizeof(json) - off,
        ",\"events_total\":%ld", total_events);

    off += snprintf(json + off, sizeof(json) - off, "}");
    send_json(cfd, 200, json, off);
}

/* strcmp 的反序: 给 serve_recordings 里的 qsort 用, 让文件名按降序排, 新的在前 */
static int strcmp_desc(const char *a, const char *b)
{
    return strcmp(b, a);
}

/*
 * 职责: 列出录像目录 (g_storage_dir) 里的 .mp4 文件, 按文件名降序 (新的在前) 拼成 JSON 发出去
 * 调用: handle_client_inner, GET /api/recordings
 * 数据: 文件名和大小先收进动态数组, 按需加倍; 目录打不开或内存不够时回一个空列表 [],
 *       数组扩容失败时只返回已经收集到的文件
 */
static void serve_recordings(int cfd)
{
    /* 先把文件名和大小收进动态数组, 排序后再拼 JSON. 用动态分配是因为录像文件多时 (几百个)
     * 固定大小的缓冲会装不下 */
    DIR *d = opendir(g_storage_dir);
    if (!d) {
        const char *e = "[]";
        send_json(cfd, 200, e, (int)strlen(e));
        return;
    }

    struct rec_entry {
        char name[256];
        long size;
    };
    int cap = 64, cnt = 0;
    struct rec_entry *list = malloc(sizeof(struct rec_entry) * cap);
    if (!list) { closedir(d); const char *e = "[]"; send_json(cfd, 200, e, 2); return; }

    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        const char *name = e->d_name;
        if (name[0] == '.') continue;
        size_t l = strlen(name);
        if (l < 5 || l >= sizeof(list[0].name) || strcmp(name + l - 4, ".mp4")) continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", g_storage_dir, name);
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (cnt >= cap) {
            cap *= 2;
            struct rec_entry *nl = realloc(list, sizeof(struct rec_entry) * cap);
            if (!nl) break;      /* 数组扩容失败: 到此为止, 已收集的照常返回 */
            list = nl;
        }
        strncpy(list[cnt].name, name, sizeof(list[cnt].name) - 1);
        list[cnt].name[sizeof(list[cnt].name) - 1] = 0;
        list[cnt].size = (long)st.st_size;
        cnt++;
    }
    closedir(d);

    /* 按文件名降序: 文件名里带时间戳 (rec_YYYYmmdd_HHMMSS_NN.mp4), 字典序就是时间顺序 */
    qsort(list, cnt, sizeof(struct rec_entry),
          (int (*)(const void *, const void *))strcmp_desc);

    /* 按每个名字的长度估算 JSON 的大小, 另留 16 字节余量 */
    size_t need = 2;  /* "[]" */
    for (int i = 0; i < cnt; i++)
        need += strlen(list[i].name) + 32 + (i ? 1 : 0);
    char *json = malloc(need + 16);
    if (!json) { free(list); const char *e = "[]"; send_json(cfd, 200, e, 2); return; }

    int off = 0;
    off += snprintf(json + off, need + 16 - off, "[");
    for (int i = 0; i < cnt; i++) {
        off += snprintf(json + off, need + 16 - off,
            "%s{\"name\":\"%s\",\"size\":%ld}",
            i ? "," : "", list[i].name, list[i].size);
    }
    off += snprintf(json + off, need + 16 - off, "]");

    send_json(cfd, 200, json, off);
    free(json);
    free(list);
}

/*
 * 职责: 把一个录像段发给客户端, 支持 HTTP Range 只取文件的一部分 (拖动进度条用)
 * 调用: handle_client_inner, GET /rec/<name>; range_hdr 是请求里的 Range 头, 没有就是 NULL
 * 数据: 路径直接拼在 g_storage_dir 后面, 含 ".." 的回 403, 打不开回 404.
 *       带 Range 且写的是 bytes= 时回 206 和 Content-Range, 否则回 200 发整个文件
 */
static void serve_file(int cfd, const char *name, const char *range_hdr)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", g_storage_dir, name);
    if (strstr(name, "..")) {
        const char *e = "HTTP/1.1 403 Forbidden\r\nConnection: close\r\n\r\n";
        send(cfd, e, strlen(e), 0); return;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        const char *e = "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n";
        send(cfd, e, strlen(e), 0); return;
    }
    struct stat st;
    fstat(fd, &st);
    long total = (long)st.st_size;
    long start = 0, end = total - 1;

    int partial = 0;
    if (range_hdr && strstr(range_hdr, "bytes=")) {
        const char *p = strstr(range_hdr, "bytes=") + 6;
        start = strtol(p, NULL, 10);
        const char *dash = strchr(p, '-');
        if (dash && *(dash + 1) >= '0' && *(dash + 1) <= '9') {
            end = strtol(dash + 1, NULL, 10);
        }
        /* 越界的值不回 416, 而是收回来: start 越界从头开始, end 越界取到文件末尾.
         * 已知缺陷: bytes=-N (只要末尾 N 字节) 会被当成 0 到 N; end 小于 start 时
         * Content-Length 是负数, 正文为空 */
        if (start < 0 || start >= total) start = 0;
        if (end < 0 || end >= total) end = total - 1;
        partial = 1;
    }

    long content_len = end - start + 1;
    char hdr[512];
    int hlen;
    if (partial) {
        hlen = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 206 Partial Content\r\n"
            "Content-Type: video/mp4\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Range: bytes %ld-%ld/%ld\r\n"
            "Content-Length: %ld\r\n"
            "Connection: close\r\n\r\n",
            start, end, total, content_len);
    } else {
        hlen = snprintf(hdr, sizeof(hdr),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: video/mp4\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Length: %ld\r\n"
            "Connection: close\r\n\r\n",
            content_len);
    }
    send(cfd, hdr, hlen, 0);

    lseek(fd, start, SEEK_SET);
    char buf[32 * 1024];
    long sent = 0;
    while (sent < content_len) {
        long want = content_len - sent;
        if (want > (long)sizeof(buf)) want = sizeof(buf);
        ssize_t n = read(fd, buf, want);
        if (n <= 0) break;
        if (send(cfd, buf, n, 0) < 0) break;
        sent += n;
    }
    close(fd);
}

/*
 * 职责: 按条件列出事件, 拼成 JSON 发出去
 * 调用: handle_client_inner, GET /api/events; query 是查询串,
 *       支持 limit、offset、type 三个参数, 都可以不带
 * 数据: limit 默认 50, 允许 1 到 200; offset 小于 0 时按 0; type 最多取 31 个字节, 再做 URL 解码.
 *       JSON 缓冲不够时加倍; 加倍时内存不够就不发响应, 直接断开.
 *       已知缺陷: 结果数组只有 64 个位置, limit 超过 64 也只返回 64 条.
 *       已知缺陷: 每条记录只预留 512 字节, 而一条记录转义后能超过 512 字节
 *       (光 description 就能到 510 字节). 超长时 snprintf 截断, off 仍按完整长度累加:
 *       结果 JSON 中间夹着没初始化的字节; 最后一条超长时, 末尾写 "]" 的位置已经越过缓冲区
 */
static void serve_events(int cfd, const char *query)
{
    int limit = 50, offset = 0;
    char type_filter[32] = {0};
    if (query) {
        const char *p = strstr(query, "limit=");
        if (p) limit = atoi(p + 6);
        p = strstr(query, "offset=");
        if (p) offset = atoi(p + 7);
        p = strstr(query, "type=");
        if (p) {
            const char *v = p + 5;
            const char *amp = strchr(v, '&');
            int vl = amp ? (int)(amp - v) : (int)strlen(v);
            if (vl > 31) vl = 31;
            memcpy(type_filter, v, vl);
            type_filter[vl] = 0;
            url_decode(type_filter);
        }
        if (limit <= 0 || limit > 200) limit = 50;
        if (offset < 0) offset = 0;
    }

    event_t evs[64];
    int n = event_bus_query_filtered(evs, limit > 64 ? 64 : limit,
                                     type_filter[0] ? type_filter : NULL, offset);

    size_t cap = 4096;
    /* 已知缺陷: malloc 的返回值不检查 */
    char *json = malloc(cap);
    int off = 0;
    off += snprintf(json + off, cap - off, "[");
    for (int i = 0; i < n; i++) {
        char esc_desc[600];
        json_escape(esc_desc, sizeof(esc_desc), evs[i].description);
        const char *snap = "";
        char snapname[64] = {0};
        if (evs[i].jpeg_path[0]) {
            const char *base = strrchr(evs[i].jpeg_path, '/');
            snprintf(snapname, sizeof(snapname), "%s", base ? base + 1 : evs[i].jpeg_path);
            snap = snapname;
        }
        int need = 512;
        while ((int)cap - off < need) {
            cap *= 2;
            char *nb = realloc(json, cap);
            if (!nb) { free(json); return; }
            json = nb;
        }
        off += snprintf(json + off, cap - off,
            "%s{\"id\":%ld,\"ts\":%lld,\"event_type\":\"%s\",\"confidence\":%.2f,"
            "\"description\":\"%s\",\"suggested_action\":\"%s\",\"snapshot\":\"%s\"}",
            i ? "," : "",
            evs[i].id, (long long)evs[i].created_at,
            evs[i].event_type, evs[i].confidence,
            esc_desc, evs[i].suggested_action, snap);
    }
    off += snprintf(json + off, cap - off, "]");
    send_json(cfd, 200, json, off);
    free(json);
}

/* 按 id 取一条事件发出去, 没有这个 id 时回 404.
 * 由 handle_client_inner 在 GET /api/event/<id> 时调用 */
static void serve_event_detail(int cfd, long id)
{
    event_t ev;
    if (event_bus_get(id, &ev) != 0) {
        const char *e = "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n";
        send(cfd, e, strlen(e), 0);
        return;
    }
    char esc_desc[600];
    json_escape(esc_desc, sizeof(esc_desc), ev.description);
    const char *base = strrchr(ev.jpeg_path, '/');
    char json[1024];
    int off = snprintf(json, sizeof(json),
        "{\"id\":%ld,\"ts\":%lld,\"event_type\":\"%s\",\"confidence\":%.2f,"
        "\"description\":\"%s\",\"suggested_action\":\"%s\",\"snapshot\":\"%s\"}",
        ev.id, (long long)ev.created_at, ev.event_type, ev.confidence,
        esc_desc, ev.suggested_action, ev.jpeg_path[0] ? (base ? base + 1 : ev.jpeg_path) : "");
    send_json(cfd, 200, json, off);
}

/* 把事件的快照 JPEG 发出去: name 必须是 evt_<id>.jpg,
 * 快照路径取自 event_bus 里这条事件的 jpeg_path.
 * 名字含 ".."、查不到事件、事件没有快照、文件打不开, 这四种情况都回 404.
 * 由 handle_client_inner 在 GET /snap/<name> 时调用 */
static void serve_snapshot(int cfd, const char *name)
{
    if (strstr(name, "..")) {
        const char *e = "HTTP/1.1 403 Forbidden\r\nConnection: close\r\n\r\n";
        send(cfd, e, strlen(e), 0); return;
    }
    long id = -1;
    if (sscanf(name, "evt_%ld.jpg", &id) != 1) {
        const char *e = "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n";
        send(cfd, e, strlen(e), 0); return;
    }
    event_t ev;
    if (event_bus_get(id, &ev) != 0 || ev.jpeg_path[0] == 0) {
        const char *e = "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n";
        send(cfd, e, strlen(e), 0); return;
    }
    int fd = open(ev.jpeg_path, O_RDONLY);
    if (fd < 0) {
        const char *e = "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n";
        send(cfd, e, strlen(e), 0); return;
    }
    struct stat st;
    fstat(fd, &st);
    char hdr[256];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nContent-Length: %ld\r\n"
        "Cache-Control: no-cache\r\nConnection: close\r\n\r\n", (long)st.st_size);
    send(cfd, hdr, hlen, 0);
    char buf[16 * 1024];
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        if (send(cfd, buf, n, 0) < 0) break;
    }
    close(fd);
}

/*
 * 职责: 把本模块的配置副本 g_cfg 拼成 JSON 发出去
 * 调用: handle_client_inner, GET /api/config
 * 数据: 键名和 conf.h 里的字段名一致. 凭据掩码: anthropic_auth_token 只回显前 8 个字符
 *       (不足 8 个时什么都不回显), 后面接 ****; mqtt_pass 只回显有没有设置.
 *       结果拼进 4096 字节的栈上缓冲.
 *       已知缺陷: 字段值不做 JSON 转义, 值里带双引号时这个响应不是合法的 JSON
 */
static void serve_config_get(int cfd)
{
    char json[4096];
    int off = 0;
    gateway_conf_t *c = &g_cfg;

    off += snprintf(json + off, sizeof(json) - off, "{");

    off += snprintf(json + off, sizeof(json) - off,
        "\"rtsp_url\":\"%s\",\"rtsp_sub_url\":\"%s\",\"rtsp_timeout_us\":%ld,"
        "\"rtsp_transport\":\"%s\",\"rtsp_reconnect_s\":%d,",
        c->rtsp_url, c->rtsp_sub_url, c->rtsp_timeout_us,
        c->rtsp_transport, c->rtsp_reconnect_s);

    off += snprintf(json + off, sizeof(json) - off,
        "\"rtsp_server_enable\":%s,\"rtsp_server_port\":%d,",
        c->rtsp_server_enable ? "true" : "false", c->rtsp_server_port);

    off += snprintf(json + off, sizeof(json) - off,
        "\"storage_dir\":\"%s\",\"segment_seconds\":%d,\"storage_min_free_mb\":%ld,"
        "\"segment_prefix\":\"%s\",",
        c->storage_dir, c->segment_seconds, c->storage_min_free_mb, c->segment_prefix);

    off += snprintf(json + off, sizeof(json) - off,
        "\"ai_enable\":%s,\"ai_fps\":%d,\"ai_frame_width\":%d,\"ai_jpeg_quality\":%d,"
        "\"ai_http_timeout_s\":%d,\"ai_max_queue\":%d,"
        "\"anthropic_base_url\":\"%s\",",
        c->ai_enable ? "true" : "false",
        c->ai_fps, c->ai_frame_width, c->ai_jpeg_quality,
        c->ai_http_timeout_s, c->ai_max_queue, c->anthropic_base_url);
    /* token 只回显前 8 个字符, 后面接 ****; 不超过 8 个字符时只回显 **** */
    if (c->anthropic_auth_token[0]) {
        char masked[64];
        int tl = (int)strlen(c->anthropic_auth_token);
        if (tl <= 8) {
            snprintf(masked, sizeof(masked), "****");
        } else {
            snprintf(masked, sizeof(masked), "%.8s****", c->anthropic_auth_token);
        }
        off += snprintf(json + off, sizeof(json) - off,
            "\"anthropic_auth_token\":\"%s\",", masked);
    } else {
        off += snprintf(json + off, sizeof(json) - off,
            "\"anthropic_auth_token\":\"\",");
    }
    off += snprintf(json + off, sizeof(json) - off,
        "\"anthropic_model\":\"%s\",\"ai_prompt\":\"%s\",",
        c->anthropic_model, c->ai_prompt);

    off += snprintf(json + off, sizeof(json) - off,
        "\"alarm_gpio_led\":%d,\"alarm_gpio_buzzer\":%d,"
        "\"alarm_trigger_types\":\"%s\",\"alarm_min_confidence\":%.2f,"
        "\"alarm_active_s\":%d,",
        c->alarm_gpio_led, c->alarm_gpio_buzzer,
        c->alarm_trigger_types, c->alarm_min_confidence, c->alarm_active_s);

    off += snprintf(json + off, sizeof(json) - off,
        "\"web_bind\":\"%s\",\"web_port\":%d,\"web_mjpeg_fps\":%d,\"web_root\":\"%s\",",
        c->web_bind, c->web_port, c->web_mjpeg_fps, c->web_root);

    off += snprintf(json + off, sizeof(json) - off,
        "\"mqtt_enable\":%s,\"mqtt_host\":\"%s\",\"mqtt_port\":%d,"
        "\"mqtt_client_id\":\"%s\",\"mqtt_topic\":\"%s\","
        "\"mqtt_user\":\"%s\",\"mqtt_pass\":\"%s\",",
        c->mqtt_enable ? "true" : "false",
        c->mqtt_host, c->mqtt_port, c->mqtt_client_id, c->mqtt_topic,
        c->mqtt_user, c->mqtt_pass[0] ? "****" : "");

    off += snprintf(json + off, sizeof(json) - off,
        "\"log_level\":\"%s\",\"log_file\":\"%s\"",
        c->log_level, c->log_file);

    off += snprintf(json + off, sizeof(json) - off, "}");
    send_json(cfd, 200, json, off);
}

/* 在 JSON 文本里找 "key" 后面的字符串值, 解掉转义后拷进 out (超长截断);
 * 找到返回 0, 找不到或后面不是字符串返回 -1. 只是在文本里找子串, 不做完整的 JSON 解析.
 * 只有 serve_config_post 调用 */
static int json_get_str(const char *json, const char *key, char *out, int outcap)
{
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p += strlen(pat);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    if (*p != '"') return -1;
    p++;
    int o = 0;
    while (*p && *p != '"' && o < outcap - 1) {
        if (*p == '\\' && *(p + 1)) {
            p++;
            switch (*p) {
                case '"':  out[o++] = '"'; break;
                case '\\': out[o++] = '\\'; break;
                case 'n':  out[o++] = '\n'; break;
                case 'r':  out[o++] = '\r'; break;
                case 't':  out[o++] = '\t'; break;
                default:   out[o++] = *p; break;
            }
        } else {
            out[o++] = *p;
        }
        p++;
    }
    out[o] = 0;
    return 0;
}

/* 在 JSON 文本里找 "key" 后面的整数, 用 atoi 解析; 找到返回 0, 找不到返回 -1.
 * 只有 serve_config_post 调用 */
static int json_get_int(const char *json, const char *key, int *out)
{
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p += strlen(pat);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    *out = atoi(p);
    return 0;
}

/* 在 JSON 文本里找 "key" 后面的浮点数, 用 atof 解析; 找到返回 0, 找不到返回 -1.
 * 只有 serve_config_post 调用 */
static int json_get_float(const char *json, const char *key, float *out)
{
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p += strlen(pat);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    *out = (float)atof(p);
    return 0;
}

/* 在 JSON 文本里找 "key" 后面的布尔值: 是 true 就置 1, 其他一律置 0; 找到返回 0, 找不到返回 -1.
 * 只有 serve_config_post 调用 */
static int json_get_bool(const char *json, const char *key, int *out)
{
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return -1;
    p += strlen(pat);
    while (*p == ' ' || *p == ':' || *p == '\t') p++;
    if (!strncmp(p, "true", 4)) { *out = 1; return 0; }
    *out = 0;
    return 0;
}

/* 整数范围检查: v 不在 lo 到 hi 之间时把原因写进 err 并返回 -1, 否则返回 0.
 * 只有 validate_conf 调用 */
static int conf_check_range(int v, int lo, int hi, const char *name,
                            char *err, size_t errsz)
{
    if (v < lo || v > hi) {
        snprintf(err, errsz, "%s: expect %d-%d, got %d", name, lo, hi, v);
        return -1;
    }
    return 0;
}

/* 浮点数的范围检查, 规则同 conf_check_range */
static int conf_check_frange(float v, float lo, float hi, const char *name,
                             char *err, size_t errsz)
{
    if (v < lo || v > hi) {
        snprintf(err, errsz, "%s: expect %.1f-%.1f, got %.3f", name, lo, hi, v);
        return -1;
    }
    return 0;
}

/*
 * 职责: 检查一份配置里的关键字段是否合法
 * 调用: serve_config_post, 在全部字段解析完之后、conf_save 之前; 只检查, 不修改
 * 数据: c 只读. 遇到第一处不合法就把原因写进 err 并返回 -1, 全部合法返回 0.
 *       原因里不回显字段的原值: 一是原值里的双引号会破坏 JSON 响应, 二是凭据不能进响应和日志
 */
static int validate_conf(const gateway_conf_t *c, char *err, size_t errsz)
{
    /* 端口限 1 到 65535. 小于 1024 的特权端口不拦: 嵌入式部署常用最高权限运行, 拦了会拒绝合法配置;
     * 拦的是 0 和大于 65535 (bind 的参数非法): 这种值存盘后当时没有症状,
     * 下次启动 web 和 rtsp 直接起不来 */
    if (conf_check_range(c->web_port, 1, 65535, "web_port", err, errsz))
        return -1;
    if (conf_check_range(c->rtsp_server_port, 1, 65535, "rtsp_server_port", err, errsz))
        return -1;
    if (conf_check_range(c->mqtt_port, 1, 65535, "mqtt_port", err, errsz))
        return -1;

    /* 帧率限 1 到 30. 帧率为 0 时 emit_jpeg_from_frame 里的节流整个不起作用,
     * 每一帧都解码、缩放、编 JPEG, CPU 被占满. 上限取源流帧率的量级, 再高没有收益;
     * 云 AI 这边每张图都是一次计费调用 */
    if (conf_check_range(c->web_mjpeg_fps, 1, 30, "web_mjpeg_fps", err, errsz))
        return -1;
    if (conf_check_range(c->ai_fps, 1, 30, "ai_fps", err, errsz))
        return -1;

    /* 单段时长限 10 到 86400 秒. recorder_write_packet 比较段时长时没有守卫: 不大于 0 时
     * 每个关键帧都会开一个新段 (文件数量爆炸). 下限 10 秒防止切得太碎 (小文件多, 存储卡磨损),
     * 上限一天防止单个文件过大 */
    if (conf_check_range(c->segment_seconds, 10, 86400, "segment_seconds", err, errsz))
        return -1;

    /* JPEG 质量限 1 到 100 (FFmpeg 的 qscale 范围), 越界时的行为没有定义 */
    if (conf_check_range(c->ai_jpeg_quality, 1, 100, "ai_jpeg_quality", err, errsz))
        return -1;

    /* 置信度是概率: 大于 1 永远不触发 (报警悄悄失效), 小于 0 永远触发 */
    if (conf_check_frange(c->alarm_min_confidence, 0.0f, 1.0f,
                          "alarm_min_confidence", err, errsz))
        return -1;

    /* GPIO 编号限 -1 到 1023: 负数表示不启用这一路 (合法), 其余要在 sysfs 常见的编号范围内;
     * 越界的值到响铃时导出和写入会失败, 报警悄悄断掉 */
    if (conf_check_range(c->alarm_gpio_led, -1, 1023, "alarm_gpio_led", err, errsz))
        return -1;
    if (conf_check_range(c->alarm_gpio_buzzer, -1, 1023, "alarm_gpio_buzzer", err, errsz))
        return -1;

    /* 传输方式只接受 tcp 和 udp: 拉流时它原样交给 FFmpeg 的 rtsp_transport 选项 */
    if (strcmp(c->rtsp_transport, "tcp") && strcmp(c->rtsp_transport, "udp")) {
        snprintf(err, errsz, "rtsp_transport: expect tcp or udp");
        return -1;
    }

    /* 拉流地址必须以 rtsp:// 开头: 空串或别的前缀会让 FFmpeg 打不开源, 拉流线程不停重连 */
    if (strncmp(c->rtsp_url, "rtsp://", 7) != 0) {
        snprintf(err, errsz, "rtsp_url: expect non-empty rtsp:// URL");
        return -1;
    }

    /* 凭据里出现 **** 就拒绝. 原因: GET /api/config 回显的是掩码 (serve_config_get 只回显
     * 前 8 个字符再加 ****, 短值就是纯 ****), 前端原样回传时如果不拒绝, 真值就被掩码覆盖.
     * 真实凭据里正好带四个星号的情况极少, 误拒的代价 (换一个 token) 远小于漏放 */
    if (strstr(c->anthropic_auth_token, "****") || strstr(c->mqtt_pass, "****")) {
        snprintf(err, errsz, "credentials: masked placeholder not accepted");
        return -1;
    }

    return 0;
}

/*
 * 职责: 用 JSON 请求体更新配置: 解析, 校验, 写回配置文件, 下发热更新的字段, 最后替换本模块的副本
 * 调用: handle_client_inner, POST /api/config (连接线程上)
 * 数据: 以 g_cfg 为底, 请求体里出现的字段才覆盖; body 归 handle_client_inner 所有, 这里只读.
 *       成功回 {"ok":true}; 请求体为空或不合法回 400, 写文件失败回 500, 这两种情况什么都不改
 * 退出: 不循环; conf_apply_hot 会阻塞到各模块更新完 (启用状态翻转时要等云 AI 线程返回)
 */
static void serve_config_post(int cfd, const char *body, int body_len)
{
    if (!body || body_len <= 0) {
        const char *e = "{\"ok\":false,\"error\":\"empty body\"}";
        send_json(cfd, 400, e, (int)strlen(e));
        return;
    }

    /* 请求体不以 NUL 结尾, 而下面的 json_get_* 要 C 字符串, 所以拷一份再补上.
     * 已知缺陷: malloc 的返回值不检查 */
    char *js = malloc(body_len + 1);
    memcpy(js, body, body_len);
    js[body_len] = 0;

    gateway_conf_t new_cfg = g_cfg; /* 没出现在请求体里的字段保持原值 */

    /* 1. 逐字段解析: 请求体里出现的字段才覆盖 */
    char buf[1024];
    int iv; float fv;

    if (json_get_str(js, "rtsp_url", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.rtsp_url, buf, sizeof(new_cfg.rtsp_url) - 1);
    if (json_get_str(js, "rtsp_sub_url", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.rtsp_sub_url, buf, sizeof(new_cfg.rtsp_sub_url) - 1);
    if (json_get_int(js, "rtsp_timeout_us", &iv) == 0) new_cfg.rtsp_timeout_us = iv;
    if (json_get_str(js, "rtsp_transport", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.rtsp_transport, buf, sizeof(new_cfg.rtsp_transport) - 1);
    if (json_get_int(js, "rtsp_reconnect_s", &iv) == 0) new_cfg.rtsp_reconnect_s = iv;
    if (json_get_bool(js, "rtsp_server_enable", &iv) == 0) new_cfg.rtsp_server_enable = iv;
    if (json_get_int(js, "rtsp_server_port", &iv) == 0) new_cfg.rtsp_server_port = iv;
    if (json_get_str(js, "storage_dir", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.storage_dir, buf, sizeof(new_cfg.storage_dir) - 1);
    if (json_get_int(js, "segment_seconds", &iv) == 0) new_cfg.segment_seconds = iv;
    if (json_get_int(js, "storage_min_free_mb", &iv) == 0) new_cfg.storage_min_free_mb = iv;
    if (json_get_bool(js, "ai_enable", &iv) == 0) new_cfg.ai_enable = iv;
    if (json_get_int(js, "ai_fps", &iv) == 0) new_cfg.ai_fps = iv;
    if (json_get_int(js, "ai_frame_width", &iv) == 0) new_cfg.ai_frame_width = iv;
    if (json_get_int(js, "ai_jpeg_quality", &iv) == 0) new_cfg.ai_jpeg_quality = iv;
    if (json_get_int(js, "ai_http_timeout_s", &iv) == 0) new_cfg.ai_http_timeout_s = iv;
    if (json_get_int(js, "ai_max_queue", &iv) == 0) new_cfg.ai_max_queue = iv;
    if (json_get_str(js, "anthropic_base_url", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.anthropic_base_url, buf, sizeof(new_cfg.anthropic_base_url) - 1);
    if (json_get_str(js, "anthropic_auth_token", buf, sizeof(buf)) == 0) {
        /* 只回传掩码 **** 时不写回, 保留原来的 token */
        if (strcmp(buf, "****"))
            strncpy(new_cfg.anthropic_auth_token, buf, sizeof(new_cfg.anthropic_auth_token) - 1);
    }
    if (json_get_str(js, "anthropic_model", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.anthropic_model, buf, sizeof(new_cfg.anthropic_model) - 1);
    if (json_get_str(js, "ai_prompt", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.ai_prompt, buf, sizeof(new_cfg.ai_prompt) - 1);
    if (json_get_int(js, "alarm_gpio_led", &iv) == 0) new_cfg.alarm_gpio_led = iv;
    if (json_get_int(js, "alarm_gpio_buzzer", &iv) == 0) new_cfg.alarm_gpio_buzzer = iv;
    if (json_get_str(js, "alarm_trigger_types", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.alarm_trigger_types, buf, sizeof(new_cfg.alarm_trigger_types) - 1);
    if (json_get_float(js, "alarm_min_confidence", &fv) == 0) new_cfg.alarm_min_confidence = fv;
    if (json_get_int(js, "alarm_active_s", &iv) == 0) new_cfg.alarm_active_s = iv;
    if (json_get_str(js, "web_bind", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.web_bind, buf, sizeof(new_cfg.web_bind) - 1);
    if (json_get_int(js, "web_port", &iv) == 0) new_cfg.web_port = iv;
    if (json_get_int(js, "web_mjpeg_fps", &iv) == 0) new_cfg.web_mjpeg_fps = iv;
    if (json_get_str(js, "web_root", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.web_root, buf, sizeof(new_cfg.web_root) - 1);
    if (json_get_bool(js, "mqtt_enable", &iv) == 0) new_cfg.mqtt_enable = iv;
    if (json_get_str(js, "mqtt_host", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.mqtt_host, buf, sizeof(new_cfg.mqtt_host) - 1);
    if (json_get_int(js, "mqtt_port", &iv) == 0) new_cfg.mqtt_port = iv;
    if (json_get_str(js, "mqtt_client_id", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.mqtt_client_id, buf, sizeof(new_cfg.mqtt_client_id) - 1);
    if (json_get_str(js, "mqtt_topic", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.mqtt_topic, buf, sizeof(new_cfg.mqtt_topic) - 1);
    if (json_get_str(js, "mqtt_user", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.mqtt_user, buf, sizeof(new_cfg.mqtt_user) - 1);
        /* 同上: 只回传掩码 **** 时保留原来的 mqtt_pass */
    if (json_get_str(js, "mqtt_pass", buf, sizeof(buf)) == 0) {
        if (strcmp(buf, "****"))
            strncpy(new_cfg.mqtt_pass, buf, sizeof(new_cfg.mqtt_pass) - 1);
    }
    if (json_get_str(js, "log_level", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.log_level, buf, sizeof(new_cfg.log_level) - 1);
    if (json_get_str(js, "log_file", buf, sizeof(buf)) == 0)
        strncpy(new_cfg.log_file, buf, sizeof(new_cfg.log_file) - 1);

    free(js);

    /* 2. 校验: 全部解析完之后、写文件之前统一做. 不合法就回 400, 这份新配置整个作废,
     * 不会出现一部分字段生效的情况 */
    char verr[128];
    if (validate_conf(&new_cfg, verr, sizeof(verr)) != 0) {
        char ebody[192];
        snprintf(ebody, sizeof(ebody),
                 "{\"ok\":false,\"error\":\"%s\"}", verr);
        send_json(cfd, 400, ebody, (int)strlen(ebody));
        return;
    }

    /* 3. 写回配置文件: 失败回 500. 到这一步为止各模块都还没改 */
    if (conf_save(&new_cfg) != 0) {
        const char *e = "{\"ok\":false,\"error\":\"save failed\"}";
        send_json(cfd, 500, e, (int)strlen(e));
        return;
    }

    /* 4. 把标 "热" 的字段下发给各模块 */
    conf_apply_hot(&new_cfg);

    /* 5. 最后才替换本模块的副本. 监听线程只在启动时读 web_bind 和 web_port,
     * 这两项改了要重启才生效 */
    g_cfg = new_cfg;

    const char *ok = "{\"ok\":true}";
    send_json(cfd, 200, ok, (int)strlen(ok));
}

/* 在请求头里找名为 name 的字段 (名字不分大小写), 把值拷进 out (超长截断); 找到返回 1, 找不到返回 0.
 * 只有 handle_client_inner 用, 取 Content-Length 和 Range 两个头 */
static int req_hdr_get(const char *req, const char *name, char *out, int outcap)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "%s:", name);
    const char *p = req;
    while (*p) {
        const char *le = strstr(p, "\r\n");
        if (!le) break;
        int ll = (int)(le - p);
        if (ll > 0) {
            int i;
            for (i = 0; i < (int)strlen(pat) && i < ll; i++)
                if (tolower((unsigned char)p[i]) != tolower((unsigned char)pat[i])) break;
            if (i == (int)strlen(pat)) {
                const char *v = p + i;
                while (*v == ' ' || *v == '\t') v++;
                int vl = ll - (int)(v - p);
                if (vl >= outcap) vl = outcap - 1;
                memcpy(out, v, vl); out[vl] = 0;
                return 1;
            }
        }
        p = le + 2;
    }
    return 0;
}

/*
 * 职责: 读一个 HTTP 请求, 按方法和路径分发给对应的处理函数
 * 调用: client_thread, 每个连接一次
 * 数据: 请求头只 recv 一次, 最多 4095 字节, 更长的请求读不全;
 *       请求体按 Content-Length 继续 recv 补齐, 放在 malloc 的缓冲里, 函数返回前释放.
 *       各处理函数直接往 cfd 上写响应
 * 退出: 不循环; 第一遍 recv 没收到数据就直接返回, 不发任何响应
 */
static void handle_client_inner(int cfd)
{
    char req[4096] = {0};
    ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
    if (n <= 0) return;

    /* 1. 从请求行取方法和路径 (路径做 URL 解码), 再拆出查询串.
     * 已知缺陷: method 没有初值, 请求行里连第一个词都取不到时, 后面是在拿没初始化的内存做比较 */
    char method[16], path[1024];
    path[0] = 0;
    sscanf(req, "%15s %1023s", method, path);
    url_decode(path);

    char *query = strchr(path, '?');
    if (query) { *query = 0; query++; }

    /* 2. 取请求体: 先从请求头里拿 Content-Length, 再看请求体有没有跟着请求头一起到 */
    char cl_str[32] = {0};
    int content_length = 0;
    if (req_hdr_get(req, "Content-Length", cl_str, sizeof(cl_str))) {
        content_length = atoi(cl_str);
    }
    /* 请求体的开头这时在 req 里, 不够的部分下面继续 recv 补齐 */
    const char *body_start = strstr(req, "\r\n\r\n");
    char *post_body = NULL;
    int post_len = 0;
    if (body_start) {
        body_start += 4;
        int already = (int)((req + n) - body_start);
        if (content_length > 0) {
            /* 已知缺陷: malloc 的返回值不检查 */
            post_body = malloc(content_length + 1);
            /* 先拷贝已随头部到达的部分 */
            int copy = already;
            if (copy > content_length) copy = content_length;
            if (copy > 0) memcpy(post_body, body_start, copy);
            /* 不足部分继续 recv 补齐 */
            int remain = content_length - copy;
            int total = copy;
            while (remain > 0) {
                ssize_t rn = recv(cfd, post_body + total, remain, 0);
                if (rn <= 0) break;
                total += rn;
                remain -= rn;
            }
            post_body[total] = 0;
            post_len = total;
        }
    }

    /* 3. 路由: GET 按路径分发, 没匹配上的当静态文件; POST 只认 /api/config; 别的方法回 405 */
    if (!strcmp(method, "GET")) {
        char range[128] = {0};
        req_hdr_get(req, "Range", range, sizeof(range));

        if (!strcmp(path, "/api/status")) {
            serve_status(cfd);
        } else if (!strcmp(path, "/api/snapshot")) {
            serve_snapshot_jpeg(cfd);
        } else if (!strcmp(path, "/api/recordings")) {
            serve_recordings(cfd);
        } else if (!strcmp(path, "/api/events")) {
            serve_events(cfd, query);
        } else if (!strncmp(path, "/api/event/", 11)) {
            serve_event_detail(cfd, atol(path + 11));
        } else if (!strcmp(path, "/api/config")) {
            serve_config_get(cfd);
        } else if (!strncmp(path, "/stream", 7)) {
            serve_mjpeg(cfd);
        } else if (!strncmp(path, "/rec/", 5)) {
            serve_file(cfd, path + 5, range);
        } else if (!strncmp(path, "/snap/", 6)) {
            serve_snapshot(cfd, path + 6);
        } else {
            /* 兜底: 当成 web_root 下的静态文件 */
            serve_static(cfd, path);
        }
    } else if (!strcmp(method, "POST")) {
        if (!strcmp(path, "/api/config")) {
            serve_config_post(cfd, post_body, post_len);
        } else {
            const char *e = "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n";
            send(cfd, e, strlen(e), 0);
        }
    } else {
        const char *e = "HTTP/1.1 405 Method Not Allowed\r\nConnection: close\r\n\r\n";
        send(cfd, e, strlen(e), 0);
    }

    free(post_body);
}

/* 一个连接的线程入口: 处理完这个连接就把它关掉.
 * web_thread 创建它之后马上用 pthread_detach 分离 */
static void *client_thread(void *arg)
{
    int cfd = (int)(intptr_t)arg;
    handle_client_inner(cfd);
    close(cfd);
    return NULL;
}

/*
 * 职责: 监听线程主循环: 建监听 socket, 每接到一个连接就起一个 client_thread 去处理
 * 调用: web_start 用 pthread_create 启动, 全程只有这一个线程
 * 退出: g_running 被 web_stop 清零, 监听 socket 被关闭后 accept 出错返回, 循环结束.
 *       已知缺陷: bind 或 listen 失败时直接返回, 只记日志; web_start 那边看到的仍是成功
 */
static void *web_thread(void *arg)
{
    (void)arg;
    struct sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_port = htons(g_port);
    /* 已知缺陷: inet_pton 的返回值不检查: web_bind 不是合法的 IPv4 地址时,
     * sin_addr 是没初始化的值 */
    inet_pton(AF_INET, g_bind, &addr.sin_addr);

    g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    if (bind(g_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        LOG_ERR("Web bind %s:%d failed: %s", g_bind, g_port, strerror(errno));
        return NULL;
    }
    if (listen(g_listen_fd, 8) < 0) {
        LOG_ERR("Web listen failed");
        return NULL;
    }
    LOG_INF("Web server listening on %s:%d, root=%s", g_bind, g_port, g_web_root);

    while (g_running) {
        struct sockaddr_in caddr;
        socklen_t clen = sizeof(caddr);
        int cfd = accept(g_listen_fd, (struct sockaddr *)&caddr, &clen);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            continue;
        }
        pthread_t tid;
        if (pthread_create(&tid, NULL, client_thread, (void *)(intptr_t)cfd) != 0) {
            close(cfd); continue;
        }
        pthread_detach(tid);
    }
    return NULL;
}

/*
 * 职责: 保存一份配置 (监听地址、端口、录像目录、网页根目录, 以及整份 g_cfg), 启动监听线程
 * 调用: main.c 的 main, 启动时调用一次; 已在运行时重复调用直接返回 0
 * 数据: 返回 0 不代表端口已经在监听: bind 在监听线程里做, 失败只记日志 (见 web_thread);
 *       线程创建失败返回 -1
 */
int web_start(const gateway_conf_t *cfg)
{
    if (g_running) return 0;
    strcpy(g_bind, cfg->web_bind);
    g_port = cfg->web_port;
    strcpy(g_storage_dir, cfg->storage_dir);
    strcpy(g_web_root, cfg->web_root);
    g_cfg = *cfg;
    g_running = 1;
    if (pthread_create(&g_tid, NULL, web_thread, NULL) != 0) {
        g_running = 0;
        LOG_ERR("Failed to create web thread");
        return -1;
    }
    return 0;
}

/*
 * 职责: 关掉监听 socket 并等监听线程退出
 * 调用: main.c 的 main, 在退出路径上; 没在运行时直接返回
 * 退出: 只等监听线程. 已经接进来的连接由各自的 client_thread 跑完才断, 这里不等它们;
 *       其中的 MJPEG 预览会在下一轮循环看到 g_running 为 0 时结束
 */
void web_stop(void)
{
    if (!g_running) return;
    g_running = 0;
    if (g_listen_fd >= 0) { shutdown(g_listen_fd, SHUT_RDWR); close(g_listen_fd); g_listen_fd = -1; }
    pthread_join(g_tid, NULL);
    LOG_INF("Web server stopped");
}
