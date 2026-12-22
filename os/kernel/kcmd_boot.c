// カーネルのコマンド: 再起動・電源・試しの起動・ウォッチドッグ、recv（シリアルからファイルを受け取る）

#define _DEFAULT_SOURCE
#include <fcntl.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "timer.h"
#include "uart.h"
#include "led.h"
#include "usb.h"
#include "rexec.h"
#include "tryboot.h"
#include "watchdog.h"
#include "klog_file.h"
#include "board.h"
#include "../fs/vfs.h"
#include "../slimcc/cache.h"
#include "clock.h"
#include "klog.h"
#include "kcmd.h"
#include "kcmd_int.h"

// CRC-32（IEEE 802.3。zlib の crc32 と同じ値）
static uint32_t crc32_update(uint32_t crc, const unsigned char *p, size_t n)
{
    static uint32_t table[256];
    if (!table[1]) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = (c & 1) ? 0xEDB88320U ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    }
    crc = ~crc;
    for (size_t i = 0; i < n; i++)
        crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

// UART か USB でファイルを受け取る（Pi 5 側は tools/uart/nos.py）。
//   recv PATH SIZE CRC32（16 進） [BLOCK]
// 「recv: ready」の後、送る側は BLOCK バイト（既定 4096、最大 32768）ずつ送り、そのたびに「+」を待つ
// （受信バッファ 64KB があふれないように）。全体をメモリに受け取り、CRC32 が合えば PATH.tmp に書いてから
// PATH に置き換える
#define RECV_BLOCK      4096
#define RECV_BLOCK_MAX  32768
#define RECV_TIMEOUT_US 3000000

int cmd_recv(int argc, char **argv)
{
    if (argc != 4 && argc != 5) {
        printf("usage: recv PATH SIZE CRC32 [BLOCK]\n");
        return 1;
    }
    size_t block = argc == 5 ? strtoul(argv[4], nullptr, 10) : RECV_BLOCK;
    if (block == 0 || block > RECV_BLOCK_MAX) {
        printf("usage: recv PATH SIZE CRC32 [BLOCK]（BLOCK は 1〜%d）\n", RECV_BLOCK_MAX);
        return 1;
    }
    const char *path = argv[1];
    size_t size = strtoul(argv[2], nullptr, 10);
    uint32_t want = (uint32_t)strtoul(argv[3], nullptr, 16);
    unsigned char *buf = malloc(size ? size : 1);
    if (!buf) {
        printf("recv: out of memory\n");
        return 1;
    }
    uint64_t dropped = uart_rx_dropped();
    printf("recv: ready\n");
    size_t off = 0;
    while (off < size) {
        size_t n = size - off < block ? size - off : block;
        size_t got = uart_read(buf + off, n, RECV_TIMEOUT_US);
        off += got;
        if (got < n) {
            printf("recv: timeout at %zu of %zu bytes\n", off, size);
            free(buf);
            return 1;
        }
        printf("+\n");
    }
    uint32_t crc = crc32_update(0, buf, size);
    if (crc != want || uart_rx_dropped() != dropped) {
        printf("recv: crc mismatch (%08lx, expected %08lx, dropped %llu)\n", (unsigned long)crc,
               (unsigned long)want, (unsigned long long)(uart_rx_dropped() - dropped));
        free(buf);
        return 1;
    }

    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
    ssize_t w = fd >= 0 ? write(fd, buf, size) : -1;
    int c = fd >= 0 ? close(fd) : -1;
    free(buf);
    if (w != (ssize_t)size || c != 0) {
        printf("recv: cannot write %s: %s\n", tmp, strerror(errno));
        unlink(tmp);
        return 1;
    }
    unlink(path);
    if (rename(tmp, path) != 0) {
        printf("recv: cannot rename %s: %s\n", tmp, strerror(errno));
        return 1;
    }
    printf("recv: ok %zu bytes\n", size);
    return 0;
}

int cmd_reboot(int argc, char **argv)
{
    if (argc > 1) {
        if (strcmp(argv[1], "tryboot") != 0) {
            fprintf(stderr, "usage: reboot [tryboot]\n");
            return 2;
        }
        bool ok = board_trial_boot_next();
        printf("reboot: tryboot flag %s\n", ok ? "set" : "NOT accepted by the firmware");
        if (!ok)
            return 1;
    }
    system_reboot(true);
    return 1;
}

