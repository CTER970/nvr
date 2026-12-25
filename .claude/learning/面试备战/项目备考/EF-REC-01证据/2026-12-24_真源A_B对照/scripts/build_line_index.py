import json
import os
import sys

ev_root = os.path.abspath(sys.argv[1])
tags = sys.argv[2:]
result = {}


def find_lines(path, pred):
    out = []
    with open(path, encoding='utf-8', errors='replace') as f:
        for i, l in enumerate(f, 1):
            l = l.rstrip('\n')
            if pred(l):
                out.append((i, l))
    return out


def first_last(items):
    if not items:
        return {'count': 0, 'first': None, 'last': None, 'samples': []}
    return {
        'count': len(items),
        'first': items[0],
        'last': items[-1],
        'samples': items[:3] + (items[-2:] if len(items) > 3 else []),
    }


for tag in tags:
    d = os.path.join(ev_root, tag)
    if not os.path.isdir(d):
        continue
    g = find_lines(os.path.join(d, 'gateway.log'), lambda _: True)
    serr_path = os.path.join(d, 'stderr.log')
    sout_path = os.path.join(d, 'stdout.log')
    se = find_lines(serr_path, lambda _: True) if os.path.exists(serr_path) else []
    so = find_lines(sout_path, lambda _: True) if os.path.exists(sout_path) else []

    def gl(pat):
        return find_lines(os.path.join(d, 'gateway.log'), lambda l: pat in l)

    seg_new = gl('新录像段:')
    seg_end = gl('输入会话结束')
    avrf = gl('av_read_frame:')
    wf = gl('写帧失败')
    wrec = gl('录像写错误过多')
    sleep_log = gl('休眠')
    fail_open = gl('拉流失败')
    vstream = gl('视频流:')
    dts_err = [x for x in se if 'non monotonically increasing dts' in x[1]]
    dts_out = [x for x in so if 'non monotonically increasing dts' in x[1]]
    ipts_se = [x for x in se if 'Invalid pts' in x[1]]
    ipts_so = [x for x in so if 'Invalid pts' in x[1]]

    # sample.csv line numbers for selected moments
    csv_path = os.path.join(d, 'sample.csv')
    rows = find_lines(csv_path, lambda _: True)
    # header is line 1
    sample_special = {}
    for i, line in rows[1:]:
        if tag == '旧版_A' and ('16:50:31.131' in line or '16:54:10.131' in line or '16:51:35.' in line):
            sample_special[i] = line
        if tag == '旧版_B2' and ('17:12:33.970' in line or '17:14:48.970' in line):
            sample_special[i] = line

    result[tag] = {
        'gateway_log_total_lines': len(g),
        'stderr_total_lines': len(se),
        'stdout_total_lines': len(so),
        '新录像段': first_last(seg_new),
        '输入会话结束': first_last(seg_end),
        'av_read_frame': first_last(avrf),
        '写帧失败': first_last(wf),
        '写错重连': first_last(wrec),
        '休眠重连日志': first_last(sleep_log),
        '拉流失败_open_input': first_last(fail_open),
        '视频流_open_input成功': first_last(vstream),
        'DTS非递增_stderr': first_last(dts_err),
        'DTS非递增_stdout_count': len(dts_out),
        'Invalid_pts_stderr': first_last(ipts_se),
        'Invalid_pts_stdout_count': len(ipts_so),
        'sample_csv_special_rows': sample_special,
    }

out_path = os.path.join(ev_root, '证据行号索引.json')
if os.path.exists(out_path):
    old = json.load(open(out_path, encoding='utf-8'))
    old.update(result)
    result = old
json.dump(result, open(out_path, 'w', encoding='utf-8'), ensure_ascii=False, indent=2)
for k, v in result.items():
    if k in tags:
        print('===', k, 'gw_lines=', v['gateway_log_total_lines'], 'se_lines=', v['stderr_total_lines'])
        for key in ['新录像段', '输入会话结束', 'av_read_frame', '写帧失败', '写错重连', '拉流失败_open_input', '视频流_open_input成功', 'DTS非递增_stderr', 'Invalid_pts_stderr']:
            f = v[key]
            print('  ', key, 'count=', f['count'], 'first=', f['first'], 'last=', f['last'])
