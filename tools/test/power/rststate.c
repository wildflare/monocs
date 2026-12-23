// SD カードを決まった状態にしてからリセットし、次に起動するかを調べる（tools/test/power/rststate.sh）。Monocs で動かす。
//   rststate 状態 [quiet]
//     idle   何もしていない（比べる用。ふつうの reboot と同じ）
//     rcv    複数ブロックの書き込みの途中（カードは残りのデータを待っている。ブロックの半分まで送った所）
//     prg    書き込みを送り終わって、カードが中に書いている（ビジー）
//     data   複数ブロックの読み出しの途中（カードが送っている）
//   quiet を付けると、リセットの前にカードを落ち着かせる（CMD12 → ビジーの終わりを待つ → CMD0）。直し方の候補
// 書くのは、FAT で空きとわかったクラスタの中だけ。VFS のロックを持ったまま（ほかのコアは SD カードを触らない）、
// SDHOST のレジスタを直接使う（値の意味は os/board/rpi3/sdhost.c。リセットは power.c）
#include <monocs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define REG(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define SD 0x3F202000u
#define CMD REG(SD + 0x00)
#define ARG REG(SD + 0x04)
#define HSTS REG(SD + 0x20)
#define EDM REG(SD + 0x34)
#define HBCT REG(SD + 0x3C)
#define DATA REG(SD + 0x40)
#define HBLC REG(SD + 0x50)
#define NEW 0x8000
#define FAIL 0x4000
#define L(p) (*(uint32_t *)(p))
#define H(p) (*(uint16_t *)(p))

static uint64_t now(void) { uint64_t v; __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(v)); return v; }
static uint64_t hz(void) { uint64_t v; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v)); return v; }

static int command(uint32_t v, uint32_t arg)        // 0 で成功
{
    HSTS = 0x7F8;
    ARG = arg;
    CMD = v | NEW;
    uint64_t end = now() + hz() / 10;
    while (CMD & NEW)
        if (now() > end)
            return -1;
    return CMD & FAIL ? -2 : 0;
}

static int send_words(int n)
{
    uint64_t end = now() + hz() / 2;
    while (n > 0) {
        if (((EDM >> 4) & 0x1F) < 16) {
            DATA = 0x5A5A5A5A ^ n;
            n--;
        } else if (now() > end) {
            return -1;
        }
    }
    return 0;
}

// 空きのクラスタが 512 セクタ以上続く所を、FAT の後ろのほうから探す（FAT のセクタが丸ごと 0 の所）。始めのセクタを返す
static uint32_t free_area(void)
{
    static uint8_t b[512] __attribute__((aligned(8)));
    uint32_t part, size, total;
    monocs_disk_read(0, 1, b);
    memcpy(&part, b + 454, 4);
    monocs_disk_read(part, 1, b);
    memcpy(&total, b + 32, 4);
    memcpy(&size, b + 36, 4);
    uint32_t spc = b[13], fat = part + H(b + 14), data = fat + b[16] * size;
    uint32_t clusters = (total - (data - part)) / spc, need = 512 / (spc * 128) + 1, run = 0;
    for (uint32_t sec = (clusters + 2) / 128 - 1; sec > size / 2; sec--) {      // 最後の半端なセクタは除く
        monocs_disk_read(fat + sec, 1, b);
        run++;
        for (int i = 0; i < 128; i++)
            if (L(b + i * 4) & 0x0FFFFFFF)
                run = 0;
        if (run == need)
            return data + (sec * 128 - 2) * spc;
    }
    return 0;
}

static void quiet(void)
{
    uint64_t end;
    EDM |= 1u << 19;                                // 状態機械をデータモードに戻す（書き込みの待ちから出る）
    int r = command(12 | 0x800, 0);
    for (end = now() + 2 * hz(); !(REG(0x3F200038) >> 18 & 1) && now() < end;)     // DAT0（GPIO50）が Low の間はビジー
        ;
    int busy = now() >= end;
    int z = command(0 | 0x400, 0);
    printf("quiet: CMD12 %d, still busy %d, CMD0 %d\n", r, busy, z);
}

int main(int argc, char **argv)
{
    const char *s = argc > 1 ? argv[1] : "";
    int q = argc > 2 && !strcmp(argv[2], "quiet"), r = 0;
    if (strcmp(s, "idle") && strcmp(s, "rcv") && strcmp(s, "prg") && strcmp(s, "data")) {
        fprintf(stderr, "usage: rststate idle|rcv|prg|data [quiet]\n");
        return 2;
    }
    uint32_t at = free_area();
    if (!at) {
        printf("no free area\n");
        return 1;
    }
    printf("state %s%s at sector %u\n", s, q ? ", quiet" : "", (unsigned)at);
    fflush(stdout);
    sleep(1);                                       // 表示を送り切る
    monocs_fs_repair_begin();                       // 遅らせた書き込みを書き出し、SD カードを独り占め
    HBCT = 512;
    if (!strcmp(s, "rcv")) {
        HBLC = 256;
        r = command(25 | 0x80, at);
        r |= send_words(128 * 20 + 64);             // 20 ブロックと半分
    } else if (!strcmp(s, "prg")) {
        HBLC = 64;
        r = command(25 | 0x80, at);
        r |= send_words(128 * 64);
        uint64_t end = now() + hz() / 5;            // 最後のブロックを送り終わるまで
        while (((EDM >> 4) & 0x1F) && now() < end)
            ;
        CMD = 12 | 0x800 | NEW;                     // 止める → 残りを中に書く（ビジー）
        for (end = now() + hz() / 5000; now() < end;)   // 0.2ms
            ;
    } else if (!strcmp(s, "data")) {
        HBLC = 256;
        r = command(18 | 0x40, at);
        for (int i = 0; i < 128 * 20 + 64;)
            if ((EDM >> 4) & 0x1F)
                (void)DATA, i++;
    }
    uint32_t edm = EDM, hsts = HSTS;
    if (q)
        quiet();
    if (r)
        printf("rststate: could not make the state (%d; edm %#x, hsts %#x)\n", r, (unsigned)edm, (unsigned)hsts);
    __asm__ volatile("msr daifset, #3; dsb sy");
    REG(0x3F100024) = 0x5A000000 | 2;               // PM_WDOG: 2/65536 秒後
    REG(0x3F10001C) = 0x5A000000 | (REG(0x3F10001C) & 0xFFFFFFCF) | 0x20;   // PM_RSTC: FULL_RESET
    for (;;)
        ;
}
