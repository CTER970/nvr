/*
 * event_bus.h —— 事件中枢对外接口: 把事件写进 SQLite 并存下快照, 再在发布者的线程里同步通知订阅者
 * 使用方: main.c (event_bus_init、event_bus_deinit);
 *         cloud_ai.c 的 process_one_frame (event_bus_publish);
 *         alarm.c 的 alarm_init (event_bus_subscribe);
 *         web.c (event_bus_count、event_bus_query_filtered、event_bus_get)
 * 实现: event_bus.c
 * 约定: 所有接口内部共用一把锁; 订阅回调在发布者的线程里同步执行
 */

#ifndef EDGEFUSION_EVENT_BUS_H
#define EDGEFUSION_EVENT_BUS_H

#include <stdint.h>

/* 一条事件. 发布时由调用者填 event_type、confidence、description、suggested_action,
 * event_bus_publish 回填 id、created_at 和 jpeg_path */
typedef struct {
    long   id;                  /* 事件在数据库里的自增 id, 发布成功后被回填 */
    int64_t created_at;         /* 创建时间 (Unix 秒), 发布时填当前的墙钟 */
    char   event_type[32];      /* 事件类型; cloud_ai.c 在模型没给类型时填 none */
    float  confidence;          /* 置信度, 取值 0-1 */
    char   description[256];   /* 事件的文字描述 */
    char   suggested_action[32];/* 建议动作, 来自模型输出, 只展示, 不参与报警判断 */
    char   jpeg_path[256];      /* 触发帧快照的本地路径; 空串表示没有快照 */
} event_t;

/* 事件订阅回调. 在发布者的线程里由 event_bus_publish 同步调用, 调用时 event_bus 已经放开了内部的锁;
 * 回调返回前 event_bus_publish 不会返回, 所以要尽快返回 */
typedef void (*event_cb_t)(const event_t *ev, void *user);

/* 初始化: 打开 (不存在就创建) db_path 指定的数据库并建表, 记下快照目录.
 * min_free_mb 大于 0 时, 快照目录剩余空间低于它就删最旧的快照; 小于等于 0 不清理.
 * 成功返回 0, 失败返回 -1 */
int  event_bus_init(const char *db_path, const char *snapshot_dir, long min_free_mb);
/* 关闭数据库并清空订阅者名单; 之后发布直接失败 */
void event_bus_deinit(void);

/* 登记一个订阅者, 名单最多 MAX_SUBS 个, 满了以后再登记的会被忽略; 发布时按登记顺序逐个回调 */
void event_bus_subscribe(event_cb_t cb, void *user);

/* 发布一条事件: 写数据库, 带 jpeg 时把它存成快照并回填 ev->jpeg_path, 最后逐个通知订阅者.
 * jpeg 为 NULL 或 jpeg_size 为 0 表示不带快照. 返回事件的 id, 失败返回 -1 (这时不会通知订阅者).
 * jpeg 只读, 所有权不变; ev 会被回填 */
long event_bus_publish(event_t *ev, const uint8_t *jpeg, int jpeg_size);

/* 查询最近 max_count 条事件, 填进 out (调用者分配), 返回实际写入的条数.
 * 当前没有被调用, 查询都走 event_bus_query_filtered */
int  event_bus_query(event_t *out, int max_count);

/* 事件总数; type_filter 为 NULL 或空串时统计全部, 否则只数 event_type 等于它的 */
long event_bus_count(const char *type_filter);

/* 分页查询: type_filter 为 NULL 或空串时不按类型过滤; 跳过最近的前 offset 条, 最多取 max_count 条.
 * 结果新的在前, 填进 out (调用者分配), 返回实际写入的条数 */
int  event_bus_query_filtered(event_t *out, int max_count, const char *type_filter, int offset);

/* 按 id 取一条事件, 填进 out; 找到返回 0, 没有这个 id 返回 -1 */
int  event_bus_get(long id, event_t *out);

#endif
