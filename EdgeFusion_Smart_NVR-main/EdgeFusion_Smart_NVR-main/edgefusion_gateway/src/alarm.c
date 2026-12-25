/*
 * alarm.c —— 输出端: 订阅事件, 命中报警规则时点亮 LED 和蜂鸣器 (GPIO) 一段时间
 * 上游: main.c 的 main (alarm_init、alarm_stop); conf.c 的 conf_apply_hot (alarm_reload);
 *       event_bus.c 的 event_bus_publish (回调 on_event, 在云 AI 线程上)
 * 下游: sysfs 的 GPIO 接口 (/sys/class/gpio 下的 export、direction、value 三个文件)
 * 数据: 事件 ev 只在回调期间有效, 只读; 报警请求只是 g_pending 里的一个秒数,
 *       不排队, 新的覆盖旧的
 * 生命周期: 报警线程由 alarm_init 创建、alarm_stop 等它结束;
 *           停止后订阅不取消 (event_bus 没有取消接口)
 * 说明: 五个配置字段只有 alarm_reload 会在运行中改写 (持 g_mtx);
 *       on_event 读 g_trigger_types、g_min_conf 和 alarm_thread 读 g_led、g_buzzer 时都不持锁,
 *       所以热更新期间读到的值不保证完整
 */

#include "alarm.h"
#include "log.h"
#include "event_bus.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* 报警配置的副本: alarm_init 在启动时写, alarm_reload 在运行中改写 */
static int  g_led = -1;            /* LED 的 GPIO 编号, 小于 0 表示不启用 */
static int  g_buzzer = -1;         /* 蜂鸣器的 GPIO 编号, 小于 0 表示不启用 */
static int  g_active_s = 0;        /* 每次报警持续的秒数; 不大于 0 时取 3 秒 */
static char g_trigger_types[128];  /* 会触发报警的事件类型, 逗号分隔; 空串表示都不报警 */
static float g_min_conf = 0.6f;    /* 触发报警的最低置信度 */

/* 线程状态. g_running 由 alarm_init 和 alarm_stop 改, 报警线程读;
 * g_pending 和 g_cond 由 g_mtx 保护 */
static volatile bool g_running = false;
static pthread_t     g_tid;
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_cond = PTHREAD_COND_INITIALIZER;
/* 报警请求: 大于 0 表示有一次报警等待执行, 值是持续的秒数; 新的覆盖旧的, 不排队 */
static int g_pending = 0;

/* 往 sysfs 文件写一行: 打不开就直接返回, 不记日志; write 的返回值不检查 */
static void sysfs_write(const char *path, const char *val)
{
    int fd = open(path, O_WRONLY);
    if (fd < 0) return;
    write(fd, val, strlen(val));
    close(fd);
}

/* 把编号为 pin 的 GPIO 写成 0 或 1; pin 小于 0 时什么都不做 (表示这一路没启用).
 * 任何一步失败都不报错 (sysfs_write 打不开文件就返回); 只有 alarm_thread 和 alarm_stop 调用 */
static void gpio_set(int pin, int val)
{
    if (pin < 0) return;
    char p[64];
    snprintf(p, sizeof(p), "/sys/class/gpio/gpio%d/value", pin);
    /* 节点不存在: 先导出这个引脚, 等 100 毫秒, 再把方向设成输出 */
    if (access(p, F_OK) != 0) {
        char ep[64];
        snprintf(ep, sizeof(ep), "%d", pin);
        sysfs_write("/sys/class/gpio/export", ep);
        usleep(100 * 1000);
        char dp[64];
        snprintf(dp, sizeof(dp), "/sys/class/gpio/gpio%d/direction", pin);
        sysfs_write(dp, "out");
    }
    sysfs_write(p, val ? "1" : "0");
}

/* 判断事件类型在不在 g_trigger_types 里: 按逗号切开, 只去掉每项前导的空格, 区分大小写;
 * g_trigger_types 是空串时恒为 false. 只有 on_event 调用 */
static bool type_matches(const char *event_type)
{
    if (g_trigger_types[0] == 0) return false;
    char buf[128];
    strncpy(buf, g_trigger_types, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = 0;
    for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        /* 只去掉前导的空格, 末尾的空格不去 */
        while (*tok == ' ') tok++;
        if (strcmp(tok, event_type) == 0) return true;
    }
    return false;
}

/*
 * 职责: event_bus 的订阅回调: 事件的类型命中 g_trigger_types 且置信度不低于 g_min_conf 时,
 *       记下一次报警请求
 * 调用: event_bus.c 的 event_bus_publish, 在发布者的线程上 (当前是云 AI 线程); 由 alarm_init 登记
 * 数据: ev 只在回调期间有效, 只读. 请求的秒数取 g_active_s, 它不大于 0 时取 3 秒;
 *       已有请求还没被执行时直接被覆盖, 不累加
 */
static void on_event(const event_t *ev, void *user)
{
    (void)user;
    if (type_matches(ev->event_type) && ev->confidence >= g_min_conf) {
        pthread_mutex_lock(&g_mtx);
        g_pending = g_active_s > 0 ? g_active_s : 3;
        pthread_cond_signal(&g_cond);
        pthread_mutex_unlock(&g_mtx);
        LOG_INF("alarm 触发: type=%s conf=%.2f", ev->event_type, ev->confidence);
    }
}

