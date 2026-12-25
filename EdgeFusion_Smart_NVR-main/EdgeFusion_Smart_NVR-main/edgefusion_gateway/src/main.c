/*
 * main.c —— 程序入口与总装配: 解析参数、加载配置、按依赖顺序启动五个模块, 收到退出信号后逆序停止
 *
 * 全链路总图 (全项目只在这里画一次, 其他文件头只写自己的位置):
 *
 *   V821 摄像头 (板外设备) --RTSP--> stream_receiver.c  receiver_thread
 *         av_read_frame 取出一个 H.264 压缩包 (AVPacket), 依次借给下面三路只读,
 *         三路都返回后由本线程 av_packet_unref; 包全程不拷贝 (recorder 内部自己 av_packet_clone)
 *         |-- 录像主线 --> recorder.c  recorder_write_packet
 *         |                av_packet_clone 拷出一份 -> 按固定时基 1/90000 写 fragmented MP4
 *         |                (落在 storage_dir, 文件名形如 rec_YYYYmmdd_HHMMSS_NN.mp4)
 *         |-- 旁路解码 --> frame_grabber.c  frame_grabber_feed
 *         |                软解码 -> 等比缩放 -> 编码 JPEG -> 加锁覆盖"最新一张" (只留 1 张)
 *         |                (软解码、缩放、编 JPEG 都算在拉流线程上)
 *         |                |-- cloud_ai.c  ai_thread: 取 malloc 拷贝 -> HTTPS POST 云端大模型
 *         |                |                 解析结果 -> event_bus_publish 发布事件
 *         |                `-- web.c       serve_mjpeg: 取 malloc 拷贝 -> multipart MJPEG
 *         |                                  持续推给浏览器 (一次 GET 之后连接不断)
 *         `-- 原样转发 --> rtsp_server.c  rtsp_server_on_packet
 *                          切 NALU -> 打 RTP 包 -> 发给各预览客户端 (TCP interleaved 或 UDP)
 *
 *   事件链 (发布者只有 cloud_ai.c):  ai_thread --event_bus_publish--> event_bus.c
 *         写 SQLite 的 events 表 -> 存快照 <storage_dir>/../snapshots/evt_<id>.jpg
 *         -> 在发布线程内同步回调订阅者 alarm.c 的 on_event
 *            (唤醒 alarm_thread, 由它拉高 LED/蜂鸣器对应的 GPIO)
 *
 *   控制链 (浏览器 -> web.c 的 client_thread -> conf.c -> 各模块):
 *         POST /api/config -> serve_config_post -> conf_save 写回配置文件 -> conf_apply_hot
 *         -> alarm_reload / cloud_ai_reload / frame_grabber_set_target_fps /
 *            stream_receiver_set_segment_seconds
 *
 *   状态读取 (web.c 的 client_thread 只读拉取):
 *         serve_status -> stream_receiver_get_status (内含 recorder_get_status)
 *                         / rtsp_server_client_count / cloud_ai_get_status / event_bus_count
 *         录像回放与事件抓拍: web.c 直接读 storage_dir 下的 MP4 和快照目录下的 JPEG
 *
 * 上游: 进程启动; 命令行 -path 指定配置文件, SIGINT/SIGTERM 触发退出
 * 下游: conf.c (conf_load、conf_apply_log、conf_dump)
 *       event_bus.c、alarm.c、stream_receiver.c、cloud_ai.c、web.c 五个模块的启动与停止
 * 数据: gateway_conf_t 的主副本是本文件的静态变量 cfg, 它的地址借给拉流线程只读;
 *       cloud_ai.c 和 web.c 各持一份副本, 在 Web 上改配置不会回写到这里
 * 生命周期: 一个进程; 主线程启动完各模块后只等退出信号, 各模块的线程由本文件按顺序启动、逆序停止
 * 说明: 启动顺序是事件库、报警、拉流、云 AI、网页服务, 停止顺序反过来;
 *       启动失败时没有清理的地方标在 main 里
 */

#include "conf.h"
#include "log.h"
#include "stream_receiver.h"
#include "event_bus.h"
#include "cloud_ai.h"
#include "alarm.h"
#include "web.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* 退出标志: 初值 1; 只在 on_signal (信号处理函数) 里被置 0, 主线程在主循环里反复读 */
static volatile sig_atomic_t g_running = 1;

