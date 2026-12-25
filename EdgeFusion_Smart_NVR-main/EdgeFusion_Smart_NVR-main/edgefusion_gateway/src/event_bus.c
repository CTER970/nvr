/*
 * event_bus.c —— 事件中枢: 把事件写进 SQLite、存下触发帧快照, 再在发布者的线程里同步通知订阅者
 * 上游: main.c 的 main (event_bus_init、event_bus_deinit);
 *       cloud_ai.c 的 process_one_frame (event_bus_publish);
 *       alarm.c 的 alarm_init (event_bus_subscribe);
 *       web.c 的 serve_status、serve_events、serve_event_detail、serve_snapshot
 * 下游: SQLite 数据库文件 (sqlite_db_path)、快照目录下的 evt_<id>.jpg、订阅者的回调
 *       (当前只有 alarm.c 的 on_event)
 * 数据: event_t 归调用者所有, event_bus_publish 只回填 id、created_at、jpeg_path;
 *       jpeg 只读, 写进快照文件后不再引用; 回调拿到的 ev 指针只在回调期间有效
 * 生命周期: 没有自己的线程; 数据库连接由 event_bus_init 打开、event_bus_deinit 关闭,
 *           订阅名单也在这两个调用之间有效 (event_bus_deinit 清空)
 * 说明: 所有接口共用 g_lock. event_bus_publish 持锁期间做完了数据库写入、快照落盘和快照清理,
 *       放锁之后才回调订阅者, 所以发布期间的查询会被挡住
 */

#include "event_bus.h"
#include "log.h"

#include <dirent.h>
#include <pthread.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

/* 全局状态, 都由 g_lock 保护 (g_db 的全部使用、订阅者名单、快照目录和剩余空间下限) */
static sqlite3      *g_db = NULL;            /* 事件数据库连接: 初始化时打开, 停止时关闭 */
static char          g_snap_dir[256] = {0};  /* 快照目录; 空串表示不存快照 */
static long          g_min_free_mb = 0;      /* 剩余空间下限 (MB), 不大于 0 不清理 */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER; /* 见上面的说明 */

#define MAX_SUBS 8    /* 订阅者名单的上限, 超出的登记被忽略 */
static event_cb_t g_subs_cb[MAX_SUBS];   /* 订阅者的回调函数 */
static void      *g_subs_user[MAX_SUBS]; /* 登记时传进来的 user, 回调时原样传回 */
static int        g_sub_count = 0;       /* 已登记的订阅者个数 */

/* 登记一个订阅者, 名单满了就忽略. 当前只有 alarm.c 的 alarm_init 调用一次 */
void event_bus_subscribe(event_cb_t cb, void *user)
{
    pthread_mutex_lock(&g_lock);
    if (g_sub_count < MAX_SUBS) {
        g_subs_cb[g_sub_count] = cb;
        g_subs_user[g_sub_count] = user;
        g_sub_count++;
    }
    pthread_mutex_unlock(&g_lock);
}

/*
 * 职责: 快照目录的剩余空间低于 g_min_free_mb 时, 按文件名字典序从前往后删 .jpg 文件, 删到够为止
 * 调用: 只有 event_bus_publish, 在存完一张快照之后 (持 g_lock)
 * 数据: g_min_free_mb 小于等于 0、没设快照目录、statvfs 或 scandir 失败时直接返回, 不删任何东西.
 *       文件名是 evt_ 加事件 id, 字典序不等于 id 的大小顺序 (两位数的 id 会排在一位数的前面)
 */
