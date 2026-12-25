#!/bin/bash
# EF-REC-01 上板验证的一轮（在 IMX6ULL 上后台运行，约 6–8 分钟）
#   用法: bash efrec01_run.sh <标签> <输出目录>
# 流程: 清场检查 → 起测试源 → 起采样 → 起网关（用 gateway_testsrc.conf）
#       → 等已有两段封口、且当前正开着的段已开满 30 秒 → 停源 → 60 秒后起源
#       → 观察 150 秒 → 停网关 → 停采样和测试源 → 取出本轮日志和文件清单
# 不改网关二进制和两份配置；新增的只有输出目录、/tmp/ef_testsrc.pid、gateway_testsrc.pid，
# 以及 recordings_testsrc/ 里的段文件和两份日志的新增行（旧日志不删，按行数偏移取）。
set -u
LABEL=${1:?label}; OUT=${2:?outdir}
T=/root/edgefusion/testsrc; G=/root/edgefusion/gateway; S=/root/efrec01
SAMPLE=testsrc2_1080p15_g15.h264
SRC="python3 rtsp_test_server.py $SAMPLE --bind 127.0.0.1 --port 9554 --path ch0 --fps 15 --mtu 1400"
mkdir -p "$OUT/snap"; cd "$OUT" || exit 1
trap 'echo $? > "$OUT/DONE"' EXIT

mono() { awk '{print $1}' /proc/uptime; }          # 开机以来的秒数，和采样器同一个时钟
ev() { echo "$(mono) $(date '+%F %T') $*" >> "$OUT/events.txt"; echo "$(date '+%T') $*"; }
is_src() { [ -n "$1" ] && [ -r "/proc/$1/cmdline" ] && tr '\0' ' ' < "/proc/$1/cmdline" | grep -q rtsp_test_server.py; }

# 0) 清场: 不能有网关、测试源、探测、ffmpeg 在跑; 录像目录必须是空的
if ps -eo pid,args | grep -E "edgefusion_gateway|rtsp_test_server|probe|ffmpeg" | grep -v grep >/dev/null; then
    ev "ABORT: other tasks running"; ps -eo pid,args | grep -E "edgefusion_gateway|rtsp_test_server|probe|ffmpeg" | grep -v grep; exit 3
