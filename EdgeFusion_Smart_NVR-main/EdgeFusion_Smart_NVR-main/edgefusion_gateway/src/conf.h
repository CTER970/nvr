/*
 * conf.h —— 配置对外接口: 整份配置的结构体 gateway_conf_t, 以及配置文件的加载、保存和热更新
 * 使用方: main.c (conf_load、conf_apply_log、conf_dump);
 *         stream_receiver.c、cloud_ai.c、alarm.c、web.c (读 gateway_conf_t 的字段);
 *         web.c 的 serve_config_post (conf_save、conf_apply_hot)
 * 实现: conf.c
 * 约定: 各组字段里标 "热" 的由 conf_apply_hot 下发, 改了立即生效;
 *       其余字段只在启动时读一次, 改了要重启.
 *       标 "未使用" 的字段只有加载、保存和网页表单在读写, 没有任何模块拿它做事
 */

#ifndef EDGEFUSION_CONF_H
#define EDGEFUSION_CONF_H

#include <stddef.h>

/* 整份配置, 字段名和配置文件里的键名一致. 启动时由 conf_load 从配置文件填好.
 * main.c 的静态副本是主本, 地址借给拉流线程只读; cloud_ai.c 和 web.c 各留一份自己的副本 */
typedef struct {
    /* 拉流 (rtsp_): stream_receiver.c 在连接和重连时读, 改了要重启才生效.
     * rtsp_sub_url 和 rtsp_timeout_us 未使用: 没有任何模块读它们 */
    char  rtsp_url[256];
    char  rtsp_sub_url[256];      /* 未使用 */
    long  rtsp_timeout_us;        /* 未使用 */
    char  rtsp_transport[8];      /* 取值 "tcp" / "udp" */
    int   rtsp_reconnect_s;

    /* 本地 RTSP 转发 (rtsp_server 开头的两项): stream_receiver.c 在首次连上源流后读,
     * 改了要重启才生效 */
    int   rtsp_server_enable;
    int   rtsp_server_port;

    /* 录像: storage_dir、segment_prefix、storage_min_free_mb 在建录像器时读一次,
     * 改了要重启才生效; segment_seconds 标 "热" */
    char  storage_dir[256];
    int   segment_seconds;          /* 热 */
    long  storage_min_free_mb;
    char  segment_prefix[32];

    /* 事件库: main.c 在启动时读一次, 建事件库用 */
    char  sqlite_db_path[256];

    /* 云端 AI: ai_、anthropic_ 开头的字段由 cloud_ai.c 用, 标 "热" 的 conf_apply_hot 会下发;
     * ai_frame_width 和 ai_jpeg_quality 例外, 是 stream_receiver.c 建抽帧旁路时读的, 不热 */
    int   ai_enable;                /* 热; 非 0 且 anthropic_auth_token 非空才上云 */
    int   ai_fps;                   /* 热; 对已经在跑的云 AI 线程不起作用, 要等它下次启动 */
    int   ai_frame_width;
    int   ai_jpeg_quality;
    int   ai_http_timeout_s;        /* 热 */
    int   ai_max_queue;             /* 未使用 */
    char  anthropic_base_url[256];  /* 热 */
    char  anthropic_auth_token[256]; /* 不热更新: 只在 cloud_ai_start 时读一次 */
    char  anthropic_model[64];      /* 热 */
    char  ai_prompt[1024];          /* 热 */

    /* 报警: alarm_ 开头的五个字段由 alarm.c 用, 全部标 "热" */
    int   alarm_gpio_led;           /* 热; GPIO 编号, 负数表示不启用 */
    int   alarm_gpio_buzzer;        /* 热; GPIO 编号, 负数表示不启用 */
    char  alarm_trigger_types[128]; /* 热; 逗号分隔的事件类型, 空串表示都不报警 */
    float alarm_min_confidence;     /* 热 */
    int   alarm_active_s;           /* 热; 每次报警持续的秒数 */

    /* 网页服务 (web_ 开头的四项): web.c 用; web_mjpeg_fps 标 "热" (下发给抽帧旁路),
     * 其余改了要重启才生效 */
    char  web_bind[64];
    int   web_port;
    int   web_mjpeg_fps;            /* 热 */
    char  web_root[256];        /* 静态前端文件目录 */

    /* MQTT (mqtt_ 开头的七项): 预留, 全部未使用: 只能加载、保存和在网页表单里改,
     * 没有任何模块读它们 */
    int   mqtt_enable;
    char  mqtt_host[128];
    int   mqtt_port;
    char  mqtt_client_id[64];
    char  mqtt_topic[128];
    char  mqtt_user[64];
    char  mqtt_pass[64];

    /* 日志: log_level 标 "热" (conf_apply_hot 立即改日志级别); log_file 只在启动时读一次 */
    char  log_level[16];            /* 热 */
    char  log_file[256];
} gateway_conf_t;

/* 把 path 指向的配置文件读进 cfg: 先填默认值, 再逐行用文件里的值覆盖
 * (每行 key=value, # 后面是注释, 不认识的 key 忽略).
 * 成功返回 0; 文件打不开返回 -1, 这时 cfg 里只有默认值. 由 main.c 的 main 在启动时调用 */
int conf_load(gateway_conf_t *cfg, const char *path);

/* 按 cfg 里的 log_level 和 log_file 设置日志; 由 main.c 的 main 在启动时调用 */
void conf_apply_log(const gateway_conf_t *cfg);

/* 把配置摘要打进日志, token 只打有没有设置; 由 main.c 的 main 在启动时调用 */
void conf_dump(const gateway_conf_t *cfg);

/* 当前没有被调用: 返回最近一次 conf_load 成功打开的配置文件路径 */
const char *conf_get_path(void);

/* 把 cfg 写回 conf_load 用过的那个配置文件: 只替换认识的 key 的值, 注释和其他行原样保留;
 * 先写临时文件, 再用 rename 覆盖. 成功返回 0, 失败返回 -1.
 * 由 web.c 的 serve_config_post 在 web 的连接线程上调用 */
int conf_save(const gateway_conf_t *cfg);

/* 把标 "热" 的配置下发给各模块, 立即生效: log_level、alarm_ 开头的五个字段、
 * cloud_ai.c 的六个字段 (见 cloud_ai.h 的 cloud_ai_reload)、web_mjpeg_fps、segment_seconds;
 * 其余字段要重启才生效.
 * 由 web.c 的 serve_config_post 在 web 的连接线程上调用, 每次保存配置调一次 */
void conf_apply_hot(const gateway_conf_t *cfg);

#endif