static void cleanup_snapshots(void)
{
    if (g_min_free_mb <= 0 || g_snap_dir[0] == 0) return;
    struct statvfs vfs;
    if (statvfs(g_snap_dir, &vfs) != 0) return;
    /* 剩余空间 (MB) = 可用块数乘块大小再除以 1MB; 乘积的类型是 unsigned long */
    unsigned long free_mb = (vfs.f_bavail * (unsigned long)vfs.f_frsize) / (1024 * 1024);
    if ((long)free_mb >= g_min_free_mb) return;

    LOG_WRN("快照盘剩余 %luMB < %ldMB，清理最旧快照", free_mb, g_min_free_mb);
    struct dirent **namelist = NULL;
    int n = scandir(g_snap_dir, &namelist, NULL, alphasort);
    if (n < 0) return;
    for (int i = 0; i < n; i++) {
        const char *name = namelist[i]->d_name;
        if (name[0] == '.') { continue; }
        size_t l = strlen(name);
        if (l < 5 || strcmp(name + l - 4, ".jpg")) { continue; }
        if (statvfs(g_snap_dir, &vfs) != 0) break;
        if ((long)((vfs.f_bavail * (unsigned long)vfs.f_frsize) / (1024 * 1024)) >= g_min_free_mb) break;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", g_snap_dir, name);
        if (unlink(path) == 0) LOG_INF("删除旧快照: %s", name);
    }
    for (int i = 0; i < n; i++) free(namelist[i]);
    free(namelist);
}

/*
 * 职责: 打开事件数据库 (不存在就新建) 并建表、建索引, 记下快照目录和剩余空间下限
 * 调用: main.c 的 main, 启动时调用一次
 * 数据: db_path 和 snapshot_dir 只在这里读 (目录路径抄进 g_snap_dir); 失败返回 -1
 */
int event_bus_init(const char *db_path, const char *snapshot_dir, long min_free_mb)
{
    pthread_mutex_lock(&g_lock);
    g_min_free_mb = min_free_mb;
    if (snapshot_dir) {
        strncpy(g_snap_dir, snapshot_dir, sizeof(g_snap_dir) - 1);
        /* 目录不存在就建一个, 返回值不检查 */
        mkdir(g_snap_dir, 0755);
    }
    /* 打开失败: sqlite3_open 失败时也会留下一个连接, 按它的约定要关掉, 所以先关再置成 NULL */
    if (sqlite3_open(db_path, &g_db) != SQLITE_OK) {
        LOG_ERR("打开 SQLite 失败: %s (%s)", db_path, sqlite3_errmsg(g_db));
        sqlite3_close(g_db);
        g_db = NULL;
        pthread_mutex_unlock(&g_lock);
        return -1;
    }
    /* 建表, 再建一个按时间排序用的索引; 已经存在就跳过 */
    const char *sql =
        "CREATE TABLE IF NOT EXISTS events ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  created_at INTEGER NOT NULL,"
        "  event_type TEXT,"
        "  confidence REAL,"
        "  description TEXT,"
        "  suggested_action TEXT,"
        "  jpeg_path TEXT);"
        "CREATE INDEX IF NOT EXISTS idx_events_ts ON events(created_at DESC);";
    char *err = NULL;
    /* 建表失败: 返回 -1, 但连接不关, 留到 event_bus_deinit 再关 */
    if (sqlite3_exec(g_db, sql, NULL, NULL, &err) != SQLITE_OK) {
        LOG_ERR("建表失败: %s", err ? err : "?");
        sqlite3_free(err);
        pthread_mutex_unlock(&g_lock);
        return -1;
    }
    pthread_mutex_unlock(&g_lock);
    LOG_INF("event_bus 就绪: db=%s snapshots=%s", db_path, g_snap_dir);
    return 0;
}

/*
 * 职责: 把一条事件落进 SQLite, 存下触发帧快照, 最后在调用者的线程里逐个回调订阅者
 * 调用: cloud_ai.c 的 process_one_frame (云 AI 线程), 每识别出一个非 none 的事件调一次;
 *       当前只有这一个发布者
 * 数据: ev 归调用者所有, 本函数回填 id、created_at 和 jpeg_path; jpeg 只读, 写进快照文件后不再引用.
 *       返回事件的 id; 数据库没打开或写库失败返回 -1, 这两种情况不通知订阅者
 * 退出: 不循环; 快照没存成也不影响事件 (它已经入库), 照样通知订阅者
 */
