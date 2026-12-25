/*
 * rtsp_server.c —— 输出端: 自研轻量 RTSP 服务, 把拉流拿到的 H.264 包原样打成 RTP 转发出去
 * 上游: stream_receiver.c 的 receiver_thread (rtsp_server_init、rtsp_server_on_packet、
 *       rtsp_server_deinit); 网络: 播放器或 NVR 发来的 RTSP 控制连接, 由监听线程 accept;
 *       web.c 的 serve_status (rtsp_server_client_count)
 * 下游: 各客户端的 socket: TCP interleaved 模式走控制连接, UDP 模式走 SETUP 时建的 udp_rtp_fd
 * 数据: 输入包只读借用, 切出的 NALU 是指向包内部的指针,
 *       所以发送必须在 rtsp_server_on_packet 返回前做完;
 *       client_t 归监听线程所有, PLAY 之后挂进 g_clients 链表给拉流线程遍历, 链表由 g_mtx 保护
 * 生命周期: 由 stream_receiver.c 在首次连上源流后初始化、停止时释放;
 *           每个控制连接在监听线程里串行处理
 * 说明: 不解码不转码; RTSP 的请求应答都在 handle_client 里
 */

#include "rtsp_server.h"
#include "log.h"

#include "libavutil/mathematics.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define MTU 1400        /* 单个 RTP 包的最大字节数, 含 12 字节 RTP 头 */
#define RTP_HDR_LEN 12  /* RTP 固定头的长度 (字节); 本模块不发头扩展 */
#define MAX_CLIENTS 8   /* 未使用: 客户端链表没有数量上限 */

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
/* 把 SPS、PPS 这类二进制数据编成 Base64 文本, 给 SDP 用; 只有 sdp_collect_cb 调用.
 * cloud_ai.c 里有一个同名的 static 函数, 签名不同, 两者互不相干 */
static void b64_encode(const uint8_t *src, int len, char *out)
{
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
}

/* 输入格式分两种: data[0] 为 1 且 data[1] 不为 0 时按 avcC 配置记录解析, 其余按 Annex B 解析
 * (每个 NALU 前有 3 或 4 字节的起始码 00 00 01). 按长度前缀分段的 AVCC 包当前没有解析 */
/* parse_nalus 每切出一个 NALU 就回调一次; nal 指向传给 parse_nalus 的 data 内部 */
typedef void (*nal_cb_t)(const uint8_t *nal, int len, void *user);

/* 从 p 起找起始码 (00 00 01 或 00 00 00 01), 返回它的下标, 长度写进 *sc_len; 找不到返回 -1 */
static int find_startcode(const uint8_t *p, int len, int *sc_len)
{
    for (int i = 0; i < len - 3; i++) {
        if (p[i] == 0 && p[i + 1] == 0) {
            if (p[i + 2] == 1) { *sc_len = 3; return i; }
            if (p[i + 2] == 0 && i + 3 < len && p[i + 3] == 1) { *sc_len = 4; return i; }
        }
    }
    return -1;
}

/*
 * 职责: 把一段 H.264 数据切成一个个 NALU, 每切出一个就调一次 cb
 * 调用: rtsp_server_init (切 codecpar 的 extradata, 回调是 sdp_collect_cb);
 *       rtsp_server_on_packet (切每个输入包, 回调是 collect_cb)
 * 数据: data 和 len 是输入, 只读; 切出来的 NALU 是指向 data 内部的指针, 不拷贝
 */
static void parse_nalus(const uint8_t *data, int len, nal_cb_t cb, void *user)
{
    if (len <= 0) return;
    /* avcC 分支: 把 data[4] 当 SPS 个数, 从 data[5] 起读 SPS 长度,
     * SPS 之后是 PPS 个数和 PPS 长度 */
    if (data[0] == 1 && data[1] != 0) {
        int idx = 5;
        int num_sps = data[4] & 0x1f;
        for (int i = 0; i < num_sps && idx + 2 <= len; i++) {
            int nlen = (data[idx] << 8) | data[idx + 1];
            idx += 2;
            if (idx + nlen > len) break;
            cb(data + idx, nlen, user);
            idx += nlen;
        }
        if (idx + 1 <= len) {
            int num_pps = data[idx];
            idx++;
            for (int i = 0; i < num_pps && idx + 2 <= len; i++) {
                int nlen = (data[idx] << 8) | data[idx + 1];
                idx += 2;
                if (idx + nlen > len) break;
                cb(data + idx, nlen, user);
                idx += nlen;
            }
        }
        return;
    }
    /* Annex B: 先找到第一个起始码, 相邻起始码之间的数据就是一个 NALU */
    int pos = 0;
    int sc = 0;
    int p = find_startcode(data, len, &sc);
    /* 一个起始码都没有: 把整段当成单个 NALU */
    if (p < 0) { cb(data, len, user); return; }
    pos = p + sc;
    while (pos < len) {
        int next_sc = 0;
        int q = find_startcode(data + pos, len - pos, &next_sc);
        if (q < 0) {
            cb(data + pos, len - pos, user);
            break;
        }
        cb(data + pos, q, user);
        pos += q + next_sc;
    }
}

