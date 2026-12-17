// カーネルのコマンド（2026-12-15 に os/shell/shell.c から分けた。docs/simplify.md の 7）。シェルの言語（字句・構文・
// 展開・リダイレクト）とは分けて持ち、シェルは名前で呼ぶ（kcmd_find）。中身は前と同じ
// カーネルは -std=c23（ISO）でビルドするので、POSIX の宣言（strdup、strcasecmp など）を見えるようにする
#define _DEFAULT_SOURCE
#include <dirent.h>
#include <fnmatch.h>
#include <signal.h>
#include <limits.h>
#include <fcntl.h>
#include <errno.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <time.h>
#include "../libc/heap.h"
#include "kshell.h"
#include "../slimcc/plan.h"
#include "../libc/env.h"
#include "../drivers/bcm2837.h"
#include "../drivers/mmio.h"
#include "../drivers/irq.h"
#include "../drivers/timer.h"
#include "../drivers/uart.h"
#include "../drivers/mailbox.h"
#include "../drivers/led.h"
#include "../drivers/usb.h"
#include "../net/net.h"
#include "../kernel/svc.h"
#include "../kernel/contap.h"
#include "../kernel/rexec.h"
#include "../kernel/tryboot.h"
#include "../kernel/watchdog.h"
#include "../kernel/smp.h"
#include "../kernel/klog_file.h"
#include "../libc/console.h"
#include "../kernel/app.h"
#include "../kernel/qpu.h"
#include "../kernel/version.h"
#include "../kernel/lock.h"
#include "../kernel/sysreg.h"
#include "../net/tcp_api.h"
#include "../drivers/sd.h"
#include "../fs/writeback.h"
#include "../kernel/memory.h"
#include "../fs/vfs.h"
#include "../slimcc/cmd.h"
#include "../slimcc/run.h"
#include "../slimcc/cache.h"
#include "../shell/wifi_cmd.h"
#include "../libc/console.h"
#include "../kernel/term.h"
#include "../kernel/clock.h"
#include "../kernel/klog.h"
#include "../api/include/glob.h"
#include "../net/wbtrace.h"
#include "kcmd.h"
#include "../libc/termios_os.h"

#define LINE_MAX_LEN    1024
#define SOURCE_MAX      (256 * 1024)
#define READ_EOF        KSHELL_EOF          // 行頭で Ctrl-D
#define READ_CANCEL     KSHELL_CANCEL       // Ctrl-C

// エラーは stderr へ（リダイレクトしても画面に出る。GNU と同じ）
static void report_errno(const char *what)
{
    fprintf(stderr, "%s: %s\n", what, strerror(errno));
}

// "." だけの行か Ctrl-D までを読み、malloc した文字列で返す
char *kcmd_read_text(void)
{
    char *text = malloc(SOURCE_MAX);
    if (!text) {
        printf("out of memory\n");
        return nullptr;
    }
    size_t len = 0;
    char line[LINE_MAX_LEN];
    printf("(\".\" だけの行か Ctrl-D で終わり、Ctrl-C で取り消し)\n");
    for (;;) {
        int n = kshell_read_line("> ", line, sizeof(line));
        if (n == READ_CANCEL) {
            free(text);
            return nullptr;
        }
        if (n == READ_EOF || strcmp(line, ".") == 0)
            break;
        if (len + n + 2 > SOURCE_MAX) {
            printf("too long\n");
            break;
        }
        memcpy(text + len, line, n);
        len += n;
        text[len++] = '\n';
    }
    text[len] = '\0';
    return text;
}