/* 枚举本机除 loopback 以外的 IPv4 地址, 逐个打印 Web 和 RTSP 的访问入口.
 * 一块板子可能有 eth0、wlan0 等多个网卡, 所以全部列出; 只有 main 在启动完成后调一次 */
static void print_access_urls(const gateway_conf_t *cfg)
{
    struct ifaddrs *ifap = NULL, *ifa;
    char ip[INET_ADDRSTRLEN];
    int found = 0;

    printf("\n========================================\n");
    printf(" 网关访问地址\n");
    printf("========================================\n");

    if (getifaddrs(&ifap) != 0) {
        printf(" (获取本机 IP 失败，请用 ifconfig 查看板子 IP)\n");
        printf(" Web 管理界面 : http://<板子IP>:%d\n", cfg->web_port);
        if (cfg->rtsp_server_enable)
            printf(" RTSP 转发    : rtsp://<板子IP>:%d/track0\n", cfg->rtsp_server_port);
        printf("========================================\n\n");
        return;
    }

    for (ifa = ifap; ifa != NULL; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr) continue;
        if (ifa->ifa_addr->sa_family != AF_INET) continue;
        struct sockaddr_in *sa = (struct sockaddr_in *)ifa->ifa_addr;
        if (sa->sin_addr.s_addr == htonl(INADDR_LOOPBACK)) continue;  /* 跳过 127.0.0.1 */
        if (!inet_ntop(AF_INET, &sa->sin_addr, ip, sizeof(ip))) continue;
        found = 1;
        printf(" [%s] %s\n", ifa->ifa_name, ip);
        printf("   Web 管理界面 : http://%s:%d\n", ip, cfg->web_port);
        if (cfg->rtsp_server_enable)
            printf("   RTSP 转发    : rtsp://%s:%d/track0\n", ip, cfg->rtsp_server_port);
    }
    freeifaddrs(ifap);

    if (!found) {
        printf(" (未发现可用的非环回 IPv4 地址，请检查网络)\n");
        printf(" Web 管理界面 : http://<板子IP>:%d\n", cfg->web_port);
        if (cfg->rtsp_server_enable)
            printf(" RTSP 转发    : rtsp://<板子IP>:%d/track0\n", cfg->rtsp_server_port);
    }
    printf("========================================\n\n");
    fflush(stdout);
}

/* 退出信号处理函数: 只把 g_running 置 0, 通知 main 的主循环开始收尾.
 * 经 sigaction 的 sa_handler 注册给 SIGINT 和 SIGTERM, 在信号上下文里异步执行,
 * 所以只做置标志这一件事 */
static void on_signal(int sig)
{
    (void)sig;
    g_running = 0;
}

/* 把命令行用法打印到 stderr; 只有 main 在 -h、--help 或遇到未知参数时调用 */
static void usage(const char *prog)
{
    fprintf(stderr,
        "EdgeFusion Gateway (IMX6ULL AI NVR 核心)\n"
        "用法: %s -path <config>\n"
        "  -path <config>  配置文件路径 (默认 /mnt/extsd/gateway/config/gateway.conf)\n"
        "  -h              显示帮助\n",
        prog);
}

/*
 * 职责: 解析参数、加载配置、按依赖顺序启动各模块, 收到退出信号后按相反顺序停止它们
 * 调用: 进程入口, 整个生命周期只执行一次
 * 数据: 配置读进静态变量 cfg, 各模块启动时拿到它的地址或副本;
 *       快照目录由 storage_dir 推导, 不单独配置
 * 退出: 启动阶段只有 stream_receiver_start 失败会直接 return 1,
 *       其余模块启动失败只记日志, 进程继续运行;
 *       正常退出路径是 on_signal 把 g_running 置 0 后走到第 10 步
 */