static char g_sps_b64[512];  /* SPS 的 Base64 文本, 拼 SDP 用 */
static char g_pps_b64[256];  /* PPS 的 Base64 文本, 拼 SDP 用 */
static int  g_have_sps = 0, g_have_pps = 0; /* 是否已拿到 SPS、PPS; 没拿到时 SDP 用写死的缺省值 */

/* parse_nalus 的回调: 只收第一组 SPS 和 PPS; 由 rtsp_server_init 调用 */
static void sdp_collect_cb(const uint8_t *nal, int len, void *user)
{
    (void)user;
    if (len < 1) return;
    int nal_type = nal[0] & 0x1f;
    if (nal_type == 7 && !g_have_sps) {       /* SPS 参数集 */
        b64_encode(nal, len, g_sps_b64);
        g_have_sps = 1;
    } else if (nal_type == 8 && !g_have_pps) { /* PPS 参数集 */
        b64_encode(nal, len, g_pps_b64);
        g_have_pps = 1;
    }
}

/* 拼出 H.264 的 SDP 文本; 没拿到 SPS 或 PPS 时用写死的一组缺省值, 它和实际码流是否匹配没有保证.
 * 只有 rtsp_server_init 调用 */
static void build_sdp(char *out, int outcap)
{
    snprintf(out, outcap,
        "v=0\r\n"
        "o=- 0 0 IN IP4 0.0.0.0\r\n"
        "s=EdgeFusion NVR\r\n"
        "c=IN IP4 0.0.0.0\r\n"
        "t=0 0\r\n"
        "m=video 0 RTP/AVP 96\r\n"
        "a=control:track0\r\n"
        "a=rtpmap:96 H264/90000\r\n"
        "a=fmtp:96 packetization-mode=1; sprop-parameter-sets=%s,%s\r\n",
        g_have_sps ? g_sps_b64 : "Z0LAHtkA2D3oP5gQgABH",
        g_have_pps ? g_pps_b64 : "aM48gA==");
}

/* 客户端的传输方式: SETUP 之前是 TR_NONE, 之后由 SETUP 请求里的 Transport 头决定 */
typedef enum { TR_NONE, TR_TCP, TR_UDP } transport_t;

/* 一个 RTSP 客户端会话: 控制连接、传输参数和发送状态. 由 handle_client 创建和销毁,
 * PLAY 之后挂进 g_clients 链表, 拉流线程遍历它来发送 */
typedef struct client {
    int                fd;                     /* RTSP 控制 TCP 连接: recv 请求、send 响应都用它 */
    transport_t        tr;                     /* 传输方式, SETUP 时确定 */
    int                rtp_channel;            /* TCP interleaved 的 RTP 通道号 */
    int                udp_rtp_fd;             /* UDP 模式发 RTP 的 socket */
    int                udp_rtcp_fd;            /* 未使用: 只建 socket, 从不收发 */
    struct sockaddr_in client_rtp_addr;        /* UDP 模式客户端的 RTP 地址 */
    struct sockaddr_in client_rtcp_addr;       /* 未使用 */
    int                client_rtp_port;        /* SETUP 里客户端给的 RTP 端口 */
    uint32_t           session_id;             /* 会话号, SETUP 时生成 */
    int                playing;                /* 1 表示已 PLAY, 拉流线程给它发 RTP */
    uint16_t           seq;                    /* RTP 序号, 每发一包加一, PLAY 时清零 */
    uint32_t           ssrc;                   /* RTP 同步源标识, 建会话时生成 */
    uint32_t           ts_base;                /* 未使用 */
    int                fail_count;             /* 连续发送失败的包数, 超过 3 就把 playing 清 0 */
    struct client     *next;                   /* g_clients 链表的下一个 */
} client_t;

