import csv
import re
import glob
import json
import os
import struct
import sys
from datetime import datetime

ev_root = sys.argv[1]
sys.path.insert(0, os.path.join(ev_root, 'scripts'))
import mp4_inspect as mi

MEDIA = r'D:\EdgeFusion_efrec01_media\2026-12-24_真源A_B'


def parse_dt(w):
    w = w[:12]
    if '.' not in w:
        w = w + '.000'
    return datetime.strptime('2026-12-24 ' + w, '%Y-%m-%d %H:%M:%S.%f')


def sample_durs(path, timescale):
    buf = open(path, 'rb').read()
    out = []
    cum = 0
    # walk top-level boxes like mp4_inspect.parse_fragments
    pos = 0
    while pos + 8 <= len(buf):
        sz = struct.unpack_from('>I', buf, pos)[0]
        bt = buf[pos+4:pos+8]
        hdr = 8
        if sz == 1:
            sz = struct.unpack_from('>Q', buf, pos+8)[0]
            hdr = 16
        elif sz == 0:
            sz = len(buf) - pos
        if sz < hdr:
            break
        me = min(pos + sz, len(buf))
        pos += sz
        if bt != b'moof':
            continue
        for tbt, ts, te in mi.read_boxes(buf, pos - me + (me - (pos - sz if False else 0)) if False else 0, 0):
            pass
    # simpler: replicate exact loop offsets using original style
    out = []
    cum = 0
    pos = 0
    while pos + 8 <= len(buf):
        sz = struct.unpack_from('>I', buf, pos)[0]
        bt = buf[pos+4:pos+8]
        hdr = 8
        if sz == 1:
            sz = struct.unpack_from('>Q', buf, pos+8)[0]
            hdr = 16
        elif sz == 0:
            sz = len(buf) - pos
        if sz < hdr:
            break
        box_pos = pos
        end_box = min(pos + sz, len(buf))
        pos += sz
        if bt != b'moof':
            continue
        for tbt, ts, te in mi.read_boxes(buf, box_pos + hdr, end_box):
            if tbt != b'traf':
                continue
            tfhd_def_dur = 0
            tfhd = mi.find_box(buf, ts, te, b'tfhd')
            if tfhd:
                s, e = tfhd
                flags = int.from_bytes(buf[s+1:s+4], 'big')
                off = s + 8
                if flags & 0x1:
                    off += 8
                if flags & 0x2:
                    off += 4
                if flags & 0x8:
                    tfhd_def_dur = struct.unpack_from('>I', buf, off)[0]
                    off += 4
            trun = mi.find_box(buf, ts, te, b'trun')
            if not trun:
                continue
            s, e = trun
            flags = int.from_bytes(buf[s+1:s+4], 'big')
            n = struct.unpack_from('>I', buf, s+4)[0]
            off = s + 8
            if flags & 0x1:
                off += 4
            if flags & 0x4:
                off += 4
            for _ in range(n):
                dur = tfhd_def_dur
                if flags & 0x100:
                    dur = struct.unpack_from('>I', buf, off)[0]
                    off += 4
                if flags & 0x200:
                    off += 4
                if flags & 0x400:
                    off += 4
                if flags & 0x800:
                    off += 4
                out.append((len(out), round(cum / timescale, 4), round(dur / timescale, 4)))
                cum += dur
    return out


