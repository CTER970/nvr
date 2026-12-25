#!/bin/bash
# EF-REC-01 真源实验一轮跑完后的文件检查（在 IMX6ULL 上运行，只读录像，不改配置）
# 用法: bash truesrc_check.sh <rundir> [要完整解码的段文件名...]
set -u
OUT=${1:?rundir}; shift
R="$OUT/recordings"
mkdir -p "$OUT/check"
{
    echo "### 0) 段文件 md5 ($(date '+%F %T'))"
    (cd "$R" && md5sum ./*.mp4 2>/dev/null) || true
    echo
    echo "### 1) 段文件清单 ($(date '+%F %T'))"
    ls -l --full-time "$R" 2>/dev/null || true
    echo
    echo "### 2) 每段包数与封装时长（ffmpeg -c copy -f null，不解码）"
    for f in "$R"/*.mp4; do
        [ -f "$f" ] || continue
        b=$(basename "$f")
        ffmpeg -nostdin -hide_banner -loglevel info -i "$f" -c copy -f null - -progress "$OUT/check/$b.copy.prog" </dev/null >"$OUT/check/$b.copy.log" 2>&1
        rc=$?
        fr=$(tr '\r' '\n' < "$OUT/check/$b.copy.prog" | grep -E "^frame=" | tail -n 1)
        ot=$(tr '\r' '\n' < "$OUT/check/$b.copy.prog" | grep -E "^out_time=" | tail -n 1)
        sz=$(stat -c %s "$f")
        echo "$b  rc=$rc  $fr  $ot  size=$sz"
    done
    for name in "$@"; do
        f="$R/$name"
        echo
        echo "### 3) 完整解码 $name"
        if [ ! -f "$f" ]; then echo "文件不存在"; continue; fi
        ffmpeg -nostdin -hide_banner -v warning -i "$f" -f null - -progress "$OUT/check/$name.decode.prog" </dev/null >"$OUT/check/$name.decode.log" 2>&1
        echo "ffmpeg 退出码 $?"
        echo "解码帧数: $(tr '\r' '\n' < "$OUT/check/$name.decode.prog" | grep -E "^frame=" | tail -n 1)"
        echo "解码时长(媒体时间): $(tr '\r' '\n' < "$OUT/check/$name.decode.prog" | grep -E "^out_time=" | tail -n 1)"
        echo "警告/错误行数: $(grep -c "" "$OUT/check/$name.decode.log")"
        head -n 8 "$OUT/check/$name.decode.log"
        ffmpeg -nostdin -hide_banner -v error -i "$f" -frames:v 1 -vf scale=640:-1 -q:v 3 -y "$OUT/check/$name.first.jpg" </dev/null >/dev/null 2>&1
        echo "第一帧存图: $(ls -l "$OUT/check/$name.first.jpg" 2>/dev/null | awk '{print $5" bytes"}')"
    done
    echo
    echo "### 4) 网关进程是否已退出、录像目录里还有没有被打开的文件"
    ps -eo pid,args | grep -E "edgefusion_gateway" | grep -v grep; echo "(进程列表结束)"
} > "$OUT/file_checks.txt" 2>&1
(cd "$R" && md5sum ./*.mp4 2>/dev/null) > "$OUT/recordings_md5.txt" || true
cat "$OUT/file_checks.txt"
