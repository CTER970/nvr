/*
 * test_recorder_session.c —— EF-REC-01 的模块测试: 不拉流, 用合成的 H.264 包直接驱动录像器,
 *                            验证断流时封口 (S1) 和首段时间基准 (S2)
 * 上游: 无 (测试入口, main 在这里)
 * 下游: recorder.c 的 recorder_create、recorder_destroy、recorder_write_packet、
 *       recorder_input_session_end、recorder_get_status; 日志走 log.c
 * 数据: 合成包 = Annex B 起始码 + NAL 头 + 几个填充字节, 只有 NAL 类型是真的 (5 = IDR, 1 = 非 IDR);
 *       写出来的 MP4 只用来数段、比大小, 不用来解码 (能不能解码上板用真实源验证)
 * 生命周期: 每个用例各用一个录像目录, 跑完不删, 留给人工查看
 * 说明: 和网关用同一套工具链和 FFmpeg 库, 编出来在板上运行;
 *       退出码 0 表示全部通过, 1 表示有用例失败. 用法: test_recorder_session [录像根目录]
 */

#include "recorder.h"
#include "log.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define SEG_SECONDS     10    /* 测试用的单段时长 (秒): 取配置允许的最小值, 少送几个包就能走到切段 */
#define FRAME_INTERVAL  3000  /* 包与包之间的时间戳间隔 (1/90000 单位, 约 33ms) */
/* 包没有时间戳时, 没有有效标志的旧调用方会把 AV_NOPTS_VALUE 当成数字换算, 得到约 -9.2e18.
 * ts_valid 为 0 时录像器必须完全不看 ts, 所以测试故意把这个值传进去 */
#define GARBAGE_TS ((double)AV_NOPTS_VALUE)

static int g_failed = 0;       /* 没通过的检查项个数, 决定退出码 */

/* 检查一项: 条件不成立就记一次失败. desc 写成一句完整的话, 失败时照着它就能知道是哪一条 */
#define CHECK(cond, desc) do { \
        if (cond) printf("  ok   %s\n", (desc)); \
        else { printf("  FAIL %s\n", (desc)); g_failed++; } \
    } while (0)

/* 拼出一个用例的录像目录: 根目录/用例名 */
static const char *dir_of(const char *base, const char *name, char *out, size_t n)
{
    snprintf(out, n, "%s/%s", base, name);
    return out;
}

/* 文件大小 (字节), 取不到时返回 -1 */
static long file_size(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

/* 统计一个目录里的 .mp4 文件: 个数和总字节数. 目录打不开时返回 -1, 此时两个输出都是 0 */
static int mp4_stats(const char *dir, int *count, long *bytes)
{
    *count = 0;
    *bytes = 0;
    DIR *d = opendir(dir);
    if (!d) return -1;
    const struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t l = strlen(e->d_name);
        if (l <= 4 || strcmp(e->d_name + l - 4, ".mp4") != 0) continue;
        char path[600];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        long sz = file_size(path);
        if (sz > 0) *bytes += sz;
        (*count)++;
    }
    closedir(d);
    return 0;
}

/* 数一个目录里的 .mp4 文件个数; 目录打不开时返回 -1 */
static int count_mp4(const char *dir)
{
    int c;
    long b;
    if (mp4_stats(dir, &c, &b) != 0) return -1;
    return c;
}

/* 录像器当前的状态快照; 取不到时全 0 */
static recorder_status_t status_of(recorder_t *r)
{
    recorder_status_t st;
    if (recorder_get_status(r, &st) != 0) memset(&st, 0, sizeof(st));
    return st;
}

/* 造一个合成包交给录像器, 返回 recorder_write_packet 的返回值.
 * key 非 0 是关键帧; ts、ts_valid 原样转给录像器 (只影响段龄判断);
 * dts 是包自己的时间戳 (1/90000 单位), 传 AV_NOPTS_VALUE 表示包本身也没有时间戳 */
