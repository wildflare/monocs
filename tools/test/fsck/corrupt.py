#!/usr/bin/env python3
# FAT32 のイメージ（区画だけ）をわざと壊す（tools/test/fsck/test.sh）。
#   corrupt.py IMAGE KIND
# KIND: size（ファイルの大きさを増やす）、cross（2 つ目のファイルの始まりを 1 つ目と同じに）、
#       lost（空きのクラスタを使用中に）、fats（2 つ目の FAT だけ変える）、free（鎖の途中を空きに）、
#       dotdot（フォルダの「..」を変える）
import struct, sys

img, kind = sys.argv[1], sys.argv[2]
f = open(img, 'r+b')
b = f.read(512)
bps, spc = struct.unpack_from('<HB', b, 11)
res, nf = struct.unpack_from('<HB', b, 14)
fsz, = struct.unpack_from('<I', b, 36)
root, = struct.unpack_from('<I', b, 44)
fat0 = res * bps
data = (res + nf * fsz) * bps
csz = spc * bps

def fat_get(c):
    f.seek(fat0 + c * 4); return struct.unpack('<I', f.read(4))[0] & 0x0FFFFFFF

def fat_set(c, v, which=None):
    for i in range(nf) if which is None else [which]:
        f.seek(fat0 + i * fsz * bps + c * 4); f.write(struct.pack('<I', v))

def entries(cl):
    # フォルダの (位置, 名前, 属性, 始まり, 大きさ)
    out = []
    while cl < 0x0FFFFFF8:
        f.seek(data + (cl - 2) * csz); blk = f.read(csz)
        for o in range(0, csz, 32):
            e = blk[o:o + 32]
            if e[0] == 0: return out
            if e[0] == 0xE5 or e[11] & 0x3F == 0x0F or e[11] & 8: continue
            start = struct.unpack_from('<H', e, 20)[0] << 16 | struct.unpack_from('<H', e, 26)[0]
            out.append((data + (cl - 2) * csz + o, e[:11], e[11], start, struct.unpack_from('<I', e, 28)[0]))
        cl = fat_get(cl)
    return out

top = entries(root)
big = [e for e in top if not e[2] & 0x10 and e[4] > 2 * csz]
small = [e for e in top if not e[2] & 0x10 and 0 < e[4]]
folders = [e for e in top if e[2] & 0x10]
if kind == 'size':
    e = small[0]; f.seek(e[0] + 28); f.write(struct.pack('<I', e[4] + 10 * csz))
elif kind == 'longer':     # 電源が切れて、鎖が大きさより長く残った形
    e = big[0]; f.seek(e[0] + 28); f.write(struct.pack('<I', csz + 1))
elif kind == 'cross':
    a, c = small[0], small[1]
    f.seek(c[0] + 20); f.write(struct.pack('<H', a[3] >> 16)); f.seek(c[0] + 26); f.write(struct.pack('<H', a[3] & 0xFFFF))
elif kind == 'lost':
    tot = struct.unpack_from('<H', b, 19)[0] or struct.unpack_from('<I', b, 32)[0]
    n = (tot - data // bps) // spc + 2      # 本当にあるクラスタの番号の終わり
    for c in range(n - 1, 2, -1):
        if fat_get(c) == 0: fat_set(c, 0x0FFFFFFF); break
elif kind == 'fats':
    fat_set(small[0][3], 0x0FFFFFF8 if fat_get(small[0][3]) != 0x0FFFFFF8 else 0x0FFFFFFF, which=1)
elif kind == 'free':
    fat_set(big[0][3], 0)
elif kind == 'dotdot':
    d = entries(folders[0][3])
    f.seek(d[1][0] + 26); f.write(struct.pack('<H', 12345))
f.close()