// mem [-r]: メモリ・ファイルのキャッシュ・SD カードの様子。-r は「いちばん多かったとき」を今の量に戻す
static int cmd_mem(int argc, char **argv)
{
    // sbrk で切り出した量（減らない）と、そのうち malloc で使用中の量
    struct mallinfo mi = mallinfo();
    printf("heap %#lx-%#lx (%lu KB)\n",
           (unsigned long)memory_heap_start(), (unsigned long)memory_heap_end(),
           (unsigned long)((memory_heap_end() - memory_heap_start()) / 1024));
    printf("  sbrk %zu KB, in use %zu KB, free %zu KB\n",
           memory_heap_used() / 1024, mi.uordblks / 1024, mi.fordblks / 1024);
    // 使用中の量のいちばん多かったとき（起動してから、または mem -r から。2026-11-20）。多く使うコンパイルは dmesg の「cc:」
    size_t kp, ap, tp;
    malloc_peak(&kp, &ap, &tp, argc > 1 && !strcmp(argv[1], "-r"));
    printf("  peak in use %zu KB (kernel %zu KB, app %zu KB)%s\n", tp / 1024, kp / 1024, ap / 1024,
           argc > 1 && !strcmp(argv[1], "-r") ? " (reset now)" : "");
    size_t app_arena, app_leaked;
    malloc_last_app(&app_arena, &app_leaked);
    printf("  last app heap %zu KB, not freed %zu KB (discarded when the app ended)\n",
           app_arena / 1024, app_leaked / 1024);
    struct vfs_cache_info ci;
    vfs_cache_info(&ci);
    printf("  file cache %zu KB (%u files), hits %llu, misses %llu; missing paths %u (hits %llu)\n",
           ci.bytes / 1024, ci.files, (unsigned long long)ci.hits, (unsigned long long)ci.misses,
           ci.missing, (unsigned long long)ci.missing_hits);
    struct sd_stats st;
    sd_get_stats(&st);
    char sdname[32];
    snprintf(sdname, sizeof sdname, "SDHOST %u MHz", (unsigned)(sd_clock_hz() / 1000000));
    printf("  sd (%s): read %llu cmds %llu KB %llu ms, write %llu cmds %llu KB %llu ms\n", sdname,
           (unsigned long long)st.reads, (unsigned long long)st.read_sectors / 2,
           (unsigned long long)st.read_us / 1000, (unsigned long long)st.writes,
           (unsigned long long)st.write_sectors / 2, (unsigned long long)st.write_us / 1000);
    printf("      command %llu ms, wait ready %llu ms, pio %llu ms, wait done %llu ms\n",
           (unsigned long long)st.cmd_us / 1000, (unsigned long long)st.ready_us / 1000,
           (unsigned long long)st.pio_us / 1000, (unsigned long long)st.done_us / 1000);
    unsigned dirty;
    uint64_t flushes, rewrites, trimmed;
    diskio_writeback_info(&dirty, &flushes, &rewrites, &trimmed);
    printf("      write-back: %u sectors pending, %llu flushes, %llu rewrites merged, %llu dropped (deleted files); "
           "errors: read %llu, write %llu\n",
           dirty, (unsigned long long)flushes, (unsigned long long)rewrites, (unsigned long long)trimmed,
           (unsigned long long)st.read_errors, (unsigned long long)st.write_errors);
    return 0;
}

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

static int cmd_recv(int argc, char **argv)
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


// ウォッチドッグで再起動する（出典: Linux の drivers/watchdog/bcm2835_wdt.c の bcm2835_restart）
// reboot tryboot: 次の 1 回だけ、ファームウェアに config.txt の代わりに tryboot.txt を読ませる（Linux の reboot "0 tryboot"）
// run FILE.c|DIR|- [引数]: その場でコンパイルして動かす（ファイルは作らない。キャッシュで 2 回目から速い。2026-11-19 に戻した）
static int cmd_run(int argc, char **argv)
{
    // -std=c17 などで規格を選ぶ（既定は gnu23）。-D・-U・-I・-l（/lib のライブラリ）も（ファイルの前に）
    const char *flags[argc + 1];    // 引数の数だけ（前は 31 個で、それより後のオプションをファイル名と取り違えた）
    int nflags = 0;
    bool watch = false;     // -w: ソースが書き換わるたびに動かし直す（2026-12-03）
    bool no_run = false;    // -n: コンパイルしてつなげるかを確かめ、キャッシュに入れるだけ（/usr/bin/make が使う。2026-12-15）
    while (argc >= 2 && (!strcmp(argv[1], "-w") || !strcmp(argv[1], "-n"))) {
        if (argv[1][1] == 'w')
            watch = true;
        else
            no_run = true;
        argc--;
        argv++;
    }
    while (argc >= 2 && argv[1][0] == '-' && argv[1][1] &&
           (strchr("sDUIl", argv[1][1]) || !strcmp(argv[1], "-fopenmp") || !strcmp(argv[1], "-g") ||
            !strcmp(argv[1], "-d") ||
            !strcmp(argv[1], "-fno-schedule-insns2") || !strcmp(argv[1], "-fschedule-insns2") ||
            !strcmp(argv[1], "-fno-unroll-loops") || !strcmp(argv[1], "-funroll-loops") ||
            !strcmp(argv[1], "-fno-strict-aliasing") || !strcmp(argv[1], "-fstrict-aliasing"))) {
        flags[nflags++] = argv[1];
        argc--;
        argv++;
    }
    flags[nflags] = nullptr;
    if (argc < 2) {
        printf("usage: run [-w|-n] [-g] [-d] [-std=STD] [-DNAME[=VALUE]] [-UNAME] [-IDIR] [-lLIB] [-fopenmp] [-fno-schedule-insns2] [-fno-unroll-loops] [-fno-strict-aliasing] FILE[.c]|DIR|- [ARGS...]\n");
        return 1;
    }
    if (watch && !strcmp(argv[1], "-")) {
        fprintf(stderr, "run: -w needs a file or a folder\n");
        return 2;
    }
    if (!strcmp(argv[1], "-")) {
        // run -: キーボードから打ち込んだ C をその場で実行する（2026-11-07 までのシェルの cc）
        char *src = kcmd_read_text();
        if (!src)
            return 1;
        int r = slimcc_run_source("-", src, flags, argc - 1, argv + 1);
        free(src);
        return r;
    }
    // run NAME: NAME（ファイル・フォルダ）がなく NAME.c があれば、それを（2026-11-19。名前で動かすときと同じ）
    struct stat st;
    char withc[LINE_MAX_LEN];
    if (stat(argv[1], &st) != 0) {
        snprintf(withc, sizeof withc, "%s.c", argv[1]);
        if (stat(withc, &st) == 0 && S_ISREG(st.st_mode))
            argv[1] = withc;
    }
    if (no_run) {
        if (nflags) {
            fprintf(stderr, "run: -n takes no compiler options (put them in the Makefile or compile_flags.txt)\n");
            return 2;
        }
        SlimccImage *img = slimcc_load_program(argv[1], false);
        if (!img)
            return 1;
        slimcc_free_image(img);
        return 0;
    }
    // プログラムには argv[1]（ファイル名）を argv[0] として渡す
    if (watch)
        return slimcc_run_watch(argv[1], flags, argc - 1, argv + 1);
    return slimcc_run_source(argv[1], nullptr, flags, argc - 1, argv + 1);
}


