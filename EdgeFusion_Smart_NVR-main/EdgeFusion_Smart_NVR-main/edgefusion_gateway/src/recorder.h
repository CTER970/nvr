/*
 * recorder.h —— 录像模块接口: H.264 包重封装成按关键帧切段的 fragmented MP4, 容量不足时删最旧段
 * 使用方: 只有 stream_receiver.c (recorder_create、recorder_destroy、recorder_write_packet、
 *         recorder_input_session_end、recorder_get_status、recorder_set_segment_seconds)
 * 实现: recorder.c
 * 约定: 写包在拉流线程上, 读状态和改分段时长在 web 的连接线程上, 两边并发
 */

#ifndef EDGEFUSION_RECORDER_H
#define EDGEFUSION_RECORDER_H

#include <stdint.h>
#include "libavcodec/avcodec.h"
#include "libavformat/avformat.h"

/* 录像分段的参数 */
typedef struct {
    char  dir[256];          /* 录像目录 */
    char  prefix[32];        /* 文件名前缀, 最长 31 个字符 */
    int   segment_seconds;   /* 单段时长 (秒), 到期后的下一个关键帧处切段 */
    long  min_free_mb;       /* 录像目录所在文件系统的剩余空间下限 (MB), 低于它就删最旧段 */
} recorder_cfg_t;

/* 不透明的录像器类型, 定义在 recorder.c; 调用者只持有指针 */
typedef struct recorder recorder_t;

/* 创建录像器: 抄一份 cfg, 再拷一份 stream_codecpar (之后每开一段都要用它写 MP4 头).
 * 成功返回录像器 (归调用者, 用 recorder_destroy 释放);
 * stream_codecpar 为 NULL 或内存不够时返回 NULL */
recorder_t *recorder_create(const recorder_cfg_t *cfg, AVCodecParameters *stream_codecpar);
/* 关闭当前段并释放录像器; 传 NULL 不做任何事 */
void        recorder_destroy(recorder_t *r);

/* 把一个压缩包重封装进当前录像段, 必要时切段. ts 是该包的时间戳 (秒), 只用来判断段是否到期;
 * ts_valid 为 0 表示这个包没有可用的时间戳, 此时 ts 的值没有意义, 也不参与段是否到期的判断;
 * is_key 非 0 表示关键帧. 返回 0 表示这一包已写入, 或者是等关键帧期间按规则丢弃的非关键帧;
 * 返回 -1 表示这一包没写进去. pkt 只读, 所有权不变 */
int recorder_write_packet(recorder_t *r, AVPacket *pkt, int is_key, double ts, int ts_valid);

/* 输入会话结束 (断流, 接下来要重连): 封口当前录像段、释放这一段的资源, 回到等关键帧的状态;
 * 录像器对象保留, 重连后的第一个关键帧开新段. 没有打开的段时什么都不做, 重复调用安全 */
void        recorder_input_session_end(recorder_t *r);

/* 录像运行状态快照, 供 Web 的 /api/status 聚合 */
typedef struct {
    int  recording;          /* 当前是否在录: 1 表示段已打开且文件头已写入 */
    char cur_segment[128];   /* 当前段文件名, 不含目录 */
    int  seg_index;          /* 段序号: 录像器建好以来成功打开过的段数, 从 1 起 */
    int  seg_elapsed_s;      /* 当前段已录秒数 (按墙钟算) */
    int  bitrate_kbps;       /* 当前段平均码率 (kbit/s), 估算值 */
} recorder_status_t;
/* 把状态快照填进 *st (进来先清零); 返回 0, r 或 st 为 NULL 时返回 -1. 任何线程都能调 */
int  recorder_get_status(const recorder_t *r, recorder_status_t *st);

/* 热更新单段时长 (秒), 从下一段开始生效; seconds 小于等于 0 时忽略 */
void recorder_set_segment_seconds(recorder_t *r, int seconds);

#endif