static int feed(recorder_t *r, int key, double ts, int ts_valid, int64_t dts)
{
    /* Annex B 起始码 + NAL 头 (低 5 位是 NAL 类型: 0x65 是 IDR, 0x41 是非 IDR) + 几个填充字节.
     * 两个数组一样长 */
    static uint8_t idr[] = {0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, 0x2A, 0x3B, 0x4C, 0x5D};
    static uint8_t nal[] = {0x00, 0x00, 0x00, 0x01, 0x41, 0x9A, 0x20, 0x2A, 0x3B, 0x4C, 0x5D};

    AVPacket pkt;
    av_init_packet(&pkt);
    pkt.data = key ? idr : nal;
    pkt.size = (int)sizeof(idr);
    pkt.flags = key ? AV_PKT_FLAG_KEY : 0;
    pkt.pts = dts;
    pkt.dts = dts;
    pkt.duration = dts == AV_NOPTS_VALUE ? 0 : FRAME_INTERVAL;
    return recorder_write_packet(r, &pkt, key, ts, ts_valid);
}

/* 建一个录像器: 录像目录是 根目录/用例名, 编码参数是一路 320x240 的 H.264.
 * 成功返回录像器 (归调用者, 用 recorder_destroy 释放), 内存不够时返回 NULL */
static recorder_t *make_recorder(const char *base, const char *name)
{
    /* 一组 x264 编码的 SPS/PPS (Annex B 格式, 320x240). MP4 muxer 只把它打包进 avcC 盒子, 不校验内容 */
    static const uint8_t sps_pps[] = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xC0, 0x1E, 0x8C, 0x8D, 0x42, 0x02,
        0x80, 0xBF, 0xE5, 0x84, 0xA0, 0x00, 0x00, 0x03, 0x00, 0x20, 0x00, 0x00,
        0x06, 0x51, 0xE2, 0x85, 0x54,
        0x00, 0x00, 0x00, 0x01, 0x68, 0xCE, 0x3C, 0x80,
    };

    AVCodecParameters *cp = avcodec_parameters_alloc();
    if (!cp) return NULL;
    cp->codec_type = AVMEDIA_TYPE_VIDEO;
    cp->codec_id   = AV_CODEC_ID_H264;
    cp->width  = 320;
    cp->height = 240;
    /* extradata 必须是 av_malloc 出来的内存: avcodec_parameters_free 用 av_free 释放它 */
    cp->extradata = av_mallocz(sizeof(sps_pps) + AV_INPUT_BUFFER_PADDING_SIZE);
    if (!cp->extradata) { avcodec_parameters_free(&cp); return NULL; }
    memcpy(cp->extradata, sps_pps, sizeof(sps_pps));
    cp->extradata_size = (int)sizeof(sps_pps);

    recorder_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    snprintf(cfg.dir, sizeof(cfg.dir), "%s/%s", base, name);
    strncpy(cfg.prefix, name, sizeof(cfg.prefix) - 1);
    cfg.segment_seconds = SEG_SECONDS;
    cfg.min_free_mb = 0; /* 不清理旧段: 这个值不大于 0 时录像器直接跳过清理 */

    recorder_t *r = recorder_create(&cfg, cp);
    avcodec_parameters_free(&cp);
    return r;
}

/* T1 未开段时结束会话: 录像器刚建好、还没有段, 这时结束会话应该什么都不做 */
static void case_end_without_segment(const char *base)
{
    char dir[300];
    dir_of(base, "t1", dir, sizeof(dir));
    printf("\n[T1] 未开段时结束会话\n");
    recorder_t *r = make_recorder(base, "t1");
    if (!r) { CHECK(0, "建录像器"); return; }

    recorder_input_session_end(NULL); /* 传 NULL 不崩 */
    recorder_input_session_end(r);    /* 没有打开的段: 什么都不做 */

    recorder_status_t st = status_of(r);
    CHECK(st.recording == 0, "结束后 recording 为 0");
    CHECK(count_mp4(dir) == 0, "目录里没有生成任何文件");
    recorder_destroy(r);
}