/* 全局状态. g_clients 链表由 g_mtx 保护: 监听线程在 PLAY、TEARDOWN 和断开时增删节点,
 * 拉流线程在 rtsp_server_on_packet 里持锁遍历并发送. g_sdp 在初始化时写一次, 之后只读 */
static client_t      *g_clients = NULL;                     /* 客户端链表, 由 g_mtx 保护 */
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;   /* 保护 g_clients 链表 */
static int            g_listen_fd = -1;                     /* RTSP 监听 socket */
static pthread_t      g_tid;                                /* 监听线程句柄 */
static volatile int   g_running = 0;                        /* 存活标志: 初始化时置 1, 停止时置 0 */
static char           g_sdp[1024];                          /* 拼好的 SDP 文本 */
static int            g_sdp_len;                            /* g_sdp 的长度, 不含结尾的 NUL */

/* 把 fd 设成非阻塞; 调用点是 handle_client 开头 (紧接着又改回阻塞)
 * 和 SETUP 的 UDP 分支 (udp_rtp_fd) */
static void set_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

/* 在阻塞 socket 上把 buf 的 len 个字节全部发完: 中途出错返回 -1, 否则返回已发的字节数.
 * 发送期间调用线程一直等着 */
static int send_all(int fd, const char *buf, int len)
{
    int total = 0;
    while (total < len) {
        ssize_t n = send(fd, buf + total, len - total, MSG_NOSIGNAL);
        if (n <= 0) { if (errno == EINTR) continue; return -1; }
        total += (int)n;
    }
    return total;
}

/*
 * 职责: 把一个 NALU 打成 RTP 包发给一个客户端: 装得下就发单 NAL 包, 装不下就拆成 FU-A 分片
 * 调用: 只有 rtsp_server_on_packet, 对每个客户端的每个 NALU 调一次 (拉流线程上, 持 g_mtx)
 * 数据: 单个 RTP 包不超过 MTU 字节; seq 每发一个 RTP 包加一;
 *       调用方传来的 marker 为 1 时, 它只打在这个 NALU 的最后一个 RTP 包上.
 *       返回 0 表示发完或者按规则丢弃, 返回 -1 表示 TCP 发送失败,
 *       或者 UDP 发送报了 EAGAIN 以外的错误
 */
