#!/usr/bin/env python3
# 電源断の後、SD カードに残った中身を、Monocs が書き出したもの（wbtrace の記録）と比べる（tools/test/power/run.sh）
#   analyze.py recv PORT FILE    wbtrace のパケットを受けて FILE に足していく（止めるまで）
#   analyze.py check FILE OUTDIR 実機のカードのセクタを読み（secdump.c）、セクタごとに分ける:
#     ok        いちばん新しい書き終わった版（か、書いている途中だった版）と同じ
#     STALE     もっと古い書き終わった版と同じ（カードが、書き終えたと答えた中身を古いものに戻した）
#     OTHER     どの版とも違う（書いている途中で切れて半端になった、か起動の後に書き換えられた）
#   FAT の領域のセクタは中身まで受けているので、4 バイトの項目ごとにも比べる
import os, signal, socket, struct, subprocess, sys, time

HEAD = struct.Struct('<4sIIIIIQ')
R = os.path.abspath(os.path.join(os.path.dirname(__file__), '../../..'))
NOS = [sys.executable, os.path.join(R, 'tools/uart/nos.py')]


def recv(port, path):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 8 << 20)
    s.bind(('0.0.0.0', port))
    signal.signal(signal.SIGTERM, lambda *a: sys.exit(0))
    with open(path, 'ab') as f:
        while True:
            d = s.recv(4096)
            f.write(struct.pack('<dH', time.time(), len(d)) + d)
            f.flush()


def load(path):
    out = []
    with open(path, 'rb') as f:
        b = f.read()
    i = 0
    while i + 10 <= len(b):
        t, n = struct.unpack_from('<dH', b, i)
        d = b[i + 10:i + 10 + n]
        i += 10 + n
        if len(d) >= HEAD.size and d[:4] == b'WBT1':
            out.append((t, d))
    return out


def fnv(b):
    h = 2166136261
    for c in b:
        h = ((h ^ c) * 16777619) & 0xffffffff
    return h


def parse(pkts):
    # versions[sector] = [[run, hash, content or None, acked, t_ack], ...]（書いた順）
    versions, runs, seqs = {}, [], []
    cur = None
    for t, d in pkts:
        magic, seq, kind, sector, count, ok, t_us = HEAD.unpack_from(d)
        body = d[HEAD.size:]
        seqs.append(seq)
        if kind == 0:
            cur = len(runs)
            runs.append({'start': sector, 'count': count, 'acked': None, 't': t})
        elif kind == 1 and cur is not None:
            for k in range(count):
                h, = struct.unpack_from('<I', body, 4 * k)
                versions.setdefault(sector + k, []).append([cur, h, None, False, None])
        elif kind == 2 and cur is not None:
            versions.setdefault(sector, []).append([cur, fnv(body), body, False, None])
        elif kind == 3:
            for i in range(len(runs) - 1, -1, -1):
                r = runs[i]
                if r['start'] == sector and r['count'] == count and r['acked'] is None:
                    r['acked'] = bool(ok)
                    r['t_ack'] = t
                    break
    for vs in versions.values():
        for v in vs:
            r = runs[v[0]]
            v[3] = bool(r['acked'])
            v[4] = r.get('t_ack')
    gaps = 0
    seqs.sort()
    for a, b in zip(seqs, seqs[1:]):
        if b > a + 1:
            gaps += b - a - 1
    return versions, runs, gaps


def ranges(nums):
    nums = sorted(nums)
    out, i = [], 0
    while i < len(nums):
        j = i
        while j + 1 < len(nums) and nums[j + 1] == nums[j] + 1:
            j += 1
        out.append((nums[i], nums[j]))
        i = j + 1
    return out


def nos(*args):
    return subprocess.run(NOS + list(args), capture_output=True, text=True, timeout=600)