/* T2 写了一段后结束会话, 再重复结束一次: 旧段被封口, 文件不再变化 */
static void case_end_and_repeat(const char *base)
{
    char dir[300];
    dir_of(base, "t2", dir, sizeof(dir));
    printf("\n[T2] 结束会话并重复结束\n");
    recorder_t *r = make_recorder(base, "t2");
    if (!r) { CHECK(0, "建录像器"); return; }

    CHECK(feed(r, 1, 100.0, 1, 0) == 0, "关键帧开段并写入");
    for (int i = 1; i <= 9; i++)
        feed(r, 0, 100.0 + 0.2 * i, 1, i * FRAME_INTERVAL);
    recorder_status_t st = status_of(r);
    CHECK(st.recording == 1, "写入期间 recording 为 1");

    char old_name[128];
    snprintf(old_name, sizeof(old_name), "%s", st.cur_segment);
    char old_path[448];
    snprintf(old_path, sizeof(old_path), "%s/%s", dir, old_name);

    recorder_input_session_end(r); /* 模拟断流 */
    st = status_of(r);
    CHECK(st.recording == 0, "结束会话后 recording 为 0");
    CHECK(count_mp4(dir) == 1, "目录里只有这一个段");
    long size1 = file_size(old_path);
    CHECK(size1 > 0, "旧段文件非空");

    recorder_input_session_end(r); /* 重复结束 */
    CHECK(count_mp4(dir) == 1 && file_size(old_path) == size1, "重复结束后文件个数和大小都不变");
    recorder_destroy(r);
}

/* T3 结束会话后, 新会话先来非关键帧、后来关键帧, 时间戳从 0 重新开始:
 *    非关键帧必须被丢弃、不开段; 关键帧开的新段是另一个文件 */
static void case_new_session_from_zero(const char *base)
{
    char dir[300];
    dir_of(base, "t3", dir, sizeof(dir));
    printf("\n[T3] 新会话先来非关键帧、后来关键帧 (时间戳从 0 开始)\n");
    recorder_t *r = make_recorder(base, "t3");
    if (!r) { CHECK(0, "建录像器"); return; }

    feed(r, 1, 100.0, 1, 0);                /* 旧会话: 开段 */
    feed(r, 0, 100.2, 1, FRAME_INTERVAL);
    char old_name[128];
    snprintf(old_name, sizeof(old_name), "%s", status_of(r).cur_segment);
    recorder_input_session_end(r);          /* 断流 */
    int n = count_mp4(dir);

    CHECK(feed(r, 0, 0.0, 1, 0) == 0, "新会话的非关键帧被丢弃 (返回 0)");
    recorder_status_t st = status_of(r);
    CHECK(st.recording == 0 && count_mp4(dir) == n, "丢弃非关键帧之后没有开新段");

    CHECK(feed(r, 1, 0.1, 1, FRAME_INTERVAL) == 0, "新会话的关键帧写入");
    st = status_of(r);
    CHECK(st.recording == 1 && count_mp4(dir) == n + 1, "关键帧开了一个新段");
    CHECK(strcmp(st.cur_segment, old_name) != 0, "新段文件名与旧段不同");

    for (int i = 2; i <= 5; i++)
        feed(r, 0, 0.1 * i, 1, i * FRAME_INTERVAL);
    recorder_input_session_end(r);
    recorder_destroy(r);
}

/* T4 新会话的时间戳接着涨 (103、104…): 新段的起点取自新会话, 不受旧段起点影响; 顺带验证正常切段 */
static void case_new_session_continuing(const char *base)
{
    char dir[300];
    dir_of(base, "t4", dir, sizeof(dir));
    printf("\n[T4] 新会话的时间戳接着涨, 并验证正常切段\n");
    recorder_t *r = make_recorder(base, "t4");
    if (!r) { CHECK(0, "建录像器"); return; }

    feed(r, 1, 100.0, 1, 0);
    recorder_input_session_end(r);          /* 断流 */
    int n = count_mp4(dir);

    CHECK(feed(r, 1, 103.0, 1, 0) == 0, "新会话的关键帧写入");
    CHECK(count_mp4(dir) == n + 1, "新会话的关键帧开了新段");

    feed(r, 1, 103.0 + SEG_SECONDS - 1, 1, FRAME_INTERVAL);
    CHECK(count_mp4(dir) == n + 1, "离开新段起点 9 秒时的关键帧不切段");
    feed(r, 1, 103.0 + SEG_SECONDS, 1, 2 * FRAME_INTERVAL);
    CHECK(count_mp4(dir) == n + 2, "离开新段起点 10 秒时的关键帧切段");
    recorder_input_session_end(r);
    recorder_destroy(r);
}