// コンパイルのキャッシュ（os/slimcc/cache.c）: 数・大きさ・使えた回数。clear で消す

// cache clear NAME|PATH: そのプログラムのキャッシュだけ消す（2026-11-21）。名前はシェルが動かすものと同じ探し方
// （PATH）、/ を含むか .c で終わるものはパス（ファイル・フォルダ）
static int cache_clear_one(const char *arg)
{
    char found[PATH_MAX], abs[PATH_MAX];
    struct stat st;
    size_t n = strlen(arg);
    bool as_path = strchr(arg, '/') || (n > 2 && !strcmp(arg + n - 2, ".c"));
    if (as_path && stat(arg, &st) == 0)
        snprintf(found, sizeof found, "%s", arg);
    else if (!kcmd_find_app(arg, found, sizeof found)) {
        fprintf(stderr, "cache: %s: not found\n", arg);
        return 1;
    }
    if (!realpath(found, abs) || stat(abs, &st) != 0) {
        fprintf(stderr, "cache: %s: not found\n", arg);
        return 1;
    }
    if (!S_ISDIR(st.st_mode) && slimcc_is_executable(abs)) {
        fprintf(stderr, "cache: %s: an executable (made with cc -o; it has no compile cache)\n", abs);
        return 1;
    }
    int removed = cache_clear_program(abs, S_ISDIR(st.st_mode));
    printf("%s: removed %d cached file%s (%s)\n", arg, removed, removed == 1 ? "" : "s", abs);
    return 0;
}

static int cmd_cache(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "clear")) {
        if (argc == 2) {
            cache_clear();
            printf("compile cache cleared\n");
            return 0;
        }
        int r = 0;
        for (int i = 2; i < argc; i++)
            r |= cache_clear_one(argv[i]);
        return r;
    }
    if (argc != 1) {
        printf("usage: cache [clear [NAME|PATH]...]\n");
        return 1;
    }
    int files;
    uint64_t bytes, hits, misses;
    cache_usage(&files, &bytes);
    cache_stats(&hits, &misses);
    printf("compile cache: %d files, %llu KB (/var/cache/slimcc). since boot: %llu used, %llu compiled\n", files,
           (unsigned long long)(bytes / 1024), (unsigned long long)hits, (unsigned long long)misses);
    return 0;
}


static int cmd_reboot(int argc, char **argv)
{
    if (argc > 1) {
        if (strcmp(argv[1], "tryboot") != 0) {
            fprintf(stderr, "usage: reboot [tryboot]\n");
            return 2;
        }
        bool ok = mailbox_set_reboot_flags(1);
        printf("reboot: tryboot flag %s\n", ok ? "set" : "NOT accepted by the firmware");
        if (!ok)
            return 1;
    }
    system_reboot(true);
    return 1;
}

// tryboot [status]: 試しの起動か・残りの秒数・コマンドライン。tryboot confirm: 確かめた（ウォッチドッグを止め、このカーネルで
// 動き続ける）。os/kernel/tryboot.c
static int cmd_tryboot(int argc, char **argv)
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
    while (mmio_read32(UART0_FR) & (1U << 3))  // 送り終わるまで（FR の BUSY）
        ;
    usb_disconnect();
    klog_set_end(halt ? KLOG_END_POWEROFF : KLOG_END_REBOOT);   // 次の起動で、ふつうに終わったとわかる
    klog_persist_flush();
    if (halt)
        mmio_write32(PM_RSTS, mmio_read32(PM_RSTS) | PM_PASSWORD | PM_RSTS_RASPBERRYPI_HALT);
    mmio_write32(PM_WDOG, PM_PASSWORD | 10);  // 10 / 65536 秒後
    mmio_write32(PM_RSTC, (mmio_read32(PM_RSTC) & PM_RSTC_WRCFG_CLR) | PM_PASSWORD |
                              PM_RSTC_WRCFG_FULL_RESET);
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
static int cmd_poweroff(int, char **)
{
    klog_printf("poweroff");
    clock_save(true);           // 今の時刻を覚える（次の起動はこの時刻から）
    klog_file_sync(true);       // 記録を /var/log/dmesg に書き足す（独り占めの前に）
    return vfs_exclusive(poweroff_locked, nullptr);
}

