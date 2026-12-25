/*
 * stream_receiver.c —— RTSP 拉流线程: 全链路唯一的数据包生产者, 一个包依次交给录像、抽帧、转发
 * 上游: main.c 的 main (stream_receiver_start、stream_receiver_stop);
 *       web.c 的 serve_status (stream_receiver_get_status);
 *       conf.c 的 conf_apply_hot (stream_receiver_set_segment_seconds)
 * 下游: recorder.c 的 recorder_write_packet、recorder_input_session_end,
 *       frame_grabber.c 的 frame_grabber_feed、rtsp_server.c 的 rtsp_server_on_packet;
 *       这三个模块的创建和释放也都由本文件代劳
 * 数据: 包来自 cfg->rtsp_url 指向的 V821 摄像头. AVPacket 由本线程 av_read_frame 取得、
 *       av_packet_unref 归还; 三个下游只读借用, 不接管所有权
 * 生命周期: 线程由 stream_receiver_start 创建、stream_receiver_stop 等它结束;
 *           recorder 在首次连上源流后创建, frame_grabber 和 rtsp_server 也是首次连上后才初始化
 * 说明: 全链路总图见 main.c; g_ic 和 g_rec 没有锁保护,
 *       跨线程读取的隐患标在 stream_receiver_get_status 里
 */

#include "stream_receiver.h"
#include "log.h"
#include "frame_grabber.h"
#include "rtsp_server.h"

#include "libavcodec/avcodec.h"
#include "libavformat/avformat.h"
#include "libavutil/opt.h"
#include "libavutil/time.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static pthread_t      g_tid;            /* 拉流线程句柄: 启动时写入, 停止时用它等线程结束 */
static volatile int   g_running = 0;    /* 存活标志: 启动时置 1, 停止时置 0; 拉流线程读 */
static AVFormatContext *g_ic = NULL;    /* 当前输入上下文: 拉流线程写, 状态查询无锁读 */
static recorder_t     *g_rec = NULL;    /* 录像器: 拉流线程建, 停止时销毁; 跨线程读不加锁 */
static int             g_fg_inited = 0; /* frame_grabber 已初始化: 拉流线程写, 停止时读 */
static int             g_rtsp_inited = 0; /* rtsp_server 已初始化: 拉流线程写, 停止时读 */

/*
 * 职责: 打开 RTSP 源流并找到视频流的下标, 把输入上下文交给调用者
 * 调用: 只有 receiver_thread 调用, 每次 (重) 连接一次
 * 数据: 成功时 *pic 拿到已打开的上下文 (归调用者关闭), *vstream_idx 是视频流下标;
 *       失败返回 -1, 不留下打开的上下文
 */