long event_bus_publish(event_t *ev, const uint8_t *jpeg, int jpeg_size)
{
    /* 1. 填创建时间, id 先置成 -1, 入库成功后再改 */
    if (!g_db || !ev) return -1;
    ev->id = -1;
    ev->created_at = (int64_t)time(NULL);
    /* 空操作: 条件成立时把已经是 0 的字节再赋成 0, 没有任何效果 */
    if (ev->jpeg_path[0] == 0) ev->jpeg_path[0] = 0;

    /* 2. 写库: 持 g_lock 把事件 INSERT 进 events 表 */
    pthread_mutex_lock(&g_lock);
    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "INSERT INTO events(created_at,event_type,confidence,description,suggested_action,jpeg_path)"
        " VALUES(?,?,?,?,?,?);";
    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        LOG_ERR("INSERT prepare 失败: %s", sqlite3_errmsg(g_db));
        pthread_mutex_unlock(&g_lock);
        return -1;
    }
    sqlite3_bind_int64(stmt, 1, ev->created_at);
    sqlite3_bind_text(stmt, 2, ev->event_type, -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 3, (double)ev->confidence);
    sqlite3_bind_text(stmt, 4, ev->description, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, ev->suggested_action, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, ev->jpeg_path, -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        LOG_ERR("INSERT 失败: %s", sqlite3_errmsg(g_db));
        pthread_mutex_unlock(&g_lock);
        return -1;
    }
    long id = (long)sqlite3_last_insert_rowid(g_db);
    ev->id = id;

    /* 3. 存快照: id 已知后用 evt_<id>.jpg 命名, 写完把路径回填进 ev 和数据库 */
    if (jpeg && jpeg_size > 0 && g_snap_dir[0]) {
        char path[512];
        snprintf(path, sizeof(path), "%s/evt_%ld.jpg", g_snap_dir, id);
        FILE *fp = fopen(path, "wb");
        if (fp) {
            if (fwrite(jpeg, 1, jpeg_size, fp) == (size_t)jpeg_size) {
                strncpy(ev->jpeg_path, path, sizeof(ev->jpeg_path) - 1);
                ev->jpeg_path[sizeof(ev->jpeg_path) - 1] = 0;
                /* 把快照路径写回数据库里的这一行 */
                sqlite3_stmt *u = NULL;
                if (sqlite3_prepare_v2(g_db, "UPDATE events SET jpeg_path=? WHERE id=?;", -1, &u, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(u, 1, ev->jpeg_path, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(u, 2, id);
                    sqlite3_step(u);
                    sqlite3_finalize(u);
                }
            } else {
                LOG_WRN("快照写入不完整: %s", path);
            }
            fclose(fp);
        }
        /* 4. 清理旧快照 */
        cleanup_snapshots();
    }

    /* 5. 通知订阅者: 先在锁里把名单抄一份, 放锁之后再逐个回调 */
    event_cb_t cbs[MAX_SUBS];
    void      *users[MAX_SUBS];
    int nsub = g_sub_count;
    for (int i = 0; i < nsub; i++) { cbs[i] = g_subs_cb[i]; users[i] = g_subs_user[i]; }
    pthread_mutex_unlock(&g_lock);

    for (int i = 0; i < nsub; i++) {
        if (cbs[i]) cbs[i](ev, users[i]);
    }
    return id;
}

/* 把 SQLite 查询结果的当前行拷进 event_t (先把 e 清零);
 * 只给本文件的 event_bus_query_filtered 和 event_bus_get 用 */
static void row_to_event(sqlite3_stmt *stmt, event_t *e)
{
    memset(e, 0, sizeof(*e));
    e->id = (long)sqlite3_column_int64(stmt, 0);
    e->created_at = sqlite3_column_int64(stmt, 1);
    const char *s;
    if ((s = (const char *)sqlite3_column_text(stmt, 2))) strncpy(e->event_type, s, sizeof(e->event_type) - 1);
    e->confidence = (float)sqlite3_column_double(stmt, 3);
    if ((s = (const char *)sqlite3_column_text(stmt, 4))) strncpy(e->description, s, sizeof(e->description) - 1);
    if ((s = (const char *)sqlite3_column_text(stmt, 5))) strncpy(e->suggested_action, s, sizeof(e->suggested_action) - 1);
    if ((s = (const char *)sqlite3_column_text(stmt, 6))) strncpy(e->jpeg_path, s, sizeof(e->jpeg_path) - 1);
}

/* 当前没有被调用: 等价于 event_bus_query_filtered 不带过滤和偏移 */
int event_bus_query(event_t *out, int max_count)
{
    return event_bus_query_filtered(out, max_count, NULL, 0);
}

/* 数事件条数, 持 g_lock; 由 web.c 的 serve_status 在 web 的连接线程上调用 */
long event_bus_count(const char *type_filter)
{
    if (!g_db) return 0;
    long n = 0;
    pthread_mutex_lock(&g_lock);
    sqlite3_stmt *stmt = NULL;
    if (type_filter && type_filter[0]) {
        if (sqlite3_prepare_v2(g_db, "SELECT COUNT(*) FROM events WHERE event_type=?;", -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, type_filter, -1, SQLITE_TRANSIENT);
        }
    } else {
        sqlite3_prepare_v2(g_db, "SELECT COUNT(*) FROM events;", -1, &stmt, NULL);
    }
    if (stmt && sqlite3_step(stmt) == SQLITE_ROW) {
        n = (long)sqlite3_column_int64(stmt, 0);
    }
    if (stmt) sqlite3_finalize(stmt);
    pthread_mutex_unlock(&g_lock);
    return n;
}

/* 分页查询, 持 g_lock; 由 web.c 的 serve_events 在 web 的连接线程上调用 */
int event_bus_query_filtered(event_t *out, int max_count, const char *type_filter, int offset)
{
    if (!g_db || max_count <= 0) return 0;
    pthread_mutex_lock(&g_lock);
    sqlite3_stmt *stmt = NULL;
    const char *sql = NULL;
    if (type_filter && type_filter[0]) {
        sql = "SELECT id,created_at,event_type,confidence,description,suggested_action,jpeg_path"
              " FROM events WHERE event_type=? ORDER BY created_at DESC,id DESC LIMIT ? OFFSET ?;";
        if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
            pthread_mutex_unlock(&g_lock);
            return 0;
        }
        sqlite3_bind_text(stmt, 1, type_filter, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt, 2, max_count);
        sqlite3_bind_int(stmt, 3, offset);
    } else {
        sql = "SELECT id,created_at,event_type,confidence,description,suggested_action,jpeg_path"
              " FROM events ORDER BY created_at DESC,id DESC LIMIT ? OFFSET ?;";
        if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
            pthread_mutex_unlock(&g_lock);
            return 0;
        }
        sqlite3_bind_int(stmt, 1, max_count);
        sqlite3_bind_int(stmt, 2, offset);
    }
    int n = 0;
    while (sqlite3_step(stmt) == SQLITE_ROW && n < max_count) {
        row_to_event(stmt, &out[n]);
        n++;
    }
    sqlite3_finalize(stmt);
    pthread_mutex_unlock(&g_lock);
    return n;
}

/* 按 id 取一条, 持 g_lock;
 * 由 web.c 的 serve_event_detail 和 serve_snapshot 在 web 的连接线程上调用 */
int event_bus_get(long id, event_t *out)
{
    if (!g_db || !out) return -1;
    pthread_mutex_lock(&g_lock);
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "SELECT id,created_at,event_type,confidence,description,suggested_action,jpeg_path"
                                 " FROM events WHERE id=?;", -1, &stmt, NULL) != SQLITE_OK) {
        pthread_mutex_unlock(&g_lock);
        return -1;
    }
    sqlite3_bind_int64(stmt, 1, id);
    int rc = -1;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        row_to_event(stmt, out);
        rc = 0;
    }
    sqlite3_finalize(stmt);
    pthread_mutex_unlock(&g_lock);
    return rc;
}

/* 关闭数据库并清空订阅者名单; 由 main.c 的 main 在退出路径上调用 */
void event_bus_deinit(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_db) {
        sqlite3_close(g_db);
        g_db = NULL;
    }
    g_sub_count = 0;
    pthread_mutex_unlock(&g_lock);
    LOG_INF("event_bus 已关闭");
}
