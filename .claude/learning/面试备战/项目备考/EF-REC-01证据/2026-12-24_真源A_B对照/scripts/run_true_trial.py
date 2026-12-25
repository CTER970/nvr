#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""EF-REC-01 真源单轮流程驱动（在电脑 PC 上运行，Python 3.11+）。
用法:
  python run_true_trial.py --label old_A --group A --ver old --repo-dir <目录>
  python run_true_trial.py --label old_B --group B --ver old --repo-dir <目录>
安全约束:
  - 只用独立二进制副本与独立配置/录像目录/日志目录，不改 /root/edgefusion/gateway 下任何文件；
  - V821 停流只用 /etc/init.d/S03efrtsp stop + kill -INT（绝不发 SIGTERM）；
  - B 组只动 V821 自身 Wi-Fi（串口 COM4 与 USB adb 双独立管理通道），IMX6ULL 与 AP 不动；
  - 任何异常都会走恢复与清理兜底；板上录像回传并核对 MD5 无误后才删除板上本轮目录。
"""
import argparse
import csv
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import tarfile
import time
import traceback
import urllib.request

SSH = r"C:\Program Files\Git\usr\bin\ssh.exe"
ADB = os.path.expandvars(r"%LOCALAPPDATA%\Microsoft\WinGet\Packages\Google.PlatformTools_Microsoft.Winget.Source_8wekyb3d8bbwe\platform-tools\adb.exe")
SERIAL_PS1 = r"C:\Users\Windows\Desktop\EdgeFusion_Smart_NVR\.zcode\env_fix_2026-12-16\scripts\v821_console.ps1"
V821_SERIAL = "4c48410491c30611f52"
BOARD_SCRIPTS = "/root/efrec01_truesrc/scripts"
BOARD_RUNS = "/root/efrec01_truesrc/runs"
GW_DIR = "/root/edgefusion/gateway"

EXPECTED_MD5 = {
    "old": "5e1496ab98a90f212da3e8ae96a8b8d8",
    "cand": "fb126a3af0acffcf3fecf22adb123afa",
}

ap = argparse.ArgumentParser()
ap.add_argument('--label', required=True)
ap.add_argument('--group', required=True, choices=['A', 'B'])
ap.add_argument('--ver', required=True, choices=['old', 'cand'])
ap.add_argument('--repo-dir', required=True)
args = ap.parse_args()

LABEL = args.label
assert re.match(r'^[A-Za-z0-9_]+$', LABEL), 'unsafe label'
BIN_BOARD = f"/root/efrec01_truesrc/bin/edgefusion_gateway_{'old' if args.ver == 'old' else 'cand'}"
RDIR = f"{BOARD_RUNS}/{LABEL}"
EXT_ROOT = r"D:\EdgeFusion_efrec01_media\2026-12-24_真源A_B"
LOCAL_FULL = os.path.join(EXT_ROOT, LABEL)
WORK_TMP = LOCAL_FULL + "_incoming"

os.makedirs(WORK_TMP, exist_ok=True)
T0_MONO = time.monotonic()
EV_F = open(os.path.join(WORK_TMP, 'driver_events.jsonl'), 'w', encoding='utf-8', buffering=1)
TXT_F = open(os.path.join(WORK_TMP, 'events.txt'), 'w', encoding='utf-8', buffering=1)


def ev(ev_name, **kw):
    rel = round(time.monotonic() - T0_MONO, 3)
    wall = time.strftime('%H:%M:%S') + '.%03d' % (int(time.time() * 1000) % 1000)
    rec = {'ev': ev_name, 'pc_rel_s': rel, 'pc_wall': wall, **kw}
    EV_F.write(json.dumps(rec, ensure_ascii=False) + '\n')
    compact = ' '.join(f'{k}={str(v)[:140]}' for k, v in kw.items())
    TXT_F.write(f'{wall} (+{rel:.3f}s) {ev_name} {compact}\n')
    print(f'[{wall} +{rel:.1f}s] {ev_name} {compact}', flush=True)


def ssh(cmd, timeout=40):
    r = subprocess.run([SSH, '-n', '-o', 'ConnectTimeout=8', '-o', 'BatchMode=yes', 'board', cmd],
                       capture_output=True, timeout=timeout)
    out = r.stdout.decode('utf-8', errors='replace')
    err = r.stderr.decode('utf-8', errors='replace')
    return r.returncode, out, err


def ssh_ok(cmd, timeout=40):
    rc, out, err = ssh(cmd, timeout)
    if rc != 0:
        raise RuntimeError(f'ssh failed rc={rc}: {cmd[:120]} :: {err[:200]}')
    return out


def adb(shell_cmd, timeout=35):
    r = subprocess.run([ADB, '-s', V821_SERIAL, 'shell', shell_cmd], capture_output=True, timeout=timeout)
    return r.stdout.decode('utf-8', errors='replace').replace('\r', '')


def serial(inline, tag, timeout=45):
    outp = os.path.join(WORK_TMP, f'serial_{tag}.txt')
    r = subprocess.run([
        'powershell.exe', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', SERIAL_PS1,
        '-Inline', inline, '-OutFile', outp, '-TimeoutSec', '15', '-IdleMs', '1200'
    ], capture_output=True, timeout=timeout)
    if os.path.exists(outp):
        with open(outp, 'r', encoding='utf-8', errors='replace') as f:
            return f.read()
    return r.stdout.decode('utf-8', errors='replace')


def board_uptime():
    try:
        out = ssh('cat /proc/uptime', timeout=15)[1]
        return float(out.split()[0])
    except Exception:
        return None


def v821_sample_info():
    out = adb('echo PID=$(pidof sample_rtsp); cat /proc/uptime; grep ":216A" /proc/net/tcp')
    pid_m = re.search(r'PID=(\d+)', out)
    pid = int(pid_m.group(1)) if pid_m else None
    up = None
    listen = False
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0].replace('.', '', 1).isdigit():
            try:
                up = float(parts[0])
            except ValueError:
                pass
        if ':216A' in line and len(parts) > 3 and parts[3] == '0A':
            listen = True
    return {'sample_pid': pid, 'v821_uptime': up, 'rtsp_listen': listen}


def board_grep(pattern):
    out = ssh("grep -n '" + pattern + "' " + RDIR + "/logs/gateway.log 2>/dev/null || true", timeout=15)[1]
    lines = [l for l in out.splitlines() if l.strip()]
    return lines


def parse_sample_csv_text(txt):
    rows = []
    rdr = csv.DictReader(io.StringIO(txt))
    for r in rdr:
        rows.append(r)
    return rows


def read_csv_tail(n=15):
    out = ssh(f"tail -n {n} {RDIR}/sample.csv 2>/dev/null || true", timeout=15)[1]
    lines = out.splitlines()
    if not lines or not lines[0].startswith('t,'):
        # 需要表头一起返回，改成直接读全文件（文件小）
        full = ssh(f"cat {RDIR}/sample.csv 2>/dev/null || true", timeout=15)[1]
        return parse_sample_csv_text(full)[-n:]
    full = ssh(f"cat {RDIR}/sample.csv 2>/dev/null || true", timeout=15)[1]
    return parse_sample_csv_text(full)[-n:]


def parse_row_open(row):
    if not row:
        return set(), {}
    open_names = set((row.get('open_fds') or '').split())
    files = {}
    for tok in (row.get('files') or '').split():
        if ':' in tok:
            k, v = tok.rsplit(':', 1)
            try:
                files[k] = int(v)
            except ValueError:
                pass
    return open_names, files


def http_status_pc():
    try:
        raw = urllib.request.urlopen('http://192.168.250.2:8080/api/status', timeout=2.0).read().decode()
        return json.loads(raw).get('stream', {})
    except Exception:
        return None


def restore_v821_source(reason):
    try:
        out = adb('/etc/init.d/S03efrtsp start; sleep 2; echo PID=$(pidof sample_rtsp)')
        ev('restore_v821_source', reason=reason, result=out.strip().replace('\n', ' '))
    except Exception as ex:
        ev('restore_v821_source_error', reason=reason, err=repr(ex))


def restore_v821_wifi(reason):
    # 2026-12-24 实测：wifimanager 2.0.8.5 只接受两参数 wifi -c ssid pwd；
    # wifi -a enable 后紧跟 wifi -t 会报 0ms auto connect fail，故统一走 adb 两参数 wifi -c（密码在 V821 shell 内读取不打印）。
    try:
        out = adb('P=$(awk -F= "/^xrlink_last_connected_pwd=/{print substr(\\$0, index(\\$0,\\"=\\")+1)}" /etc/wifi/wifimg.config); ifconfig wlan0 up; wifi -c EdgeFusion-Board "$P" >/tmp/ef_wifi_c.log 2>&1; RC=$?; unset P; echo WIFI_C_RC=$RC', timeout=35)
        ev('restore_v821_wifi_c', reason=reason, result=out.strip().replace('\n', ' ')[-200:])
    except Exception as ex:
        ev('restore_v821_wifi_error', reason=reason, err=repr(ex))


def board_tcp_8554_states(gw_pid):
    out = ssh(f"awk 'NR>1 && ($2 ~ /:216A$/ || $3 ~ /:216A$/) {{print $2, $3, $4}}' /proc/{gw_pid}/net/tcp 2>/dev/null", timeout=15)[1]
    names = {'01': 'ESTABLISHED', '02': 'SYN_SENT', '03': 'SYN_RECV', '04': 'FIN_WAIT1', '05': 'FIN_WAIT2',
             '06': 'TIME_WAIT', '07': 'CLOSE', '08': 'CLOSE_WAIT', '09': 'LAST_ACK', '0A': 'LISTEN'}
    res = []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3:
            res.append(f"{parts[0]}->{parts[1]}:{names.get(parts[2].upper(), parts[2])}")
    return res


def find_sta_state(serial_txt):
    m = re.findall(r'sta state:\s*([A-Z_]+)', serial_txt)
    return m[-1] if m else None


def board_ping_v821():
    out = ssh('ping -c 1 -W 1 192.168.50.20 >/dev/null 2>&1 && echo OK || echo FAIL', timeout=15)[1]
    return 'OK' in out


def main():
    meta = {
        'label': LABEL, 'group': args.group, 'ver': args.ver,
        'expected_binary_md5': EXPECTED_MD5[args.ver],
        'binary_path_on_board': BIN_BOARD,
        'run_dir_on_board': RDIR,
        'local_full_dir': LOCAL_FULL,
        'repo_dir': os.path.abspath(args.repo_dir),
        'start_pc_wall': time.strftime('%F %T'),
    }
    precheck_done = False
    gw_started = False
    gw_stopped = False
    sampler_started = False
    source_stopped_a = False
    source_restored_a = False
    wifi_disrupted_b = False
    wifi_restored_b = False
    seg_first = None
    seg_interrupted = None
    seg_post_new = None
    pre_files = set()
    milestones = set()
    error_text = None

    try:
        # 0) 清场与开工只读检查
        ps_out = ssh('ps -eo pid,args | grep edgefusion_gateway | grep -v grep || true')[1].strip()
        if ps_out:
            raise RuntimeError('IMX6ULL 上已有网关进程在跑，拒绝抢占: ' + ps_out)
        df_line = ssh("df -h / | tail -n 1")[1].strip()
        avail_mb = int(df_line.split()[3].rstrip('M')) if df_line.split()[3].endswith('M') else int(df_line.split()[3]) // 1024
        if avail_mb < 250:
            raise RuntimeError(f'根分区可用空间不足 250MB: {df_line}')
        md5s = ssh_ok(f'md5sum {BIN_BOARD} {GW_DIR}/edgefusion_gateway {GW_DIR}/edgefusion_gateway.bak_20261224_5e1496ab {GW_DIR}/gateway.conf')
        if EXPECTED_MD5[args.ver] not in md5s.splitlines()[0]:
            raise RuntimeError('待测二进制 MD5 与预期不符: ' + md5s)
        if '5e1496ab98a90f212da3e8ae96a8b8d8' not in md5s or 'fb126a3af0acffcf3fecf22adb123afa' not in md5s:
            raise RuntimeError('留档旧版或候选版指纹异常: ' + md5s)
        netstat_out = ssh('netstat -tln 2>/dev/null | grep -E ":8080|:8554" || true')[1].strip()
        if netstat_out:
            raise RuntimeError('8080 或 8554 端口已被监听: ' + netstat_out)
        vs_pre = v821_sample_info()
        if not vs_pre['sample_pid'] or not vs_pre['rtsp_listen']:
            raise RuntimeError(f'V821 出流未就绪: {vs_pre}')
        kpid = adb('cat /tmp/efrtsp_keeper.pid 2>/dev/null').strip()
        ev('precheck_ok', board_df=df_line, md5s=md5s.replace('\n', ' | '), v821_sample_pid=vs_pre['sample_pid'],
           keeper_pid=kpid, stream_buf=ssh("true")[1].strip() or '')
        meta['precheck'] = {'df': df_line, 'md5s': md5s, 'v821_before': vs_pre, 'keeper_pid': kpid}

        # 建独立运行目录和配置（只改 storage_dir / log_file / sqlite_db_path 三个路径键）
        base_conf = ssh_ok(f'cat {GW_DIR}/gateway.conf')
        lines = []
        for ln in base_conf.splitlines():
            s = ln.strip()
            if s.startswith('storage_dir') and '=' in s:
                lines.append(f'storage_dir = {RDIR}/recordings')
            elif s.startswith('log_file') and '=' in s:
                lines.append(f'log_file = {RDIR}/logs/gateway.log')
            elif s.startswith('sqlite_db_path') and '=' in s:
                lines.append(f'sqlite_db_path = {RDIR}/events.db')
            else:
                lines.append(ln)
        conf_txt = '\n'.join(lines) + '\n'
        with open(os.path.join(WORK_TMP, 'config_used.conf'), 'w', encoding='utf-8', newline='\n') as f:
            f.write(conf_txt)
        # 与现行配置逐行 diff 摘要留档（证明业务配置完全一致）
        diffs = [d for d in conf_txt.splitlines() if d not in base_conf.splitlines()]
        ev('config_diff_only_paths', diff_lines=diffs)

        if os.path.exists(RDIR):
            raise RuntimeError('板上已存在同名运行目录: ' + RDIR)
        ssh_ok(f'mkdir -p {RDIR}/recordings {RDIR}/snapshots {RDIR}/logs')
        # 用 python 在板端写配置，避免 shell 转义问题
        b64 = hashlib.md5(conf_txt.encode('utf-8')).hexdigest()
        import base64
        enc = base64.b64encode(conf_txt.encode('utf-8')).decode('ascii')
        ssh_ok(f"python3 -c \"import base64;open('{RDIR}/gateway.conf','wb').write(base64.b64decode('{enc}'))\"")
        got_md5 = ssh_ok(f'md5sum {RDIR}/gateway.conf').split()[0]
        assert got_md5 == b64, f'config md5 mismatch {got_md5} != {b64}'

        # 上传脚本并启动采样器、网关
        ssh_ok(f'mkdir -p {BOARD_SCRIPTS}')
        for name in ('truesrc_sample.py',):
            local_s = os.path.join(os.path.dirname(os.path.abspath(__file__)), name)
            r = subprocess.run([r"C:\Program Files\Git\usr\bin\scp.exe", '-q', local_s, f'board:{BOARD_SCRIPTS}/{name}'],
                               capture_output=True, timeout=30)
            if r.returncode != 0:
                raise RuntimeError('scp sampler failed')
        local_c = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'truesrc_check.sh')
        with open(local_c, 'rb') as f:
            chk_lf = f.read().replace(b'\r\n', b'\n')
        import base64 as _b64
        ssh_ok(f"python3 -c \"import base64;open('{BOARD_SCRIPTS}/truesrc_check.sh','wb').write(base64.b64decode('{_b64.b64encode(chk_lf).decode()}'))\"")

        ssh_ok(f'nohup python3 {BOARD_SCRIPTS}/truesrc_sample.py {RDIR} {RDIR}/gateway.pid {RDIR}/STOP {RDIR}/recordings </dev/null >{RDIR}/sampler.out 2>&1 & echo $! > {RDIR}/sampler.pid')
        sampler_started = True
        time.sleep(1)
        precheck_done = True

        ssh_ok(f'cd {RDIR}; nohup {BIN_BOARD} -path {RDIR}/gateway.conf </dev/null >{RDIR}/stdout.log 2>{RDIR}/stderr.log & echo $! > {RDIR}/gateway.pid')
        gw_pid = ssh_ok(f'cat {RDIR}/gateway.pid').strip()
        meta['gateway_pid'] = int(gw_pid)
        gw_started = True
        time.sleep(1)
        alive_chk = ssh_ok(f'[ -d /proc/{gw_pid} ] && echo ALIVE || echo DEAD').strip()
        ev('gateway_started', pid=gw_pid, state=alive_chk, binary_md5=EXPECTED_MD5[args.ver])
        if alive_chk != 'ALIVE':
            raise RuntimeError('网关启动后 1 秒即退出，见 stderr/stdout')

        # 1) 基线：至少一段封口、当前段开着且开满 20s、recording=true、基线内预览有更新
        b0 = board_uptime() or 0
        open_since = {}
        seen_files_first = set()
        closed_announced = set()
        baseline_snaps_new = 0
        base_ok = False
        base_deadline = b0 + 360
        cur_open = ''
        while (board_uptime() or b0) < base_deadline:
            time.sleep(3)
            if ssh(f'[ -d /proc/{gw_pid} ] && echo Y || echo N')[1].strip() != 'Y':
                raise RuntimeError('基线期间网关进程消失')
            csv_txt = ssh(f'cat {RDIR}/sample.csv 2>/dev/null || true')[1]
            rows = parse_sample_csv_text(csv_txt) if csv_txt.startswith('t,') else []
            up_now = board_uptime() or b0
            baseline_snaps_new = sum(1 for r in rows if r.get('snap_new') == '1')
            if rows:
                last = rows[-1]
                open_set, files_map = parse_row_open(last)
                for fn in sorted(files_map):
                    if fn not in seen_files_first:
                        seen_files_first.add(fn)
                        if seg_first is None:
                            seg_first = fn
                            ev('cold_segment_first_seen', name=fn)
                closed_now = set(files_map) - open_set
                newly_closed = closed_now - closed_announced
                for fn in sorted(newly_closed):
                    closed_announced.add(fn)
                    ev('segment_closed_observed', name=fn, size=files_map[fn], total_closed=len(closed_now),
                       open_segments=','.join(sorted(open_set)))
                for nm in open_set:
                    open_since.setdefault(nm, up_now)
                cur_open = sorted(open_set)[0] if open_set else ''
                open_age = (up_now - open_since[cur_open]) if cur_open else 0
                if len(closed_now) >= 1 and open_set and open_age >= 20 and str(last.get('recording')) == 'True':
                    pre_files = set(files_map.keys())
                    seg_interrupted = cur_open
                    ev('baseline_ok', closed=','.join(sorted(closed_now)), open_seg=cur_open,
                       open_age_s=round(open_age, 1), closed_sizes={k: files_map[k] for k in closed_now},
                       baseline_snap_new_samples=baseline_snaps_new, last_wall=last.get('wall'))
                    base_ok = True
                    break
        if not base_ok:
            raise RuntimeError('基线超时（360s 内未出现 1 段封口 + 当前段开满 20s 且录制中）')

        # 2) 注入
        inject_done_mono = None
        if args.group == 'A':
            vs0 = v821_sample_info()
            old_spid = vs0['sample_pid']
            ev('A_stop_cmd_begin', old_sample_pid=old_spid, board_uptime=board_uptime(), stop_window_s=60)
            src_stopped_a = True
            out_stop = adb('/etc/init.d/S03efrtsp stop; P=$(pidof sample_rtsp); echo TARGET=$P; [ -n "$P" ] && kill -INT $P; '
                           'i=0; while [ -n "$(pidof sample_rtsp)" ] && [ $i -lt 15 ]; do sleep 1; i=$((i+1)); done; '
                           'sleep 2; echo AFTER=$(pidof sample_rtsp); echo PS_KEEPER; ps | grep rtsp_keeper | grep -v grep; cat /proc/uptime', timeout=40)
            t_stop_conf = time.monotonic()
            ev('A_source_stopped_ack', raw=out_stop.strip().replace('\n', ' | '), board_uptime=board_uptime())
            vs_ack = v821_sample_info()
            if vs_ack['sample_pid'] is not None:
                ev('A_sample_still_alive_retry_sigint', pid=vs_ack['sample_pid'])
                adb(f'kill -INT {vs_ack["sample_pid"]}; sleep 2')
            # 60 秒停流窗口（从 T_stop_mono = stop_cmd_begin 的 monotonic 起算；记录实际恢复命令时刻）
            t_cmd_begin_mono = t_stop_conf - 0.5  # 记录宽松下界，另在 events 用精确 pc_mono 差值核算
            t_stop_mono = t_stop_conf
            t_stop_mono = t_stop_conf
            t_cmd_mono = T0_MONO + [json.loads(l)['pc_rel_s'] for l in open(EV_F.name, encoding='utf-8') if json.loads(l)['ev'] == 'A_stop_cmd_begin'][0]
            deadline = t_stop_mono + 60.0
            t_lost_a = None
            while time.monotonic() < deadline:
                time.sleep(5)
                # 每 5s 同时看网关是否已报 av_read_frame
                rf = board_grep('av_read_frame:')
                if rf and t_lost_a is None:
                    t_lost_a = rf[0]
                    ev('A_first_av_read_frame_observed', line=t_lost_a, observed_mono_rel=round(time.monotonic() - T0_MONO, 3),
                       board_uptime=board_uptime(), during_window=True)
                # 查源是否被意外拉起（只读）
                spid = v821_sample_info()['sample_pid']
                if spid is not None:
                    ev('A_unexpected_sample_pid_during_window', pid=spid)
            ev('A_stop_window_end_restore_cmd', elapsed_from_stop_ack_s=round(time.monotonic() - t_stop_mono, 3),
               elapsed_from_cmd_s=round(time.monotonic() - t_cmd_mono, 3))
            source_restored_a = True
            restore_v821_source('window_end')
            # 等源就绪（新 PID + 8554 LISTEN 0A）
            t_rest_mono = time.monotonic()
            t_ready = None
            new_spid = None
            while time.monotonic() - t_rest_mono < 60:
                info = v821_sample_info()
                if info['sample_pid'] and new_spid is None and info['sample_pid'] != old_spid:
                    new_spid = info['sample_pid']
                    ev('A_new_sample_pid', new_sample_pid=new_spid, old_sample_pid=old_spid)
                if info['sample_pid'] and info['rtsp_listen']:
                    t_ready = time.monotonic()
                    new_spid = info['sample_pid']
                    ev('T_ready_source_serving', new_sample_pid=new_spid, old_sample_pid=old_spid,
                       board_uptime=board_uptime(), dt_from_restore_cmd_s=round(t_ready - t_rest_mono, 3))
                    break
                time.sleep(2)
            obs_start_mono = t_ready if t_ready else time.monotonic()
            ev('A_post_restore_observe_begin', observe_s=150)
            t_end = obs_start_mono + 150.0
            while time.monotonic() < t_end:
                time.sleep(5)
                txt = board_grep('视频流:')
                if len(txt) >= 2 and 'reconnect' not in milestones:
                    milestones.add('reconnect')
                    ev('A_gw_reconnect_open_input', line=txt[1], board_uptime=board_uptime())
                # 检查新段
                seg_lines = board_grep('新录像段:')
                for sl in seg_lines:
                    mpath = re.search(r'新录像段:\s*(\S+)', sl)
                    if mpath:
                        nm = os.path.basename(mpath.group(1))
                        if nm not in pre_files and seg_post_new is None:
                            seg_post_new = nm
                            ev('A_first_new_segment_after_restore', name=nm, log_line=sl)
            # 确认断流但未看到读失败的补充记录
            rf_final = board_grep('av_read_frame:')
            ev('A_injection_summary_raw', av_read_frame_count=len(rf_final),
               first_av_read_frame=(rf_final[0] if rf_final else 'NONE'),
               write_fail_lines=len(board_grep('写帧失败')),
               write_err_reconnect_lines=len(board_grep('录像写错误过多')),
               conn_fail_retry_lines=len(board_grep('拉流失败')))

        else:  # group B：只断 V821 Wi-Fi，不停 sample_rtsp
            vs0 = v821_sample_info()
            pre_spid = vs0['sample_pid']
            ser_ok = serial('echo B_SER_PRE; pidof sample_rtsp; wifi -i', 'b_pre')
            meta['serial_b_pre_tail'] = ser_ok[-500:]
            ev('B_preflight_channels', sample_pid_pre=pre_spid, keeper_pid=kpid,
               serial_ok=('B_SER_PRE' in ser_ok), sta_pre=find_sta_state(ser_ok))
            if 'B_SER_PRE' not in ser_ok:
                raise RuntimeError('B 组开工前串口通道无应答，按规则 B 标未做并退出')

            t_dis_cmd = time.monotonic()
            ev('B_wifi_disconnect_cmd', sample_pid_pre=pre_spid, board_uptime=board_uptime())
            dis_method = 'wifi -a disable; wifi -d'
            serial('echo B_WIFI_DIS; wifi -a disable; wifi -d', 'b_disconnect', timeout=45)
            wifi_disrupted_b = True
            # 15s 内确认断开（serial sta state 非 NET_CONNECTED 且 IMX6ULL ping 不通）
            t_conf = None
            t_chk0 = time.monotonic()
            while time.monotonic() - t_chk0 < 15:
                stxt = serial('wifi -i', 'b_chk_dis_' + str(int(time.monotonic() - t_chk0)))
                sta = find_sta_state(stxt)
                ping_ok = board_ping_v821()
                ev('B_disconnect_poll', sta=sta, ping_ok=ping_ok)
                if (sta is not None and sta != 'NET_CONNECTED') or (not ping_ok):
                    if not ping_ok:
                        t_conf = time.monotonic()
                        break
                time.sleep(1)
            if t_conf is None:
                ev('B_wifi_d_not_confirmed_fallback_ifconfig_down')
                serial('echo B_IF_DOWN; ifconfig wlan0 down', 'b_ifconfig_down', timeout=30)
                dis_method = dis_method + ' + ifconfig wlan0 down'
                time.sleep(3)
                t_conf = time.monotonic()
            meta['b_disconnect_method'] = dis_method
            ev('B_wifi_disconnected_confirmed', method=dis_method, dt_from_cmd_s=round(t_conf - t_dis_cmd, 3))

            # 60s 实际断网窗口（从确认断开起算）
            t_dead = t_conf + 60.0
            seen_pid_b = pre_spid
            while time.monotonic() < t_dead:
                time.sleep(10)
                info = v821_sample_info()
                if info['sample_pid'] != seen_pid_b:
                    ev('B_sample_pid_changed_during_outage', old_pid=seen_pid_b, new_pid=info['sample_pid'],
                       outage_rel_s=round(time.monotonic() - t_conf, 2))
                    seen_pid_b = info['sample_pid']
                rf = board_grep('av_read_frame:')
                ev('B_outage_tick', remain_s=round(t_dead - time.monotonic(), 1), sample_pid=info['sample_pid'],
                   rtsp_listen=info['rtsp_listen'], av_read_frame_count=len(rf),
                   first_av_read_frame=(rf[0] if rf else 'NONE'),
                   tcp_8554=board_tcp_8554_states(meta.get('gateway_pid', 0)))

            # 恢复 Wi-Fi（两参数 wifi -c，实测有效）
            ev('B_wifi_restore_cmd', window_actual_s=round(time.monotonic() - t_conf, 3), sample_pid_before_restore=seen_pid_b)
            restore_v821_wifi('primary')
            t_rest_w = time.monotonic()
            t_wconn = None
            t_ping_ok = None
            t_ready_b = None
            step2_done = False
            while time.monotonic() - t_rest_w < 80:
                stxt = serial('wifi -i;; pidof sample_rtsp', 'b_poll_' + str(int(time.monotonic() - t_rest_w)))
                sta = find_sta_state(stxt)
                info = v821_sample_info()
                if info['sample_pid'] != seen_pid_b:
                    ev('B_sample_pid_changed_during_restore', old_pid=seen_pid_b, new_pid=info['sample_pid'])
                    seen_pid_b = info['sample_pid']
                if sta == 'NET_CONNECTED' and t_wconn is None:
                    t_wconn = time.monotonic()
                    ev('B_sta_state_connected', dt_from_restore_s=round(t_wconn - t_rest_w, 2))
                if sta == 'NET_CONNECTED' and board_ping_v821() and t_ping_ok is None:
                    t_ping_ok = time.monotonic()
                    ev('B_ping_ok_from_imx6ull', dt_from_restore_s=round(t_ping_ok - t_rest_w, 2))
                if t_ping_ok is not None and info['rtsp_listen'] and info['sample_pid']:
                    t_ready_b = time.monotonic()
                    ev('T_ready_wifi_and_rtsp_ok', sample_pid_after=info['sample_pid'], sample_pid_before=pre_spid,
                       same_sample_process=(info['sample_pid'] == pre_spid),
                       dt_from_restore_s=round(t_ready_b - t_rest_w, 3), dt_from_disconnect_s=round(t_ready_b - t_conf, 3))
                    break
                if not step2_done and t_ping_ok is None and (time.monotonic() - t_rest_w) > 35:
                    step2_done = True
                    ev('B_wifi_restore_step2_ladder')
                    restore_v821_wifi('step2')
                time.sleep(3)
            wifi_restored_b = t_ready_b is not None
            obs_start_mono = t_ready_b if t_ready_b else t_rest_w
            ev('B_post_observe_begin', observe_s=150, source_recovered=bool(t_ready_b))
            t_end = obs_start_mono + 150.0
            milestones.clear()
            last_tcp_log = 0.0
            while time.monotonic() < t_end:
                time.sleep(5)
                if time.monotonic() - last_tcp_log >= 20:
                    last_tcp_log = time.monotonic()
                    rf_now = board_grep('av_read_frame:')
                    ev('B_post_observe_tick', remain_s=round(t_end - time.monotonic(), 1),
                       av_read_frame_count=len(rf_now), tcp_8554=board_tcp_8554_states(meta.get('gateway_pid', 0)))
                txt = board_grep('视频流:')
                if len(txt) >= 2 and 'reconnect' not in milestones:
                    milestones.add('reconnect')
                    ev('B_gw_reconnect_open_input', line=txt[1], board_uptime=board_uptime())
                seg_lines = board_grep('新录像段:')
                for sl in seg_lines:
                    mpath = re.search(r'新录像段:\s*(\S+)', sl)
                    if mpath:
                        nm = os.path.basename(mpath.group(1))
                        if nm not in pre_files and seg_post_new is None:
                            seg_post_new = nm
                            ev('B_first_new_segment_after_recovery', name=nm, log_line=sl)
            rf_final = board_grep('av_read_frame:')
            meta['sample_pid_pre_b'] = pre_spid
            meta['sample_pid_end_b'] = seen_pid_b
            ev('B_injection_summary_raw', av_read_frame_count=len(rf_final),
               first_av_read_frame=(rf_final[0] if rf_final else 'NONE'),
               write_fail_lines=len(board_grep('写帧失败')),
               write_err_reconnect_lines=len(board_grep('录像写错误过多')),
               sample_pid_pre=pre_spid, sample_pid_end=seen_pid_b)

        # 3) 停机与采样收尾（finally 里兜底）
    except Exception as ex:
        error_text = repr(ex) + '\n' + traceback.format_exc()
        ev('RUN_ERROR', err=repr(ex), trace=traceback.format_exc()[-1500:])
    finally:
        # 源/网络恢复兜底
        if source_stopped_a and not source_restored_a:
            restore_v821_source('finally_unrestored')
        if wifi_disrupted_b and not wifi_restored_b:
            restore_v821_wifi('finally_unrestored')

        open_fds_before_stop = []
        if gw_started and not gw_stopped:
            gw_pid_s = str(meta.get('gateway_pid', ''))
            if gw_pid_s:
                ls_fd = ssh(f'ls -l /proc/{gw_pid_s}/fd 2>/dev/null | grep "\\.mp4" || true')[1]
                open_fds_before_stop = [l for l in ls_fd.splitlines() if l.strip()]
                ev('gateway_open_mp4_fds_before_stop', count=len(open_fds_before_stop), lines=open_fds_before_stop)
                t_sig = time.monotonic()
                ev('gateway_sigint_sent', pid=gw_pid_s)
                ssh_ok(f'kill -INT {gw_pid_s} 2>/dev/null || true; for i in $(seq 1 20); do [ -d /proc/{gw_pid_s} ] || break; sleep 1; done; [ -d /proc/{gw_pid_s} ] && echo STILL || echo GONE', timeout=40)
                st_out = ssh(f'[ -d /proc/{gw_pid_s} ] && echo STILL || echo GONE')[1].strip()
                ev('gateway_stop_result', state=st_out, dt_s=round(time.monotonic() - t_sig, 2), stage='SIGINT_20s')
                if st_out != 'GONE':
                    # 网关阻塞在 av_read_frame 时 SIGINT 只置标志无法唤醒阻塞读，按 cmdline 精确匹配本测试副本后升级 TERM/KILL
                    chk = ssh(f'tr "\\0" " " < /proc/{gw_pid_s}/cmdline 2>/dev/null || true')[1].strip()
                    if BIN_BOARD in chk:
                        ssh_ok(f'kill -TERM {gw_pid_s} 2>/dev/null || true; for i in $(seq 1 5); do [ -d /proc/{gw_pid_s} ] || break; sleep 1; done; [ -d /proc/{gw_pid_s} ] || true', timeout=20)
                        st_out = ssh(f'[ -d /proc/{gw_pid_s} ] && echo STILL || echo GONE')[1].strip()
                        ev('gateway_stop_result', state=st_out, dt_s=round(time.monotonic() - t_sig, 2), stage='after_SIGTERM_5s')
                    if st_out != 'GONE':
                        chk = ssh(f'tr "\\0" " " < /proc/{gw_pid_s}/cmdline 2>/dev/null || true')[1].strip()
                        if BIN_BOARD in chk:
                            ssh_ok(f'kill -KILL {gw_pid_s} 2>/dev/null || true; for i in $(seq 1 3); do [ -d /proc/{gw_pid_s} ] || break; sleep 1; done', timeout=15)
                            st_out = ssh(f'[ -d /proc/{gw_pid_s} ] && echo STILL || echo GONE')[1].strip()
                            ev('gateway_stop_result', state=st_out, dt_s=round(time.monotonic() - t_sig, 2), stage='after_SIGKILL_3s')
                gw_stopped = (st_out == 'GONE')
        if sampler_started:
            ssh(f'touch {RDIR}/STOP')
            time.sleep(3)
            spid = ssh(f'cat {RDIR}/sampler.pid 2>/dev/null || true')[1].strip()
            if spid and ssh(f'[ -d /proc/{spid} ] && tr "\\0" " " < /proc/{spid}/cmdline || true')[1].find('truesrc_sample.py') >= 0:
                ssh(f'kill {spid} 2>/dev/null || true')

        # 板上文件检查（独立容错，失败不阻塞回传）+ 回传
        pulled_ok = False
        try:
            dec_names = []
            for nm in (seg_first, seg_interrupted, seg_post_new):
                if nm and nm not in dec_names:
                    dec_names.append(nm)
            local_c = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'truesrc_check.sh')
            with open(local_c, 'rb') as f:
                import base64
                enc = base64.b64encode(f.read().replace(b'\r\n', b'\n')).decode('ascii')
            ssh_ok(f"python3 -c \"import base64;open('{BOARD_SCRIPTS}/truesrc_check.sh','wb').write(base64.b64decode('{enc}'))\"")
            ev('board_file_checks_begin', full_decode_segments=dec_names)
            chk_out = ssh_ok(f"timeout -k 10 210 bash {BOARD_SCRIPTS}/truesrc_check.sh {RDIR} {' '.join(dec_names)}", timeout=235)
            ev('board_file_checks_done')
        except Exception as ex_chk:
            ev('BOARD_FILE_CHECKS_ERROR', err=repr(ex_chk))

        try:
            board_md5_txt = ssh_ok(f'cd {RDIR}/recordings && md5sum ./*.mp4 2>/dev/null || true', timeout=30)
            with open(os.path.join(WORK_TMP, 'recordings_md5.txt'), 'w', encoding='utf-8') as f:
                f.write(board_md5_txt)
            rtsp_local = os.path.join(WORK_TMP, 'v821_rtsp.log')
            subprocess.run([ADB, '-s', V821_SERIAL, 'pull', '/tmp/rtsp.log', rtsp_local], capture_output=True, timeout=30)
            # keeper 日志（若存在）
            keeper_out = adb('if [ -f /tmp/efrtsp_keeper.log ]; then cat /tmp/efrtsp_keeper.log; fi')
            with open(os.path.join(WORK_TMP, 'v821_keeper.log'), 'w', encoding='utf-8') as f:
                f.write(keeper_out)

            # 记录时钟差与结束 df
            t_pc_a = time.time()
            bdate = float(ssh("date +%s")[1].strip())
            t_pc_b = time.time()
            meta['board_epoch_minus_pc_epoch_sec_approx'] = round(bdate - (t_pc_a + t_pc_b) / 2, 3)
            meta['end_board_df'] = ssh('df -h / | tail -n 1')[1].strip()
            meta['error_text'] = error_text
            with open(os.path.join(WORK_TMP, 'meta.json'), 'w', encoding='utf-8') as f:
                json.dump(meta, f, ensure_ascii=False, indent=2)

            # 打 tar 回传
            tar_path = LOCAL_FULL + '.tar'
            ev('pull_tar_begin')
            with open(tar_path, 'wb') as tf:
                p = subprocess.run([SSH, '-n', 'board', f'tar cf - -C {BOARD_RUNS} {LABEL}'], stdout=tf, timeout=180)
            if p.returncode != 0:
                raise RuntimeError(f'tar pull rc={p.returncode}')
            with tarfile.open(tar_path, 'r') as t:
                t.extractall(path=EXT_ROOT)
            os.remove(tar_path)
            # 合并 driver 文件到解包目录
            for fn in os.listdir(WORK_TMP):
                shutil.copy2(os.path.join(WORK_TMP, fn), os.path.join(LOCAL_FULL, fn))

            # 核对 MP4 md5（板上 recordings_md5.txt vs 电脑本地）
            md5_file = os.path.join(LOCAL_FULL, 'recordings_md5.txt')
            mismatches = []
            checked_n = 0
            local_mp4s = [n for n in os.listdir(os.path.join(LOCAL_FULL, 'recordings')) if n.endswith('.mp4')] if os.path.isdir(os.path.join(LOCAL_FULL, 'recordings')) else []
            manifest_count = 0
            if os.path.exists(md5_file):
                for line in open(md5_file, encoding='utf-8', errors='replace'):
                    line = line.strip()
                    if not line or len(line) < 35:
                        continue
                    h, nm = line.split(None, 1)
                    nm = nm.lstrip('./')
                    manifest_count += 1
                    lp = os.path.join(LOCAL_FULL, 'recordings', nm)
                    if not os.path.exists(lp):
                        mismatches.append(f'missing {nm}')
                        continue
                    lh = hashlib.md5(open(lp, 'rb').read()).hexdigest()
                    checked_n += 1
                    if lh != h:
                        mismatches.append(f'{nm}: local {lh} != board {h}')
            if checked_n == 0 or checked_n != len(local_mp4s) or manifest_count != len(local_mp4s):
                mismatches.append(f'count mismatch: checked={checked_n} manifest={manifest_count} local_files={len(local_mp4s)}')
            ev('local_copy_verify', checked_mp4=checked_n, local_mp4_files=len(local_mp4s), mismatches=mismatches)
            if mismatches:
                meta['cleanup_board_skipped_reason'] = 'mp4 md5 mismatch'
            else:
                # 全部核对无误才删板上本轮目录（只删 /root/efrec01_truesrc/runs/<label>）
                rm_out = ssh_ok(f'[ -d {RDIR}/recordings ] && rm -rf {RDIR} && echo REMOVED || echo NO_RDIR')
                ev('board_run_dir_cleaned_after_verified_pull', result=rm_out.strip(), freed_df=ssh('df -h / | tail -n 1')[1].strip())
                pulled_ok = True
            # 刷新 meta（含拉取/清理结果）
            with open(os.path.join(LOCAL_FULL, 'meta.json'), 'w', encoding='utf-8') as f:
                json.dump(meta, f, ensure_ascii=False, indent=2)
        except Exception as ex2:
            ev('POST_COLLECT_ERROR', err=repr(ex2), trace=traceback.format_exc()[-1000:])

        # 精选文件拷入仓库证据目录（不含大体积 MP4 与全量每秒快照）
        try:
            repo_d = os.path.abspath(args.repo_dir)
            os.makedirs(repo_d, exist_ok=True)
            src_root = LOCAL_FULL if os.path.isdir(LOCAL_FULL) else WORK_TMP
            copy_files = ['gateway.log', 'stdout.log', 'stderr.log', 'sample.csv', 'status_raw.jsonl',
                          'file_checks.txt', 'recordings_md5.txt', 'config_used.conf', 'meta.json',
                          'events.txt', 'driver_events.jsonl', 'v821_rtsp.log', 'v821_keeper.log', 'sampler.out']
            for fn in copy_files:
                cand_src = [os.path.join(src_root, 'logs', fn)] if fn == 'gateway.log' else []
                cand_src += [os.path.join(src_root, fn), os.path.join(WORK_TMP, fn)]
                for s in cand_src:
                    if os.path.exists(s):
                        shutil.copy2(s, os.path.join(repo_d, fn))
                        if fn == 'gateway.log' and s != os.path.join(src_root, 'gateway.log'):
                            shutil.copy2(s, os.path.join(src_root, 'gateway.log'))
                        break
            for sub in ('check',):
                sd = os.path.join(src_root, sub)
                if os.path.isdir(sd):
                    dd = os.path.join(repo_d, sub)
                    os.makedirs(dd, exist_ok=True)
                    for fn in os.listdir(sd):
                        if fn.endswith(('.log', '.prog', '.jpg')) and not fn.endswith('.copy.log'):
                            shutil.copy2(os.path.join(sd, fn), os.path.join(dd, fn))
            # 精选快照（最多 18 张，均匀+关键时刻覆盖）
            snap_src = os.path.join(src_root, 'snap')
            if os.path.isdir(snap_src):
                snaps = sorted(os.listdir(snap_src))
                pick = set()
                if snaps:
                    pick.update([snaps[0], snaps[-1]])
                    if len(snaps) <= 16:
                        pick.update(snaps)
                    else:
                        for i in range(16):
                            pick.add(snaps[int(i * (len(snaps) - 1) / 15)])
                snap_dst = os.path.join(repo_d, '快照')
                os.makedirs(snap_dst, exist_ok=True)
                for fn in sorted(pick):
                    shutil.copy2(os.path.join(snap_src, fn), os.path.join(snap_dst, fn))
            # MP4 索引解析（本地纯 python，若有 MP4）
            rec_local = os.path.join(LOCAL_FULL, 'recordings')
            if os.path.isdir(rec_local):
                insp_script = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mp4_inspect.py')
                subprocess.run(['C:\\Users\\Windows\\AppData\\Local\\Programs\\Python\\Python311\\python.exe',
                                insp_script, rec_local,
                                os.path.join(repo_d, 'mp4_index.json'),
                                os.path.join(repo_d, 'mp4_index.txt')], capture_output=True, timeout=60)
                shutil.copy2(os.path.join(repo_d, 'mp4_index.json'), os.path.join(LOCAL_FULL, 'mp4_index.json'))
                shutil.copy2(os.path.join(repo_d, 'mp4_index.txt'), os.path.join(LOCAL_FULL, 'mp4_index.txt'))
            with open(os.path.join(repo_d, 'ORCH_FINISHED'), 'w', encoding='utf-8') as f:
                f.write(f'{time.strftime("%F %T")} error={error_text}\n')
        except Exception as ex3:
            ev('CURATE_ERROR', err=repr(ex3))

        ev('ORCHESTRATOR_DONE', had_error=bool(error_text), pulled_ok=pulled_ok)
        EV_F.close()
        TXT_F.close()


if __name__ == '__main__':
    main()