/*
 * 职责: 报警线程主循环: 等报警请求, 取到后点亮 LED 和蜂鸣器, 持续指定的秒数后熄灭
 * 调用: alarm_init 用 pthread_create 启动, 全程只有这一个线程
 * 数据: g_led、g_buzzer 在点亮和熄灭时直接读, 不持 g_mtx
 * 退出: g_running 被 alarm_stop 置 false; 正在逐秒等待时最多再等 1 秒就结束本次报警并熄灭
 */
static void *alarm_thread(void *arg)
{
    (void)arg;
    while (g_running) {
        int wait_s = 0;
        /* 1. 等请求: 没有请求就一直睡在条件变量上, g_running 变 false 时被唤醒退出 */
        pthread_mutex_lock(&g_mtx);
        while (g_running && g_pending == 0) {
            pthread_cond_wait(&g_cond, &g_mtx);
        }
        /* 2. 取走请求 (清空 g_pending); 报警期间不持锁 */
        wait_s = g_pending;
        g_pending = 0;
        pthread_mutex_unlock(&g_mtx);
        if (!g_running || wait_s <= 0) continue;

        /* 3. 点亮 LED 和蜂鸣器, 逐秒等 wait_s 秒 (g_running 变 false 就提前结束), 再熄灭 */
        gpio_set(g_led, 1);
        gpio_set(g_buzzer, 1);
        for (int i = 0; i < wait_s && g_running; i++) sleep(1);
        /* 已知缺陷: 这里重新读 g_led 和 g_buzzer, 等待期间 alarm_reload 改了引脚的话,
         * 之前点亮的是旧引脚, 它不会被熄灭 */
        gpio_set(g_led, 0);
        gpio_set(g_buzzer, 0);
    }
    return NULL;
}

/*
 * 职责: 保存报警配置, 启动报警线程, 向 event_bus 登记回调
 * 调用: main.c 的 main, 启动时调用一次
 * 数据: cfg 的五个报警字段抄进全局变量 (这时还没有别的线程, 不需要锁);
 *       成功返回 0, 线程创建失败返回 -1, 这时不登记回调
 */
int alarm_init(const gateway_conf_t *cfg)
{
    g_led = cfg->alarm_gpio_led;
    g_buzzer = cfg->alarm_gpio_buzzer;
    g_active_s = cfg->alarm_active_s;
    strncpy(g_trigger_types, cfg->alarm_trigger_types, sizeof(g_trigger_types) - 1);
    g_min_conf = cfg->alarm_min_confidence;

    /* 没配 GPIO 也照常起线程、登记回调: gpio_set 对负引脚什么都不做 */
    g_running = true;
    if (pthread_create(&g_tid, NULL, alarm_thread, NULL) != 0) {
        g_running = false;
        LOG_ERR("创建 alarm 线程失败");
        return -1;
    }
    event_bus_subscribe(on_event, NULL);
    if (g_led < 0 && g_buzzer < 0) {
        LOG_INF("alarm 就绪(无 GPIO 配置, 仅订阅, 不实际驱动)");
    } else {
        LOG_INF("alarm 就绪: led=%d buzzer=%d active=%ds 阈值=%.2f 触发类型=%s",
                g_led, g_buzzer, g_active_s, g_min_conf, g_trigger_types);
    }
    return 0;
}

/*
 * 职责: 唤醒报警线程并等它退出, 最后把 GPIO 置低
 * 调用: main.c 的 main, 在退出路径上; 没在运行时直接返回
 * 数据: 订阅不取消: event_bus 没有取消订阅的接口, 停止后 on_event 仍会被调用,
 *       它改的 g_pending 没有线程再来取
 * 退出: 线程正在报警时, 它会先熄灭 GPIO 再返回, 所以这里最多等约 1 秒
 */
void alarm_stop(void)
{
    if (!g_running) return;
    g_running = false;
    pthread_mutex_lock(&g_mtx);
    pthread_cond_signal(&g_cond);
    pthread_mutex_unlock(&g_mtx);
    pthread_join(g_tid, NULL);
    /* 退出前把两路 GPIO 都置低 */
    gpio_set(g_led, 0);
    gpio_set(g_buzzer, 0);
    LOG_INF("alarm 已停止");
}

/*
 * 职责: 把新的报警配置抄进全局变量
 * 调用: conf.c 的 conf_apply_hot, 运行在 web 的连接线程上, 每次保存配置调一次
 * 数据: 五个字段全部更新, 持 g_mtx 写.
 *       已知缺陷: on_event 读 g_trigger_types、g_min_conf,
 *       alarm_thread 读 g_led、g_buzzer 时都不持 g_mtx, 读到的值不保证是完整的一份数据
 */
void alarm_reload(const gateway_conf_t *cfg)
{
    pthread_mutex_lock(&g_mtx);
    g_led = cfg->alarm_gpio_led;
    g_buzzer = cfg->alarm_gpio_buzzer;
    g_active_s = cfg->alarm_active_s;
    strncpy(g_trigger_types, cfg->alarm_trigger_types, sizeof(g_trigger_types) - 1);
    g_trigger_types[sizeof(g_trigger_types) - 1] = 0;
    g_min_conf = cfg->alarm_min_confidence;
    pthread_mutex_unlock(&g_mtx);
    LOG_INF("alarm 参数已热重载: led=%d buzzer=%d 阈值=%.2f", g_led, g_buzzer, g_min_conf);
}
