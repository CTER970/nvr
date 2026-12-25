/*
 * alarm.h —— 报警对外接口: 订阅事件, 命中规则时点亮 LED 和蜂鸣器一段时间
 * 使用方: main.c (alarm_init、alarm_stop); conf.c 的 conf_apply_hot (alarm_reload)
 * 实现: alarm.c
 * 约定: 事件类型在 alarm_trigger_types 里且置信度不低于 alarm_min_confidence 才触发;
 *       GPIO 编号配成负数表示这一路不启用
 */

#ifndef EDGEFUSION_ALARM_H
#define EDGEFUSION_ALARM_H

#include "conf.h"

/* 保存报警配置, 启动报警线程并登记 event_bus 回调; 成功返回 0, 线程创建失败返回 -1 */
int  alarm_init(const gateway_conf_t *cfg);
/* 停止报警线程并等它退出, 最后把 GPIO 置低; 没在运行时直接返回 */
void alarm_stop(void);

/* 热更新报警配置 (引脚、触发类型、阈值、持续秒数), 立即生效 */
void alarm_reload(const gateway_conf_t *cfg);

#endif
