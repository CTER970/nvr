/*
 * frame_grabber.h —— 抽帧旁路对外接口: 软解码视频包, 按帧率上限产出 JPEG, 只缓存最新一张
 * 使用方: stream_receiver.c (frame_grabber_init、frame_grabber_deinit、frame_grabber_feed);
 *         cloud_ai.c 的 ai_thread、web.c 的 serve_mjpeg 和 serve_snapshot_jpeg
 *         (frame_grabber_get_jpeg);
 *         conf.c 的 conf_apply_hot (frame_grabber_set_target_fps)
 * 实现: frame_grabber.c
 * 约定: frame_grabber_feed 只能在拉流线程上串行调用;
 *       frame_grabber_get_jpeg 和 frame_grabber_set_target_fps 线程安全, 任何线程都能调
 */

#ifndef EDGEFUSION_FRAME_GRABBER_H
#define EDGEFUSION_FRAME_GRABBER_H

#include <stddef.h>
#include <stdint.h>
#include "libavcodec/avcodec.h"
#include "libavformat/avformat.h"

/* 抽帧旁路的配置 */

typedef struct {
    int   target_fps;     /* 产出帧率上限 (fps); 0 表示不限, 每个解码帧都产出 */
    int   out_width;      /* 输出宽度 (像素); 0 表示用源宽 */
    int   jpeg_quality;   /* JPEG 质量, 取值 1-100, 越大越清晰 */
} frame_grabber_cfg_t;

/* 按 cfg 建好解码器、缩放器和 JPEG 编码器; 成功返回 0, 失败返回 -1 并释放已建的资源.
 * codecpar 只在初始化时读, 之后不再引用 */
int  frame_grabber_init(const frame_grabber_cfg_t *cfg, AVCodecParameters *codecpar);

/* 释放全部资源并清空最新 JPEG 缓存; 之后要再用必须重新 frame_grabber_init */
void frame_grabber_deinit(void);

/* 送入一个压缩包, 由 stream_receiver.c 的拉流线程串行调用. 内部解码,
 * 按帧率上限产出 JPEG 并覆盖缓存. 始终返回 0: 坏包、送包失败都只跳过.
 * pkt 只读, 所有权不变, 调用者仍负责 av_packet_unref */
int  frame_grabber_feed(AVPacket *pkt);

/* 取最新一张 JPEG 的拷贝, 所有权转给调用者, 用完要 free(*out_data).
 * 返回拷贝的字节数; 还没有帧时把 *out_data 置 NULL 并返回 0;
 * 内存不够时也返回 0, 但不改 *out_data, 所以调用者要先把 *out_data 初始化成 NULL.
 * 内部加锁拷贝, 任何线程都能调 */
int  frame_grabber_get_jpeg(uint8_t **out_data);

/* 热更新产出帧率上限 (fps), 立即生效; 0 表示不限 */
void frame_grabber_set_target_fps(int fps);

#endif