/* T5 起始包没有可用的时间戳, 过了几个包才来有效的:
 *    没有基准时不做段龄判定; 基准在第一个有效时间戳上建立, 从那里起算满 SEG_SECONDS 才切.
 *    这里包本身带着有效的 dts (muxer 那一侧照常), 无效的只是交给录像器算段龄用的 ts */
static void case_invalid_timestamp(const char *base)
{
    char dir[300];
    dir_of(base, "t5", dir, sizeof(dir));
    printf("\n[T5] 起始包没有可用时间戳, 之后才有\n");
    recorder_t *r = make_recorder(base, "t5");
    if (!r) { CHECK(0, "建录像器"); return; }

    CHECK(feed(r, 1, GARBAGE_TS, 0, 0) == 0, "时间戳无效的关键帧照常开段");
    for (int i = 1; i <= 5; i++)
        feed(r, 0, GARBAGE_TS, 0, i * FRAME_INTERVAL);
    feed(r, 1, GARBAGE_TS, 0, 6 * FRAME_INTERVAL);
    CHECK(count_mp4(dir) == 1, "还没有基准时来的关键帧不切段");

    feed(r, 1, 5.0, 1, 7 * FRAME_INTERVAL);
    CHECK(count_mp4(dir) == 1, "第一个有效时间戳只用来建立基准, 这时不切段");
    feed(r, 1, 5.0 + SEG_SECONDS - 1, 1, 8 * FRAME_INTERVAL);
    CHECK(count_mp4(dir) == 1, "离开基准 9 秒时的关键帧不切段");
    feed(r, 1, 5.0 + SEG_SECONDS, 1, 9 * FRAME_INTERVAL);
    CHECK(count_mp4(dir) == 2, "离开基准 10 秒时的关键帧切段");
    recorder_input_session_end(r);
    recorder_destroy(r);
}

/* T6 只观察、不判定: 包本身也没有时间戳 (pts、dts 都是 AV_NOPTS_VALUE) 时 muxer 收不收 */
static void observe_packet_without_timestamp(const char *base)
{
    char dir[300];
    dir_of(base, "t6", dir, sizeof(dir));
    printf("\n[T6] 观察: 包本身没有时间戳\n");
    recorder_t *r = make_recorder(base, "t6");
    if (!r) { printf("  建录像器失败, 跳过\n"); return; }

    int ok = 0, bad = 0;
    for (int i = 0; i < 10; i++) {
        if (feed(r, i == 0, GARBAGE_TS, 0, AV_NOPTS_VALUE) == 0) ok++;
        else bad++;
    }
    recorder_input_session_end(r);
    int count;
    long bytes;
    mp4_stats(dir, &count, &bytes);
    printf("  观察: 10 个包里写入成功 %d 个、失败 %d 个; 目录里 %d 个段, 共 %ld 字节\n",
           ok, bad, count, bytes);
    recorder_destroy(r);
}

int main(int argc, char **argv)
{
    const char *base = argc > 1 ? argv[1] : "/tmp/ef_rec_test";
    mkdir(base, 0755); /* 已存在时这一句会失败, 不要紧 */

    printf("EF-REC-01 模块测试: 单段时长 %d 秒, 录像根目录 %s\n", SEG_SECONDS, base);
    case_end_without_segment(base);
    case_end_and_repeat(base);
    case_new_session_from_zero(base);
    case_new_session_continuing(base);
    case_invalid_timestamp(base);
    observe_packet_without_timestamp(base);

    printf("\n==== %s: %d 项检查没通过 ====\n", g_failed ? "未通过" : "全部通过", g_failed);
    return g_failed ? 1 : 0;
}
