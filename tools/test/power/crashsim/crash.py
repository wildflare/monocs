#!/usr/bin/env python3
# sim run の記録から、電源の切れたイメージを作って調べる（tools/test/power/crashsim/test.sh）。
#   crash.py DIR SIM FSCK [STEP]
# 切れ目: コマンドの前ごと（STEP ごと）と、複数セクタのコマンドの途中（1 セクタ・半分・最後の 1 つ手前まで）。
# fsck.fat の問題のうち、どのファイルにも属さないクラスタ（lost）と、鎖が大きさより長いものは許す
# （場所が無駄になるだけ）。ほかの問題と、sim check の BAD を数える
import os, re, struct, subprocess, sys

d, sim, fsck = sys.argv[1:4]
step = int(sys.argv[4]) if len(sys.argv) > 4 else 1
img = bytearray(open(os.path.join(d, 'start.img'), 'rb').read())
marks = []
for line in open(os.path.join(d, 'marks.txt')):
    a, b = line.split()
    marks.append((int(a), int(b)))
cmds = []
with open(os.path.join(d, 'cmds.bin'), 'rb') as f:
    while True:
        h = f.read(8)
        if len(h) < 8:
            break
        s, n = struct.unpack('<II', h)
        cmds.append((s, n, f.read(512 * n)))
tmp = os.path.join(d, 'cut.img')
allowed = re.compile(r'belong to no file|files, .* folders|problems? found|^note|FSInfo|the FATs differ')
longer = re.compile(r'has (\d+) clusters but its size needs (\d+)')


def minsync(done):
    v = 0
    for a, b in marks:
        if a <= done:
            v = b
    return v


repair = os.environ.get('REPAIR') == '1'   # 切れたイメージを fsck.fat -a で直し、中身と dosfstools でもう一度調べる
stats = {'repair_bad': 0, 'cuts': 0, 'ok': 0, 'lost': 0, 'longer': 0, 'fatdiff': 0, 'empty': 0, 'fsck': 0, 'data': 0}
shown = 0


def test(image, done, where):
    global shown
    with open(tmp, 'wb') as f:
        f.write(image)
    fo = subprocess.run([fsck, '-n', tmp], capture_output=True, text=True).stdout
    co = subprocess.run([sim, 'check', tmp, str(minsync(done))], capture_output=True, text=True).stdout.strip()
    stats['cuts'] += 1
    bad = []
    for line in fo.split('\n'):
        line = line.strip()
        if not line:
            continue
        m = longer.search(line)
        if m and int(m.group(1)) > int(m.group(2)):
            stats['longer'] += 1
            continue
        if 'belong to no file' in line:
            stats['lost'] += 1
        if 'the FATs differ' in line:
            stats['fatdiff'] += 1
        if not allowed.search(line):
            bad.append(line)
    if bad:
        stats['fsck'] += 1
    if not co.startswith('check: ok'):
        stats['data'] += 1
    if 'empty)' in co:
        stats['empty'] += 1
    if repair:
        pre = open(tmp, 'rb').read()
        ra = subprocess.run([fsck, '-a', tmp], capture_output=True, text=True)
        rc = subprocess.run([sim, 'check', tmp, str(minsync(done))], capture_output=True, text=True).stdout.strip()
        rd = subprocess.run(['fsck.fat', '-n', tmp], capture_output=True, text=True).returncode
        if ra.returncode not in (0, 1) or rd != 0 or not rc.startswith('check: ok'):
            stats['repair_bad'] += 1
            if stats['repair_bad'] == 1 and os.environ.get('KEEP'):
                import shutil
                shutil.copy(tmp, os.environ['KEEP'])
                open(os.environ['KEEP'] + '.pre', 'wb').write(pre)
            if shown < 15:
                shown += 1
                print(f'  cut {where}: after fsck.fat -a (exit {ra.returncode}): {rc}, dosfstools {rd}')
    if not bad and co.startswith('check: ok'):
        stats['ok'] += 1
    elif shown < 15:
        shown += 1
        print(f'  cut {where}: {co}' + ('' if not bad else ' | fsck: ' + '; '.join(bad[:3])))


for k, (s, n, data) in enumerate(cmds):
    if k % step == 0:
        test(img, k, f'before command {k}')
    if n > 1:
        for m in sorted({1, n // 2, n - 1}):
            if 0 < m < n:
                part = bytearray(img)
                part[s * 512:(s + m) * 512] = data[:m * 512]
                test(part, k, f'in command {k} after {m}/{n} sectors')
    img[s * 512:(s + n) * 512] = data
test(img, len(cmds), 'after everything')
os.remove(tmp)
print(f"{len(cmds)} commands, {stats['cuts']} cuts: ok {stats['ok']}, fsck problems {stats['fsck']}, "
      f"broken data {stats['data']} (allowed: lost clusters in {stats['lost']}, chain longer than size in {stats['longer']}, "
      f"FAT 2 behind FAT 1 in {stats['fatdiff']}, a new file still empty in {stats['empty']})")
if repair:
    print(f"after fsck.fat -a: {stats['cuts'] - stats['repair_bad']} of {stats['cuts']} cuts clean (dosfstools) with the data intact")
sys.exit(1 if stats['fsck'] or stats['data'] or stats['repair_bad'] else 0)
