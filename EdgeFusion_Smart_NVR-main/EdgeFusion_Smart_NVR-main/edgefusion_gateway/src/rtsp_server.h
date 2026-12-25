/*
 * rtsp_server.h —— RTSP 转发服务: 把拉流拿到的 H.264 包原样打成 RTP, 供播放器或 NVR 拉流预览
 * 使用方: stream_receiver.c (rtsp_server_init、rtsp_server_on_packet、rtsp_server_deinit);
 *         web.c 的 serve_status (rtsp_server_client_count)
 * 实现: rtsp_server.c
 * 约定: rtsp_server_on_packet 在拉流线程上调用, 发送是同步的, 耗时算在拉流线程上;
 *       支持 TCP interleaved 和 UDP 两种传输
 */

#ifndef EDGEFUSION_RTSP_SERVER_H
#define EDGEFUSION_RTSP_SERVER_H

#include "libavcodec/avcodec.h"
#include "libavutil/rational.h"

/* 初始化: 从 codecpar 的 extradata 里提取 SPS、PPS 拼出 SDP, 监听 port 并启动监听线程.
 * 成功返回 0, 失败返回 -1; codecpar 只在这里读 */
int  rtsp_server_init(int port, const AVCodecParameters *codecpar);
/* 停止监听线程并关闭全部客户端会话; 会阻塞到监听线程返回 */
void rtsp_server_deinit(void);

/* 拉流线程每收到一个视频包调一次: 切 NALU, 打成 RTP 包, 发给所有处于 PLAY 状态的客户端.
 * pkt 只读, 所有权不变. 发给某个客户端出错只累计它自己的失败次数, 不影响调用方;
 * 但发送是同步的, 客户端收得慢会直接拖慢调用它的拉流线程 */
void rtsp_server_on_packet(const AVPacket *pkt, const AVRational *time_base);

/* 当前处于 PLAY 状态的客户端数; 任何线程都能调 */
int  rtsp_server_client_count(void);

#endif
