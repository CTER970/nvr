#!/usr/bin/env python3
"""Minimal RTSP server + pull client used only for the EdgeFusion environment check.

It stands in for the V821 camera when that board is unreachable:
  * server mode  : loops an H.264 Annex-B file as rtsp://<bind>:<port>/<path> (RTP over TCP, interleaved)
  * --info       : analyses an H.264 Annex-B file and exits
  * --pull URL   : acts as an RTSP client (DESCRIBE/SETUP/PLAY over TCP), counts RTP data, exits

Plain Python 3 standard library only (no ffmpeg, no downloads).
Supported server methods: OPTIONS, DESCRIBE, SETUP (RTP/AVP/TCP), PLAY, GET_PARAMETER,
SET_PARAMETER, TEARDOWN.
"""
import argparse
import base64
import re
import socket
import struct
import sys
import threading
import time

START = re.compile(b'\x00\x00\x01')
EPB = re.compile(b'\x00\x00\x03')
SLICE_TYPES = (1, 2, 3, 4, 5)
SSRC = 0x5E1F0042  # "EdgeFusion" test ssrc
SLICE_NAME = {0: 'P', 1: 'B', 2: 'I', 3: 'SP', 4: 'SI'}


# --------------------------------------------------------------------------- bit reader / SPS
class Bits(object):
    def __init__(self, b):
        self.b = b
        self.p = 0

    def u(self, n):
        v = 0
        for _ in range(n):
            if (self.p >> 3) >= len(self.b):
                raise ValueError('short rbsp')
            v = (v << 1) | ((self.b[self.p >> 3] >> (7 - (self.p & 7))) & 1)
            self.p += 1
        return v

    def ue(self):
        z = 0
        while self.u(1) == 0:
            z += 1
            if z > 31:
                raise ValueError('bad exp-golomb')
        return (1 << z) - 1 + (self.u(z) if z else 0)

    def se(self):
        k = self.ue()
        return (k + 1) // 2 if k & 1 else -(k // 2)


def rbsp(nal):
    return EPB.sub(b'\x00\x00', nal)[1:]          # drop emulation prevention bytes and the NAL header


def skip_scaling_list(br, size):
    last, nxt = 8, 8
    for _ in range(size):
        if nxt != 0:
            nxt = (last + br.se() + 256) % 256
        last = last if nxt == 0 else nxt


def parse_sps(nal):
    r = Bits(rbsp(nal))
    profile = r.u(8)
    r.u(8)
    level = r.u(8)
    r.ue()
    if profile in (100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135):
        cf = r.ue()
        if cf == 3:
            r.u(1)
        r.ue()
        r.ue()
        r.u(1)
        if r.u(1):
            for i in range(8 if cf != 3 else 12):
                if r.u(1):
                    skip_scaling_list(r, 16 if i < 6 else 64)
    r.ue()                                         # log2_max_frame_num_minus4
    poc = r.ue()
    if poc == 0:
        r.ue()
    elif poc == 1:
        r.u(1)
        r.se()
        r.se()
        for _ in range(r.ue()):
            r.se()
    r.ue()                                         # max_num_ref_frames
    r.u(1)                                         # gaps_in_frame_num_value_allowed_flag
    w, h = r.ue(), r.ue()
    frame_mbs_only = r.u(1)
    if not frame_mbs_only:
        r.u(1)
    r.u(1)                                         # direct_8x8_inference_flag
    cl = cr = ct = cb = 0
    if r.u(1):
        cl, cr, ct, cb = r.ue(), r.ue(), r.ue(), r.ue()
    fps = None
    if r.u(1):                                     # vui_parameters_present_flag
        if r.u(1):                                 # aspect_ratio_info_present_flag
            if r.u(8) == 255:
                r.u(16)
                r.u(16)
        if r.u(1):
            r.u(1)
        if r.u(1):                                 # video_signal_type_present_flag
            r.u(3)
            r.u(1)
            if r.u(1):
                r.u(8)
                r.u(8)
                r.u(8)
        if r.u(1):
            r.ue()
            r.ue()
        if r.u(1):                                 # timing_info_present_flag
            num = r.u(32)
            scale = r.u(32)
            if r.u(1) and num:
                fps = scale / (2.0 * num)
    return dict(profile=profile, level=level,
                width=(w + 1) * 16 - (cl + cr) * 2,
                height=(2 - frame_mbs_only) * (h + 1) * 16 - (ct + cb) * 2, fps=fps)


