#!/usr/bin/env python3
"""EF-REC-01 上板验证的采样器，在 IMX6ULL 上运行，每秒采一行，直到停止标记文件出现。

用法: python3 efrec01_sample.py <输出目录> <网关 pid 文件> <停止标记文件>
产物:
  sample.csv        每秒一行: 单调秒、墙钟、连接、录制、当前段名、各段大小、网关正开着的段文件、快照摘要
  status_raw.jsonl  每秒的 /api/status 原文
  snap/             快照内容有变化的那些秒的原图（文件名: 序号_秒_摘要.jpg）
"""
import csv
import hashlib
import json
import os
import sys
import time
import urllib.request

out_dir, pid_file, stop_file = sys.argv[1], sys.argv[2], sys.argv[3]
REC_DIR = '/root/edgefusion/gateway/recordings_testsrc'
SNAP_DIR = os.path.join(out_dir, 'snap')
os.makedirs(SNAP_DIR, exist_ok=True)


def http_get(url, timeout=2.0):
    return urllib.request.urlopen(url, timeout=timeout).read()


def uptime_s():
    """开机以来的秒数（和驱动脚本记事件用的是同一个时钟）"""
    with open('/proc/uptime') as f:
        return f.read().split()[0]


def gateway_pid():
    try:
        with open(pid_file) as f:
            pid = f.read().strip()
    except OSError:
        return ''
    return pid if pid and os.path.isdir('/proc/' + pid) else ''


def segment_files():
    """录像目录里的段文件名和字节数；目录读不了时返回空表"""
    out = []
    try:
        names = sorted(n for n in os.listdir(REC_DIR) if n.endswith('.mp4'))
    except OSError:
        return out
    for n in names:
        try:
            out.append((n, os.path.getsize(os.path.join(REC_DIR, n))))
        except OSError:
            out.append((n, -1))
    return out


def open_segments(pid):
    """网关进程此刻打开着的段文件名（读 /proc/<pid>/fd 里的符号链接）"""
    names = set()
    if not pid:
        return []
    fd_dir = '/proc/%s/fd' % pid
    try:
        fds = os.listdir(fd_dir)
    except OSError:
        return []
    for fd in fds:
        try:
            target = os.readlink(os.path.join(fd_dir, fd))
        except OSError:
            continue
        if target.startswith(REC_DIR + '/'):
            names.add(os.path.basename(target))
    return sorted(names)


def main():
    csv_f = open(os.path.join(out_dir, 'sample.csv'), 'w', newline='', buffering=1)
    w = csv.writer(csv_f)
    w.writerow(['t', 'uptime', 'wall', 'connected', 'recording', 'cur_segment', 'files', 'open_fds',
                'status_err', 'snap_md5', 'snap_bytes', 'snap_new', 'snap_err'])
    raw_f = open(os.path.join(out_dir, 'status_raw.jsonl'), 'w', buffering=1)
    last_md5 = None
    t_start = time.monotonic()
    n = 0
    while not os.path.exists(stop_file):
        n += 1
        delay = n * 1.0 - (time.monotonic() - t_start)
        if delay > 0:
            time.sleep(delay)
        t = time.monotonic() - t_start
        up = uptime_s()
        wall = time.strftime('%H:%M:%S') + '.%03d' % (int(time.time() * 1000) % 1000)
        pid = gateway_pid()
        status_err = snap_err = ''
        connected = recording = cur_segment = ''
        try:
            raw = http_get('http://127.0.0.1:8080/api/status')
            raw_f.write('%s\t%s\n' % (up, raw.decode(errors='replace')))
            stream = json.loads(raw.decode()).get('stream', {})
            connected = stream.get('connected')
            recording = stream.get('recording')
            cur_segment = stream.get('cur_segment')
        except Exception as e:
            status_err = repr(e)[:80]
        snap_md5 = snap_bytes = snap_new = ''
        try:
            data = http_get('http://127.0.0.1:8080/api/snapshot')
            snap_md5 = hashlib.md5(data).hexdigest()[:12]
            snap_bytes = len(data)
            snap_new = 0 if snap_md5 == last_md5 else 1
            if snap_new:
                with open(os.path.join(SNAP_DIR, '%06d_%s_%s.jpg' % (n, up, snap_md5)), 'wb') as f:
                    f.write(data)
            last_md5 = snap_md5
        except Exception as e:
            snap_err = repr(e)[:80]
        w.writerow(['%.3f' % t, up, wall, connected, recording, cur_segment,
                    ' '.join('%s:%d' % kv for kv in segment_files()),
                    ' '.join(open_segments(pid)), status_err, snap_md5, snap_bytes, snap_new, snap_err])


if __name__ == '__main__':
    main()