static int open_input(const gateway_conf_t *cfg, AVFormatContext **pic, int *vstream_idx)
{
    AVFormatContext *ic = avformat_alloc_context();
    if (!ic) { LOG_ERR("avformat_alloc_context 失败"); return -1; }

    /* RTSP 选项. 探测窗口放大到 5s / 10MB:
     * 源端 (sample_rtsp 在线编码加默认 GOP) 的首个关键帧来得晚, SPS/PPS 又随首个关键帧才到,
     * 默认的 1s / 512KB 收不够帧, 会因为估不出编码参数而打开失败 */
    AVDictionary *opts = NULL;
    av_dict_set(&opts, "rtsp_transport", cfg->rtsp_transport, 0);
    av_dict_set(&opts, "analyzeduration", "5000000", 0);     /* 探测时长 5s (单位微秒) */
    av_dict_set(&opts, "probesize",         "10485760", 0);  /* 探测数据量 10MB (单位字节) */
    av_dict_set(&opts, "fflags", "+discardcorrupt", 0);      /* 丢弃损坏的包 */

    int ret = avformat_open_input(&ic, cfg->rtsp_url, NULL, &opts);
    av_dict_free(&opts);
    if (ret < 0) {
        char err[128] = {0};
        av_strerror(ret, err, sizeof(err));
        LOG_ERR("打开 RTSP 失败: %s (%s)", cfg->rtsp_url, err);
        /* avformat_open_input 失败时已经释放了传入的上下文并把它置成 NULL,
         * 这一句对 NULL 不起作用 */
        avformat_free_context(ic);
        return -1;
    }

    ret = avformat_find_stream_info(ic, NULL);
    if (ret < 0) {
        LOG_ERR("find_stream_info 失败");
        avformat_close_input(&ic);
        return -1;
    }

    int idx = -1;
    for (unsigned i = 0; i < ic->nb_streams; i++) {
        if (ic->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        LOG_ERR("未找到视频流");
        avformat_close_input(&ic);
        return -1;
    }

    AVCodecParameters *cp = ic->streams[idx]->codecpar;
    LOG_INF("视频流: %s %dx%d %d/%d fps",
            avcodec_get_name(cp->codec_id),
            cp->width, cp->height,
            ic->streams[idx]->avg_frame_rate.num,
            ic->streams[idx]->avg_frame_rate.den);

    *pic = ic;
    *vstream_idx = idx;
    return 0;
}

/*
 * 职责: 拉流线程主循环: 连上源流后循环取包, 每个视频包依次交给录像、抽帧、转发,
 *       断线后按 rtsp_reconnect_s 重连
 * 调用: stream_receiver_start 用 pthread_create 启动, arg 是 main.c 静态配置的地址 (只读)
 * 数据: AVPacket 归本线程, 用 av_packet_unref 归还; 三个下游只读借用;
 *       recorder 全局只建一次, 重连后沿用同一个录像器, 但录像段不跨连接:
 *       取包失败后先封口当前段, 重连后等关键帧开新段
 * 退出: g_running 被 stream_receiver_stop 置 0 才返回; 取包失败、录像连续写失败超过 20 次
 *       都只断开当前连接去重连 (取包失败断开前会结束当前录像段, 写错超限不会);
 *       唯一的例外是 recorder_create 失败, 那时会跳出循环直接返回
 */
static void *receiver_thread(void *arg)
{
    const gateway_conf_t *cfg = (const gateway_conf_t *)arg;

    /* 录像参数从配置里抄一份, 只在第一次创建 recorder 时用;
     * 之后的修改走 stream_receiver_set_segment_seconds */
    recorder_cfg_t rcfg;
    memset(&rcfg, 0, sizeof(rcfg));
    strncpy(rcfg.dir, cfg->storage_dir, sizeof(rcfg.dir) - 1);
    strncpy(rcfg.prefix, cfg->segment_prefix, sizeof(rcfg.prefix) - 1);
    rcfg.segment_seconds = cfg->segment_seconds;
    rcfg.min_free_mb = cfg->storage_min_free_mb;

    while (g_running) {
        /* 1. 连接源流: 失败不退出线程, 按 rtsp_reconnect_s 逐秒等待后重试;
         *    等待时每秒看一次 g_running, 保证 stream_receiver_stop 能及时返回 */
        AVFormatContext *ic = NULL;
        int vidx = -1;
        if (open_input(cfg, &ic, &vidx) != 0) {
            LOG_WRN("拉流失败，%d 秒后重连...", cfg->rtsp_reconnect_s);
            for (int i = 0; i < cfg->rtsp_reconnect_s && g_running; i++) sleep(1);
            continue;
        }
        g_ic = ic;

        /* 2. 建录像器: 全局只建一次, 重连后沿用同一个 recorder (录像器对象不重建;
              录像段在取包失败时已由 recorder_input_session_end 结束, 见第 6 步).
         *    创建失败是唯一让线程直接退出的错误: 没有录像器, 后面的包无处可写 */
        if (!g_rec) {
            g_rec = recorder_create(&rcfg, ic->streams[vidx]->codecpar);
            if (!g_rec) {
                LOG_ERR("recorder_create 失败");
                avformat_close_input(&ic);
                g_ic = NULL;
                break;
            }
        }

        /* 3. 初始化抽帧旁路 (解码、缩放、编 JPEG, 供 Web 预览和云 AI 共用): 成功后才置标志;
         *    失败则本次连接没有预览和上云, 重连时会再试 */
        if (!g_fg_inited) {
            frame_grabber_cfg_t fgc;
            memset(&fgc, 0, sizeof(fgc));
            fgc.target_fps  = cfg->web_mjpeg_fps;   /* 产出帧率上限 (fps), 0 表示不限 */
            fgc.out_width   = cfg->ai_frame_width;  /* 输出宽度 (像素), 0 表示用源宽 */
            fgc.jpeg_quality= cfg->ai_jpeg_quality; /* JPEG 质量, 取值 1-100 */
            if (frame_grabber_init(&fgc, ic->streams[vidx]->codecpar) == 0) {
                g_fg_inited = 1;
            } else {
                LOG_WRN("frame_grabber 初始化失败，预览/上云将不可用");
            }
        }

        /* 4. 初始化 RTSP 转发 (H.264 原样打成 RTP): 成功后才置标志, 受 rtsp_server_enable 控制;
         *    失败则重连时会再试 */
        if (!g_rtsp_inited && cfg->rtsp_server_enable) {
            if (rtsp_server_init(cfg->rtsp_server_port, ic->streams[vidx]->codecpar) == 0) {
                g_rtsp_inited = 1;
            } else {
                LOG_WRN("rtsp_server 初始化失败，RTSP 预览将不可用");
            }
        }

        /* 5. 取包循环: 每取到一个视频包, 依次交给录像、抽帧、转发 */
        AVPacket pkt;
        av_init_packet(&pkt);
        int err_count = 0;
        /* 取包循环是不是因为取包失败跳出的: 跳出以后据此决定要不要结束录像段 */
        int read_failed = 0;
        while (g_running) {
            int ret = av_read_frame(ic, &pkt);
            if (ret < 0) {
                /* 取包失败 (断流或读错误): 放弃本次连接, 跳出循环, 关掉输入后去重连 */
                char err[128] = {0}; av_strerror(ret, err, sizeof(err));
                LOG_WRN("av_read_frame: %s，准备重连", err);
                read_failed = 1;
                break;
            }
            if (pkt.stream_index == vidx) {
                int is_key = (pkt.flags & AV_PKT_FLAG_KEY) != 0;
                /* 包时间戳换算成秒, 只给 recorder 判断录像段是否到期; 用的是源流自己的 time_base.
                 * 优先用 pts, pts 缺失 (AV_NOPTS_VALUE) 时退到 dts (av_read_frame 的注释: 有 B 帧的视频
                 * pts 可能缺失, 不解码时 dts 更可靠); 两个都没有就标成无效, 让 recorder 不拿它算段龄 */
                AVRational tb = ic->streams[vidx]->time_base;
                double ts = 0;
                int ts_valid = 0;
                if (tb.den) {
                    int64_t t = pkt.pts != AV_NOPTS_VALUE ? pkt.pts : pkt.dts;
                    if (t != AV_NOPTS_VALUE) {
                        ts = t * (double)tb.num / tb.den;
                        ts_valid = 1;
                    }
                }
                /* 录像 (主线): 连续写失败超过 20 次视为存储出了问题, 放弃本次连接去重连 */
                if (recorder_write_packet(g_rec, &pkt, is_key, ts, ts_valid) != 0) {
                    if (++err_count > 20) { LOG_WRN("录像写错误过多，重连"); break; }
                } else {
                    err_count = 0;
                }
                /* 抽帧旁路: 没初始化成功就跳过, 不影响录像 */
                if (g_fg_inited) {
                    frame_grabber_feed(&pkt);
                }
                /* 转发旁路: 没初始化成功就跳过; 这里的发送是同步的, 耗时直接算在拉流线程上 */
                if (g_rtsp_inited) {
                    rtsp_server_on_packet(&pkt, &ic->streams[vidx]->time_base);
                }
            }
            av_packet_unref(&pkt);
        }
        av_packet_unref(&pkt);

        /* 6. 收尾并准备重连: 先把 g_ic 清成 NULL 再关闭上下文;
         *    还在运行就等够 rtsp_reconnect_s 秒回到第 1 步 */
        g_ic = NULL;
        avformat_close_input(&ic);

        /* 因取包失败断开、而且还要继续运行: 这次输入会话到此为止, 让录像器封口当前段 (写 trailer、关文件),
         * 重连后等关键帧再开新段. 录像写错超限那个出口不走这里; 停机时由 recorder_destroy 关段 */
        if (read_failed && g_running) {
            recorder_input_session_end(g_rec);
        }

        if (g_running) {
            LOG_INF("休眠 %d 秒后重连...", cfg->rtsp_reconnect_s);
            for (int i = 0; i < cfg->rtsp_reconnect_s && g_running; i++) sleep(1);
        }
    }

    return NULL;
}

/*
 * 职责: 启动拉流线程; 返回 0 只代表线程已创建, 是否连上源流要用 stream_receiver_get_status 轮询
 * 调用: 只有 main.c 的 main 调用一次; 线程已在运行时重复调用直接返回 0
 * 数据: cfg 的地址原样交给线程, 本函数不拷贝配置, 所以调用者要保证 cfg 在线程存活期间一直有效
 */
int stream_receiver_start(const gateway_conf_t *cfg)
{
    if (g_running) return 0;
    /* 初始化 FFmpeg 的网络组件 (RTSP 这类网络协议依赖它);
     * 全进程只在这里调一次, 退出时没有反向的清理调用 */
    avformat_network_init();
    g_running = 1;
    if (pthread_create(&g_tid, NULL, receiver_thread, (void *)cfg) != 0) {
        g_running = 0;
        LOG_ERR("创建拉流线程失败");
        return -1;
    }
    LOG_INF("拉流线程已启动");
    return 0;
}

/*
 * 职责: 通知拉流线程退出并等它结束, 然后释放拉流线程建出来的 recorder、frame_grabber、rtsp_server
 * 调用: 只有 main.c 的 main 在退出路径上调用; 线程没在运行时直接返回
 * 退出: 会阻塞到线程返回; 线程要等当前这次 av_read_frame 返回, 才能看到 g_running 已被清零
 */
void stream_receiver_stop(void)
{
    if (!g_running) return;
    g_running = 0;
    pthread_join(g_tid, NULL);
    /* 当前不可达: 线程的每条退出路径都先把 g_ic 置成 NULL 再关闭输入, 走到这里 g_ic 恒为 NULL */
    if (g_ic) avformat_close_input(&g_ic);
    if (g_rec) { recorder_destroy(g_rec); g_rec = NULL; }
    if (g_fg_inited) { frame_grabber_deinit(); g_fg_inited = 0; }
    if (g_rtsp_inited) { rtsp_server_deinit(); g_rtsp_inited = 0; }
    LOG_INF("拉流线程已停止");
}

/*
 * 职责: 把连接状态、分辨率、帧率和录像状态汇总到调用者给的结构里
 * 调用: web.c 的 serve_status, 每个 GET /api/status 一次, 运行在 web 的连接线程里
 * 数据: st 归调用者所有, 进来先清零; st 为 NULL 返回 -1, 其余返回 0
 */
int stream_receiver_get_status(stream_status_t *st)
{
    if (!st) return -1;
    memset(st, 0, sizeof(*st));
    /* 已知缺陷: g_ic 没有锁保护. 拉流线程重连时会关闭它指向的上下文, 这里可能读到已释放的内存 */
    st->connected = (g_ic != NULL);
    if (g_ic) {
        /* 找视频流读分辨率/fps */
        for (unsigned i = 0; i < g_ic->nb_streams; i++) {
            if (g_ic->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                AVCodecParameters *cp = g_ic->streams[i]->codecpar;
                st->width = cp->width;
                st->height = cp->height;
                AVRational fr = g_ic->streams[i]->avg_frame_rate;
                if (fr.den) st->fps = (int)((fr.num + fr.den / 2) / fr.den);
                break;
            }
        }
    }
    /* g_rec 同样不加锁: 读到 NULL 表示录像器还没建出来 (还没连上源流, 或创建失败) */
    if (g_rec) {
        recorder_status_t rs;
        if (recorder_get_status(g_rec, &rs) == 0) {
            st->recording = rs.recording;
            st->bitrate_kbps = rs.bitrate_kbps;
            snprintf(st->cur_segment, sizeof(st->cur_segment), "%s", rs.cur_segment);
        }
    }
    return 0;
}

/* 把新的分段时长转给当前的 recorder, 从下一段开始生效; 由 conf.c 的 conf_apply_hot 调用.
 * recorder 还没建出来时这次更新直接丢弃, 不会留到创建时再用 */
void stream_receiver_set_segment_seconds(int seconds)
{
    if (g_rec) recorder_set_segment_seconds(g_rec, seconds);
}