static int send_nal_to_client(client_t *c, const uint8_t *nal, int nal_len,
                              uint32_t ts, int marker)
{
    /* 发送缓冲: 按 "RTP 头 + 最大载荷 + FU-A 的 2 字节分片头" 留足 */
    uint8_t rtp[MTU + RTP_HDR_LEN + 2];
    int max_payload = MTU - RTP_HDR_LEN;

    if (nal_len <= max_payload) {
        /* 单 NAL 包 */
        rtp[0] = 0x80;                       /* V=2 */
        rtp[1] = (marker ? 0x80 : 0) | 96;   /* M, PT=96 */
        rtp[2] = (c->seq >> 8) & 0xff; rtp[3] = c->seq & 0xff; c->seq++;
        rtp[4] = (ts >> 24) & 0xff; rtp[5] = (ts >> 16) & 0xff;
        rtp[6] = (ts >> 8) & 0xff;  rtp[7] = ts & 0xff;
        rtp[8] = (c->ssrc >> 24) & 0xff; rtp[9] = (c->ssrc >> 16) & 0xff;
        rtp[10] = (c->ssrc >> 8) & 0xff; rtp[11] = c->ssrc & 0xff;
        memcpy(rtp + RTP_HDR_LEN, nal, nal_len);
        int pktlen = RTP_HDR_LEN + nal_len;

        if (c->tr == TR_TCP) {
            /* interleaved 帧头: '$' 加通道号加 16 位长度 */
            uint8_t hdr[4] = { '$', (uint8_t)c->rtp_channel,
                               (uint8_t)((pktlen >> 8) & 0xff), (uint8_t)(pktlen & 0xff) };
            if (send_all(c->fd, (char *)hdr, 4) < 0) return -1;
            if (send_all(c->fd, (char *)rtp, pktlen) < 0) return -1;
        } else { /* UDP 模式 */
            if (sendto(c->udp_rtp_fd, rtp, pktlen, 0,
                       (struct sockaddr *)&c->client_rtp_addr, sizeof(c->client_rtp_addr)) < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) return 0; /* 丢帧 */
                return -1;
            }
        }
        return 0;
    }

    /* NALU 比一个 RTP 包的载荷还大: 按 FU-A 分片发 */
    uint8_t nal_hdr = nal[0];
    uint8_t indicator = (nal_hdr & 0xE0) | 28; /* FU-A 的类型号是 28 */
    int offset = 1; /* 跳过原 NAL 头, 类型放进 FU header */
    int first = 1;
    while (offset < nal_len) {
        int frag = nal_len - offset;
        if (frag > max_payload - 2) frag = max_payload - 2;
        int last = (offset + frag >= nal_len);

        rtp[0] = 0x80;
        rtp[1] = ((last && marker) ? 0x80 : 0) | 96;
        rtp[2] = (c->seq >> 8) & 0xff; rtp[3] = c->seq & 0xff; c->seq++;
        rtp[4] = (ts >> 24) & 0xff; rtp[5] = (ts >> 16) & 0xff;
        rtp[6] = (ts >> 8) & 0xff;  rtp[7] = ts & 0xff;
        rtp[8] = (c->ssrc >> 24) & 0xff; rtp[9] = (c->ssrc >> 16) & 0xff;
        rtp[10] = (c->ssrc >> 8) & 0xff; rtp[11] = c->ssrc & 0xff;
        rtp[RTP_HDR_LEN] = indicator;
        uint8_t fu = nal_hdr & 0x1f;
        if (first) fu |= 0x80;      /* S 位: 分片起始 */
        if (last)  fu |= 0x40;      /* E 位: 分片结束 */
        rtp[RTP_HDR_LEN + 1] = fu;
        memcpy(rtp + RTP_HDR_LEN + 2, nal + offset, frag);
        int pktlen = RTP_HDR_LEN + 2 + frag;

        if (c->tr == TR_TCP) {
            uint8_t hdr[4] = { '$', (uint8_t)c->rtp_channel,
                               (uint8_t)((pktlen >> 8) & 0xff), (uint8_t)(pktlen & 0xff) };
            if (send_all(c->fd, (char *)hdr, 4) < 0) return -1;
            if (send_all(c->fd, (char *)rtp, pktlen) < 0) return -1;
        } else {
            if (sendto(c->udp_rtp_fd, rtp, pktlen, 0,
                       (struct sockaddr *)&c->client_rtp_addr, sizeof(c->client_rtp_addr)) < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
                return -1;
            }
        }
        offset += frag;
        first = 0;
    }
    return 0;
}

#define MAX_NALS 32   /* 单个输入包里最多收集这么多个 NALU, 超出的丢弃 */
typedef struct { const uint8_t *p; int len; } nal_t;           /* 一个 NALU 的指针和长度 */
typedef struct { nal_t nals[MAX_NALS]; int count; } nal_list_t; /* 一个输入包切出的全部 NALU */
/* parse_nalus 的回调: 把切出的 NALU 的指针和长度记进数组,
 * 这样 rtsp_server_on_packet 知道哪个 NALU 是最后一个, marker 才能打对位置 */
static void collect_cb(const uint8_t *nal, int len, void *user)
{
    nal_list_t *l = (nal_list_t *)user;
    if (l->count < MAX_NALS) { l->nals[l->count].p = nal; l->nals[l->count].len = len; l->count++; }
}

/*
 * 职责: 把一个 H.264 输入包切成 NALU, 打成 RTP 包, 发给所有处于 PLAY 状态的客户端
 * 调用: stream_receiver.c 的 receiver_thread, 每个视频包一次 (拉流线程上)
 * 数据: pkt 只读, 所有权不变; 时间戳用 tb 把 pkt 的 pts 换算成 90kHz 的 RTP 时间戳
 * 退出: 不等客户端; 某个客户端发送出错只记它自己的 fail_count, 连续超过 3 个包就不再给它发
 */
