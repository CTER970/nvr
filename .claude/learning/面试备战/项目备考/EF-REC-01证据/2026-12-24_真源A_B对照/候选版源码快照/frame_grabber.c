/*
 * frame_grabber.c —— 旁路: 软解码、等比缩放、编 JPEG, 只保留最新一张, 给云 AI 和 Web 预览共用
 * 上游: stream_receiver.c 的 receiver_thread (frame_grabber_init、frame_grabber_feed、
 *       frame_grabber_deinit); conf.c 的 conf_apply_hot (frame_grabber_set_target_fps)
 * 下游: cloud_ai.c 的 ai_thread、web.c 的 serve_mjpeg 和 serve_snapshot_jpeg
 *       (都是 frame_grabber_get_jpeg)
 * 数据: 压缩包只读借用; 解码、缩放、编码三步都在拉流线程上做, 编出的 JPEG 拷进缓存后立即释放;
 *       消费者拿到的是 frame_grabber_get_jpeg 返回的 malloc 拷贝, 归消费者释放
 * 生命周期: 由 stream_receiver.c 在首次连上源流后初始化、停止时释放;
 *           解码器、缩放器和帧缓冲只由拉流线程使用, 没有锁;
 *           跨线程共享的只有最新 JPEG 缓存 (读写都持 g_lock)
 *           和 g_cfg.target_fps (写时持锁, 读时不持)
 * 说明: 这是一条旁路: 解码或编码失败只是没有新帧, 不影响录像和转发; 它在总图里的位置见 main.c
 */

#include "frame_grabber.h"
#include "log.h"

#include "libavcodec/avcodec.h"
#include "libavutil/imgutils.h"
#include "libavutil/opt.h"
#include "libswscale/swscale.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static AVCodecContext    *g_dec = NULL;        /* 解码器上下文: 初始化时创建, 释放时销毁 */
static AVCodecContext    *g_enc = NULL;        /* MJPEG 编码器 */
static int64_t            g_next_jpeg_pts = 0; /* 下一次送给 JPEG 编码器的时间戳 */
static struct SwsContext *g_sws = NULL;        /* 缩放器 */
static AVFrame           *g_dec_frame = NULL;  /* 解码输出帧 */
static AVFrame           *g_dst_frame = NULL;  /* 缩放后的目标帧 (YUVJ420P) */
static int                g_dst_w = 0, g_dst_h = 0;    /* 输出宽高 (像素) */

/* 配置副本. 运行期间只有 target_fps 会被改:
 * frame_grabber_set_target_fps 持锁写, 节流判断时不持锁读 */
static frame_grabber_cfg_t g_cfg;

/* 最新一张 JPEG 的缓存和它的锁: 拉流线程持锁覆盖写, 取帧的线程持锁拷贝 */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *g_jpeg = NULL;         /* 最新 JPEG 的数据, realloc 维护, 释放时 free */
static int       g_jpeg_size = 0;      /* g_jpeg 的有效字节数 */

/* 上一次产出 JPEG 的时刻 (微秒), 帧率节流用; 只有拉流线程读写 */
static int64_t g_last_emit_us = 0;

/* 取单调时钟的当前值 (微秒); 只有 emit_jpeg_from_frame 做帧率节流时调用 */
static int64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

/*
 * 职责: 建好解码器、缩放器和 JPEG 编码器, 算出输出尺寸, 让模块进入可以接收包的状态
 * 调用: stream_receiver.c 的 receiver_thread, 首次连上源流后调用一次; 失败后重连时会再调
 * 数据: cfg 按值抄一份, codecpar 只在这里读 (拷进解码器上下文), 之后不再引用;
 *       成功返回 0; 失败返回 -1 并调用 frame_grabber_deinit 释放已建好的资源, 模块回到未初始化状态
 */