def window_stats(rows, t0, t1):
    sel = [r for r in rows if t0 <= parse_dt(r['wall']) < t1]
    alive = [r for r in sel if r['gw_alive'] == '1']
    cur_counts = {}
    for r in alive:
        c = os.path.basename(r['cur_segment']) if r['cur_segment'] else ''
        cur_counts[c] = cur_counts.get(c, 0) + 1
    max_unch = 0
    cur_unch = 0
    longest_span = None
    st_wall = None
    best_start = None
    for r in alive:
        if r['snap_new'] == '1':
            if cur_unch > max_unch:
                max_unch = cur_unch
                best_start = (st_wall, r['wall'])
            cur_unch = 0
            st_wall = None
        else:
            if st_wall is None:
                st_wall = r['wall']
            cur_unch += 1
    if cur_unch > max_unch:
        max_unch = cur_unch
        best_start = (st_wall, alive[-1]['wall'] if alive else None)
    return {
        'window_s': round((t1 - t0).total_seconds(), 3),
        'first_wall': sel[0]['wall'] if sel else None,
        'last_wall': sel[-1]['wall'] if sel else None,
        'rows_total_incl_dead': len(sel),
        'gw_alive_rows': len(alive),
        'recording_true_rows': sum(1 for r in alive if r['recording'] == 'True'),
        'connected_true_rows': sum(1 for r in alive if r['connected'] == 'True'),
        'snap_new_1_rows': sum(1 for r in alive if r['snap_new'] == '1'),
        'distinct_snap_md5': len(set(r['snap_md5'] for r in alive if r['snap_md5'])),
        'max_consecutive_unchanged_rows': max_unch,
        'longest_unchanged_span_walls': list(best_start) if best_start else None,
        'cur_segment_counts': cur_counts,
    }


def size_trace_summary(rows, fname, t0, t1):
    target = None
    vals = []
    for r in rows:
        w = parse_dt(r['wall'])
        if not (t0 <= w <= t1):
            continue
        for item in r['files'].split():
            if ':' in item:
                fn, b = item.rsplit(':', 1)
                if os.path.basename(fn) == fname and b.isdigit():
                    vals.append((r['wall'], int(b)))
    if not vals:
        return None
    first_sz = vals[0][1]
    last_sz = vals[-1][1]
    # first time after t_mid (disconnect confirmed) where size exceeds value at t0
    return {
        'file': fname,
        'rows': len(vals),
        'size_at_first_row': first_sz,
        'size_at_last_row': last_sz,
        'distinct_sizes_count': len(set(v[1] for v in vals)),
        'first_wall': vals[0][0],
        'last_wall': vals[-1][0],
    }


