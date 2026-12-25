#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""分析单轮真源证据目录，输出分析摘要.json 并打印关键数字（只做统计，不改原始证据）。
用法: python analyze_run.py <repo_group_dir>
"""
import csv
import json
import os
import re
import sys
from datetime import datetime


def lines_with_no(path):
    if not os.path.exists(path):
        return []
    out = []
    with open(path, 'r', encoding='utf-8', errors='replace') as f:
        for i, ln in enumerate(f, 1):
            out.append((i, ln.rstrip('\r\n')))
    return out


def hms_to_s(hms):
    try:
        h, m, s = hms.split(':')
        return int(h) * 3600 + int(m) * 60 + float(s)
    except Exception:
        return None


def log_ts_s(line):
    m = re.search(r'\[(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})\]', line)
    if not m:
        return None
    try:
        return datetime.strptime(m.group(1), '%Y-%m-%d %H:%M:%S').timestamp()
    except Exception:
        return None


def main():
    d = sys.argv[1]
    evs = []
    ev_path = os.path.join(d, 'driver_events.jsonl')
    if os.path.exists(ev_path):
        for ln in open(ev_path, encoding='utf-8'):
            try:
                evs.append(json.loads(ln))
            except Exception:
                pass

    def first_ev(name):
        for e in evs:
            if e.get('ev') == name:
                return e
        return None

    g = lines_with_no(os.path.join(d, 'gateway.log'))
    se = lines_with_no(os.path.join(d, 'stderr.log'))
    so = lines_with_no(os.path.join(d, 'stdout.log'))

    def grep_ls(items, pat):
        return [(n, l) for n, l in items if pat in l]

    segs = grep_ls(g, '新录像段:')
    rf = grep_ls(g, 'av_read_frame:')
    wf = grep_ls(g, '写帧失败')
    wer = grep_ls(g, '录像写错误过多')
    conn_fail = grep_ls(g, '拉流失败')
    sleep_re = grep_ls(g, '秒后重连')
    seal = grep_ls(g, '输入会话结束')
    clean_del = grep_ls(g, '删除旧录像')

    dts_se = grep_ls(se, 'non monotonically increasing dts')
    dts_so = grep_ls(so, 'non monotonically increasing dts')
    inv_se = grep_ls(se, 'Invalid pts')
    inv_so = grep_ls(so, 'Invalid pts')

    # 写错重连间隔（gateway.log 相邻两行 录像写错误过多 的秒差）
    wer_ts = [log_ts_s(l) for _, l in wer if log_ts_s(l) is not None]
    wer_gaps = [round(wer_ts[i + 1] - wer_ts[i], 2) for i in range(len(wer_ts) - 1)]
    wer_seconds_span = (round(wer_ts[-1] - wer_ts[0], 1) if len(wer_ts) >= 2 else 0)

    # 注入时刻在 gateway.log 的秒
    inj_ev = first_ev('A_stop_cmd_begin') or first_ev('B_wifi_disconnect_cmd')
    base_ev = first_ev('baseline_ok')
    ready_ev = first_ev('T_ready_source_serving') or first_ev('T_ready_wifi_and_rtsp_ok')
    stop_gw_ev = first_ev('gateway_sigint_sent')

    # 写失败分阶段统计：baseline（baseline_ok 之前）、injection_to_ready（baseline_ok 到 ready）、post_ready（ready 之后）
    t_base = log_ts_s('[' + str(base_ev.get('wall_gw', '')) + ']') if base_ev else None
    # 用 gateway.log 第一条时间戳做相对秒轴更稳：以 gateway.log 首行秒为 0 点
    g0_ts = log_ts_s(g[0][1]) if g else None

    # 采样 CSV 统计
    rows = []
    sp = os.path.join(d, 'sample.csv')
    if os.path.exists(sp):
        with open(sp, encoding='utf-8', errors='replace', newline='') as f:
            rows = list(csv.DictReader(f))

    def up_of(ev):
        return float(ev['board_uptime']) if ev and ev.get('board_uptime') is not None else None

    up_ready = up_of(ready_ev)
    up_inj = None
    # 注入起点对应的 board uptime 优先用 source_stopped_ack / disconnected_confirmed 的事件字段
    ack_ev = first_ev('A_source_stopped_ack') or first_ev('B_wifi_disconnected_confirmed')
    up_ack = up_of(ack_ev)
    up_base = None
    if base_ev:
        # baseline_ok 事件本身记了 open_age_s，往前推 open_age 是开段 uptime，记录精确基线点用紧随的 CSV 行
        pass

    # 以 gateway.log 时间戳定位注入点：找第一条 av_read_frame 的时间戳或从 events 里取 board_uptime
    post_rows = [r for r in rows if up_ready is not None and r.get('uptime') and float(r['uptime']) >= up_ready]
    all_ok_rows = [r for r in rows if r.get('status_err') == '' and r.get('gw_alive') == '1']

    def seg_window_stats(rsub):
        if not rsub:
            return {}
        md5s = set(r['snap_md5'] for r in rsub if r.get('snap_md5'))
        snew = sum(1 for r in rsub if r.get('snap_new') == '1')
        rec_t = sum(1 for r in rsub if r.get('recording') == 'True')
        con_t = sum(1 for r in rsub if r.get('connected') == 'True')
        cur_segs = {}
        for r in rsub:
            cs = r.get('cur_segment') or ''
            cur_segs[cs] = cur_segs.get(cs, 0) + 1
        # 最长连续未更新秒数
        run0 = max0 = 0
        for r in rsub:
            if r.get('snap_new') == '0':
                run0 += 1
                if run0 > max0:
                    max0 = run0
            else:
                run0 = 0
        last_open = (rsub[-1].get('open_fds') or '').split()
        return {
            'rows': len(rsub), 'recording_true_rows': rec_t, 'connected_true_rows': con_t,
            'snap_new_rows': snew, 'distinct_snap_md5': len(md5s), 'longest_no_snap_change_s': max0,
            'cur_segment_counts': cur_segs, 'last_row_open_fds': last_open,
            'first_wall': rsub[0].get('wall'), 'last_wall': rsub[-1].get('wall'),
        }

    # 最后打开段（断流前正在写的段）在各窗口的大小变化
    seg_sizes = {}
    if rows:
        # 在 baseline_ok 附近找当时打开的段
        pre_open = []
        if base_ev:
            # 找 baseline_ok 之后 10 行内的 open_fds
            bmono = None
            for e in evs:
                if e.get('ev') == 'baseline_ok':
                    # events.txt 有 wall，从 driver_events.jsonl 没有 board_uptime，找最接近的 up
                    break
        # 直接找最后在整个录制过程中出现过的时间最长 open 段名
        all_open_counts = {}
        for r in rows:
            for nm in (r.get('open_fds') or '').split():
                all_open_counts[nm] = all_open_counts.get(nm, 0) + 1
        sorted_open = sorted(all_open_counts.items(), key=lambda kv: -kv[1])
        main_open = sorted_open[0][0] if sorted_open else None
        if main_open:
            series = []
            for r in rows:
                for tok in (r.get('files') or '').split():
                    if tok.startswith(main_open + ':') and r.get('uptime'):
                        try:
                            series.append((float(r['uptime']), int(tok.split(':')[1]), r.get('wall')))
                        except Exception:
                            pass
            if series and up_ready is not None:
                post_s = [s for s in series if s[0] >= up_ready]
                seg_sizes[main_open] = {
                    'open_row_count': all_open_counts[main_open],
                    'size_first': series[0][1], 'size_last': series[-1][1],
                    'last_wall': series[-1][2],
                    'size_at_ready': next((s[1] for s in series if s[0] >= up_ready), None),
                    'size_at_post_end': post_s[-1][1] if post_s else None,
                }

    # MP4 索引
    mp4_idx = []
    mp = os.path.join(d, 'mp4_index.json')
    if os.path.exists(mp):
        mp4_idx = json.load(open(mp, encoding='utf-8'))

    summary = {
        'dir': d,
        'error_in_run': (first_ev('RUN_ERROR') or {}).get('err') if first_ev('RUN_ERROR') else None,
        'gateway_start_event': next(({'pc_wall': e['pc_wall'], 'pid': e.get('pid')} for e in evs if e.get('ev') == 'gateway_started'), None),
        'milestones_events': [
            {k: e.get(k) for k in ('ev', 'pc_wall', 'pc_rel_s', 'board_uptime', 'old_sample_pid', 'new_sample_pid',
                                   'sample_pid_pre', 'sample_pid_after', 'sample_pid_end', 'same_sample_process',
                                   'dt_from_restore_cmd_s', 'dt_from_restore_s', 'dt_from_disconnect_s',
                                   'elapsed_from_stop_ack_s', 'window_actual_s', 'dt_s', 'state', 'count', 'lines',
                                   'first_av_read_frame', 'line', 'name', 'method', 'dt_from_cmd_s', 'size')}
            for e in evs if e.get('ev') in (
                'baseline_ok', 'A_stop_cmd_begin', 'A_source_stopped_ack', 'A_first_av_read_frame_observed',
                'A_stop_window_end_restore_cmd', 'A_new_sample_pid', 'T_ready_source_serving', 'A_gw_reconnect_open_input',
                'A_first_new_segment_after_restore', 'B_preflight_channels', 'B_wifi_disconnect_cmd',
                'B_wifi_disconnected_confirmed', 'B_sample_pid_changed_during_outage', 'B_sample_pid_changed_during_restore',
                'B_wifi_restore_cmd', 'B_sta_state_connected', 'B_ping_ok_from_imx6ull', 'T_ready_wifi_and_rtsp_ok',
                'B_gw_reconnect_open_input', 'B_first_new_segment_after_recovery', 'B_wifi_restore_step2_ladder',
                'gateway_open_mp4_fds_before_stop', 'gateway_stop_result', 'RUN_ERROR', 'board_file_checks_begin'
            )
        ],
        'counts': {
            'segments_opened': len(segs), 'segments_lines': segs,
            'av_read_frame': len(rf), 'av_read_frame_first5': rf[:5], 'av_read_frame_last': rf[-1] if rf else None,
            'write_fail': len(wf), 'write_fail_first3': wf[:3], 'write_fail_last': wf[-1] if wf else None,
            'write_fail_distinct_seconds': len(set((re.search(r'(\d{2}:\d{2}:\d{2})', l).group(1) for _, l in wf if re.search(r'(\d{2}:\d{2}:\d{2})', l)))) if wf else 0,
            'write_err_reconnect': len(wer), 'write_err_reconnect_first3': wer[:3], 'write_err_reconnect_last': wer[-1] if wer else None,
            'write_err_reconnect_gaps_s_first15': wer_gaps[:15], 'write_err_reconnect_span_s': wer_seconds_span,
            'open_input_ok_视频流': len(grep_ls(g, '视频流:')), 'open_input_ok_lines': grep_ls(g, '视频流:'), 'conn_open_fail_拉流失败': len(conn_fail), 'conn_open_fail_first3': conn_fail[:3], 'conn_open_fail_last': conn_fail[-1] if conn_fail else None,
            'sleep_before_reconnect_秒后重连': len(sleep_re),
            'seal_session_输入会话结束': len(seal), 'seal_lines': seal,
            'cleanup_deleted_删除旧录像': len(clean_del),
            'non_monotonic_dts_stderr': len(dts_se), 'non_monotonic_dts_stdout': len(dts_so),
            'dts_first3_stderr': dts_se[:3], 'dts_last_stderr': dts_se[-1] if dts_se else None,
            'Invalid_pts_stderr': len(inv_se), 'Invalid_pts_stdout': len(inv_so),
            'Invalid_pts_stderr_first3': inv_se[:3], 'Invalid_pts_stderr_last': inv_se[-1] if inv_se else None,
            'Invalid_pts_first_ts': log_ts_s(inv_se[0][1]) if inv_se else None,
            'Invalid_pts_last_ts': log_ts_s(inv_se[-1][1]) if inv_se else None,
        },
        'csv_stats_post_ready': seg_window_stats(post_rows),
        'csv_stats_all_gateway_alive': seg_window_stats(all_ok_rows),
        'interrupted_or_longest_open_segment_size_track': seg_sizes,
        'mp4_index': mp4_idx,
    }
    with open(os.path.join(d, '分析摘要.json'), 'w', encoding='utf-8') as f:
        json.dump(summary, f, ensure_ascii=False, indent=2)

    c = summary['counts']
    print('==', os.path.basename(d), '==')
    print('新录像段', c['segments_opened'], [(n, l[-40:]) for n, l in c['segments_lines']])
    print('av_read_frame', c['av_read_frame'], '首条:', c['av_read_frame_first5'][:1])
    print('写帧失败', c['write_fail'], '(distinct seconds:', c['write_fail_distinct_seconds'], ') 首/末:', c['write_fail_first3'][:1], c['write_fail_last'])
    print('录像写错误过多(写错重连)', c['write_err_reconnect'], '首/末:', c['write_err_reconnect_first3'][:1], c['write_err_reconnect_last'])
    print('连接打开失败(拉流失败)', c['conn_open_fail_拉流失败'], '输入会话结束封口', c['seal_session_输入会话结束'])
    print('DTS non-monotonic stderr/stdout:', c['non_monotonic_dts_stderr'], c['non_monotonic_dts_stdout'], '首:', c['dts_first3_stderr'][:1], '末:', c['dts_last_stderr'])
    print('Invalid pts stderr/stdout:', c['Invalid_pts_stderr'], c['Invalid_pts_stdout'])
    print('post_ready CSV:', json.dumps(summary['csv_stats_post_ready'], ensure_ascii=False)[:600])
    print('MP4:', len(mp4_idx), '段')
    for r in mp4_idx:
        print('  ', r.get('file'), 'stts_s=', r.get('stts_media_duration_s'), 'samples=', r.get('stts_sample_count'), 'keys=', r.get('keyframe_count'), 'first_key=', r.get('first_sample_is_key'), 'timescale=', r.get('timescale'))


if __name__ == '__main__':
    main()