// watchdog [on|off|status]: 固まったら・止まったら再起動する仕組み（os/kernel/watchdog.c）。off は固まった様子を
// UART やデバッガで見たいときに（次の起動でまた入る）。watchdog test halt|hang は試験用: カーネルを止める（数秒後に
// 再起動）・割り込みを止めて固める（約 16 秒でリセット）。次の起動の dmesg と /var/log/dmesg.1 で確かめる
static int cmd_watchdog(int argc, char **argv)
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
        __asm__ volatile("msr daifset, #2" ::: "memory");
        for (;;)
            __asm__ volatile("nop");
    } else if (argc >= 2 && strcmp(argv[1], "status") != 0) {
        fprintf(stderr, "usage: watchdog [on|off|status|test halt|test hang]\n");
        return 2;
    }
    printf("watchdog: %s\n", watchdog_enabled() ? "on (restarts about 16 s after a hang, 5 s after a kernel halt)"
                                                  : "off (a hang or a kernel halt stays as it is)");
    return 0;
}

// CPU のサイクルカウンタ（PMCCNTR_EL0）を動かす（ARM ARM D7.10 PMU。PMCR_EL0.E、PMCNTENSET_EL0.C）
static uint64_t read_cycles(void)
{
    uint64_t v;
    __asm__ volatile("isb; mrs %0, pmccntr_el0" : "=r"(v));
    return v;
}

static void print_mhz(const char *name, uint32_t tag, uint32_t id)
{
    uint32_t v;
    if (mailbox_get_value(tag, id, &v))
        printf("  %-18s %u MHz\n", name, (unsigned)(v / 1000000));
    else
        printf("  %-18s (error)\n", name);
}

// クロックの確認: ファームウェアの申告と、サイクルカウンタで実測した値
// clock: クロック・温度・電圧を出す。clock arm MHz: ARM のクロックをファームウェアに頼む（実験用。config.txt の
// force_turbo=1 のときは変わらない）
static int cmd_clock(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "arm")) {
        uint32_t got = mailbox_set_clock_rate(MBOX_CLOCK_ARM, (uint32_t)atoi(argv[2]) * 1000000U, false);
        printf("clock arm: asked %s MHz, firmware says %u MHz\n", argv[2], (unsigned)(got / 1000000));
    }
    printf("ARM:\n");
    print_mhz("current", MBOX_TAG_GET_CLOCK_RATE, MBOX_CLOCK_ARM);
    print_mhz("measured", MBOX_TAG_GET_CLOCK_RATE_MEASURED, MBOX_CLOCK_ARM);
    print_mhz("min", MBOX_TAG_GET_MIN_CLOCK_RATE, MBOX_CLOCK_ARM);
    print_mhz("max", MBOX_TAG_GET_MAX_CLOCK_RATE, MBOX_CLOCK_ARM);
    printf("CORE (VPU):\n");
    print_mhz("current", MBOX_TAG_GET_CLOCK_RATE, MBOX_CLOCK_CORE);
    print_mhz("measured", MBOX_TAG_GET_CLOCK_RATE_MEASURED, MBOX_CLOCK_CORE);
    print_mhz("max", MBOX_TAG_GET_MAX_CLOCK_RATE, MBOX_CLOCK_CORE);
    uint32_t v;
    if (mailbox_get_value(MBOX_TAG_GET_TEMPERATURE, 0, &v))
        printf("temperature %u.%u C", (unsigned)(v / 1000), (unsigned)(v % 1000 / 100));
    if (mailbox_get_value(MBOX_TAG_GET_MAX_TEMPERATURE, 0, &v))
        printf(" (max %u C)", (unsigned)(v / 1000));
    printf("\n");
    if (mailbox_get_value(MBOX_TAG_GET_THROTTLED, 0, &v))
        printf("throttled %#x\n", (unsigned)v);
    if (mailbox_get_value(MBOX_TAG_GET_VOLTAGE, MBOX_VOLTAGE_CORE, &v))
        printf("core voltage %u.%04u V\n", (unsigned)(v / 1000000), (unsigned)(v % 1000000 / 100));

    // 100ms の間に進んだサイクル数（割り込みを止めて測る）
    __asm__ volatile("msr pmcr_el0, %0; msr pmcntenset_el0, %1; isb" :: "r"(1UL), "r"(1UL << 31));
    __asm__ volatile("msr daifset, #2");
    uint64_t t0 = timer_now_us(), c0 = read_cycles();
    while (timer_now_us() - t0 < 100000)
        ;
    uint64_t t1 = timer_now_us(), c1 = read_cycles();
    __asm__ volatile("msr daifclr, #2");
    printf("cycle counter: %llu MHz\n", (unsigned long long)((c1 - c0) / (t1 - t0)));
    return 0;
}

static int cmd_usb(int, char **)
{
    usb_status();
    net_status();
    tcp_api_status();
    return 0;
}

