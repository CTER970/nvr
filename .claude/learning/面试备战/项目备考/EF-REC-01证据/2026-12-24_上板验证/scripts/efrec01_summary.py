#!/usr/bin/env python3
"""EF-REC-01 一轮证据的汇总（在电脑上运行，只读一个轮次的证据目录）

用法: python -I efrec01_summary.py <轮次证据目录>
输出一段文字: 事件时刻、状态翻转、旧段的打开与大小变化、日志计数、快照是否变化、文件清单。
时刻统一用板子的开机秒数（events.txt 和 sample.csv 的 uptime 列）；网关日志只有墙钟，按秒对齐。
"""
import csv
import io
import os
import re
import sys


def rd(name):
    try:
        return io.open(os.path.join(d, name), encoding='utf-8', errors='replace').read()
    except OSError:
        return ''


def wall_s(w):
    """墙钟 HH:MM:SS(.mmm) -> 当天秒数"""
    h, m, s = w.split(':')
    return int(h) * 3600 + int(m) * 60 + float(s)


d = sys.argv[1]
sys.stdout.reconfigure(encoding='utf-8')

# ---- 事件 ----
E = {}
for l in rd('events.txt').splitlines():
    m = re.match(r'([\d.]+) (\S+) (\S+) (.*)', l)
    if m:
        E.setdefault(m.group(4).split()[0], (float(m.group(1)), m.group(3), m.group(4)))
print('== 事件（开机秒 / 墙钟）')
for k, (up, wall, msg) in E.items():
    print('  %-9.2f %s  %s' % (up, wall, msg))

# ---- 采样 ----
rows = list(csv.DictReader(io.StringIO(rd('sample.csv'))))
for r in rows:
    r['up'] = float(r['uptime'])
    r['sizes'] = dict(x.rsplit(':', 1) for x in r['files'].split() if ':' in x)
    r['sizes'] = {k: int(v) for k, v in r['sizes'].items()}
    r['fds'] = r['open_fds'].split()
    r['wallf'] = wall_s(r['wall'])
print('采样行数 %d（每秒一行）' % len(rows))

stop_up = E['stop_source'][0]
ready_up = E['source_ready_again'][0]
at_stop = [r for r in rows if r['up'] <= stop_up][-1]
old_segs = at_stop['fds']
print('\n== 停源那一刻（开机秒 %.2f）网关正开着的段: %s' % (stop_up, ' '.join(old_segs) or '（无）'))

# ---- 状态翻转 ----
print('\n== 状态采样里发生变化的那几秒（开机秒 / 墙钟 / 连接 / 录制 / 当前段 / 正开着的段）')
prev = None
for r in rows:
    key = (r['connected'], r['recording'], r['cur_segment'], tuple(r['fds']))
    if key != prev:
        print('  %9.2f %s  connected=%-5s recording=%-5s cur=%s  open=[%s]' % (
            r['up'], r['wall'][:8], r['connected'], r['recording'],
            os.path.basename(r['cur_segment']) or r['cur_segment'], ' '.join(os.path.basename(x) for x in r['fds'])))
        prev = key
last = rows[-1]
print('  %9.2f %s  （最后一行）connected=%s recording=%s cur=%s  open=[%s]' % (
    last['up'], last['wall'][:8], last['connected'], last['recording'],
    os.path.basename(last['cur_segment']) or last['cur_segment'], ' '.join(os.path.basename(x) for x in last['fds'])))

# ---- 断流发现、旧段 ----
disc = [r for r in rows if r['up'] > stop_up and r['connected'] == 'False']
if disc:
    print('\n== 网关确认断流: 停源后 %.1f 秒（开机秒 %.2f，墙钟 %s）第一次采到 connected=false' % (
        disc[0]['up'] - stop_up, disc[0]['up'], disc[0]['wall'][:8]))
    print('   此刻 recording=%s，正开着的段=[%s]' % (
        disc[0]['recording'], ' '.join(os.path.basename(x) for x in disc[0]['fds'])))
    for seg in old_segs:
        still = [r for r in rows if r['up'] >= disc[0]['up'] and seg in r['fds']]
        grown = [r for r in still if r['sizes'].get(seg, -1) > disc[0]['sizes'].get(seg, -1)]
        lastg = grown[-1] if grown else None
        print('   旧段 %s: 确认断流后仍被网关打开的时长 %.0f 秒（到 %s 或采样结束）%s' % (
            seg, (still[-1]['up'] - disc[0]['up']) if still else 0,
            ('%.2f' % still[-1]['up']) if still else '-',
            ('，期间大小从 %d 长到 %d，最后一次变大的时刻 %.2f' % (
                disc[0]['sizes'].get(seg, -1), lastg['sizes'].get(seg, -1), lastg['up'])) if lastg else '，之后大小没再变'))