def slice_head(nal):
    r = Bits(rbsp(nal))
    first_mb = r.ue()
    stype = r.ue() % 5
    return first_mb, stype


# --------------------------------------------------------------------------- Annex-B -> access units
def split_nals(data):
    starts = [m.start() for m in START.finditer(data)]
    nals = []
    for i, s in enumerate(starts):
        e = starts[i + 1] if i + 1 < len(starts) else len(data)
        payload = data[s + 3:e]
        if i + 1 < len(starts):
            payload = payload.rstrip(b'\x00')      # trailing zero bytes belong to the next start code
        if payload:
            nals.append(payload)
    return nals


def group_aus(nals):
    aus, cur, has_slice = [], [], False
    for nal in nals:
        t = nal[0] & 0x1f
        if t in SLICE_TYPES:
            try:
                first_mb, _ = slice_head(nal)
            except ValueError:
                first_mb = 0
            if has_slice and first_mb == 0:        # first slice of a new picture
                aus.append(cur)
                cur = []
            cur.append(nal)
            has_slice = True
        else:
            if has_slice and t in (6, 7, 8, 9):    # SEI/SPS/PPS/AUD announce the next picture
                aus.append(cur)
                cur, has_slice = [], False
            cur.append(nal)
    if cur:
        aus.append(cur)
    # start at the first IDR so a player can decode immediately
    for i, au in enumerate(aus):
        if any((n[0] & 0x1f) == 5 for n in au):
            return aus[i:]
    return aus


class Stream(object):
    def __init__(self, path):
        with open(path, 'rb') as f:
            data = f.read()
        self.nals = split_nals(data)
        self.aus = group_aus(self.nals)
        self.sps = next((n for n in self.nals if (n[0] & 0x1f) == 7), None)
        self.pps = next((n for n in self.nals if (n[0] & 0x1f) == 8), None)
        if self.sps is None or self.pps is None or not self.aus:
            raise SystemExit('file has no SPS/PPS or no slices: not an H.264 Annex-B stream')
        self.sps_info = parse_sps(self.sps)

    def sprop(self):
        return base64.b64encode(self.sps).decode() + ',' + base64.b64encode(self.pps).decode()

    def profile_level_id(self):
        return '%02X%02X%02X' % (self.sps[1], self.sps[2], self.sps[3])

    def info(self, fps):
        kinds = {}
        stypes = {}
        idr = 0
        au_sizes = []
        for au in self.aus:
            au_sizes.append(sum(len(n) for n in au))
            for n in au:
                t = n[0] & 0x1f
                kinds[t] = kinds.get(t, 0) + 1
                if t in SLICE_TYPES:
                    st = slice_head(n)[1]
                    stypes[st] = stypes.get(st, 0) + 1
                    if t == 5:
                        idr += 1
        i = self.sps_info
        print('sps: profile_idc=%d level_idc=%d (%dx%d) vui_fps=%s' % (
            i['profile'], i['level'], i['width'], i['height'], i['fps']))
        print('nal types (type:count): %s' % ' '.join('%d:%d' % kv for kv in sorted(kinds.items())))
        print('access units=%d  IDR pictures=%d  slices by type: %s' % (
            len(self.aus), idr, ' '.join('%s:%d' % (SLICE_NAME[k], v) for k, v in sorted(stypes.items()))))
        if au_sizes:
            avg = sum(au_sizes) / float(len(au_sizes))
            print('bytes/picture avg=%.0f max=%d ; at %.2f fps -> %.0f kbit/s, loop length %.1f s' % (
                avg, max(au_sizes), fps, avg * fps * 8 / 1000.0, len(self.aus) / fps))
        print('sprop-parameter-sets=%s  profile-level-id=%s' % (self.sprop(), self.profile_level_id()))