int frame_grabber_init(const frame_grabber_cfg_t *cfg, AVCodecParameters *codecpar)
{
    g_cfg = *cfg;

    /* 1. 解码器: 按源流的 codec_id 找解码器, 把源流编码参数拷进上下文;
     *    AV_CODEC_FLAG2_FAST 打开快速模式 (允许不完全按规范的加速做法) */
    const AVCodec *dec = avcodec_find_decoder(codecpar->codec_id);
    if (!dec) { LOG_ERR("frame_grabber: 找不到解码器 %d", codecpar->codec_id); return -1; }
    g_dec = avcodec_alloc_context3(dec);
    if (!g_dec) return -1;
    if (avcodec_parameters_to_context(g_dec, codecpar) < 0) { LOG_ERR("参数到上下文失败"); goto fail; }
    g_dec->flags2 |= AV_CODEC_FLAG2_FAST;
    if (avcodec_open2(g_dec, dec, NULL) < 0) { LOG_ERR("解码器打开失败"); goto fail; }

    /* 2. 两个帧缓冲: g_dec_frame 接解码输出, g_dst_frame 存缩放结果 */
    g_dec_frame = av_frame_alloc();
    g_dst_frame = av_frame_alloc();
    if (!g_dec_frame || !g_dst_frame) goto fail;

    /* 3. 输出尺寸: 宽度取 out_width, 填 0 则用源宽 */
    g_dst_w = cfg->out_width > 0 ? cfg->out_width : codecpar->width;
    /* 高度按比例换算, 再把最低位清零 (对齐到偶数) */
    if (cfg->out_width > 0 && codecpar->width > 0) {
        g_dst_h = (codecpar->height * cfg->out_width / codecpar->width) & ~1;
    } else {
        g_dst_h = codecpar->height;
    }
    /* 换算不出正数的高度时兜底 480 */
    if (g_dst_h <= 0) g_dst_h = 480;

    /* 4. JPEG 编码器: 输出固定为 YUVJ420P */
    const AVCodec *enc = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
    if (!enc) { LOG_ERR("找不到 MJPEG 编码器"); goto fail; }
    g_enc = avcodec_alloc_context3(enc);
    g_enc->width = g_dst_w;
    g_enc->height = g_dst_h;
    g_enc->pix_fmt = AV_PIX_FMT_YUVJ420P;
    g_enc->time_base = (AVRational){1, 25};
    /* JPEG 质量用 qmin 和 qmax 一起限定 (两者相等, 量化参数就固定了): 取值 1-31, 越小质量越高,
     * 这里把 1-100 的质量值线性映射过去 */
    int qscale = 31 - (cfg->jpeg_quality * 30 / 100);
    if (qscale < 1) qscale = 1;
    if (qscale > 31) qscale = 31;
    g_enc->qmin = qscale;
    g_enc->qmax = qscale;
    AVDictionary *opts = NULL;
    if (avcodec_open2(g_enc, enc, &opts) < 0) {
        /* 已知缺陷: av_strerror 要的是 FFmpeg 的错误码, 这里传的是 errno, 打出的文字对不上 */
        char err[128] = {0}; av_strerror(errno, err, sizeof(err));
        LOG_ERR("MJPEG 编码器打开失败 (errno:%s)", err);
        av_dict_free(&opts); goto fail;
    }
    av_dict_free(&opts);

    /* 5. 缩放器: 源流的像素格式和尺寸 -> 输出尺寸的 YUVJ420P */
    g_sws = sws_getContext(codecpar->width, codecpar->height, g_dec->pix_fmt,
                           g_dst_w, g_dst_h, AV_PIX_FMT_YUVJ420P,
                           SWS_FAST_BILINEAR, NULL, NULL, NULL);
    if (!g_sws) { LOG_ERR("sws_getContext 失败"); goto fail; }

    /* 6. 给目标帧分配图像缓冲 (按 32 字节对齐), 之后每帧缩放都写进这一块 */
    if (av_image_alloc(g_dst_frame->data, g_dst_frame->linesize,
                       g_dst_w, g_dst_h, AV_PIX_FMT_YUVJ420P, 32) < 0) {
        LOG_ERR("av_image_alloc 失败"); goto fail;
    }
    g_dst_frame->width = g_dst_w;
    g_dst_frame->height = g_dst_h;
    g_dst_frame->format = AV_PIX_FMT_YUVJ420P;

    /* 只在新建编码器后归零, 重连沿用原编码器时继续编号 */
    g_next_jpeg_pts = 0;

    LOG_INF("frame_grabber 就绪: %dx%d -> %dx%d JPEG q=%d fps=%d",
            codecpar->width, codecpar->height, g_dst_w, g_dst_h, cfg->jpeg_quality, cfg->target_fps);
    return 0;
    /* 任何一步失败都跳到这里, 由 frame_grabber_deinit 统一释放 (它对没建的资源不做任何事) */
fail:
    frame_grabber_deinit();
    return -1;
}

/*
 * 职责: 释放解码器、缩放器、编码器、帧缓冲和最新 JPEG 缓存, 模块回到未初始化状态
 * 调用: stream_receiver.c 的 stream_receiver_stop (拉流线程结束后, 在主线程上);
 *       本文件 frame_grabber_init 的失败分支
 * 数据: 全局指针清成 NULL, 之后 frame_grabber_feed 直接返回, frame_grabber_get_jpeg 返回 0;
 *       重复调用无害
 */
void frame_grabber_deinit(void)
{
    if (g_dec) avcodec_free_context(&g_dec);
    if (g_enc) avcodec_free_context(&g_enc);
    if (g_sws) sws_freeContext(g_sws), g_sws = NULL;
    if (g_dec_frame) av_frame_free(&g_dec_frame);
    if (g_dst_frame) {
        /* 图像缓冲是 av_image_alloc 挂在 data[0] 上的, 不归 AVFrame 的引用计数管, 要先手动释放 */
        if (g_dst_frame->data[0]) av_freep(&g_dst_frame->data[0]);
        av_frame_free(&g_dst_frame);
    }
    pthread_mutex_lock(&g_lock);
    if (g_jpeg) free(g_jpeg), g_jpeg = NULL;
    g_jpeg_size = 0;
    pthread_mutex_unlock(&g_lock);
}