static int cmd_svc(int argc, char **argv)
{
    if (argc >= 3 && !strcmp(argv[1], "start"))
        return svc_start(argv[2], argc - 2, argv + 2) ? 1 : 0;
    if (argc == 3 && !strcmp(argv[1], "stop"))
        return svc_stop(argv[2]) ? 1 : 0;
    if (argc == 1 || (argc == 2 && !strcmp(argv[1], "list"))) {
        svc_list();
        return 0;
    }
    printf("usage: svc [list] | svc start FILE.c|DIR [ARGS] | svc stop NAME\n");
    return 1;
}

static int cmd_sync(int, char **)
{
    sync();     // 開いているファイルも書き出す（os/fs/vfs.c）
    return 0;
}

// date: 日時の表示と設定（os/kernel/clock.c）。Monocs には時計がないので、nos.py がつなぐたびに Pi 5 の日時を送る
//   date                 今の日時（GNU の date と同じ形）
//   date -s @秒          UNIX 時間で設定（小数も可）
//   date -s '年-月-日 時:分[:秒]'  地方時で設定
//   date -z +0900        タイムゾーン（UTC からの差）
static int cmd_date(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-z") && i + 1 < argc) {
            const char *z = argv[++i];
            int sign = z[0] == '-' ? -1 : 1;
            if (z[0] == '+' || z[0] == '-')
                z++;
            int hhmm = atoi(z);
            if (strlen(z) != 4 || hhmm % 100 >= 60) {
                printf("date: invalid time zone '%s'（+0900 の形）\n", argv[i]);
                return 1;
            }
            clock_set_tz(sign * (hhmm / 100 * 60 + hhmm % 100));
        } else if (!strcmp(argv[i], "-s") && i + 1 < argc) {
            const char *v = argv[++i];
            if (v[0] == '@') {
                char *end;
                double sec = strtod(v + 1, &end);
                if (end == v + 1 || *end) {
                    printf("date: invalid date '%s'\n", v);
                    return 1;
                }
                clock_set((int64_t)(sec * 1000000));
            } else {
                // シェルは引用符を外さないので、「年-月-日 時:分」は 2 つの引数に分かれる
                char buf[64];
                snprintf(buf, sizeof(buf), "%s%s%s", v, i + 1 < argc && argv[i + 1][0] != '-' ? " " : "",
                         i + 1 < argc && argv[i + 1][0] != '-' ? argv[i + 1] : "");
                if (i + 1 < argc && argv[i + 1][0] != '-')
                    i++;
                for (char *q = buf; *q; q++)
                    if (*q == '\'' || *q == '"')
                        *q = ' ';
                struct tm tm = {0};
                int n = sscanf(buf, " %d-%d-%d %d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour,
                               &tm.tm_min, &tm.tm_sec);
                if (n < 5) {
                    printf("date: invalid date '%s'（@秒 か '年-月-日 時:分[:秒]'）\n", buf);
                    return 1;
                }
                tm.tm_year -= 1900;
                tm.tm_mon -= 1;
                tm.tm_isdst = 0;
                clock_set((int64_t)mktime(&tm) * 1000000);
            }
        } else {
            printf("usage: date [-s @秒|'年-月-日 時:分[:秒]'] [-z +0900]\n");
            return 1;
        }
    }
    time_t t = (time_t)(clock_realtime_us() / 1000000);
    struct tm tm;
    localtime_r(&t, &tm);
    char buf[64];
    strftime(buf, sizeof(buf), "%a %b %e %H:%M:%S %Z %Y", &tm);
    printf("%s%s\n", buf, clock_known() ? "" : clock_approx() ? "（推定。前に覚えた時刻から。まだネットワークで合わせていない）"
                                                       : "（日時は未設定。起動を 2026-01-01 として数えている）");
    return 0;
}

static int cmd_uptime(int, char **)
{
    uint64_t now = timer_now_us(), s = now / 1000000;
    // idle: コア 0 が入力などを待って眠っていた（cpu_idle）時間の割合
    printf("%llu:%02llu:%02llu, core 0 idle %llu%%", (unsigned long long)(s / 3600),
           (unsigned long long)(s / 60 % 60), (unsigned long long)(s % 60),
           (unsigned long long)(now ? timer_idle_us() * 100 / now : 0));
    // 要因のなかった割り込み（os/drivers/irq.c。Wi-Fi の受信をサービスのコアでするときに、まれに起きる）
    unsigned long sp = irq_spurious();
    if (sp)
        printf(", spurious irqs %lu", sp);
    printf("\n");
    return 0;
}