# --------------------------------------------------------------------------- RTP packetisation (RFC 6184)
def rtp_packets(au, seq, ts, mtu):
    pkts = []
    for i, nal in enumerate(au):
        last_nal = (i == len(au) - 1)
        if len(nal) <= mtu:
            m = 0x80 if last_nal else 0
            pkts.append(struct.pack('>BBHII', 0x80, m | 96, seq, ts, SSRC) + nal)
            seq = (seq + 1) & 0xffff
        else:
            # fragment the NAL payload (everything after the 1-byte NAL header) into mtu-1 byte pieces
            chunks = [nal[1 + j:1 + j + mtu - 1] for j in range(0, len(nal) - 1, mtu - 1)]
            for k, c in enumerate(chunks):
                s = 0x80 if k == 0 else 0
                e = (k == len(chunks) - 1)
                m = 0x80 if (e and last_nal) else 0
                fu = bytes([(nal[0] & 0xe0) | 28, (nal[0] & 0x1f) | s | (0x40 if e else 0)])
                pkts.append(struct.pack('>BBHII', 0x80, m | 96, seq, ts, SSRC) + fu + c)
                seq = (seq + 1) & 0xffff
    return pkts, seq


def interleaved(packets, channel=0):
    return b''.join(b'$' + bytes([channel]) + struct.pack('>H', len(p)) + p for p in packets)


# --------------------------------------------------------------------------- RTSP plumbing
def read_request(conn):
    buf = b''
    while b'\r\n\r\n' not in buf:
        d = conn.recv(4096)
        if not d:
            return None
        buf += d
        if len(buf) > 65536:
            return None
    head, body = buf.split(b'\r\n\r\n', 1)
    lines = head.split(b'\r\n')
    parts = lines[0].split(b' ')
    if len(parts) < 3:
        return None
    method, target = parts[0].decode(), parts[1].decode()
    hdrs = {}
    for ln in lines[1:]:
        if b':' in ln:
            k, v = ln.split(b':', 1)
            hdrs[k.strip().lower().decode()] = v.strip().decode()
    length = int(hdrs.get('content-length', '0') or 0)
    while len(body) < length:
        d = conn.recv(4096)
        if not d:
            break
        body += d
    return method, target, hdrs, body[:length]


def read_response(conn):
    req = read_request(conn)
    if req is None:
        return None
    method, target, hdrs, body = req          # status line comes back in "method"/"target"
    return target, hdrs, body


def log(msg):
    sys.stderr.write('[rtsp_test] %s %s\n' % (time.strftime('%H:%M:%S'), msg))
    sys.stderr.flush()