out = {}
runs = [
    ('旧版_A', 'old_A'), ('旧版_B', 'old_B'), ('旧版_B2', 'old_B2'),
    ('候选版_A', 'cand_A'), ('候选版_B', 'cand_B')
]
for tag, label in runs:
    d = os.path.join(ev_root, tag)
    meta = json.load(open(os.path.join(d, 'meta.json'), encoding='utf-8'))
    events = [json.loads(l) for l in open(os.path.join(d, 'driver_events.jsonl'), encoding='utf-8') if l.strip()]
    evmap = {}
    for e in events:
        evmap.setdefault(e['ev'], []).append(e)
    rows = list(csv.DictReader(open(os.path.join(d, 'sample.csv'), encoding='utf-8')))
    idx = {x['file']: x for x in json.load(open(os.path.join(d, 'mp4_index.json'), encoding='utf-8'))}

    def ts_of(ev_name, idx_n=0, field='pc_wall'):
        lst = evmap.get(ev_name, [])
        if not lst:
            return None
        return parse_dt(lst[idx_n][field])

    # find open times from gateway.log
    glog = open(os.path.join(d, 'gateway.log'), encoding='utf-8', errors='replace').read().splitlines()
    open_lines = []
    for l in glog:
        if '新录像段:' in l:
            # [2026-12-24 16:48:06]
            tstr = l.split('[')[1].split(']')[0].split(' ')[1]
            fn = os.path.basename(l.split('新录像段: ')[1].strip())
            open_lines.append((fn, tstr))

    segs = []
    mp4_dir = os.path.join(MEDIA, label, 'recordings')
    for i, (fn, ot) in enumerate(open_lines):
        full = [fn for fn in os.listdir(mp4_dir) if fn == fn]
        path = os.path.join(mp4_dir, fn)
        info = idx.get(fn, {})
        ts = info.get('timescale', 90000)
        durs = sample_durs(path, ts)
        top5 = sorted(durs, key=lambda x: -x[2])[:5]
        gt2 = sum(1 for x in durs if x[2] > 2.0)
        # wall lifetime: open to next open or to sigint
        open_dt = datetime.strptime('2026-12-24 ' + ot, '%Y-%m-%d %H:%M:%S')
        if i + 1 < len(open_lines):
            close_dt = datetime.strptime('2026-12-24 ' + open_lines[i+1][1], '%Y-%m-%d %H:%M:%S')
            closed_by = 'next_segment'
        else:
            sig_e = evmap['gateway_sigint_sent'][0]
            close_dt = parse_dt(sig_e['pc_wall']).replace(microsecond=0)
            closed_by = 'sigint_stop'
        wall_life = (close_dt - open_dt).total_seconds()
        stts_dur = info.get('stts_media_duration_s')
        # decode logs
        fc = open(os.path.join(d, 'file_checks.txt'), encoding='utf-8', errors='replace').read()
        dec_info = None
        m_copy = re.search(re.escape(fn) + r'\s+rc=(\d+)\s+frame=(\d+)\s+out_time=(\S+)\s+size=(\d+)', fc)
        m_dec = re.search(r'### 3\) 完整解码 ' + re.escape(fn) + r'\nffmpeg 退出码 (\d+)\n解码帧数: frame=(\d+)\n解码时长\(媒体时间\): out_time=(\S+)\n警告/错误行数: (\d+)', fc)
        m_ls = re.search(r'-(?:rw|wx).*?\s(\S+ \S+) ' + re.escape(fn), fc)
        dec_info = {
            'copy_rc': int(m_copy.group(1)) if m_copy else None,
            'copy_frame': int(m_copy.group(2)) if m_copy else None,
            'copy_out_time': m_copy.group(3) if m_copy else None,
            'full_decode_rc': int(m_dec.group(1)) if m_dec else None,
            'full_decode_frames': int(m_dec.group(2)) if m_dec else None,
            'full_decode_out_time': m_dec.group(3) if m_dec else None,
            'decode_warn_count': int(m_dec.group(4)) if m_dec else None,
            'ls_mtime': m_ls.group(1) if m_ls else None,
        }
        segs.append({
            'file': fn,
            'size_bytes': info.get('size_bytes'),
            'open_wall_gw': ot,
            'closed_by': closed_by,
            'wall_open_to_next_open_or_stop_s': wall_life,
            'samples': info.get('stts_sample_count'),
            'media_duration_s': stts_dur,
            'media_div_wall_ratio': round(stts_dur / wall_life, 3) if (stts_dur and wall_life > 0) else None,
            'keyframe_count': info.get('keyframe_count'),
            'first_sample_is_key': info.get('first_sample_is_key'),
            'max_tfdt_step_deviation_s': info.get('max_tfdt_step_deviation_s'),
            'avg_sample_rate_per_s_by_wall': round(info['stts_sample_count'] / wall_life, 2) if wall_life > 0 else None,
            'dur_gt_2s_samples': gt2,
            'top5_sample_durations': top5,
            'decode_log_summary': dec_info,
        })

    sig_wall = parse_dt(evmap['gateway_sigint_sent'][0]['pc_wall'])
    wins = {}
    if meta['group'] == 'A':
        t_base = parse_dt(evmap['baseline_ok'][0]['pc_wall'])
        wins['baseline_30s_before_ok'] = window_stats(rows, t_base - __import__('datetime').timedelta(seconds=30), t_base)
        t_ack = parse_dt(evmap['A_source_stopped_ack'][0]['pc_wall'])
        t_rdy = parse_dt(evmap['T_ready_source_serving'][0]['pc_wall'])
        wins['A_outage_ack_to_ready'] = window_stats(rows, t_ack, t_rdy)
        # strict open_input reconnect wall from gateway.log last '视频流:'
        vs = [l for l in glog if '视频流:' in l]
        rec_tstr = vs[1].split('[')[1].split(']')[0].split(' ')[1]
        rec_dt = parse_dt(rec_tstr + '.000')
        wins['A_strict_reconnect_open_to_sigint'] = window_stats(rows, rec_dt, sig_wall)
        # open cur segment name during A post window
        seg_after_open = open_lines[2][0] if len(open_lines) > 2 else None
        # interrupted segment size trace from ack to sigint
        seg_cur_outage = os.path.basename(open_lines[1][0])
        # trace exact size at ack and last sample before sigint
        vals = []
        for r in rows:
            w = parse_dt(r['wall'])
            if t_ack - __import__('datetime').timedelta(seconds=5) <= w <= sig_wall:
                for item in r['files'].split():
                    if ':' in item:
                        f, b = item.rsplit(':', 1)
                        if os.path.basename(f) == seg_cur_outage and b.isdigit():
                            vals.append((r['wall'], int(b)))
        out[tag] = {
            'label': label, 'ver': meta['ver'], 'group': meta['group'], 'meta': {k: meta.get(k) for k in ['binary_md5', 'error_text']},
            'gw_pid': next((e.get('pid') for e in evmap.get('gateway_started', [])), None),
            'src_pids_A': {'before': evmap.get('A_source_stopped_ack', [{}])[0].get('before_pids'), 'new': evmap.get('A_new_sample_pid', [{}])[0].get('new_pids')},
            'baseline_ok_pc': evmap['baseline_ok'][0]['pc_wall'],
            'inject_cmd_pc': evmap.get('A_stop_cmd_begin', [{}])[0].get('pc_wall'),
            'source_stopped_ack_pc': evmap['A_source_stopped_ack'][0]['pc_wall'],
            'sigint_pc': evmap['gateway_sigint_sent'][0]['pc_wall'],
            'stop_result': evmap.get('gateway_stop_result'),
            'open_input_success_wall': [l.split('[')[1].split(']')[0].split(' ')[1] for l in vs],
            'windows': wins,
            'interrupted_segment': seg_cur_outage,
            'interrupted_seg_size_min_max_last5_before_sigint': [min(v[1] for v in vals), max(v[1] for v in vals), vals[-6:-1]],
            'segments': segs,
        }
    else:
        t_b0 = ts_of('B_wifi_disconnected_confirmed')
        t_bcmd = ts_of('B_wifi_disconnect_cmd')
        t_brest = ts_of('B_wifi_restore_cmd')
        t_trdy = ts_of('T_ready_wifi_and_rtsp_ok')
        b_cmd_ev = evmap['B_wifi_disconnect_cmd'][0]
        b_pre = b_cmd_ev.get('sample_pid_pre')
        end_pids = evmap.get('B_injection_summary_raw', [{}])[0]
        wins['B_outage_confirmed_to_restore_cmd'] = window_stats(rows, t_b0, t_brest)
        wins['B_restore_to_sigint_T_ready_or_fallback'] = window_stats(rows, t_trdy if t_trdy else parse_dt(evmap['B_post_observe_begin'][0]['pc_wall']), sig_wall)
        # segment that was open at disconnect: cur_segment most common during outage
        out_seg = max(out_seg_k for out_seg_k in [k for k in [next(iter(wins['B_outage_confirmed_to_restore_cmd']['cur_segment_counts'].items()))[0]]] if True)
        vals = []
        for r in rows:
            w = parse_dt(r['wall'])
            if t_b0 <= w <= sig_wall:
                for item in r['files'].split():
                    if ':' in item:
                        f, b = item.rsplit(':', 1)
                        if os.path.basename(f) == out_seg and b.isdigit():
                            vals.append((r['wall'], int(b)))
        # when did segment size first change after t_b0?
        changes = []
        prev = vals[0][1] if vals else None
        for w, b in vals:
            if b != prev:
                changes.append((w, b))
                prev = b
        out[tag] = {
            'label': label, 'ver': meta['ver'], 'group': meta['group'], 'meta': {k: meta.get(k) for k in ['binary_md5', 'error_text']},
            'gw_pid': next((e.get('pid') for e in evmap.get('gateway_started', [])), None),
            'sample_pid_pre': b_pre,
            'sample_pid_end': end_pids.get('sample_pid_end'),
            'disconnect_confirmed_pc': evmap['B_wifi_disconnected_confirmed'][0]['pc_wall'],
            'restore_cmd_pc': evmap['B_wifi_restore_cmd'][0]['pc_wall'],
            't_ready_pc': evmap.get('T_ready_wifi_and_rtsp_ok', [{}])[0].get('pc_wall'),
            'sigint_pc': evmap['gateway_sigint_sent'][0]['pc_wall'],
            'stop_result': evmap.get('gateway_stop_result'),
            'open_input_success_wall': [l.split('[')[1].split(']')[0].split(' ')[1] for l in [l for l in glog if '视频流:' in l]],
            'windows': wins,
            'interrupted_segment': out_seg,
            'interrupted_seg_size_changes_during_outage_and_after': {
                'initial_size': vals[0][1] if vals else None,
                'change_points_count': len(changes),
                'first_8_change_points': changes[:8],
                'last_4_change_points': changes[-4:],
            },
            'segments': segs,
        }