// ---- アプリ（PATH: 既定は /apps:/bin） ----
// 組み込みのコマンドにない名前は、環境変数 PATH のディレクトリから順に探して run する（Linux と同じ）:
//   名前 → ディレクトリ/名前（ディレクトリ。中の .c をすべて。compile_flags.txt も）か ディレクトリ/名前.c
// 既定の PATH は /apps:/bin（os/libc/syscalls.c）。/bin は Monocs に付いてくるアプリ（リポジトリの bin/）、
// /apps は自分で作ったアプリ（mi など）。/apps が先なので、同じ名前なら自分のものが使われる
// （Linux の /root/apps が /usr/bin より先なのと同じ。ユーザーと合意、2026-11-07）。
// 組み込みのコマンドがいちばん先（同じ名前のアプリは隠れる）。変えるには export PATH=...（/.profile に書けば残る）
// PATH のディレクトリを順に（区切りは :）。fn が true を返したら止めて true
bool kcmd_for_each_path(bool (*fn)(const char *dir, void *arg), void *arg)
{
    const char *path = getenv("PATH");
    if (!path)
        path = "/root/apps:/usr/bin";
    while (*path) {
        const char *end = strchr(path, ':');
        size_t n = end ? (size_t)(end - path) : strlen(path);
        char dir[LINE_MAX_LEN];
        if (n > 0 && n < sizeof(dir)) {
            memcpy(dir, path, n);
            dir[n] = '\0';
            if (fn(dir, arg))
                return true;
        }
        path += n + (end ? 1 : 0);
    }
    return false;
}

typedef struct {
    const char *name;
    char *path;
    size_t size;
} FindApp;

static bool find_in(const char *dir, void *arg)
{
    FindApp *f = arg;
    struct stat st;
    snprintf(f->path, f->size, "%s/%s", dir, f->name);
    if (stat(f->path, &st) == 0 && (S_ISDIR(st.st_mode) || (S_ISREG(st.st_mode) && slimcc_is_executable(f->path))))
        return true;    // アプリのフォルダか、実行ファイル（make が作ったもの）
    snprintf(f->path, f->size, "%s/%s.c", dir, f->name);
    return stat(f->path, &st) == 0 && S_ISREG(st.st_mode);
}

// 名前のアプリのパス（PATH の順に、ディレクトリ/名前 か ディレクトリ/名前.c）。なければ false
// / を含む名前（/apps/mi、./tool、sub/app）は PATH を探さず、その場所を動かす（Linux と同じ）: アプリのフォルダ、
// .c のファイル、名前に .c を足したファイル、Makefile のプログラムの順。最後のものは、Linux で make した後に
// ソースのフォルダの中のプログラムを動かす形（./mi、~/dev/tools/mini-editor/mi）: そのフォルダの Makefile が
// 作るプログラムの名前なら、フォルダを動かす（.monocs-plan。os/slimcc/plan.c。名前が見つからないときだけ読む）
static bool find_path_app(const char *name, char *path, size_t size)
{
    struct stat st;
    if (stat(name, &st) == 0) {
        size_t n = strlen(name);
        if (!S_ISDIR(st.st_mode) && (n < 2 || strcmp(name + n - 2, ".c")) && !slimcc_is_executable(name))
            return false;   // C のソースでも実行ファイル（make が作ったもの）でもないファイル
        snprintf(path, size, "%s", name);
        return true;
    }
    // 親のフォルダの Makefile がこの名前のプログラムを作るなら、そのフォルダ（Linux で make した後の ./prog と同じ）。
    // 同じ名前の .c（Lua の lua.c）より先に見る（2026-11-16。前は ./lua で lua.c だけを動かしていた）
    const char *slash = strrchr(name, '/');
    char dir[LINE_MAX_LEN], prog[128];
    if (slash == name)
        snprintf(dir, sizeof dir, "/");
    else
        snprintf(dir, sizeof dir, "%.*s", (int)(slash - name), name);
    if (slash[1] && plan_program_name(dir, prog, sizeof prog) && !strcmp(prog, slash + 1)) {
        snprintf(path, size, "%s", dir);
        return true;
    }
    snprintf(path, size, "%s.c", name);
    return stat(path, &st) == 0 && !S_ISDIR(st.st_mode);
}

bool kcmd_find_app(const char *name, char *path, size_t size)
{
    if (!name[0])
        return false;
    if (strchr(name, '/'))
        return find_path_app(name, path, size);
    FindApp f = {name, path, size};
    return kcmd_for_each_path(find_in, &f);
}

// dmesg [-c|-C]: カーネルの記録（os/kernel/klog.c）
static int cmd_dmesg(int argc, char **argv)
{
    bool show = true, clear = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-c") || !strcmp(argv[i], "--read-clear")) {
            clear = true;
        } else if (!strcmp(argv[i], "-C") || !strcmp(argv[i], "--clear")) {
            clear = true;
            show = false;
        } else {
            fprintf(stderr, "dmesg: invalid option -- '%s'\n", argv[i]);
            return 1;
        }
    }
    if (show) {
        size_t size = klog_size();
        char *buf = malloc(size + 1);
        if (!buf) {
            report_errno("dmesg");
            return 1;
        }
        size_t n = klog_read(buf, size);
        fwrite(buf, 1, n, stdout);
        free(buf);
    }
    if (clear)
        klog_clear();
    return 0;
}
// perf（os/shell/perf.c）
int cmd_perf(int argc, char **argv);