def serve_client(conn, addr, cfg):
    st = {'seq': 1, 'ts': 0, 'stop': threading.Event()}
    sender = None

    def reply(code, reason, cseq, extra, body=b''):
        head = 'RTSP/1.0 %d %s\r\nCSeq: %s\r\n%s' % (code, reason, cseq, extra)
        if body:
            head += 'Content-Length: %d\r\n' % len(body)
        conn.sendall(head.encode() + b'\r\n' + body)

    log('client connected from %s' % (addr,))
    try:
        while True:
            req = read_request(conn)
            if req is None:
                break
            method, target, hdrs, _ = req
            cseq = hdrs.get('cseq', '0')
            log('%s %s' % (method, target))
            if method == 'OPTIONS':
                reply(200, 'OK', cseq, 'Public: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN, GET_PARAMETER, SET_PARAMETER\r\n')
            elif method == 'DESCRIBE':
                base = target if target.endswith('/') else target + '/'
                if not base.startswith('rtsp://'):
                    base = 'rtsp://%s:%d/%s/' % (cfg.bind, cfg.port, cfg.path)
                sdp = ('v=0\r\no=- 0 0 IN IP4 %s\r\ns=EdgeFusion env check test source\r\nc=IN IP4 %s\r\nt=0 0\r\n'
                       'a=control:*\r\nm=video 0 RTP/AVP 96\r\na=rtpmap:96 H264/90000\r\n'
                       'a=fmtp:96 packetization-mode=1; profile-level-id=%s; sprop-parameter-sets=%s\r\n'
                       'a=control:track0\r\n') % (cfg.bind, cfg.bind, cfg.stream.profile_level_id(), cfg.stream.sprop())
                reply(200, 'OK', cseq, 'Content-Base: %s\r\nContent-Type: application/sdp\r\n' % base, sdp.encode())
            elif method == 'SETUP':
                tr = hdrs.get('transport', '')
                if 'TCP' not in tr:
                    reply(461, 'Unsupported Transport', cseq, '')
                    continue
                m = re.search(r'interleaved=(\d+)-(\d+)', tr)
                cfg.channel = int(m.group(1)) if m else 0
                sess = '%08X' % (int(time.time()) & 0xffffffff)
                reply(200, 'OK', cseq, 'Session: %s;timeout=60\r\nTransport: RTP/AVP/TCP;interleaved=%d-%d;ssrc=%08X\r\n'
                      % (sess, cfg.channel, cfg.channel + 1, SSRC))
            elif method == 'PLAY':
                st['seq'], st['ts'] = 1, 1234
                sender = threading.Thread(target=send_stream, args=(conn, cfg, st), daemon=True)
                sender.start()
                reply(200, 'OK', cseq,
                      'Session: %s\r\nRTP-Info: url=%strack0;seq=%d;rtptime=%d\r\nRange: npt=0.000-\r\n'
                      % (hdrs.get('session', '0'), target if target.endswith('/') else target + '/', 1, 1234))
            elif method == 'TEARDOWN':
                st['stop'].set()
                reply(200, 'OK', cseq, 'Session: %s\r\n' % hdrs.get('session', '0'))
                break
            elif method in ('GET_PARAMETER', 'SET_PARAMETER'):
                reply(200, 'OK', cseq, 'Session: %s\r\n' % hdrs.get('session', ''))
            else:
                reply(501, 'Not Implemented', cseq, '')
    except (OSError, ValueError) as e:
        log('client %s ended: %r' % (addr, e))
    finally:
        st['stop'].set()
        try:
            conn.close()
        except OSError:
            pass
        if sender is not None:
            sender.join(2.0)
        log('client %s closed' % (addr,))


def send_stream(conn, cfg, st):
    aus = cfg.stream.aus
    step = int(round(90000.0 / cfg.fps))
    idx, seq, ts, n = 0, st['seq'], st['ts'], 0
    t0 = time.monotonic()
    try:
        while not st['stop'].is_set():
            pkts, seq = rtp_packets(aus[idx], seq, ts, cfg.mtu)
            conn.sendall(interleaved(pkts, cfg.channel))
            ts = (ts + step) & 0xffffffff
            idx, n = (idx + 1) % len(aus), n + 1
            delay = t0 + n / float(cfg.fps) - time.monotonic()
            if delay > 0:
                st['stop'].wait(delay)
            elif delay < -1.0:
                t0 = time.monotonic() - n / float(cfg.fps)   # fell behind: resynchronise the pace
    except OSError as e:
        log('sender stopped: %r' % (e,))
    st['stop'].set()


def run_server(cfg):
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((cfg.bind, cfg.port))
    srv.listen(8)
    log('serving rtsp://%s:%d/%s  (%d pictures, %.2f fps, mtu %d)' % (
        cfg.bind, cfg.port, cfg.path, len(cfg.stream.aus), cfg.fps, cfg.mtu))
    sys.stderr.flush()
    while True:
        conn, addr = srv.accept()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        threading.Thread(target=serve_client, args=(conn, addr, cfg), daemon=True).start()


