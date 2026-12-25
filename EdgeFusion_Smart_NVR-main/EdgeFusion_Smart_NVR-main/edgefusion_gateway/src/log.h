/*
 * log.h —— 日志模块对外接口: 分级日志, 各模块用 LOG_DBG、LOG_INF、LOG_WRN、LOG_ERR 四个宏写日志
 * 使用方: 除 log.c 以外的 10 个 .c 文件 (经这四个宏调 log_write);
 *         conf.c 的 conf_apply_log (log_set_level、log_set_file) 和 conf_apply_hot (log_set_level)
 * 实现: log.c
 * 约定: 线程安全, 任何线程都能调; 每条日志带时间、级别和源码位置, 写完立即 flush
 */

#ifndef EDGEFUSION_LOG_H
#define EDGEFUSION_LOG_H

#include <stdio.h>

/* 日志级别, 数值越大越严重; 低于 log_set_level 设定的级别不输出 */
typedef enum {
    LOG_DEBUG = 0,
    LOG_INFO,
    LOG_WARN,
    LOG_ERROR,
} log_level_t;

/* 设置要输出的最低日志级别 (含); 由 conf.c 的 conf_apply_log 和 conf_apply_hot 调用 */
void log_set_level(log_level_t lvl);
/* 把日志切到 path 指定的文件 (追加写); path 为空或打开失败时输出到 stdout.
 * 由 conf.c 的 conf_apply_log 调用 */
void log_set_file(const char *path);

/* 写一条日志. 业务代码不直接调它, 而是用下面四个宏; 整条日志在锁内一次写完 */
void log_write(log_level_t lvl, const char *file, int line, const char *fmt, ...);

/* 四个级别的日志宏: 自动带上源码文件名和行号 */
#define LOG_DBG(fmt, ...) log_write(LOG_DEBUG, __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#define LOG_INF(fmt, ...) log_write(LOG_INFO,  __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#define LOG_WRN(fmt, ...) log_write(LOG_WARN,  __FILE__, __LINE__, fmt, ##__VA_ARGS__)
#define LOG_ERR(fmt, ...) log_write(LOG_ERROR, __FILE__, __LINE__, fmt, ##__VA_ARGS__)

#endif
