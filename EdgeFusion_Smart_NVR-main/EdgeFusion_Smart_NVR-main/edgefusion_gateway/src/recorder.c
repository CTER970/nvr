/*
 * recorder.c —— 录像主线: 把 H.264 压缩包重封装成按关键帧切段的 fragmented MP4, 容量不足时删最旧段
 * 上游: stream_receiver.c: recorder_create、recorder_destroy、recorder_write_packet、
 *       recorder_input_session_end、recorder_get_status、recorder_set_segment_seconds;
 *       写包在拉流线程上, 读状态和改分段时长在 web 的连接线程上
 * 下游: FFmpeg 的 MP4 muxer, 文件落在录像目录; 录像目录本身还用来扫旧段和查剩余空间
 * 数据: 输入的 AVPacket 只读, 写文件用的是 av_packet_clone 出来的一份;
 *       录像器归 stream_receiver.c 所有
 * 生命周期: 录像器由 stream_receiver.c 创建一次、销毁一次: 首次连上源流后创建,
 *           拉流线程结束后销毁 (销毁时先关掉当前段), 中间重连沿用同一个;
 *           录像段不跨连接: 每次断流重连前先用 recorder_input_session_end 关掉当前段
 * 说明: 不解码不转码, 只改时间戳; 录像目录里的文件还会被 web.c 直接读 (录像列表与回放)
 */

#include "recorder.h"
#include "log.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* 录像器的全部状态. 绝大多数字段只有拉流线程读写, 不靠锁. 跨线程的只有两处:
 * recorder_get_status (web 的连接线程) 读统计字段,
 * recorder_set_segment_seconds (web 的连接线程) 改 cfg.segment_seconds.
 * mtx 一共在三处持有: 上面两个函数, 加上 recorder_write_packet 累加 bytes_written 的时候;
 * 写这一侧只有最后一处持锁, 所以状态快照不保证是同一时刻的值 */
struct recorder {
    recorder_cfg_t cfg;              /* 配置副本; segment_seconds 可被热更新 */
    AVCodecParameters *codecpar;     /* 源流编码参数的副本, 每开一段拷给输出流 */
    AVFormatContext *ofmt;           /* 当前段的输出上下文, 没有段在写时为 NULL */
    AVStream        *ost;            /* 当前段的输出视频流 */
    char             cur_path[512];  /* 当前段的文件路径 */
    int              seg_index;      /* 已成功打开的段数, 文件名里的序号是它对 100 取余 */
    double           seg_start_ts;   /* 当前段起点的时间戳 (秒), 判断段是否到期用; 下一个字段为 0 时它没有意义 */
    int              start_ts_valid; /* 当前段是否已建立时间基准: 开段时为 0, 段内第一个带有效时间戳的包把它置 1 */
    int              header_written; /* 当前段的文件头是否已写入 */
    int              waiting_key;    /* 1 表示在等关键帧, 等到之前不开新段 */
    long             bytes_written;  /* 当前段已写字节数, 算码率用 */
    time_t           seg_start_wall; /* 当前段打开时的墙钟, 算已录时长和码率用 */
    pthread_mutex_t  mtx;            /* 持锁点见结构体上方的说明 */
};

/* 生成新段的文件路径: 目录/前缀_年月日_时分秒_序号.mp4. 时间取当前本地时间,
 * 序号取段序号对 100 的余数; 只有 open_segment 调用 */
static void make_path(recorder_t *r, char *out, size_t n)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(out, n, "%s/%s_%04d%02d%02d_%02d%02d%02d_%02d.mp4",
             r->cfg.dir, r->cfg.prefix,
             tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min, tm.tm_sec,
             r->seg_index % 100);
}

/* 结束当前段: 写 trailer、关文件、释放输出上下文, 并回到等关键帧的状态; 没有打开的段时直接返回.
 * 由 recorder_write_packet 切段时、recorder_input_session_end (断流) 和 recorder_destroy 调用 */
static void close_segment(recorder_t *r)
{
    if (!r->ofmt) return;
    if (r->header_written) {
        if (av_write_trailer(r->ofmt) != 0)
            LOG_WRN("av_write_trailer 失败: %s", r->cur_path);
    }
    /* 文件是 open_segment 用 avio_open 打开的 (MP4 muxer 不带 AVFMT_NOFILE 标志), 这里对称地关掉 */
    if (!(r->ofmt->oformat->flags & AVFMT_NOFILE))
        avio_closep(&r->ofmt->pb);
    avformat_free_context(r->ofmt);
    r->ofmt = NULL;
    r->ost = NULL;
    r->header_written = 0;
    r->waiting_key = 1;
    /* 段的时间基准随段作废: 它是上一段 (可能是上一次连接) 的时间戳, 不能留给下一个段用 */
    r->start_ts_valid = 0;
}