const char *const kcmd_groups[H_GROUPS] = {
    [H_PROG]  = "プログラムを動かす・作る",
    [H_FILE]  = "ファイルとフォルダ",
    [H_SHELL] = "シェル",
    [H_SYS]   = "機械の様子と設定",
    [H_DEV]   = "開発・試験用",
};

const KCmd kcmd_table[] = {
    { "run",      cmd_run,      H_PROG, "run FILE[.c]|DIR|- [ARGS]", "その場でコンパイルして動かす",
      "ファイルは作らない（2 回目からはキャッシュ）。.c は省ける。-std= -D -I -lNAME も使える。- はキーボードから打ち込んだもの" },
    { "cc",       slimcc_cmd,   H_PROG, "cc [-o PROG] FILE.c...", "実行ファイルを作る",
      "-c なら .o。-I -D -std= -lNAME。--report: 作らずに、使う OS の機能の一覧を出す" },
    { "svc",      cmd_svc,      H_PROG, "svc [list|start FILE|DIR [ARGS]|stop NAME]", "サービス（コア 3 で裏で動く）",
      "起動のときに始めるものは /etc/services.txt に書く" },
    { "cache",    cmd_cache,    H_PROG, "cache [clear [NAME|PATH]...]", "コンパイルのキャッシュの量・消す",
      "置き場所は /var/cache/slimcc。clear NAME・PATH ならそのプログラムの分だけ消す" },
    { "ld",       slimld_cmd,   H_PROG, "ld -o kernel8.img FILE.o... LIB.a...", "リンカ（カーネルを作る専用）", nullptr },

    { "sync",     cmd_sync,     H_FILE, "sync", "SD カードへの書き込みをすぐ済ませる",
      "ふだんは最初の書き込みから 1 秒以内にまとめて書く" },

    { "mem",      cmd_mem,      H_SYS, "mem [-r]", "メモリとファイルのキャッシュの使用量",
      "いちばん多かったときの量も出す。-r でそれを今の量に戻す" },
    { "clock",    cmd_clock,    H_SYS, "clock", "CPU のクロック・電圧・温度", nullptr },
    { "usb",      cmd_usb,      H_SYS, "usb", "USB のシリアルとネットワークの状態", nullptr },
    { "wifi",     cmd_wifi,     H_SYS, "wifi [start|scan|connect|disconnect|status]", "内蔵 Wi-Fi",
      "connect は /etc/wpa_supplicant.conf か SSID PASS。ほかに pm・perf・events など" },
    { "date",     cmd_date,     H_SYS, "date [-s @秒] [-z +0900]", "日時（-s で決める）", nullptr },
    { "uptime",   cmd_uptime,   H_SYS, "uptime", "起動からの時間", nullptr },
    { "dmesg",    cmd_dmesg,    H_SYS, "dmesg [-c|-C]", "カーネルの記録",
      "起動の表示・例外・Wi-Fi・USB・サービスのできごと。-c は出して消す、-C は消すだけ" },
    { "perf",     cmd_perf,     H_SYS, "perf [-e EV,...] [-c] CMD...", "性能カウンタで数える",
      "キャッシュのミスなど。-l で数えられるものの一覧。perf record CMD でどの関数か" },
    { "watchdog", cmd_watchdog, H_SYS, "watchdog [on|off|status]", "固まったら再起動する", "off で止まったままにする" },
    { "wbtrace",  cmd_wbtrace,  H_SYS, "wbtrace [HOST PORT [FULL_BELOW] | off]", "SD カードへの書き出しを UDP で送る",
      "電源断の調べ用（tools/test/power/）" },
    { "reboot",   cmd_reboot,   H_SYS, "reboot [tryboot]", "再起動する", "tryboot: 次の 1 回だけ tryboot.txt で起動する" },
    { "poweroff", cmd_poweroff, H_SYS, "poweroff", "書き出して止まる（halt も同じ）", "その後は電源を切ってよい" },
    { "halt",     cmd_poweroff, H_NONE, nullptr, nullptr, nullptr },
    { "recv",     cmd_recv,     H_DEV, "recv PATH SIZE CRC32 [BLOCK]", "ファイルを受け取る（nos.py が使う）", nullptr },
    { "tryboot",  cmd_tryboot,  H_DEV, "tryboot [status|confirm]", "試しの起動（nos.py kernel が使う）", nullptr },
};
const int kcmd_count = sizeof kcmd_table / sizeof kcmd_table[0];

const KCmd *kcmd_find(const char *name)
{
    for (int i = 0; i < kcmd_count; i++)
        if (!strcmp(name, kcmd_table[i].name))
            return &kcmd_table[i];
    return nullptr;
}

// ---- シェル（/usr/bin/sh）を支える関数（2026-12-15。OS の関数の表。os/api/include/monocs_shell.h）----

const KCmd *kcmd_list(int *count)
{
    *count = kcmd_count;
    return kcmd_table;
}

const char *kcmd_group(int group)
{
    return group > 0 && group < H_GROUPS ? kcmd_groups[group] : "";
}