def check(path, outdir):
    os.makedirs(outdir, exist_ok=True)
    pkts = load(path)
    if not pkts:
        print('    trace: no packets')
        return 1
    versions, runs, gaps = parse(pkts)
    t_end = pkts[-1][0]
    acked = [r for r in runs if r['acked']]
    print(f'    trace: {len(pkts)} packets ({gaps} lost), {len(runs)} writes '
          f'({len(runs) - len(acked)} not acknowledged), {len(versions)} sectors')
    lst = os.path.join(outdir, 'sectors.txt')
    with open(lst, 'w') as f:
        for a, b in ranges(versions):
            f.write(f'{a}-{b}\n' if a != b else f'{a}\n')
    r = nos('push', lst, '/tmp/seclist')
    if r.returncode:
        print('    push failed:', r.stderr.strip()[-200:])
        return 1
    r = nos('cmd', ' run /root/secdump.c hash /tmp/seclist')
    card = {}
    for line in r.stdout.split('\n'):
        p = line.split()
        if len(p) == 2 and p[0].isdigit():
            card[int(p[0])] = int(p[1], 16)
    full = sorted(s for s, vs in versions.items() if any(v[2] is not None for v in vs))
    cardfull = {}
    for a, b in ranges(full):
        r = nos('cmd', f' run /root/secdump.c hex {a} {b - a + 1}')
        for line in r.stdout.split('\n'):
            p = line.split()
            if len(p) == 2 and p[0].isdigit():
                cardfull[int(p[0])] = bytes.fromhex(p[1])
    with open(os.path.join(outdir, 'card_fat.bin'), 'wb') as f:
        for s in full:
            if s in cardfull:
                f.write(struct.pack('<I', s) + cardfull[s])
    counts = {'ok': 0, 'STALE': 0, 'OTHER': 0, 'unread': 0}
    lines = []
    for s in sorted(versions):
        vs = versions[s]
        if s not in card:
            counts['unread'] += 1
            continue
        h = card[s]
        last_acked = max((i for i, v in enumerate(vs) if v[3]), default=-1)
        good = set(i for i, v in enumerate(vs) if i >= last_acked and (i == last_acked or not v[3]))
        match = [i for i, v in enumerate(vs) if v[1] == h]
        if any(i in good for i in match):
            counts['ok'] += 1
            continue
        if match:
            kind = 'STALE'
            i = max(match)
            age = t_end - vs[last_acked][4] if last_acked >= 0 and vs[last_acked][4] else None
            desc = (f'sector {s}: holds version {i + 1} of {len(vs)} (run {vs[i][0]}); the newest written one '
                    f'was acknowledged {age:.2f} s before the trace ended' if age is not None else
                    f'sector {s}: holds version {i + 1} of {len(vs)}')
        else:
            kind = 'OTHER'
            desc = f'sector {s}: matches none of its {len(vs)} versions'
        counts[kind] += 1
        if s in cardfull and last_acked >= 0 and vs[last_acked][2] is not None:
            now, want = cardfull[s], vs[last_acked][2]
            diff = []
            for k in range(0, 512, 4):
                a, = struct.unpack_from('<I', now, k)
                b, = struct.unpack_from('<I', want, k)
                if a != b:
                    olds = [j + 1 for j, v in enumerate(vs) if v[2] is not None and struct.unpack_from('<I', v[2], k)[0] == a]
                    diff.append(f'[{k // 4}] card {a:08x} written {b:08x}' + (f' (= version {olds[-1]})' if olds else ''))
            desc += f'; {len(diff)} FAT entries differ: ' + ', '.join(diff[:6]) + (' ...' if len(diff) > 6 else '')
        lines.append(f'{kind} {desc}')
    with open(os.path.join(outdir, 'result.txt'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    print('    sectors: ' + ', '.join(f'{k} {v}' for k, v in counts.items()))
    for l in lines[:12]:
        print('      ' + l)
    if len(lines) > 12:
        print(f'      ... ({len(lines)} in {outdir}/result.txt)')
    return 0


if __name__ == '__main__':
    if len(sys.argv) == 4 and sys.argv[1] == 'recv':
        recv(int(sys.argv[2]), sys.argv[3])
    elif len(sys.argv) == 4 and sys.argv[1] == 'check':
        sys.exit(check(sys.argv[2], sys.argv[3]))
    else:
        sys.exit('usage: analyze.py recv PORT FILE | check FILE OUTDIR')
