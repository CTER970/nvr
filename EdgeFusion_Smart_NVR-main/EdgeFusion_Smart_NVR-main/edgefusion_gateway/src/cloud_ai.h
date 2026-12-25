/*
 * cloud_ai.h —— 云端 AI 对外接口: 取最新一张 JPEG 送云端大模型识别, 把识别结果发布成事件
 * 使用方: main.c (cloud_ai_start、cloud_ai_stop); web.c 的 serve_status (cloud_ai_get_status);
 *         conf.c 的 conf_apply_hot (cloud_ai_reload)
 * 实现: cloud_ai.c
 * 约定: 启用条件是 ai_enable 为 1 且 anthropic_auth_token 非空, 否则不上云 (纯本地模式);
 *       cloud_ai_reload 发现启用状态翻转时, 会停掉或重新启动线程
 */

#ifndef EDGEFUSION_CLOUD_AI_H
#define EDGEFUSION_CLOUD_AI_H

#include "conf.h"

/* 保存一份 cfg 并启动云 AI 线程; 成功返回 0, 失败返回 -1, 不阻塞等第一次识别结果.
 * 已经在运行时重复调用直接返回 0 */
int  cloud_ai_start(const gateway_conf_t *cfg);
/* 停止云 AI 线程; 会阻塞到线程返回, 线程正在调云端时要等这次调用结束或超时 */
void cloud_ai_stop(void);

/* 云 AI 运行状态快照 */
typedef struct {
    int  enabled;   /* 配置允许上云, 且线程没有被停掉 */
    int  running;   /* 线程没有被停掉; 线程因未启用而自行退出后这里仍是 1 */
} cloud_ai_status_t;
/* 把状态快照填进 *st; 返回 0, st 为 NULL 时返回 -1. 任何线程都能调 */
int  cloud_ai_get_status(cloud_ai_status_t *st);

/* 热更新云 AI 配置: ai_enable、ai_fps、ai_http_timeout_s、ai_prompt、anthropic_model、
 * anthropic_base_url. token 不热更新, 沿用 cloud_ai_start 时保存的值.
 * ai_enable 翻转时会停掉或重新启动线程 */
void cloud_ai_reload(const gateway_conf_t *cfg);

#endif