/*
 * 职责: 把一个解码帧缩放并编码成 JPEG, 覆盖到最新一张缓存里; 按帧率上限节流, 间隔内的帧直接丢弃
 * 调用: 只有 frame_grabber_feed, 每解出一帧调一次 (拉流线程上)
 * 数据: 输入是 g_dec_frame, 输出写进 g_jpeg (持 g_lock 覆盖); 编码出的 AVPacket 在本函数内释放
 */
static void emit_jpeg_from_frame(void)
{
    /* 节流: 距上一次产出不足一个间隔 (1 秒 / target_fps) 就丢掉这一帧.
     *    g_last_emit_us 的判断和更新都只有拉流线程做, 不需要锁 */
    if (g_cfg.target_fps > 0) {
        int64_t interval = 1000000 / g_cfg.target_fps;
        int64_t now = now_us();
        if (now - g_last_emit_us < interval) {
            return;
        }
        g_last_emit_us = now;
    }

    /* 缩放到输出尺寸, 同时转成 YUVJ420P */
    sws_scale(g_sws, (const uint8_t *const *)g_dec_frame->data, g_dec_frame->linesize,
              0, g_dec_frame->height, g_dst_frame->data, g_dst_frame->linesize);

    /* 编码: MJPEG 编码器一帧出一包, 送帧或取包失败就放弃这一帧 */
    AVPacket *pkt = av_packet_alloc();
    if (!pkt) return;
    /* 不沿用源视频的时间戳, 避免重连后新画面的时间戳倒退 */
    g_dst_frame->pts = g_next_jpeg_pts++;
    if (avcodec_send_frame(g_enc, g_dst_frame) < 0) { av_packet_free(&pkt); return; }
    if (avcodec_receive_packet(g_enc, pkt) < 0) { av_packet_free(&pkt); return; }

    /* 持锁覆盖缓存: realloc 失败时保留旧的那一张 */
    pthread_mutex_lock(&g_lock);
    uint8_t *nb = realloc(g_jpeg, pkt->size);
    if (nb) {
        g_jpeg = nb;
        memcpy(g_jpeg, pkt->data, pkt->size);
        g_jpeg_size = pkt->size;
    }
    pthread_mutex_unlock(&g_lock);

    av_packet_free(&pkt);
}

/*
 * 职责: 把一个压缩包送进解码器, 把因此解出来的每一帧交给 emit_jpeg_from_frame
 * 调用: stream_receiver.c 的 receiver_thread, 每个视频包一次; 必须串行调用
 * 数据: pkt 只读, 所有权不变; 坏包只跳过这一包, 始终返回 0
 * 退出: 解码器暂时给不出帧 (EAGAIN) 或已到流末尾 (EOF) 就停止取帧, 这两种都不算错误
 */
int frame_grabber_feed(AVPacket *pkt)
{
    if (!g_dec) return 0;
    int ret = avcodec_send_packet(g_dec, pkt);
    if (ret < 0 && ret != AVERROR(EAGAIN)) {
        return 0; /* 坏包, 跳过 */
    }
    /* 一个包不一定立刻解出帧, 所以循环取, 直到解码器报告暂时没有帧 */
    while (1) {
        ret = avcodec_receive_frame(g_dec, g_dec_frame);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) break;
        if (ret < 0) break;
        emit_jpeg_from_frame();
    }
    return 0;
}

/*
 * 职责: 把最新一张 JPEG 拷贝一份交给调用者, 所有权随之转移
 * 调用: cloud_ai.c 的 ai_thread; web.c 的 serve_mjpeg、serve_snapshot_jpeg (web 的连接线程).
 *       任何线程都能调
 * 数据: 返回拷贝的字节数; 还没有帧时把 *out_data 置 NULL 并返回 0;
 *       内存不够时也返回 0, 但不改 *out_data, 调用者要先把它初始化成 NULL.
 *       读缓存大小和拷贝都在 g_lock 里完成, 不会拷到半新半旧的数据
 */
int frame_grabber_get_jpeg(uint8_t **out_data)
{
    pthread_mutex_lock(&g_lock);
    if (!g_jpeg || g_jpeg_size <= 0) {
        pthread_mutex_unlock(&g_lock);
        *out_data = NULL;
        return 0;
    }
    uint8_t *buf = malloc(g_jpeg_size);
    if (!buf) {
        pthread_mutex_unlock(&g_lock);
        return 0;
    }
    memcpy(buf, g_jpeg, g_jpeg_size);
    pthread_mutex_unlock(&g_lock);
    *out_data = buf;
    return g_jpeg_size;
}

/* 热更新产出帧率上限 (fps), 立即生效; 持 g_lock 写.
 * 由 conf.c 的 conf_apply_hot 在 web 的连接线程上调用 */
void frame_grabber_set_target_fps(int fps)
{
    pthread_mutex_lock(&g_lock);
    g_cfg.target_fps = fps;
    pthread_mutex_unlock(&g_lock);
}