void rtsp_server_on_packet(const AVPacket *pkt, const AVRational *tb)
{
    if (!g_running || !pkt || pkt->size <= 0) return;

    /* 时间戳转 90kHz */
    uint32_t ts;
    if (pkt->pts != AV_NOPTS_VALUE && tb && tb->den) {
        int64_t v = av_rescale_q(pkt->pts, *tb, (AVRational){1, 90000});
        ts = (uint32_t)v;
    } else {
        ts = 0; /* 没有 pts 就发 0 */
    }

    nal_list_t list; list.count = 0;
    parse_nalus(pkt->data, pkt->size, collect_cb, &list);
    if (list.count == 0) return;

    pthread_mutex_lock(&g_mtx);
    client_t *c = g_clients;
    while (c) {
        if (!c->playing) { c = c->next; continue; }
        int err = 0;
        for (int i = 0; i < list.count && !err; i++) {
            int marker = (i == list.count - 1); /* 最后一 NAL 最后一包置 marker */
            if (send_nal_to_client(c, list.nals[i].p, list.nals[i].len, ts, marker) < 0) {
                err = 1;
            }
        }
            /* 这个输入包有 NALU 没发出去: 累计失败次数, 超过 3 就停止给这个客户端发送.
             * fail_count 只统计已经返回错误的发送; TCP 发送缓冲满了时 send_all 是阻塞着等,
             * 走不到这里, 所以它挡不住收得慢的 TCP 客户端拖住拉流线程 */
        if (err) {
            c->fail_count++;
            if (c->fail_count > 3) {
                LOG_INF("rtsp 客户端 session=%u 发送失败过多，标记断开", c->session_id);
                c->playing = 0;
            }
        } else {
            c->fail_count = 0;
        }
        c = c->next;
    }
    pthread_mutex_unlock(&g_mtx);
}

/* 从 RTSP 请求文本里取名为 name 的头部字段的值 (名字比较不分大小写), 复制进 out;
 * 找到返回 1, 否则返回 0 */
static int hdr_get(const char *req, const char *name, char *out, int outcap)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "%s:", name);
    /* 大小写不敏感查找行首 */
    const char *p = req;
    while (*p) {
        const char *line_end = strstr(p, "\r\n");
        if (!line_end) break;
        int line_len = (int)(line_end - p);
        if (line_len > 0) {
            int i;
            for (i = 0; i < (int)strlen(pat) && i < line_len; i++) {
                if (tolower((unsigned char)p[i]) != tolower((unsigned char)pat[i])) break;
            }
            if (i == (int)strlen(pat)) {
                /* 取值: 跳过冒号后的空格 */
                const char *v = p + i;
                while (*v == ' ' || *v == '\t') v++;
                int vl = line_len - (int)(v - p);
                if (vl >= outcap) vl = outcap - 1;
                memcpy(out, v, vl);
                out[vl] = 0;
                return 1;
            }
        }
        p = line_end + 2;
    }
    return 0;
}

/* 关闭客户端的控制连接和两个 UDP socket, 再释放会话对象; 调用后 c 不能再用 */
static void close_client(client_t *c)
{
    if (c->fd >= 0) close(c->fd);
    if (c->udp_rtp_fd >= 0) close(c->udp_rtp_fd);
    if (c->udp_rtcp_fd >= 0) close(c->udp_rtcp_fd);
    free(c);
}

/*
 * 职责: 处理一条 RTSP 控制连接: 循环读请求, 按 OPTIONS、DESCRIBE、SETUP、PLAY、GET_PARAMETER、
 *       TEARDOWN 逐个应答, 维护这个客户端的会话状态, 连接断开后把它从链表里摘掉
 * 调用: listen_thread 在 accept 之后直接调用, 不另起线程: 一条控制连接没结束, 下一条不会被处理
 * 数据: c 是本函数建的 client_t, PLAY 之后挂进 g_clients (持 g_mtx), 断开后摘掉并 close_client;
 *       每个请求只 recv 一次, 缓冲区 4096 字节, 更长的请求读不全
 * 退出: recv 返回值不大于 0 (对端断开或出错)、发送响应失败、收到 TEARDOWN、或 g_running 被清零
 */