/*
 * 职责: 打开一个新的录像段: 建输出上下文、拷编码参数、打开文件, 并把段内统计清零
 * 调用: 只有 recorder_write_packet 调用, 每开一段一次
 * 数据: 成功返回 0, 段序号加一; 失败返回 -1, 已分配的输出上下文和已打开的文件都会释放,
 *       r 回到没有打开段的状态 (ofmt、ost 为 NULL)
 */
static int open_segment(recorder_t *r)
{
    /* 目录不存在就建一个; 返回值不检查, 后面 avio_open 打不开文件会报错 */
    mkdir(r->cfg.dir, 0755);

    make_path(r, r->cur_path, sizeof(r->cur_path));

    AVFormatContext *octx = NULL;
    if (avformat_alloc_output_context2(&octx, NULL, "mp4", r->cur_path) < 0 || !octx) {
        LOG_ERR("无法创建输出上下文");
        return -1;
    }
    r->ofmt = octx;

    AVStream *st = avformat_new_stream(octx, NULL);
    if (!st) { LOG_ERR("avformat_new_stream 失败"); goto fail; }
    if (avcodec_parameters_copy(st->codecpar, r->codecpar) < 0) {
        LOG_ERR("复制 codecpar 失败"); goto fail;
    }
    /* 把源流带来的 codec_tag 清成 0, muxer 会按输出格式的标签表填默认值;
     * 留着源流的值, 它对 MP4 不合法时 avformat_write_header 会报 Tag ... incompatible 而失败 */
    st->codecpar->codec_tag = 0;
    r->ost = st;

    if (!(octx->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&octx->pb, r->cur_path, AVIO_FLAG_WRITE) < 0) {
            LOG_ERR("打开录像文件失败: %s (%s)", r->cur_path, strerror(errno));
            goto fail;
        }
    }
    r->header_written = 0;
    r->waiting_key = 1;
    r->start_ts_valid = 0; /* 新段还没有时间基准, 等段内第一个带有效时间戳的包来建 */
    r->seg_index++;
    r->bytes_written = 0;
    r->seg_start_wall = time(NULL);
    LOG_INF("新录像段: %s", r->cur_path);
    return 0;
    /* 任何一步失败都跳到这里: 关掉已打开的文件、释放输出上下文, 不留打开的段 */
fail:
    if (octx->pb) avio_closep(&octx->pb);
    avformat_free_context(octx);
    r->ofmt = NULL;
    r->ost = NULL;
    return -1;
}

/* 给 scandir 用的排序比较函数: 按文件名字典序升序. 同一个录像器写出的文件名, 时间戳之前的部分相同,
 * 所以最旧的段排在最前 */
static int name_cmp(const struct dirent **a, const struct dirent **b)
{
    return strcmp((*a)->d_name, (*b)->d_name);
}

/*
 * 职责: 录像目录所在文件系统的剩余空间低于 min_free_mb 时, 从最旧的段开始删, 删到够为止
 * 调用: recorder_create (建录像器时) 和 recorder_write_packet (每次切段后), 都在拉流线程上
 * 数据: 只删目录下以 .mp4 结尾、不以点开头的文件, 正在写的段不删;
 *       min_free_mb 小于等于 0、statvfs 失败或 scandir 失败时直接返回, 不删任何东西
 */
static void cleanup_disk(recorder_t *r)
{
    struct statvfs vfs;
    if (statvfs(r->cfg.dir, &vfs) != 0) return;
    /* 剩余空间 (MB) = 可用块数乘块大小再除以 1MB; 乘积的类型是 unsigned long */
    unsigned long free_mb = (vfs.f_bavail * (unsigned long)vfs.f_frsize) / (1024 * 1024);
    if ((long)free_mb >= r->cfg.min_free_mb) return;

    LOG_WRN("磁盘剩余 %luMB < %ldMB，开始清理最旧录像", free_mb, r->cfg.min_free_mb);

    struct dirent **namelist = NULL;
    int n = scandir(r->cfg.dir, &namelist, NULL, name_cmp);
    if (n < 0) return;

    int deleted = 0;
    for (int i = 0; i < n && (long)((vfs.f_bavail * (unsigned long)vfs.f_frsize) / (1024 * 1024)) < r->cfg.min_free_mb; i++) {
        const char *name = namelist[i]->d_name;
        if (name[0] == '.') continue;
        size_t l = strlen(name);
        if (l < 5 || strcmp(name + l - 4, ".mp4")) continue;
        /* 跳过当前正在写的段 */
        if (strstr(r->cur_path, name)) continue;

        char path[512];
        snprintf(path, sizeof(path), "%s/%s", r->cfg.dir, name);
        if (unlink(path) == 0) {
            deleted++;
            LOG_INF("删除旧录像: %s", name);
        }
        /* 每删一个就重查一次剩余空间, 循环条件靠它决定要不要继续删 */
        if (statvfs(r->cfg.dir, &vfs) != 0) break;
    }
    for (int i = 0; i < n; i++) free(namelist[i]);
    free(namelist);
    if (deleted) LOG_INF("本次清理删除 %d 个旧段", deleted);
}