json.dump(out, open(os.path.join(ev_root, '跨组统一对比指标.json'), 'w', encoding='utf-8'), ensure_ascii=False, indent=2)

# Fix the truncated window_end_sigint_wall field in 新旧A组统一窗口指标.json
pA = os.path.join(ev_root, '新旧A组统一窗口指标.json')
if os.path.exists(pA):
    ja = json.load(open(pA, encoding='utf-8'))
    for k, v in ja.items():
        if isinstance(v, dict) and v.get('window_end_sigint_wall') == '2026-12-24 ':
            # derive from label group sigint event
            label = 'old_A' if '旧版' in k or 'old' in k.lower() else 'cand_A'
            evs = [json.loads(l) for l in open(os.path.join(ev_root, label if label in ('old_A','cand_A') else label, 'driver_events.jsonl'), encoding='utf-8')] if os.path.isdir(os.path.join(ev_root, label)) else []
            if label == 'old_A':
                d2 = os.path.join(ev_root, '旧版_A')
            else:
                d2 = os.path.join(ev_root, '候选版_A')
            evs = [json.loads(l) for l in open(os.path.join(d2, 'driver_events.jsonl'), encoding='utf-8') if l.strip()]
            sig = [e for e in evs if e['ev'] == 'gateway_sigint_sent'][0]
            v['window_end_sigint_wall'] = sig['pc_wall']
            v['window_end_sigint_wall_fixed_note'] = '由原始 driver_events.jsonl gateway_sigint_sent.pc_wall 修正原截断字符串，其他数值未改'
    json.dump(ja, open(pA, 'w', encoding='utf-8'), ensure_ascii=False, indent=2)

