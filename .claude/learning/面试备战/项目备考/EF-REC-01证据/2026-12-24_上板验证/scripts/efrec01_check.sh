#!/bin/bash
# EF-REC-01 一轮跑完后的文件检查（在 IMX6ULL 上运行）
#   用法: bash efrec01_check.sh <输出目录> [要完整解码的段文件名...]
# 做三件事，结果写进 <输出目录>/file_checks.txt：
#   1) 段文件清单；2) 每段帧数（-c copy，不解码，很快）；3) 对点名的段做完整解码并抽第一帧存图
# 不改录像目录里的任何文件。
set -u
OUT=${1:?outdir}; shift
G=/root/edgefusion/gateway; R=$G/recordings_testsrc
mkdir -p "$OUT/check"
{
    echo "### 1) 段文件清单 ($(date '+%F %T'))"
    ls -l --full-time "$R"
    echo
    echo "### 2) 每段帧数（ffmpeg -c copy -f null，不解码）"
    for f in "$R"/*.mp4; do
        [ -f "$f" ] || continue
        n=$(ffmpeg -nostdin -loglevel info -i "$f" -c copy -f null - </dev/null 2>&1 | tr '\r' '\n' | grep -o -E "^frame= *[0-9]+" | tail -n 1)
        echo "$(basename "$f")  ${n:-无帧数输出}  $(stat -c %s "$f") bytes"
    done
    for name in "$@"; do
        f="$R/$name"
        echo
        echo "### 3) 完整解码 $name"
        if [ ! -f "$f" ]; then echo "文件不存在"; continue; fi
        ffmpeg -nostdin -hide_banner -v warning -i "$f" -f null - -progress "$OUT/check/$name.prog" </dev/null >"$OUT/check/$name.decode.log" 2>&1
        echo "ffmpeg 退出码 $?"
        echo "解码帧数: $(tr '\r' '\n' < "$OUT/check/$name.prog" | grep -E "^frame=" | tail -n 1)"
        echo "解码时长(媒体时间): $(tr '\r' '\n' < "$OUT/check/$name.prog" | grep -E "^out_time=" | tail -n 1)"
        echo "警告/错误行数: $(grep -c "" "$OUT/check/$name.decode.log")"
        head -n 6 "$OUT/check/$name.decode.log"
        ffmpeg -nostdin -hide_banner -v error -i "$f" -frames:v 1 -vf scale=640:-1 -q:v 3 -y "$OUT/check/$name.first.jpg" </dev/null >/dev/null 2>&1
        echo "第一帧存图: $(ls -l "$OUT/check/$name.first.jpg" 2>/dev/null | awk '{print $5" bytes"}')"
    done
    echo
    echo "### 网关进程是否已退出、录像目录里还有没有被打开的文件"
    ps -eo pid,args | grep -E "edgefusion_gateway" | grep -v grep; echo "(进程列表结束)"
} > "$OUT/file_checks.txt" 2>&1
cat "$OUT/file_checks.txt"