// tryboot [status]: 試しの起動か・残りの秒数・コマンドライン。tryboot confirm: 確かめた（ウォッチドッグを止め、このカーネルで
// 動き続ける）。os/kernel/tryboot.c
int cmd_tryboot(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "confirm")) {
        if (!tryboot_confirm()) {
            fprintf(stderr, "tryboot: not a trial boot (or already confirmed)\n");
            return 1;
        }
        printf("tryboot: confirmed\n");
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "status") != 0) {
        fprintf(stderr, "usage: tryboot [status|confirm]\n");
        return 2;
    }
    if (tryboot_active())
        printf("trial boot: back to the previous kernel in %d s unless confirmed\n", tryboot_seconds_left());
    else if (tryboot_confirmed())
        printf("trial boot, confirmed\n");
    else
        printf("normal boot\n");
    printf("cmdline: %s\n", tryboot_cmdline());
    return 0;
}

// 表示を送り切ってから、ウォッチドッグでリセットする。halt なら、ファームウェアに「止まる」と知らせる
// （出典: Linux の drivers/watchdog/bcm2835_wdt.c の bcm2835_power_off・__bcm2835_restart）
static void watchdog_reset(bool halt)
{
    if (rexec_running()) {
        // ssh の exec の行なら、表示を相手に届ける（sshd が読み終えた後も、送り出すまでに少しかかる）
        rexec_drain(500);
        uint64_t t = timer_now_us() + 300000;
        while (timer_now_us() < t)
            cpu_idle();
    }
    uart_flush();
    uart_wait_sent();   // 線の上を送り終わるまで
    usb_disconnect();
    klog_set_end(halt ? KLOG_END_POWEROFF : KLOG_END_REBOOT);   // 次の起動で、ふつうに終わったとわかる
    klog_persist_flush();
    board_reset_soon(halt);
    uint64_t end = timer_now_us() + 1000000;
    while (timer_now_us() < end)
        ;
}

void system_reboot(bool sync)
{
    if (sync) {
        klog_printf("reboot");
        clock_save(true);       // 今の時刻を覚える（次の起動はこの時刻から。os/kernel/clock.c）
        klog_file_sync(true);   // 記録を /var/log/dmesg に書き足す
        vfs_sync(true);     // 遅らせている SD カードへの書き込みを済ませる
    }
    printf("rebooting...\n");
    watchdog_reset(false);
    printf("reboot: watchdog did not reset\n");
}

// 書き出した後、SD カードを独り占めしたまま止める（ほかのコアのサービスなどが、後から書かないように）
static int poweroff_locked(void *)
{
    led_set(false);
    printf("poweroff: SD カードに書き出しました。止まります（数秒たったら電源を切ってかまいません。電源を入れ直すと起動します）\n");
    watchdog_reset(true);
    printf("poweroff: watchdog did not reset\n");
    return 1;
}

// poweroff・halt: Linux と同じく、書き出してから止まる。Raspberry Pi は電源そのものは切れない（ファームウェアが止まった
// まま待つ）。もう一度動かすには電源を入れ直す
int cmd_poweroff(int, char **)
{
    klog_printf("poweroff");
    clock_save(true);           // 今の時刻を覚える（次の起動はこの時刻から）
    klog_file_sync(true);       // 記録を /var/log/dmesg に書き足す（独り占めの前に）
    return vfs_exclusive(poweroff_locked, nullptr);
}

// watchdog [on|off|status]: 固まったら・止まったら再起動する仕組み（os/kernel/watchdog.c）。off は固まった様子を
// UART やデバッガで見たいときに（次の起動でまた入る）。watchdog test halt|hang は試験用: カーネルを止める（数秒後に
// 再起動）・割り込みを止めて固める（約 16 秒でリセット。hang SEC なら、その秒数で戻る）。次の起動の dmesg と /var/log/dmesg.1 で確かめる
int cmd_watchdog(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "on")) {
        watchdog_set(true);
    } else if (argc >= 2 && !strcmp(argv[1], "off")) {
        watchdog_set(false);
    } else if (argc >= 3 && !strcmp(argv[1], "test") && !strcmp(argv[2], "halt")) {
        klog_printf("watchdog test: halting the kernel");
        clock_save(true);
        klog_file_sync(true);
        vfs_sync(true);
        kernel_halt("watchdog test");
    } else if (argc >= 3 && !strcmp(argv[1], "test") && !strcmp(argv[2], "hang")) {
        klog_printf("watchdog test: hanging with interrupts off");
        clock_save(true);
        klog_file_sync(true);
        vfs_sync(true);
        printf("hanging with interrupts off (the watchdog resets in about 16 s)\n");
        fflush(stdout);
        uart_flush();
        board_hang_with_irqs_off(argc >= 4 ? atoi(argv[3]) : 0);
    } else if (argc >= 2 && strcmp(argv[1], "status") != 0) {
        fprintf(stderr, "usage: watchdog [on|off|status|test halt|test hang [SEC]]\n");
        return 2;
    }
    printf("watchdog: %s\n", watchdog_enabled() ? "on (restarts about 16 s after a hang, 5 s after a kernel halt)"
                                                  : "off (a hang or a kernel halt stays as it is)");
    return 0;
}
