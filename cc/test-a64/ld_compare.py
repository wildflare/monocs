#!/usr/bin/env python3
# slimld のイメージと、GNU ld のイメージ（ELF を objcopy -O binary したもの）を比べる。
#
#   python3 ld_compare.py gnu.elf gnu.img slimld.img
#
# GOT の項目の並びは GNU ld と slimld で異なる（ld.c の冒頭を参照）ので、次の違いだけを許す:
#   - .got の中身（ただし、項目の値の集まりは同じであること）
#   - GOT から読む adrp・ldr（64 ビット、符号なしオフセット）の即値。両方が GOT の、同じ値の項目を指していること
#     （GOT が 4KB の境目をまたぐと、項目の並びの違いで adrp のページも変わる。2026-12-23）
import struct
import sys

LOAD = 0x80000


def got_range(elf):
    d = open(elf, "rb").read()
    shoff, = struct.unpack_from("<Q", d, 0x28)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", d, 0x3A)
    hdrs = [struct.unpack_from("<IIQQQQIIQQ", d, shoff + i * shentsize) for i in range(shnum)]
    stroff = hdrs[shstrndx][4]
    for h in hdrs:
        name = d[stroff + h[0]:d.index(b"\0", stroff + h[0])].decode()
        if name == ".got":
            return h[3], h[3] + h[5]
    return None


def main(elf, gnu_img, my_img):
    a = open(gnu_img, "rb").read()
    b = open(my_img, "rb").read()
    if len(a) != len(b):
        sys.exit(f"size differs: GNU ld {len(a)}, slimld {len(b)}")
    got = got_range(elf)
    q = lambda img, addr: struct.unpack_from("<Q", img, addr - LOAD)[0]
    if got:
        lo, hi = got
        va = sorted(q(a, x) for x in range(lo, hi, 8))
        vb = sorted(q(b, x) for x in range(lo, hi, 8))
        if va != vb:
            sys.exit(f"GOT values differ: {va} vs {vb}")
    def insn(img, ofs):
        return struct.unpack_from("<I", img, ofs)[0]

    def adrp_page(ins, addr):
        imm = ((ins >> 5) & 0x7FFFF) << 2 | ((ins >> 29) & 3)
        if imm >> 20:
            imm -= 1 << 21
        return (addr & ~0xFFF) + (imm << 12)

    # ofs より前（NEAR 命令まで）で、レジスタ rn に番地のページを入れた adrp の位置
    NEAR = 64

    def find_adrp(ofs, rn):
        for o in range(ofs - 4, max(ofs - 4 * NEAR, 0) - 4, -4):
            if (insn(a, o) & 0x9F00001F) == 0x90000000 | rn:
                return o
        return None

    is_ldr = lambda x: (x & 0xFFC00000) == 0xF9400000

    # ofs の ldr が、両方のイメージで GOT の同じ値の項目を読むか。読むなら、対の adrp の位置を返す
    def got_load(ofs):
        ia, ib = insn(a, ofs), insn(b, ofs)
        if not got or not is_ldr(ia) or not is_ldr(ib) or (ia & 0x3FF) != (ib & 0x3FF):
            return None
        o = find_adrp(ofs, (ia >> 5) & 31)
        if o is None or (insn(b, o) & 0x9F00001F) != (insn(a, o) & 0x9F00001F):
            return None
        ea = adrp_page(insn(a, o), o + LOAD) + ((ia >> 10) & 0xFFF) * 8
        eb = adrp_page(insn(b, o), o + LOAD) + ((ib >> 10) & 0xFFF) * 8
        ok = got[0] <= ea < got[1] and got[0] <= eb < got[1] and q(a, ea) == q(b, eb)
        return o if ok else None

    # ofs の adrp（ページが違う）を使う ldr が、最初の ldr で got_load に合うか（後の ldr は、違えば 1 つずつ調べる）
    def got_adrp(ofs):
        ia, ib = insn(a, ofs), insn(b, ofs)
        if not got or (ia & 0x9F00001F) != (ib & 0x9F00001F) or (ia & 0x9F000000) != 0x90000000:
            return False
        uses = [o for o in range(ofs + 4, min(ofs + 4 * NEAR, len(a) - 3), 4)
                if is_ldr(insn(a, o)) and (insn(a, o) >> 5) & 31 == ia & 31 and find_adrp(o, ia & 31) == ofs]
        return bool(uses) and got_load(uses[0]) == ofs

    bad = 0
    ldr_ok = 0
    for ofs in range(0, len(a) - 3, 4):
        if a[ofs:ofs + 4] == b[ofs:ofs + 4]:
            continue
        addr = ofs + LOAD
        if got and got[0] <= addr < got[1]:
            continue
        ia, ib = insn(a, ofs), insn(b, ofs)
        if got_load(ofs) is not None:
            ldr_ok += 1
            continue
        if got_adrp(ofs):
            continue
        print(f"  differs at {addr:#x}: GNU ld {ia:08x}, slimld {ib:08x}")
        bad += 1
        if bad > 20:
            break
    if bad:
        sys.exit(1)
    print(f"same ({len(a)} bytes; GOT loads that differ only in the slot: {ldr_ok})")


if __name__ == "__main__":
    main(*sys.argv[1:])
