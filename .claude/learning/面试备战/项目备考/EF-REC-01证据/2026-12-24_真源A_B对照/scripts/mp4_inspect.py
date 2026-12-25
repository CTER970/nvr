#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""纯 Python MP4 索引检查（无需 ffprobe）：读 mdhd/stts/stsz/stss，给出时基、样本数、媒体时长和首样本是否关键帧。
用法: python mp4_inspect.py <rec_dir> <out_json> <out_txt>
"""
import json
import os
import struct
import sys


def read_boxes(buf, start, end):
    pos = start
    while pos + 8 <= end:
        size = struct.unpack_from('>I', buf, pos)[0]
        btype = buf[pos + 4:pos + 8]
        hdr = 8
        if size == 1:
            if pos + 16 > end:
                break
            size = struct.unpack_from('>Q', buf, pos + 8)[0]
            hdr = 16
        elif size == 0:
            size = end - pos
        if size < hdr:
            break
        yield btype, pos + hdr, min(pos + size, end)
        pos += size


def find_box(buf, start, end, target):
    for bt, s, e in read_boxes(buf, start, end):
        if bt == target:
            return s, e
    return None


def find_path(buf, start, end, path):
    cur = [(start, end)]
    for p in path:
        nxt = None
        for s, e in cur:
            r = find_box(buf, s, e, p)
            if r:
                nxt = r
                break
        if not nxt:
            return None
        cur = [nxt]
    return cur[0]



def parse_fragments(buf, timescale):
    samples = 0
    dur_sum = 0
    keys = 0
    first_sample_dts = None
    first_sample_is_key = None
    first_five_keys = []
    expected_next_dts = None
    max_tfdt_jump_units = 0

    def is_sync_sample(file_off, sample_sz):
        if not sample_sz or sample_sz < 5 or file_off < 0 or file_off + sample_sz > len(buf):
            return None
        pos = file_off
        end = file_off + sample_sz
        # 最多检查前 20 个 NAL（SPS/PPS/SEI 后就是 VCL）
        for _ in range(20):
            if pos + 5 > end:
                break
            nlen = struct.unpack_from('>I', buf, pos)[0]
            if nlen <= 0 or pos + 4 + nlen > end:
                break
            ntype = buf[pos + 4] & 0x1f
            if ntype == 5:
                return True
            pos += 4 + nlen
            if ntype in (1, 19, 20):
                # 已经看到非 IDR 的 VCL 片且前面没有 IDR，判为非关键帧
                return False
        return False

    # 直接走根盒拿精确 moof 文件偏移（含 64bit size 处理）
    pos = 0
    root = []
    while pos + 8 <= len(buf):
        sz = struct.unpack_from('>I', buf, pos)[0]
        bt = buf[pos+4:pos+8]
        hdr = 8
        if sz == 1:
            sz = struct.unpack_from('>Q', buf, pos+8)[0]; hdr = 16
        elif sz == 0:
            sz = len(buf) - pos
        if sz < hdr:
            break
        root.append((bt, pos, hdr, min(pos + sz, len(buf))))
        pos += sz

    for bt, box_pos, hdr, me in root:
        if bt != b'moof':
            continue
        for tbt, ts, te in read_boxes(buf, box_pos + hdr, me):
            if tbt != b'traf':
                continue
            tfhd_def_dur = 0
            tfhd_def_sz = 0
            tfhd = find_box(buf, ts, te, b'tfhd')
            if tfhd:
                s, e = tfhd
                flags = int.from_bytes(buf[s+1:s+4], 'big')
                off = s + 8
                if flags & 0x1: off += 8
                if flags & 0x2: off += 4
                if flags & 0x8:
                    tfhd_def_dur = struct.unpack_from('>I', buf, off)[0]; off += 4
                if flags & 0x10:
                    tfhd_def_sz = struct.unpack_from('>I', buf, off)[0]; off += 4
            base_dts = 0
            tfdt = find_box(buf, ts, te, b'tfdt')
            if tfdt:
                s, e = tfdt
                ver = buf[s]
                base_dts = struct.unpack_from('>Q' if ver == 1 else '>I', buf, s+4)[0]
            if expected_next_dts is not None and timescale:
                jump = abs(base_dts - expected_next_dts)
                if jump > max_tfdt_jump_units:
                    max_tfdt_jump_units = jump
            trun = find_box(buf, ts, te, b'trun')
            if trun:
                s, e = trun
                flags = int.from_bytes(buf[s+1:s+4], 'big')
                n = struct.unpack_from('>I', buf, s+4)[0]
                off = s + 8
                data_off = 0
                if flags & 0x1:
                    data_off = struct.unpack_from('>i', buf, off)[0]; off += 4
                if flags & 0x4: off += 4
                local_dts = base_dts
                sample_file_off = box_pos + data_off
                for i in range(n):
                    dur = tfhd_def_dur
                    ssz = tfhd_def_sz
                    if flags & 0x100:
                        dur = struct.unpack_from('>I', buf, off)[0]; off += 4
                    if flags & 0x200:
                        ssz = struct.unpack_from('>I', buf, off)[0]; off += 4
                    if flags & 0x400: off += 4
                    if flags & 0x800: off += 4
                    ikey = is_sync_sample(sample_file_off, ssz)
                    if i == 0 and first_sample_dts is None:
                        first_sample_dts = local_dts
                        first_sample_is_key = ikey
                    if ikey:
                        keys += 1
                        if len(first_five_keys) < 5:
                            first_five_keys.append(samples + i + 1)
                    local_dts += dur
                    dur_sum += dur
                    sample_file_off += ssz
                expected_next_dts = local_dts
                samples += n
    return samples, dur_sum, keys, first_sample_dts, first_sample_is_key, first_five_keys, max_tfdt_jump_units


def parse_one(path):
    with open(path, 'rb') as f:
        buf = f.read()
    fsize = len(buf)
    info = {'file': os.path.basename(path), 'size_bytes': fsize, 'mdat_brand_ok': b'moov' in buf[:200000] or b'moov' in buf[-200000:]}
    # 找视频轨（只有一个 track，h264）；直接遍历 trak 取第一个
    moov = find_box(buf, 0, len(buf), b'moov')
    if not moov:
        info['error'] = 'no moov'
        return info
    ms, me = moov
    # 遍历所有 trak，选 handler 为 vide 的
    trak = None
    for bt, s, e in read_boxes(buf, ms, me):
        if bt != b'trak':
            continue
        hdlr = find_path(buf, s, e, [b'mdia', b'hdlr'])
        if hdlr and buf[hdlr[0] + 8:hdlr[0] + 12] == b'vide':
            trak = (s, e)
            break
    if trak is None:
        ts, te = ms, me
        info['warning'] = 'vide trak not found, using moov root'
    else:
        ts, te = trak
    mdhd = find_path(buf, ts, te, [b'mdia', b'mdhd'])
    timescale = duration = None
    if mdhd:
        s, e = mdhd
        ver = buf[s]
        if ver == 1:
            timescale = struct.unpack_from('>I', buf, s + 20)[0]
            duration = struct.unpack_from('>Q', buf, s + 24)[0]
        else:
            timescale = struct.unpack_from('>I', buf, s + 12)[0]
            duration = struct.unpack_from('>I', buf, s + 16)[0]
    info['timescale'] = timescale
    info['mdhd_duration_units'] = duration
    info['mdhd_duration_s'] = round(duration / timescale, 4) if (duration is not None and timescale) else None

    stbl_path = [b'mdia', b'minf', b'stbl']
    stts = find_path(buf, ts, te, stbl_path + [b'stts'])
    deltas_sum = 0
    sample_count_stts = 0
    if stts:
        s, e = stts
        n = struct.unpack_from('>I', buf, s + 4)[0]
        off = s + 8
        for _ in range(n):
            if off + 8 > e:
                break
            cnt, delta = struct.unpack_from('>II', buf, off)
            deltas_sum += cnt * delta
            sample_count_stts += cnt
            off += 8
    info['stts_sample_count'] = sample_count_stts
    info['stts_media_duration_s'] = round(deltas_sum / timescale, 4) if timescale else None
    if timescale and sample_count_stts:
        info['avg_fps_from_stts'] = round(sample_count_stts * timescale / deltas_sum, 3) if deltas_sum else None

    stsz = find_path(buf, ts, te, stbl_path + [b'stsz'])
    n_sample = None
    if stsz:
        s, e = stsz
        fixed_sz, n_sample = struct.unpack_from('>II', buf, s + 4)
        info['sample_size_fixed'] = fixed_sz
    info['stsz_sample_count'] = n_sample

    stss = find_path(buf, ts, te, stbl_path + [b'stss'])
    keys = []
    if stss:
        s, e = stss
        n = struct.unpack_from('>I', buf, s + 4)[0]
        off = s + 8
        for _ in range(n):
            if off + 4 > e:
                break
            keys.append(struct.unpack_from('>I', buf, off)[0])
            off += 4
    info['keyframe_count'] = len(keys) if stss else ('all' if n_sample else 0)
    info['first_sample_is_key'] = (1 in keys) if stss else bool(n_sample)
    info['first_five_key_indices'] = keys[:5]
    if info['stts_sample_count'] == 0:
        ns, dsum, nkeys, fds, fkey, fkeys, maxj = parse_fragments(buf, timescale)
        info["max_tfdt_step_deviation_s"] = round(maxj / timescale, 4) if timescale else None
        info['mp4_mode'] = 'fragmented(moof/trun)'
        info['fragment_sample_count'] = ns
        info['stts_sample_count'] = ns
        info['stts_media_duration_s'] = round(dsum / timescale, 4) if timescale else None
        info['avg_fps_from_stts'] = round(ns * timescale / dsum, 3) if (timescale and dsum) else None
        info['stsz_sample_count'] = ns
        info['keyframe_count'] = nkeys
        info['first_sample_is_key'] = fkey
        info['first_sample_dts_units'] = fds
        info['first_sample_dts_s'] = round(fds / timescale, 6) if (fds is not None and timescale) else None
        info['last_sample_dts_end_s'] = round((fds + dsum) / timescale, 6) if (fds is not None and timescale) else None
        info['first_five_key_indices'] = fkeys
    else:
        info['mp4_mode'] = 'classic(stbl)'
    return info


def main():
    rec_dir, out_json, out_txt = sys.argv[1:4]
    rows = []
    for n in sorted(os.listdir(rec_dir)):
        if n.endswith('.mp4'):
            try:
                rows.append(parse_one(os.path.join(rec_dir, n)))
            except Exception as ex:
                rows.append({'file': n, 'error': repr(ex)})
    with open(out_json, 'w', encoding='utf-8') as f:
        json.dump(rows, f, ensure_ascii=False, indent=2)
    lines = []
    for r in rows:
        lines.append(f"{r.get('file')} size={r.get('size_bytes')} timescale={r.get('timescale')} mdhd_s={r.get('mdhd_duration_s')} stts_s={r.get('stts_media_duration_s')} samples={r.get('stsz_sample_count')} keys={r.get('keyframe_count')} first_key={r.get('first_sample_is_key')} fps={r.get('avg_fps_from_stts')}" if 'mdhd_duration_s' in r else str(r))
    text = '\n'.join(lines) + '\n'
    with open(out_txt, 'w', encoding='utf-8') as f:
        f.write(text)
    print(text)


if __name__ == '__main__':
    main()