static void handle_client(int cfd, struct sockaddr_in *caddr)
{
    set_nonblock(cfd); /* 下一行起马上改回阻塞 */
    /* 控制连接保持阻塞模式: 上面的 set_nonblock 紧接着就被这里改回去, 等效于没设;
     * recv 等请求、send_all 发响应都按阻塞方式工作 */
    int fl = fcntl(cfd, F_GETFL, 0);
    if (fl >= 0) fcntl(cfd, F_SETFL, fl & ~O_NONBLOCK);

    client_t *c = calloc(1, sizeof(client_t));
    if (!c) { close(cfd); return; }
    c->fd = cfd;
    c->udp_rtp_fd = -1;
    c->udp_rtcp_fd = -1;
    c->tr = TR_NONE;
    c->ssrc = (uint32_t)((caddr->sin_addr.s_addr & 0xffff) ^ (time(NULL) & 0xffff)) | 0x80000000;

    char buf[4096];
    while (g_running) {
        /* 读请求: 简化成一次 recv 读一段, 不按空行分包 */
        ssize_t n = recv(cfd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) break;
        buf[n] = 0;

        /* 解析方法与 URL */
        char method[16] = {0}, url[256] = {0};
        sscanf(buf, "%15s %255s", method, url);

        char resp[2048];
        int rlen = 0;
        char transport[256] = {0};
        char session_hdr[64];

        if (!strcmp(method, "OPTIONS")) {
            rlen = snprintf(resp, sizeof(resp),
                "RTSP/1.0 200 OK\r\nCSeq: %s\r\n"
                "Public: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN, GET_PARAMETER\r\n\r\n",
                hdr_get(buf, "CSeq", transport, sizeof(transport)) ? transport : "1");
        } else if (!strcmp(method, "DESCRIBE")) {
            rlen = snprintf(resp, sizeof(resp),
                "RTSP/1.0 200 OK\r\nCSeq: %s\r\n"
                "Content-Type: application/sdp\r\n"
                "Content-Length: %d\r\n\r\n%s",
                hdr_get(buf, "CSeq", transport, sizeof(transport)) ? transport : "1",
                g_sdp_len, g_sdp);
        } else if (!strcmp(method, "SETUP")) {
            hdr_get(buf, "Transport", transport, sizeof(transport));
            char cseq[16];
            hdr_get(buf, "CSeq", cseq, sizeof(cseq));
            /* 生成 session id */
            c->session_id = (uint32_t)(time(NULL) ^ (caddr->sin_port << 16)) | 0x10000;
            snprintf(session_hdr, sizeof(session_hdr), "Session: %u;timeout=60", c->session_id);

            if (strstr(transport, "TCP") || strstr(transport, "interleaved")) {
                /* TCP interleaved 模式 */
                c->tr = TR_TCP;
                c->rtp_channel = 0;
                int ch = 0;
                const char *p = strstr(transport, "interleaved=");
                if (p) ch = atoi(p + 12);
                c->rtp_channel = ch;
                rlen = snprintf(resp, sizeof(resp),
                    "RTSP/1.0 200 OK\r\nCSeq: %s\r\n%s\r\n"
                    "Transport: RTP/AVP/TCP;unicast;interleaved=%d-%d\r\n\r\n",
                    cseq, session_hdr, ch, ch + 1);
                LOG_INF("rtsp SETUP TCP interleaved=%d session=%u from %s:%d",
                        ch, c->session_id, inet_ntoa(caddr->sin_addr), ntohs(caddr->sin_port));
            } else {
                /* UDP 单播模式 */
                c->tr = TR_UDP;
                int cport = 0;
                const char *p = strstr(transport, "client_port=");
                if (p) cport = atoi(p + 12);
                c->client_rtp_port = cport;
                /* 建两个 UDP socket, 让内核各分一个端口, 端口号回给客户端;
                 * 建 socket 和 bind 的返回值都不检查 */
                c->udp_rtp_fd = socket(AF_INET, SOCK_DGRAM, 0);
                c->udp_rtcp_fd = socket(AF_INET, SOCK_DGRAM, 0);
                struct sockaddr_in sa; memset(&sa, 0, sizeof(sa));
                sa.sin_family = AF_INET; sa.sin_addr.s_addr = INADDR_ANY;
                sa.sin_port = 0;
                bind(c->udp_rtp_fd, (struct sockaddr *)&sa, sizeof(sa));
                bind(c->udp_rtcp_fd, (struct sockaddr *)&sa, sizeof(sa));
                socklen_t sl = sizeof(sa);
                int sport_rtp = 0, sport_rtcp = 0;
                getsockname(c->udp_rtp_fd, (struct sockaddr *)&sa, &sl); sport_rtp = ntohs(sa.sin_port);
                sl = sizeof(sa);
                getsockname(c->udp_rtcp_fd, (struct sockaddr *)&sa, &sl); sport_rtcp = ntohs(sa.sin_port);
                set_nonblock(c->udp_rtp_fd);
                /* 客户端的 RTP、RTCP 地址: IP 用控制连接的对端 IP,
                 * 端口用 SETUP 里的 client_port 和它加一 */
                memset(&c->client_rtp_addr, 0, sizeof(c->client_rtp_addr));
                c->client_rtp_addr.sin_family = AF_INET;
                c->client_rtp_addr.sin_addr = caddr->sin_addr;
                c->client_rtp_addr.sin_port = htons(cport);
                memset(&c->client_rtcp_addr, 0, sizeof(c->client_rtcp_addr));
                c->client_rtcp_addr.sin_family = AF_INET;
                c->client_rtcp_addr.sin_addr = caddr->sin_addr;
                c->client_rtcp_addr.sin_port = htons(cport + 1);
                rlen = snprintf(resp, sizeof(resp),
                    "RTSP/1.0 200 OK\r\nCSeq: %s\r\n%s\r\n"
                    "Transport: RTP/AVP;unicast;client_port=%d-%d;server_port=%d-%d\r\n\r\n",
                    cseq, session_hdr, cport, cport + 1, sport_rtp, sport_rtcp);
                LOG_INF("rtsp SETUP UDP client_port=%d server_port=%d-%d session=%u from %s:%d",
                        cport, sport_rtp, sport_rtcp, c->session_id,
                        inet_ntoa(caddr->sin_addr), ntohs(caddr->sin_port));
            }
        } else if (!strcmp(method, "PLAY")) {
            char cseq[16]; hdr_get(buf, "CSeq", cseq, sizeof(cseq));
            c->playing = 1;
            c->seq = 0;
            /* 挂进链表头部, 拉流线程从这里开始给它发 RTP.
             * 已知缺陷: 没有检查这个节点是否已经在链表里,
             * 同一条连接第二次 PLAY 会把它再插一次, 形成自环 */
            pthread_mutex_lock(&g_mtx);
            c->next = g_clients;
            g_clients = c;
            pthread_mutex_unlock(&g_mtx);
            rlen = snprintf(resp, sizeof(resp),
                "RTSP/1.0 200 OK\r\nCSeq: %s\r\nSession: %u\r\n"
                "Range: npt=0.000-\r\n"
                "RTP-Info: url=%s;seq=0;rtptime=0\r\n\r\n",
                cseq, c->session_id, url);
            LOG_INF("rtsp PLAY session=%u 开始推流", c->session_id);
        } else if (!strcmp(method, "GET_PARAMETER")) {
            char cseq[16]; hdr_get(buf, "CSeq", cseq, sizeof(cseq));
            rlen = snprintf(resp, sizeof(resp), "RTSP/1.0 200 OK\r\nCSeq: %s\r\nSession: %u\r\n\r\n",
                            cseq, c->session_id ? c->session_id : 0);
        } else if (!strcmp(method, "TEARDOWN")) {
            char cseq[16]; hdr_get(buf, "CSeq", cseq, sizeof(cseq));
            rlen = snprintf(resp, sizeof(resp), "RTSP/1.0 200 OK\r\nCSeq: %s\r\nSession: %u\r\n\r\n",
                            cseq, c->session_id);
            /* 从链表移除 */
            pthread_mutex_lock(&g_mtx);
            client_t **pp = &g_clients;
            while (*pp && *pp != c) pp = &(*pp)->next;
            if (*pp) *pp = c->next;
            pthread_mutex_unlock(&g_mtx);
            LOG_INF("rtsp TEARDOWN session=%u", c->session_id);
            send_all(cfd, resp, rlen);
            break;
        } else {
            /* 其他方法 (包括 PAUSE) 一律回 501 */
            rlen = snprintf(resp, sizeof(resp), "RTSP/1.0 501 Not Implemented\r\n\r\n");
        }

        if (rlen > 0) {
            if (send_all(cfd, resp, rlen) < 0) break;
        }
    }

    /* 连接结束: 还在链表里就摘掉, 然后关 socket、释放会话 */
    pthread_mutex_lock(&g_mtx);
    client_t **pp = &g_clients;
    while (*pp && *pp != c) pp = &(*pp)->next;
    if (*pp) *pp = c->next;
    pthread_mutex_unlock(&g_mtx);
    close_client(c);
    LOG_INF("rtsp 控制连接断开");
}

