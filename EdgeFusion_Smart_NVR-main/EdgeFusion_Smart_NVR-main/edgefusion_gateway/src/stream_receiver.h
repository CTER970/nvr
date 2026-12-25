/*
 * stream_receiver.h —— 拉流模块对外接口: 启停拉流线程、读取运行状态快照、热更新录像分段时长
 * 使用方: main.c (stream_receiver_start、stream_receiver_stop),
 *         web.c 的 serve_status (stream_receiver_get_status),
 *         conf.c 的 conf_apply_hot (stream_receiver_set_segment_seconds)
 * 实现: stream_receiver.c
 * 约定: stream_receiver_start 返回 0 只表示线程已创建, 不表示已连上源流,
 *       连接结果靠 stream_receiver_get_status 轮询
 */

#ifndef EDGEFUSION_STREAM_RECEIVER_H
#define EDGEFUSION_STREAM_RECEIVER_H

#include "conf.h"
#include "recorder.h"

/* 启动拉流线程, 线程内创建 recorder 并按 cfg 分段录像; 成功返回 0, 失败返回 -1, 不阻塞等连接结果.
 * cfg 必须在线程存活期间一直有效 (线程只读, 不拷贝). 线程一直运行到 stream_receiver_stop 被调用,
 * 唯一的例外是 recorder 创建失败, 那时线程会自己退出 */
int  stream_receiver_start(const gateway_conf_t *cfg);

/* 停止拉流线程, 并释放它创建的 recorder、frame_grabber、rtsp_server; 会阻塞到线程返回 */
void stream_receiver_stop(void);

/* 拉流运行状态快照, 供 Web 的 /api/status 聚合 */
typedef struct {
    int  connected;          /* 源流是否连上: 1 表示输入已打开, 0 表示没连上或正在重连 */
    int  width;              /* 源分辨率宽 (像素) */
    int  height;             /* 源分辨率高 (像素) */
    int  fps;                /* 源帧率 (fps), 四舍五入后的整数 */
    int  recording;          /* 是否在录: 1 表示当前段已打开并写过数据 */
    char cur_segment[128];   /* 当前段文件名, 不含目录 */
    int  bitrate_kbps;       /* 当前段平均码率 (kbit/s), 估算值 */
} stream_status_t;

/* 把状态快照填进 *st (进来先清零); 返回 0, st 为 NULL 时返回 -1.
 * 任何线程都能调, 内部读共享变量不加锁 */
int  stream_receiver_get_status(stream_status_t *st);

/* 热更新录像分段时长, 转给当前的 recorder, 从下一段生效; recorder 还没创建时这次更新不会保留 */
void stream_receiver_set_segment_seconds(int seconds);

#endif