// アプリ（シェル）の中から、カーネルのコマンド・プログラムを動かす前後（system() と同じ）: 解析・コンパイルの間は
// Ctrl-C を後回しにし（app_call が、子のアプリの間だけ受け付ける）、コンパイラとカーネルのコマンドの確保は
// シェルのヒープに入れない
// アプリがなければ（非常用のシェル）そのまま
static bool kernel_side_begin(bool *in_app)
{
    if (cpu_id() != 0) {
        errno = ENOSYS;
        return false;
    }
    *in_app = app_is_running();
    fflush(stdout);
    fflush(stderr);
    if (*in_app) {
        abort_defer_begin();
        malloc_kernel_begin();
    }
    return true;
}

static void kernel_side_end(bool in_app)
{
    fflush(stdout);
    if (!in_app)
        return;
    malloc_kernel_end();
    abort_defer_end();
    // 外側の timeout の期限が過ぎていたら（子が止められて戻ってきた）、呼んだアプリ（入れ子のシェル）も止める。
    // タイマー割り込みを待つと、その間（10ms まで）に呼んだアプリが動き続ける
    if (lock_depth(0) == 0 && app_timeout_due()) {
        term_modes_restore_base();
        app_abort_timeout();
    }
}

int kcmd_call(int argc, char **argv)
{
    const KCmd *k = argc > 0 ? kcmd_find(argv[0]) : nullptr;
    if (!k)
        return -1;
    bool in_app;
    if (!kernel_side_begin(&in_app))
        return 1;
    int r = k->fn(argc, argv);
    kernel_side_end(in_app);
    return r < 0 ? 1 : r & 0xFF;
}

int kcmd_run_program(const char *path, int argc, char **argv)
{
    bool in_app;
    if (!kernel_side_begin(&in_app))
        return -1;
    int r = slimcc_run_source(path, nullptr, nullptr, argc, argv);
    kernel_side_end(in_app);
    return r;
}

int kcmd_timeout_push(double seconds, int sig, double kill_after)
{
    return app_timeout_push(timer_now_us() + (uint64_t)(seconds * 1e6), sig, (uint64_t)(kill_after * 1e6));
}

static int shell_status_value;

void kcmd_set_shell_status(int status)
{
    shell_status_value = status;
}

int kcmd_shell_status(void)
{
    return shell_status_value;
}

#define SH_PATH "/usr/bin/sh"

// ssh の exec（`ssh monocs 'ls /'`。os/kernel/rexec.c）: シェルが入力を待つ間に、頼まれた行を /usr/bin/sh -c で動かす。
// 標準出力・標準エラーは exec の出力の輪へ、標準入力は exec の入力の輪から（行の中のリダイレクトが勝つ）。
// sh -c は子のアプリなので、cd・変数は終わったら戻る（カーネルが戻す）。その sh -c もシェルとして扱う（その中の
// プログラムは外側のアプリ。つないだ結果の覚えが効く。os/kernel/app.c）
void kcmd_rexec_poll(void)
{
    const char *cmd = rexec_take();
    if (!cmd)
        return;
    int st = 1;
    fflush(stdout);
    if (console_redirect_push()) {
        console_redirect_rexec();
        if (console_redirect_push()) {
            char *argv[] = {"sh", "-c", (char *)cmd, nullptr};
            slimcc_run_as_shell_next();
            st = kcmd_run_program(SH_PATH, 3, argv);
            fflush(stdout);
            fflush(stderr);
            console_redirect_pop();
        }
        console_redirect_pop();
    }
    rexec_done(st < 0 ? 1 : st);
}

// 端末から読めるまで待つ。待つ間に、遅らせている SD カードへの書き込み、サービスのコアの見張り、記録・時刻の保存、
// ssh の exec の行を進める（前はカーネルの中のシェルの行の編集がしていたこと）
void kcmd_wait_input(void)
{
    while (!tty_input_ready()) {
        klog_file_sync(false);  // 記録を /var/log/dmesg に書き足す（5 秒に 1 回まで）
        clock_save(false);      // 今の時刻を覚える（60 秒に 1 回まで。os/kernel/clock.c）
        vfs_sync(false);
        svc_check();
        kcmd_rexec_poll();
        uart_wait_input();      // 次の割り込み（キー入力か、タイマー）まで眠る
    }
}

// .monocs-plan が古い・ないフォルダなら、/usr/bin/make --plan DIR で書き直す（os/slimcc/plan.c の slimcc_plan_hook。
// Makefile を読むのは /usr/bin/make。2026-12-15、docs/simplify.md の A2。前はシェルが make --plan の行を動かしていた）
void kcmd_plan_refresh(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode) || !plan_has_makefile(path) || plan_fresh(path))
        return;
    char *argv[] = {"make", "--plan", (char *)path, nullptr};
    bool in_app = cpu_id() == 0 && app_is_running();
    if (in_app) {
        abort_defer_begin();
        malloc_kernel_begin();
    }
    slimcc_run_source("/usr/bin/make", nullptr, nullptr, 3, argv);
    if (in_app) {
        malloc_kernel_end();
        abort_defer_end();
    }
}