/*
 * 职责: 监听线程主循环: accept 控制连接, 交给 handle_client 处理, 处理完再 accept 下一个
 * 调用: rtsp_server_init 用 pthread_create 启动, 全程只有这一个线程
 * 退出: g_running 被 rtsp_server_deinit 清零, 并且 accept 因监听 socket 被关闭而返回错误
 */
static void *listen_thread(void *arg)
{
    (void)arg;
    while (g_running) {
        struct sockaddr_in caddr;
        socklen_t clen = sizeof(caddr);
        int cfd = accept(g_listen_fd, (struct sockaddr *)&caddr, &clen);
        if (cfd < 0) { if (errno == EINTR) continue; continue; }
        /* 已知缺陷: handle_client 在本线程里同步跑完整个会话, 期间不会再 accept,
         * 所以第一个客户端不断开, 第二个客户端的请求一直得不到响应 */
        handle_client(cfd, &caddr);
    }
    return NULL;
}

/*
 * 职责: 生成 SDP, 监听 RTSP 端口, 启动监听线程
 * 调用: stream_receiver.c 的 receiver_thread, 首次连上源流后调用一次; 失败后重连时会再调
 * 数据: port 和 codecpar 只在这里读; 成功返回 0, 失败返回 -1 并关掉已建的 socket, g_running 保持 0
 */