def run_pull(url, seconds, mtu):
    m = re.match(r'rtsp://([^:/]+):?(\d+)?/(.*)', url)
    if not m:
        raise SystemExit('bad rtsp url')
    host, port, path = m.group(1), int(m.group(2) or 554), m.group(3)
    base = 'rtsp://%s:%d/%s' % (host, port, path)
    conn = socket.create_connection((host, port), timeout=8)
    conn.settimeout(8)

    def call(method, target, extra, body=b''):
        head = '%s %s RTSP/1.0\r\nCSeq: %d\r\n%s' % (method, target, call.n, extra)
        call.n += 1
        if body:
            head += 'Content-Length: %d\r\n' % len(body)
        conn.sendall(head.encode() + b'\r\n' + body)
        return read_response(conn)

    call.n = 1
    print(call('OPTIONS', base, 'User-Agent: rtsp_test_server.py --pull\r\n')[:2])
    status, hdrs, body = call('DESCRIBE', base, 'Accept: application/sdp\r\n')
    print('DESCRIBE ->', status)
    print(body.decode(errors='replace').strip())
    control = hdrs.get('content-base', base)
    control = control if control.endswith('/') else control + '/'
    mctl = re.search(r'a=control:(\S+)', body.decode(errors='replace'))
    track = mctl.group(1) if mctl else 'track0'
    track = track if track.startswith('rtsp://') else control + track
    status, hdrs, _ = call('SETUP', track, 'Transport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n')
    print('SETUP ->', status, '|', hdrs.get('transport', ''))
    session = hdrs.get('session', '').split(';')[0]
    status, hdrs, _ = call('PLAY', base, 'Session: %s\r\nRange: npt=0.000-\r\n' % session)
    print('PLAY ->', status, '|', hdrs.get('rtp-info', ''))
    tr = hdrs.get('transport', '')
    mm = re.search(r'interleaved=(\d+)', tr)
    chan = int(mm.group(1)) if mm else 0
    pkts = total = marks = 0
    first_ts = last_ts = None
    seqs = []
    buf = b''
    end = time.time() + seconds
    while time.time() < end:
        try:
            d = conn.recv(65536)
        except socket.timeout:
            break
        if not d:
            break
        buf += d
        while len(buf) >= 4:
            if buf[0] != 0x24:
                off = buf.find(b'$')
                if off < 0:
                    buf = b''
                    break
                buf = buf[off:]
                continue
            ln = struct.unpack('>H', buf[2:4])[0]
            if len(buf) < 4 + ln:
                break
            p = buf[4:4 + ln]
            buf = buf[4 + ln:]
            if len(p) >= 12 and p[1] & 0x7f == 96:
                pkts += 1
                total += ln
                marks += 1 if (p[1] & 0x80) else 0
                seqs.append(struct.unpack('>H', p[2:4])[0])
                tsv = struct.unpack('>I', p[4:8])[0]      # RTP timestamp (bytes 4..7)
                first_ts = first_ts if first_ts is not None else tsv
                last_ts = tsv
    span = ((last_ts - first_ts) & 0xffffffff) / 90000.0 if first_ts is not None else 0
    print('received in %.1fs: %d RTP packets, %d bytes, marker(access-unit end) bits=%d, media time span=%.2fs, ~%d kbit/s'
          % (seconds, pkts, total, marks, span, total * 8 / 1000.0 / seconds if seconds else 0))
    lost = sum(1 for a, b in zip(seqs, seqs[1:]) if ((b - a) & 0xffff) != 1)
    print('sequence gaps: %d' % lost)
    try:
        call('TEARDOWN', base, 'Session: %s\r\n' % session)
    except Exception:
        pass
    conn.close()
    return 0 if pkts > 0 else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('file', nargs='?', help='H.264 Annex-B file')
    ap.add_argument('--info', action='store_true')
    ap.add_argument('--bind', default='127.0.0.1')
    ap.add_argument('--port', type=int, default=9554)
    ap.add_argument('--path', default='ch0')
    ap.add_argument('--fps', type=float, default=15.0)
    ap.add_argument('--mtu', type=int, default=1400)
    ap.add_argument('--pull', metavar='URL', help='client mode: pull an rtsp:// URL over TCP and count RTP data')
    ap.add_argument('--seconds', type=float, default=5.0)
    cfg = ap.parse_args()
    if cfg.pull:
        sys.exit(run_pull(cfg.pull, cfg.seconds, cfg.mtu))
    if not cfg.file:
        ap.error('file is required (or use --pull)')
    cfg.stream = Stream(cfg.file)
    if cfg.info:
        cfg.stream.info(cfg.fps)
        return
    cfg.channel = 0
    run_server(cfg)


if __name__ == '__main__':
    main()
