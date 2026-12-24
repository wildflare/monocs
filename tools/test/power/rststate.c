// SD カードを決まった状態にしてからリセットし、次に起動するかを調べる（tools/test/power/rststate.sh）。Monocs で動かす。
//   rststate 状態 [quiet]
//     idle   何もしていない（比べる用。ふつうの reboot と同じ）
//     rcv    複数ブロックの書き込みの途中（カードは残りのデータを待っている。ブロックの半分まで送った所）
//     prg    書き込みを送り終わって、カードが中に書いている（ビジー）
//     data   複数ブロックの読み出しの途中（カードが送っている）
//     long   空いている所の 256MB にばらばらに書き続け、カードを待つ時間がいちばん長い所（ブロックの間か、書いた後）。
//            初めの 3 秒で長さを測り、その 8 割を超えて待っている間にリセットする
//            （カードが中を整理している。小さなファイルをたくさん書いたときと同じ形）
//     reboot コア 1 が空いている所にばらばらに書き続けている間に、カーネルの再起動（monocs_reboot）を呼ぶ。ほかの状態は
//            レジスタで直接リセットするが、これはカーネルの直し（sdhost.c の sd_settle）が効くかを見る
// リセットの直前の様子は syslog に書くので、次の起動の後に /var/log/dmesg.crash で見られる
//   quiet を付けると、リセットの前にカードを落ち着かせる（CMD12 → ビジーの終わりを待つ → CMD0）。直し方の候補
// 書くのは、FAT で空きとわかったクラスタの中だけ。VFS のロックを持ったまま（ほかのコアは SD カードを触らない）、
// SDHOST のレジスタを直接使う（値の意味は os/board/rpi3/sdhost.c。リセットは power.c）
#include <monocs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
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

