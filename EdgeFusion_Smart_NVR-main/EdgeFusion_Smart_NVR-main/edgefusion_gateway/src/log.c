/*
 * log.c —— 日志实现: 分级、带时间与源码位置, 输出到 stdout 或 conf.c 指定的文件
 * 上游: 各模块经 log.h 的 LOG_DBG、LOG_INF、LOG_WRN、LOG_ERR 宏调 log_write;
 *       conf.c 的 conf_apply_log (log_set_level、log_set_file) 和 conf_apply_hot (log_set_level)
 * 下游: stdout 或 log_file 指定的文件
 * 数据: g_level 和 g_fp 不加锁: 启动时由主线程经 conf_apply_log 设置,
 *       之后 g_level 只会被 conf_apply_hot 在 web 的连接线程上改
 * 生命周期: 没有线程; 日志文件由 log_set_file 打开, 再调一次会先关掉上一个文件;
 *           进程退出时没有专门的关闭接口, 文件随进程关闭
 * 说明: g_lock 只保证一条日志的整行输出不被其他线程拆开
 */

#include "log.h"

#include <pthread.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>

static log_level_t g_level = LOG_INFO;    /* 最低输出级别; 读和写都不加锁 */
static FILE       *g_fp    = NULL;        /* 日志文件; NULL 表示输出到 stdout */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER; /* 让整行输出不被其他线程拆开 */

/* 把级别枚举转成 5 个字符宽的固定文本; 只有 log_write 调用 */
static const char *level_str(log_level_t l)
{
    switch (l) {
    case LOG_DEBUG: return "DEBUG";
    case LOG_INFO:  return "INFO ";
    case LOG_WARN:  return "WARN ";
    case LOG_ERROR: return "ERROR";
    }
    return "?    ";
}

/* 设置最低输出级别 (含); 由 conf.c 的 conf_apply_log 和 conf_apply_hot 调用 */
void log_set_level(log_level_t lvl) { g_level = lvl; }

/* 把日志切到 path 指定的文件 (追加写), 先关掉上一个文件;
 * path 为空时不打开文件, 日志回到 stdout */
void log_set_file(const char *path)
{
    if (g_fp && g_fp != stdout && g_fp != stderr) fclose(g_fp);
    if (!path || !path[0]) { g_fp = NULL; return; }
    /* vfat 文件系统不支持设置权限和属主, 所以只用追加模式打开 */
    g_fp = fopen(path, "a");
    /* 打开失败时 g_fp 是 NULL, log_write 会回到 stdout */
}

/*
 * 职责: 输出一条日志: 时间、级别、源码位置, 再接按 fmt 格式化的正文; 整行在锁内一次写完并 flush
 * 调用: 只经 log.h 的 LOG_DBG、LOG_INF、LOG_WRN、LOG_ERR 宏, 所有线程都会调到
 * 数据: file 和 line 由宏填成 __FILE__ 和 __LINE__, 输出时只取文件名部分;
 *       低于 g_level 的日志直接丢弃
 */
void log_write(log_level_t lvl, const char *file, int line, const char *fmt, ...)
{
    if (lvl < g_level) return;

    char timebuf[32];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(timebuf, sizeof(timebuf), "%Y-%m-%d %H:%M:%S", &tm);

    /* 只打印文件名, 不带目录 */
    const char *p = strrchr(file, '/');
    if (!p) p = file; else p++;

    FILE *out = g_fp ? g_fp : stdout;

    pthread_mutex_lock(&g_lock);
    fprintf(out, "[%s] [%s] [%s:%d] ", timebuf, level_str(lvl), p, line);

    va_list ap;
    va_start(ap, fmt);
    vfprintf(out, fmt, ap);
    va_end(ap);

    fputc('\n', out);
    fflush(out);
    pthread_mutex_unlock(&g_lock);
}
