#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""EF-REC-01 真源实验每秒采样器（在 IMX6ULL 上运行，不修改被测网关）。
用法: python3 truesrc_sample.py <out_dir> <gateway_pid_file> <stop_file> <rec_dir>
"""
import csv
import hashlib
import json
import os
import sys
import time
import urllib.request

out_dir, pid_file, stop_file, rec_dir = sys.argv[1:5]
SNAP_DIR = os.path.join(out_dir, 'snap')
os.makedirs(SNAP_DIR, exist_ok=True)


def http_get(url, timeout=2.0):
    return urllib.request.urlopen(url, timeout=timeout).read()


def uptime_s():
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
    out = []
    try:
        names = sorted(n for n in os.listdir(rec_dir) if n.endswith('.mp4'))
    except OSError:
        return out
    for n in names:
        try:
            out.append((n, os.path.getsize(os.path.join(rec_dir, n))))
        except OSError:
            out.append((n, -1))
    return out


def open_segments(pid):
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
        if target.startswith(rec_dir.rstrip('/') + '/') and target.endswith('.mp4'):
            names.add(os.path.basename(target))
    return sorted(names)


def main():
    csv_f = open(os.path.join(out_dir, 'sample.csv'), 'w', newline='', buffering=1)
    w = csv.writer(csv_f)
    w.writerow(['t', 'uptime', 'wall', 'gw_alive', 'connected', 'recording', 'cur_segment',
                'files', 'open_fds', 'status_err', 'snap_md5', 'snap_bytes', 'snap_new', 'snap_err'])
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
        gw_alive = 1 if pid else 0
        status_err = snap_err = ''
        connected = recording = cur_segment = ''
        try:
            raw = http_get('http://127.0.0.1:8080/api/status')
            txt = raw.decode(errors='replace')
            raw_f.write('%s\t%s\n' % (up, txt))
            stream = json.loads(txt).get('stream', {})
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
        w.writerow(['%.3f' % t, up, wall, gw_alive, connected, recording, cur_segment,
                    ' '.join('%s:%d' % kv for kv in segment_files()),
                    ' '.join(open_segments(pid)), status_err, snap_md5, snap_bytes, snap_new, snap_err])


if __name__ == '__main__':
    main()