int rtsp_server_init(int port, const AVCodecParameters *codecpar)
{
    /* 1. 提取 SPS、PPS 并拼出 SDP: 从 codecpar 的 extradata 里找, 找不到就用缺省值 */
    g_have_sps = 0; g_have_pps = 0;
    if (codecpar && codecpar->extradata && codecpar->extradata_size > 0) {
        parse_nalus(codecpar->extradata, codecpar->extradata_size, sdp_collect_cb, NULL);
    }
    build_sdp(g_sdp, sizeof(g_sdp));
    g_sdp_len = (int)strlen(g_sdp);

    /* 2. 建监听 socket: SO_REUSEADDR 让上一次连接留下的端口还没释放干净时也能绑上 */
    g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen_fd < 0) { LOG_ERR("rtsp socket 失败"); return -1; }
    int opt = 1;
    setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);
    /* 3. 绑定并监听: 绑定失败或监听失败就关掉 socket 返回 -1 */
    if (bind(g_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        LOG_ERR("rtsp bind :%d 失败: %s", port, strerror(errno));
        close(g_listen_fd); g_listen_fd = -1; return -1;
    }
    if (listen(g_listen_fd, 8) < 0) {
        LOG_ERR("rtsp listen 失败"); close(g_listen_fd); g_listen_fd = -1; return -1;
    }
    /* 4. 起监听线程: 失败就把标志和 socket 恢复原样 */
    g_running = 1;
    if (pthread_create(&g_tid, NULL, listen_thread, NULL) != 0) {
        g_running = 0; close(g_listen_fd); g_listen_fd = -1; return -1;
    }
    LOG_INF("rtsp_server 就绪: 端口 %d, SPS=%s PPS=%s", port,
            g_have_sps ? "(已获取)" : "(缺省)", g_have_pps ? "(已获取)" : "(缺省)");
    return 0;
}

/* 数出 playing 为 1 的客户端个数, 持 g_mtx; 由 web.c 的 serve_status 在 web 的连接线程上调用 */
int rtsp_server_client_count(void)
{
    int n = 0;
    pthread_mutex_lock(&g_mtx);
    for (client_t *c = g_clients; c; c = c->next) {
        if (c->playing) n++;
    }
    pthread_mutex_unlock(&g_mtx);
    return n;
}

/*
 * 职责: 停止监听线程, 关闭全部客户端会话和监听 socket
 * 调用: stream_receiver.c 的 stream_receiver_stop, 在拉流线程结束后 (主线程上); 没在运行时直接返回
 * 退出: 会阻塞到监听线程返回. 已知缺陷: 只关了监听 socket,
 *       监听线程如果正阻塞在某个客户端的 recv 上, 要等那个客户端断开才会返回
 */
void rtsp_server_deinit(void)
{
    if (!g_running) return;
    /* 当前不可达: 上一行是同样的判断, 为假时已经返回 */
    if (!g_running) return;
    g_running = 0;
    if (g_listen_fd >= 0) { shutdown(g_listen_fd, SHUT_RDWR); close(g_listen_fd); g_listen_fd = -1; }
    pthread_join(g_tid, NULL);
    /* 链表里的客户端逐个关掉; 监听线程已经结束, 这里不会有并发访问 */
    pthread_mutex_lock(&g_mtx);
    client_t *c = g_clients;
    while (c) { client_t *n = c->next; close_client(c); c = n; }
    g_clients = NULL;
    pthread_mutex_unlock(&g_mtx);
    LOG_INF("rtsp_server 已停止");
}