int main(int argc, char *argv[])
{
    const char *conf_path = "/mnt/extsd/gateway/config/gateway.conf";
    /* 1. 解析参数: 手写循环而不用 getopt, 因为 -path 是多字母选项,
     *    getopt 会把它当成 -p、-a、-t、-h 四个短选项 */
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            usage(argv[0]);
            return 0;
        } else if (!strcmp(argv[i], "-path") && i + 1 < argc) {
            conf_path = argv[++i];
        } else {
            fprintf(stderr, "未知参数: %s\n", argv[i]);
            usage(argv[0]);
            return 1;
        }
    }

    /* 2. 加载配置并切换日志: 启动提示先走 stdout,
     *    等 conf_load 读完 log_file 才知道日志该写哪个文件 */
    fprintf(stdout, "========================================\n");
    fprintf(stdout, " EdgeFusion Gateway 启动中...\n");
    fprintf(stdout, " 配置文件: %s\n", conf_path);
    fprintf(stdout, "========================================\n");

    static gateway_conf_t cfg;
    if (conf_load(&cfg, conf_path) != 0) {
        /* 加载失败: 此时日志还没切到文件, 错误信息走 stdout; 没有配置就无法启动, 直接退出 */
        return 1;
    }
    conf_apply_log(&cfg);
    conf_dump(&cfg);

    /* 3. 注册退出信号: SIGINT 和 SIGTERM 都交给 on_signal, 由它置 g_running,
     *    主循环看到后统一收尾 */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    /* 忽略 SIGPIPE: 往已断开的 socket 或 curl 连接上写数据时, 默认动作是终止整个进程 */
    signal(SIGPIPE, SIG_IGN);

    LOG_INF("EdgeFusion Gateway 已启动 (本地数据管理云 + DeepSeek 检测)");

    /* 4. 初始化事件中枢: 快照目录取 storage_dir 的同级目录, 不单独占一个配置项 */
    char snapshot_dir[512];
    snprintf(snapshot_dir, sizeof(snapshot_dir), "%s/../snapshots", cfg.storage_dir);

    /* event_bus 必须最先初始化: 下一步的 alarm 要来订阅, 后面的 cloud_ai 要来发布;
     *    失败只告警, 进程继续 */
    if (event_bus_init(cfg.sqlite_db_path, snapshot_dir, cfg.storage_min_free_mb) != 0) {
        LOG_WRN("event_bus 初始化失败（事件入库不可用）");
    }

    /* 5. 初始化报警: 抢在 cloud_ai 前面把 on_event 订阅进 event_bus; 失败只告警 */
    if (alarm_init(&cfg) != 0) {
        LOG_WRN("alarm 初始化失败（报警不可用）");
    }

    /* 6. 启动拉流线程: 录像、抽帧、RTSP 转发都挂在它上面, 它起不来就没有任何数据 */
    if (stream_receiver_start(&cfg) != 0) {
        LOG_ERR("拉流模块启动失败，退出");
        /* 已知缺口: 这里直接 return 1, 前面已经启动的 alarm 线程和 event_bus 没有清理,
         *    靠进程退出回收 */
        return 1;
    }

    /* 7. 启动云 AI 线程: 它消费 frame_grabber 的最新一张 JPEG (token 为空时不上云);
     *    失败只影响检测 */
    if (cloud_ai_start(&cfg) != 0) {
        LOG_WRN("cloud_ai 启动失败（检测不可用，不影响录像/预览）");
    }

    /* 8. 启动 Web 服务: 失败只告警, 不影响录像 */
    if (web_start(&cfg) != 0) {
        LOG_WRN("Web 模块启动失败（不影响录像）");
    }

    /* 9. 打印访问入口 (Web 和 RTSP 的地址), 然后主循环每秒读一次 g_running, 等信号把它清零 */
    print_access_urls(&cfg);

    LOG_INF("进入主循环，等待信号退出...");
    while (g_running) {
        sleep(1);
    }

    LOG_INF("收到退出信号，正在停止...");
    /* 10. 逆序停止, 顺序与启动相反: 先停使用方, 再停被使用方.
     *     web 要读各模块的状态和帧, cloud_ai 要读 frame_grabber 的帧并往 event_bus 发布 */
    web_stop();
    cloud_ai_stop();
    stream_receiver_stop();
    alarm_stop();
    event_bus_deinit();
    LOG_INF("已退出，再见");
    return 0;
}