/*
 * 职责: 创建录像器: 抄一份配置、拷一份源流编码参数, 建录像目录并先清一次旧段
 * 调用: stream_receiver.c 的 receiver_thread, 首次连上源流后调用一次
 * 数据: 返回的录像器归调用者所有, 用 recorder_destroy 释放;
 *       stream_codecpar 为 NULL 或内存不够时返回 NULL
 */
recorder_t *recorder_create(const recorder_cfg_t *cfg, AVCodecParameters *stream_codecpar)
{
    if (!stream_codecpar) { LOG_ERR("recorder 需要 stream_codecpar"); return NULL; }
    recorder_t *r = calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->cfg = *cfg;
    r->codecpar = avcodec_parameters_alloc();
    avcodec_parameters_copy(r->codecpar, stream_codecpar);
    r->waiting_key = 1;
    pthread_mutex_init(&r->mtx, NULL);
    mkdir(r->cfg.dir, 0755);
    cleanup_disk(r);
    return r;
}

/* 关闭当前段并释放录像器; 传 NULL 不做任何事. 由 stream_receiver_stop 在拉流线程结束后调用 */
void recorder_destroy(recorder_t *r)
{
    if (!r) return;
    close_segment(r);
    if (r->codecpar) avcodec_parameters_free(&r->codecpar);
    pthread_mutex_destroy(&r->mtx);
    free(r);
}

/*
 * 职责: 把当前段的文件名、段序号、已录时长和码率填进调用者给的结构里
 * 调用: stream_receiver.c 的 stream_receiver_get_status, 运行在 web 的连接线程上, 与写包并发
 * 数据: st 归调用者所有, 进来先清零; r 或 st 为 NULL 返回 -1, 其余返回 0.
 *       时长和码率是估算值: 时长用当前墙钟减开段时的墙钟, 码率用已写字节数除以这个时长
 */
int recorder_get_status(const recorder_t *r, recorder_status_t *st)
{
    if (!r || !st) return -1;
    memset(st, 0, sizeof(*st));
    pthread_mutex_lock((pthread_mutex_t *)&r->mtx);
    st->recording = (r->ofmt != NULL && r->header_written);
    st->seg_index = r->seg_index;
        /* 只取文件名部分, 不带目录 */
    const char *base = strrchr(r->cur_path, '/');
    snprintf(st->cur_segment, sizeof(st->cur_segment), "%s", base ? base + 1 : r->cur_path);
    long bytes = r->bytes_written;
    time_t start = r->seg_start_wall;
    pthread_mutex_unlock((pthread_mutex_t *)&r->mtx);
    int elapsed = (int)(time(NULL) - start);
    if (elapsed < 0) elapsed = 0;
    st->seg_elapsed_s = elapsed;
    st->bitrate_kbps = (elapsed > 0) ? (int)((long long)bytes * 8 / 1000 / elapsed) : 0;
    return 0;
}

/* 热更新单段时长 (秒), 从下一段开始生效; seconds 小于等于 0 时忽略.
 * 由 stream_receiver_set_segment_seconds 在 web 的连接线程上调用 */
void recorder_set_segment_seconds(recorder_t *r, int seconds)
{
    if (!r || seconds <= 0) return;
    pthread_mutex_lock(&r->mtx);
    r->cfg.segment_seconds = seconds;
    pthread_mutex_unlock(&r->mtx);
    LOG_INF("分段时长热更新为 %d 秒(下一段生效)", seconds);
}

/*
 * 职责: 把一个 H.264 压缩包写进当前录像段, 段到期后在关键帧处切到新段; 每段的第一包必须是关键帧
 * 调用: stream_receiver.c 的 receiver_thread, 每个视频包一次; 只有拉流线程调
 * 数据: pkt 只读, 写文件用的是 av_packet_clone 拷出来的一份, 不接管 pkt 的所有权;
 *       ts (秒) 只用来判断段是否到期, ts_valid 为 0 时它没有意义、不参与判断;
 *       返回 0 表示已写入或按规则丢弃, -1 表示这一包没写进去
 * 退出: 不循环; 单包写失败只返回 -1, 要不要重连由调用方按连续失败的次数决定
 */