fi
N=$(ls "$G/recordings_testsrc"/*.mp4 2>/dev/null | wc -l)
[ "$N" -eq 0 ] || { ev "ABORT: recordings_testsrc not empty ($N files)"; exit 3; }
ev "start label=$LABEL binary_md5=$(md5sum < "$G/edgefusion_gateway" | cut -c1-32)"
L0=$(wc -l < "$G/logs/gateway_testsrc.log"); S0=$(wc -l < "$G/logs/stdout_testsrc.log")
echo "gateway_testsrc.log lines_before=$L0 stdout_testsrc.log lines_before=$S0" > "$OUT/log_offsets.txt"

# 1) 起测试源
cd "$T" || exit 1
: > "$OUT/src.log"
nohup $SRC </dev/null >>"$OUT/src.log" 2>&1 &
echo $! > /tmp/ef_testsrc.pid
for i in $(seq 1 30); do grep -q "serving rtsp://" "$OUT/src.log" 2>/dev/null && break; sleep 0.5; done
grep -q "serving rtsp://" "$OUT/src.log" || { ev "ABORT: test source not serving"; exit 3; }
ev "source_ready pid=$(cat /tmp/ef_testsrc.pid)"

# 2) 起采样
rm -f "$OUT/STOP"
nohup python3 "$S/efrec01_sample.py" "$OUT" "$G/gateway_testsrc.pid" "$OUT/STOP" </dev/null >"$OUT/sampler.err" 2>&1 &
SAMPLER=$!
echo $SAMPLER > "$OUT/sampler.pid"

# 3) 起网关（可控源那份配置，录像和日志都与真源分开）
cd "$G" || exit 1
nohup ./edgefusion_gateway -path "$G/gateway_testsrc.conf" </dev/null >>"$G/logs/stdout_testsrc.log" 2>&1 &
GW=$!
echo $GW > "$G/gateway_testsrc.pid"
ev "gateway_start pid=$GW"

# 4) 等到「已有两段封口，且当前正开着的段已开满 30 秒」
cur_open=""; open_since=0; deadline=$(( $(mono | cut -d. -f1) + 600 ))
while :; do
    sleep 1
    [ -d "/proc/$GW" ] || { ev "ABORT: gateway process gone"; break; }
    files=$(ls "$G/recordings_testsrc"/*.mp4 2>/dev/null | wc -l)
    nowopened=$(ls -l "/proc/$GW/fd" 2>/dev/null | grep recordings_testsrc | awk '{print $NF}' | sed 's#.*/##' | sort | tr '\n' ' ')
    open=$(echo "$nowopened" | wc -w)
    closed=$(( files - open ))
    if [ "$closed" -ge 2 ] && [ "$open" -ge 1 ]; then
        if [ "$nowopened" != "$cur_open" ]; then cur_open=$nowopened; open_since=$(mono | cut -d. -f1); ev "segment_open_observed name=$cur_open closed_before=$closed"; fi
        age=$(( $(mono | cut -d. -f1) - open_since ))
        if [ "$age" -ge 30 ]; then ev "mid_segment_reached closed=$closed open=$cur_open open_age_s=$age"; break; fi
    fi
    [ "$(mono | cut -d. -f1)" -ge "$deadline" ] && { ev "TIMEOUT waiting for mid-segment, stop anyway (closed=$closed open=$nowopened)"; break; }
done

# 5) 停源，等 60 秒
SRC_PID=$(cat /tmp/ef_testsrc.pid)
ev "stop_source pid=$SRC_PID is_test_src=$(is_src "$SRC_PID" && echo yes || echo no)"
is_src "$SRC_PID" && kill "$SRC_PID"
sleep 60
ev "source_stopped_60s_passed src_alive=$([ -d "/proc/$SRC_PID" ] && echo yes || echo no)"

# 6) 再起源
cd "$T" || exit 1
nohup $SRC </dev/null >>"$OUT/src.log" 2>&1 &
echo $! > /tmp/ef_testsrc.pid
for i in $(seq 1 30); do [ "$(grep -c "serving rtsp://" "$OUT/src.log")" -ge 2 ] && break; sleep 0.5; done
ev "source_ready_again pid=$(cat /tmp/ef_testsrc.pid)"

# 7) 观察 150 秒
sleep 150

# 8) 停网关（SIGINT，和 run.sh stop 一样）
ev "gateway_stop pid=$GW open_fds_at_stop=$(ls -l "/proc/$GW/fd" 2>/dev/null | grep -c recordings_testsrc)"
kill -INT "$GW"
for i in $(seq 1 30); do [ -d "/proc/$GW" ] || break; sleep 0.5; done
ev "gateway_gone alive=$([ -d "/proc/$GW" ] && echo yes || echo no)"

# 9) 停采样和测试源
touch "$OUT/STOP"; sleep 2; kill "$SAMPLER" 2>/dev/null
SRC_PID=$(cat /tmp/ef_testsrc.pid)
ev "stop_source_final pid=$SRC_PID"
is_src "$SRC_PID" && kill "$SRC_PID"
sleep 1
rm -f "$G/gateway_testsrc.pid" /tmp/ef_testsrc.pid

# 10) 本轮的日志（按行数偏移从旧日志里取）和文件清单
tail -n +$((L0 + 1)) "$G/logs/gateway_testsrc.log" > "$OUT/gateway.log"
tail -n +$((S0 + 1)) "$G/logs/stdout_testsrc.log" > "$OUT/stdout.log"
ls -l --full-time "$G/recordings_testsrc" > "$OUT/files_after_run.txt"
ev "end"