for tag, v in out.items():
    print('====', tag, 'gw_pid=', v['gw_pid'], 'open_input_walls=', v['open_input_success_wall'])
    for wk, wv in v['windows'].items():
        print('  win', wk, 'alive=', wv['gw_alive_rows'], 'recT=', wv['recording_true_rows'], 'connT=', wv['connected_true_rows'], 'snap_new=', wv['snap_new_1_rows'], 'md5=', wv['distinct_snap_md5'], 'max_unch=', wv['max_consecutive_unchanged_rows'], 'cur=', wv['cur_segment_counts'])
    if 'interrupted_seg_size_min_max_last5_before_sigint' in v:
        print('  interrupted seg size min/max/last5:', v['interrupted_seg_size_min_max_last5_before_sigint'])
    else:
        print('  interrupted seg changes:', v['interrupted_seg_size_changes_during_outage_and_after'])
    for s in v['segments']:
        print('  seg', s['file'], 'wall=', s['wall_open_to_next_open_or_stop_s'], 'media=', s['media_duration_s'], 'ratio=', s['media_div_wall_ratio'], 'samples=', s['samples'], 'keys=', s['keyframe_count'], 'top1dur=', s['top5_sample_durations'][0] if s['top5_sample_durations'] else None, 'gt2s=', s['dur_gt_2s_samples'], 'dec=', s['decode_log_summary'])
