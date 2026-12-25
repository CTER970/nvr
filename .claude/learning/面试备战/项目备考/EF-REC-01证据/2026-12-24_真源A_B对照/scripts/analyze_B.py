import csv
import json
import os
import re
import sys
from collections import Counter
from datetime import datetime

d = sys.argv[1]
events = []
with open(os.path.join(d, 'driver_events.jsonl'), encoding='utf-8') as f:
    for line in f:
        if line.strip():
            events.append(json.loads(line))


def ev_time(name):
    for e in events:
        if e.get('ev') == name:
            return datetime.strptime('2026-12-24 ' + e['pc_wall'][:12], '%Y-%m-%d %H:%M:%S.%f')
    return None


def parse_wall(w):
    return datetime.strptime('2026-12-24 ' + w[:12], '%Y-%m-%d %H:%M:%S.%f')


with open(os.path.join(d, 'sample.csv'), encoding='utf-8') as f:
    rows = list(csv.DictReader(f))

t_dis = ev_time('B_wifi_disconnected_confirmed')
t_rec_cmd = ev_time('B_wifi_restore_cmd')
t_ready = ev_time('T_ready_wifi_and_rtsp_ok')
t_obs_begin = ev_time('B_post_observe_begin')
t_sigint = ev_time('gateway_sigint_sent')


def stats_between(t0, t1):
    sel = [r for r in rows if t0 <= parse_wall(r['wall']) < t1]
    if not sel:
        return {'rows': 0}
    alive = [r for r in sel if r['gw_alive'] == '1']
    a = alive if alive else sel
    md5s = Counter(r['snap_md5'] for r in a if r['snap_md5'])
    # longest run without a new snapshot md5
    max_gap = 0
    cur = 0
    prev = None
    for r in a:
        m = r['snap_md5']
        if prev is not None and m == prev:
            cur += 1
        else:
            cur = 0
        max_gap = max(max_gap, cur)
        prev = m
    segs = Counter(r['cur_segment'] for r in alive)
    sizes = []
    for r in alive:
        try:
            # files column format check below
            pass
        except Exception:
            pass
    return {
        'window_s': round((t1 - t0).total_seconds(), 1),
        'first_wall': sel[0]['wall'], 'last_wall': sel[-1]['wall'],
        'rows': len(sel), 'gw_alive_rows': len(alive),
        'recording_true_rows': sum(1 for r in alive if r['recording'] == 'True'),
        'connected_true_rows': sum(1 for r in alive if r['connected'] == 'True'),
        'snap_new_rows': sum(1 for r in a if r['snap_new'] == 'True' or r['snap_new'] == '1'),
        'distinct_snap_md5': len(md5s),
        'max_consecutive_unchanged_rows': max_gap,
        'cur_segment_counts': dict(segs),
        'open_fds_nonempty_rows': sum(1 for r in alive if r.get('open_fds')),
    }


glog = open(os.path.join(d, 'gateway.log'), encoding='utf-8', errors='replace').read().splitlines()
serr = open(os.path.join(d, 'stderr.log'), encoding='utf-8', errors='replace').read().splitlines() if os.path.exists(os.path.join(d, 'stderr.log')) else []
open_in = [l for l in glog if '视频流:' in l]
av_eof = [l for l in glog if 'av_read_frame' in l]
wf = [l for l in glog if '写帧失败' in l]
wre = [l for l in glog if '录像写错误过多' in l]
open_fail = [l for l in glog if '拉流失败' in l or '连接失败' in l]
end_sess = [l for l in glog if '输入会话结束' in l]
new_seg = [l for l in glog if '新录像段:' in l]
dts_err = [l for l in serr if 'non monotonically increasing dts' in l]
invalid_pts = [l for l in serr if 'Invalid pts' in l]

meta = json.load(open(os.path.join(d, 'meta.json'), encoding='utf-8'))
stop_evs = [e for e in events if e['ev'] == 'gateway_stop_result']

out = {
    'label': meta.get('label'),
    'ver': meta.get('ver'),
    'sample_pid_pre_b': meta.get('sample_pid_pre_b'),
    'sample_pid_end_b': meta.get('sample_pid_end_b'),
    'sample_pid_same': meta.get('sample_pid_pre_b') == meta.get('sample_pid_end_b'),
    'b_disconnect_method': meta.get('b_disconnect_method'),
    'times_pc': {
        'disconnect_confirmed': t_dis.strftime('%H:%M:%S.%f')[:-3] if t_dis else None,
        'restore_cmd': t_rec_cmd.strftime('%H:%M:%S.%f')[:-3] if t_rec_cmd else None,
        't_ready_source_ok': t_ready.strftime('%H:%M:%S.%f')[:-3] if t_ready else None,
        'post_observe_begin': t_obs_begin.strftime('%H:%M:%S.%f')[:-3] if t_obs_begin else None,
        'sigint_sent': t_sigint.strftime('%H:%M:%S.%f')[:-3] if t_sigint else None,
    },
    'outage_60s_stats': stats_between(t_dis, t_rec_cmd) if (t_dis and t_rec_cmd) else {},
    'post_ready_stats': stats_between(t_ready, t_sigint) if (t_ready and t_sigint) else (stats_between(t_obs_begin, t_sigint) if (t_obs_begin and t_sigint) else {}),
    'counts': {
        '视频流_open_input': len(open_in), '视频流行': open_in,
        'av_read_frame': len(av_eof), 'av_read_frame_lines': av_eof,
        '写帧失败': len(wf), '写帧失败_first_last': (wf[0], wf[-1]) if wf else None,
        '写错重连': len(wre), '写错重连_lines': wre,
        '连接失败相关': len(open_fail), '连接失败相关_lines': open_fail[:5],
        '输入会话结束': len(end_sess),
        '新录像段': len(new_seg), '新录像段_lines': new_seg,
        'DTS非递增_stderr': len(dts_err), 'DTS非递增_首末': (dts_err[0], dts_err[-1]) if dts_err else None,
        'Invalid_pts_stderr': len(invalid_pts), 'Invalid_pts_lines': invalid_pts[:5],
    },
    'gateway_stop_stages': stop_evs,
    'error_text': meta.get('error_text'),
    'pull_and_cleanup_verified': meta.get('board_run_dir_cleaned') if 'board_run_dir_cleaned' in meta else None,
}
with open(os.path.join(d, 'B分析摘要.json'), 'w', encoding='utf-8') as f:
    json.dump(out, f, ensure_ascii=False, indent=2)
print(json.dumps(out, ensure_ascii=False, indent=2))