else:
    print('\n== 停源之后没有采到 connected=false')

# ---- 恢复 ----
reconn = [r for r in rows if r['up'] > ready_up and r['connected'] == 'True']
if reconn:
    newf = [r for r in rows if r['up'] > ready_up and any(f not in old_segs for f in r['fds'])]
    print('\n== 恢复: 源重新就绪（开机秒 %.2f）后 %.1f 秒重新连上' % (ready_up, reconn[0]['up'] - ready_up))
    if newf:
        r0 = newf[0]
        big = [r for r in newf if r['sizes'].get([f for f in r['fds'] if f not in old_segs][0], 0) > 4096]
        print('   源就绪后 %.1f 秒出现新的段文件 %s（首个超过 4KB 的采样: 源就绪后 %s 秒，大小 %s）' % (
            r0['up'] - ready_up, ' '.join(f for f in r0['fds'] if f not in old_segs),
            ('%.1f' % (big[0]['up'] - ready_up)) if big else '未出现',
            big[0]['sizes'].get([f for f in big[0]['fds'] if f not in old_segs][0]) if big else '-'))
    else:
        print('   源就绪后没有出现新的段文件')
    print('   重新连上那一刻 recording=%s cur=%s' % (
        reconn[0]['recording'], os.path.basename(reconn[0]['cur_segment']) or reconn[0]['cur_segment']))

# ---- 快照 ----
print('\n== 预览快照（内容变了才记为一次新图）')
chg = [r for r in rows if r['snap_new'] == '1']
before = [r for r in chg if r['up'] <= stop_up]
print('   停源前最后一张新图: 开机秒 %s；停源前共 %d 张新图' % (
    ('%.2f' % before[-1]['up']) if before else '-', len(before)))
run = best = 0
for r in rows:
    run = run + 1 if r['snap_new'] == '0' else 0
    best = max(best, run)
tail0 = 0
for r in reversed(rows):
    if r['snap_new'] == '0':
        tail0 += 1
    else:
        break
if reconn:
    after = [r for r in chg if r['up'] >= reconn[0]['up']]
    print('   网关重新连上（开机秒 %.2f）之后: 新图 %d 张%s' % (
        reconn[0]['up'], len(after),
        ('，第一张在连上后 %.1f 秒（%s）' % (after[0]['up'] - reconn[0]['up'], after[0]['snap_md5'])) if after else ''))
print('   连续「内容和上一秒相同」的最长一段: %d 秒；采样最后连续相同: %d 秒' % (best, tail0))
print('   取不到快照的采样行数: %d' % sum(1 for r in rows if r['snap_err']))

# ---- 日志计数 ----
g = rd('gateway.log').splitlines()
s = rd('stdout.log').splitlines()


def cnt(lines, pat):
    return sum(1 for l in lines if re.search(pat, l))


print('\n== 网关日志 gateway.log（%d 行）' % len(g))
for label, pat in [('写帧失败', r'写帧失败'), ('录像写错误过多→重连', r'录像写错误过多'),
                   ('拉流失败（打不开流，含断流期间的重试）', r'拉流失败'), ('休眠后重连', r'休眠 \d+ 秒后重连'),
                   ('av_read_frame 失败（网关确认断流）', r'av_read_frame'), ('新录像段', r'新录像段'),
                   ('输入会话结束、封口', r'输入会话结束')]:
    print('   %-34s %d' % (label, cnt(g, pat)))
print('   新录像段的时间: ' + '; '.join(l[1:20] + ' ' + os.path.basename(l.split('新录像段: ')[-1]) for l in g if '新录像段' in l))
print('   av_read_frame 失败的时间: ' + '; '.join(l[1:20] for l in g if 'av_read_frame' in l))
print('== 标准输出 stdout.log（%d 行，FFmpeg 库自己的提示在这里）' % len(s))
for label, pat in [('Invalid pts（预览编码器拒收）', r'invalid pts', ),
                   ('时间戳未设置（包没有时间戳）', r'Timestamps are unset'),
                   ('非单调递减的时间戳被封装器拒绝', r'non monotonically increasing')]:
    print('   %-34s %d' % (label, cnt(s, pat) if 'pts' not in pat else sum(1 for l in s if re.search(pat, l, re.I))))