// 空きのクラスタが want セクタ以上続く所を、FAT の後ろのほうから探す（FAT のセクタが丸ごと 0 の所）。始めのセクタを返す
static uint32_t free_area(uint32_t want)
{
    static uint8_t b[512] __attribute__((aligned(8)));
    uint32_t part, size, total;
    monocs_disk_read(0, 1, b);
    memcpy(&part, b + 454, 4);
    monocs_disk_read(part, 1, b);
    memcpy(&total, b + 32, 4);
    memcpy(&size, b + 36, 4);
    if (part + total <= 4194304)                    // 2GB までのカードは番地をバイトで数える（ここはセクタで渡す）
        return 0;
    uint32_t spc = b[13], fat = part + H(b + 14), data = fat + b[16] * size;
    uint32_t clusters = (total - (data - part)) / spc, need = want / (spc * 128) + 1, run = 0;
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

static int busy(void) { return !(REG(0x3F200038) >> 18 & 1); }      // DAT0（GPIO50）が Low

// ばらばらの場所に 8 セクタずつ書き、カードを待つ時間が長い所で、待ったまま戻る。12 秒なければあきらめる（-1）。
// 手順は sdhost.c の transfer と同じ（ブロックごとに HSTS の BLOCK を待つ）
static int long_busy(uint32_t at, uint32_t range, char *msg, size_t len)
{
    uint64_t us = hz() / 1000000, start = now(), top[2] = {0, 0}, limit = UINT64_MAX;    // [0] ブロックの間、[1] 書いた後
    uint32_t seed = (uint32_t)start | 1;
    int n = 0;
    for (; now() - start < 12 * hz(); n++) {
        if (limit == UINT64_MAX && now() - start > 3 * hz())
            limit = (top[0] > top[1] ? top[0] : top[1]) * 8 / 10;
        seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
        HSTS = 0x7F8;
        HBCT = 512;
        HBLC = 8;
        if (command(25 | 0x80, at + seed % (range / 64) * 64))
            return -2;
        for (int b = 0; b < 8; b++) {
            if (send_words(128))
                return -3;
            uint64_t b0 = now();
            while (!(HSTS & 0x200)) {
                if (now() - b0 > limit) {
                    snprintf(msg, len, "waited %d us after block %d of write %d", (int)((now() - b0) / us), b, n + 1);
                    return 0;
                }
                if (now() - b0 > 2 * hz())
                    return -4;
            }
            if (now() - b0 > top[0])
                top[0] = now() - b0;
            HSTS = 0x200;
        }
        HSTS = 0x7F8;
        CMD = 12 | 0x800 | NEW;
        uint64_t b0 = now();
        for (uint64_t i = b0 + 50 * us; now() < i;)     // 0.05ms: ビジーが始まるまで
            ;
        while (busy()) {
            if (now() - b0 > limit) {
                snprintf(msg, len, "waited %d us after write %d", (int)((now() - b0) / us), n + 1);
                return 0;
            }
            if (now() - b0 > 2 * hz())
                return -5;
        }
        if (now() - b0 > top[1])
            top[1] = now() - b0;
        for (uint64_t end = now() + hz(); CMD & NEW;)
            if (now() > end)
                return -6;
        if ((EDM & 0xF) != 1)                           // データモードでなければ戻す
            EDM |= 1u << 19;
    }
    snprintf(msg, len, "%d writes, longest wait %d us between blocks, %d us after", n, (int)(top[0] / us), (int)(top[1] / us));
    return -1;
}

// 空いている所にばらばらに書き続ける（コア 1 で）
static uint32_t area;
static volatile int writes;
static void writer(void *arg)
{
    static uint8_t b[8 * 512] __attribute__((aligned(8)));
    (void)arg;
    memset(b, 0x5A, sizeof b);
    for (uint32_t seed = (uint32_t)now() | 1;; writes++) {
        seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
        monocs_disk_write(area + seed % (524288 / 64) * 64, 8, b);
    }
}

static void quiet(void)
{
    uint64_t end;
    EDM |= 1u << 19;                                // 状態機械をデータモードに戻す（書き込みの待ちから出る）
    int r = command(12 | 0x800, 0);
    for (end = now() + 2 * hz(); busy() && now() < end;)
        ;
    int still = now() >= end;
    int z = command(0 | 0x400, 0);
    printf("quiet: CMD12 %d, still busy %d, CMD0 %d\n", r, still, z);
}

int main(int argc, char **argv)
{
    const char *s = argc > 1 ? argv[1] : "";
    int q = argc > 2 && !strcmp(argv[2], "quiet"), r = 0;
    if (strcmp(s, "idle") && strcmp(s, "rcv") && strcmp(s, "prg") && strcmp(s, "data") && strcmp(s, "long") && strcmp(s, "reboot")) {
        fprintf(stderr, "usage: rststate idle|rcv|prg|data|long|reboot [quiet]\n");
        return 2;
    }
    uint32_t range = !strcmp(s, "long") || !strcmp(s, "reboot") ? 524288 : 512, at = free_area(range);
    char msg[120] = "";
    if (!at) {
        printf("no free area (or the card is 2 GB or smaller)\n");
        return 1;
    }
    printf("state %s%s at sector %u\n", s, q ? ", quiet" : "", (unsigned)at);
    fflush(stdout);
    sleep(1);                                       // 表示を送り切る
    if (!strcmp(s, "reboot")) {
        area = at;
        monocs_core_start(1, writer, NULL);
        usleep(2000000 + now() % 500000);
        syslog(LOG_INFO, "rststate: reboot after %d writes", writes);
        monocs_reboot(false);
        return 1;
    }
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
    } else if (!strcmp(s, "long")) {
        r = long_busy(at, range, msg, sizeof msg);
    }
    uint32_t edm = EDM, hsts = HSTS;
    if (q)
        quiet();
    if (r)
        printf("rststate: could not make the state (%d; edm %#x, hsts %#x)\n", r, (unsigned)edm, (unsigned)hsts);
    syslog(LOG_INFO, "rststate: %s%s: result %d, DAT0 %s, edm %#x, hsts %#x %s", s, q ? " quiet" : "", r,
           busy() ? "low" : "high", (unsigned)edm, (unsigned)hsts, msg);
    __asm__ volatile("msr daifset, #3; dsb sy");
    REG(0x3F100024) = 0x5A000000 | 2;               // PM_WDOG: 2/65536 秒後
    REG(0x3F10001C) = 0x5A000000 | (REG(0x3F10001C) & 0xFFFFFFCF) | 0x20;   // PM_RSTC: FULL_RESET
    for (;;)
        ;
}