int recorder_write_packet(recorder_t *r, AVPacket *pkt, int is_key, double ts, int ts_valid)
{
    if (!r) return -1;

    /* 1. 等关键帧: 新段必须从关键帧开始, 否则解码端缺参考帧解不出来. 等到之前来的非关键帧丢弃 */
    if (r->waiting_key) {
        if (!is_key) return 0; /* 等关键帧期间的非关键帧直接丢弃 */
        /* 关键帧到了: 手上没有打开的段就开一个 (新段的时间基准还是空的, 由第 2 步建立) */
        if (!r->ofmt) {
            if (open_segment(r) != 0) return -1;
        }
        r->waiting_key = 0;
    }

    /* 2. 建立段的时间基准: 段内第一个带有效时间戳的包就是段起点. 开段的包自己没有有效时间戳时
     *    基准先空着 (close_segment 和 open_segment 都把它置成无效), 等后面第一个有效的包来补 */
    if (!r->start_ts_valid && ts_valid) {
        r->seg_start_ts = ts;
        r->start_ts_valid = 1;
    }

    /* 3. 切段: 当前段已写过数据、这个包是关键帧、段起点和本包的时间戳都有效、
     *    且离开段的时间已达到 segment_seconds, 同时成立才切. 所以只在关键帧处切, 实际段长不短于配置值;
     *    任一侧时间戳无效时差值算不出来, 不切 */
    if (r->header_written && is_key && r->start_ts_valid && ts_valid &&
        (ts - r->seg_start_ts) >= r->cfg.segment_seconds) {
        close_segment(r);
        cleanup_disk(r);
        if (open_segment(r) != 0) return -1;
        /* 新段从这个关键帧算起; 能走到这里 ts_valid 一定是 1 */
        r->seg_start_ts = ts;
        r->start_ts_valid = 1;
        r->waiting_key = 0;
    }

    /* 4. 写文件头: 每段只写一次, 放在第一个有效包之前 */
    if (!r->header_written) {
        /* 时间戳: 输出时基固定 1/90000, 第 5 步的重打也把输入当成 1/90000,
         * 本函数拿不到源流的实际时基 */
        r->ost->time_base = (AVRational){1, 90000};
        /* 用 fragmented MP4, 降低对最终 trailer 的依赖, 提高写入中断后的可恢复性.
         * movflags 是 MP4 muxer 的选项, 值是用 + 连起来的三个标志:
         * empty_moov 把初始化信息写在文件开头; frag_keyframe 每个关键帧开一个 fragment;
         * default_base_moof 让每个 fragment 用相对自己的数据偏移 */
        AVDictionary *opts = NULL;
        av_dict_set(&opts, "movflags", "+frag_keyframe+empty_moov+default_base_moof", 0);
        av_dict_set(&opts, "frag_duration", "10000000", 0); /* 10s 一个 fragment 兜底 (单位微秒) */
        if (avformat_write_header(r->ofmt, &opts) < 0) {
            LOG_ERR("avformat_write_header 失败");
            av_dict_free(&opts);
            return -1;
        }
        av_dict_free(&opts);
        r->header_written = 1;
    }

    /* 5. 拷一份去写: 时间戳从 1/90000 重打到输出时基 (两边相同, 数值不变),
     *    流下标固定为 0, 因为输出里只有这一路视频 */
    AVPacket *out = av_packet_clone(pkt);
    if (!out) return -1;
    av_packet_rescale_ts(out, (AVRational){1, 90000}, r->ost->time_base);
    out->stream_index = 0;

    int ret = av_interleaved_write_frame(r->ofmt, out);
        /* 已写字节数按包大小累加, 不含 MP4 封装的开销 */
    if (ret >= 0) {
        pthread_mutex_lock(&r->mtx);
        r->bytes_written += out->size;
        pthread_mutex_unlock(&r->mtx);
    }
    av_packet_free(&out);
    if (ret < 0) {
        LOG_WRN("写帧失败 ret=%d", ret);
    }
    return ret < 0 ? -1 : 0;
}

/*
 * 职责: 输入会话结束 (取包失败, 接下来要重连) 时结束当前录像段: 封口、释放这一段的资源,
 *       回到等关键帧的状态; 录像器对象本身保留, 重连后的第一个关键帧会开一个新文件
 * 调用: stream_receiver.c 的 receiver_thread, 每次因取包失败断开连接后、重连之前调一次
 * 数据: 没有打开的段时什么都不做 (重复调用安全); 录像器的最终释放仍归 recorder_destroy
 */
void recorder_input_session_end(recorder_t *r)
{
    if (!r || !r->ofmt) return;
    LOG_INF("输入会话结束, 封口当前录像段: %s", r->cur_path);
    close_segment(r);
}
