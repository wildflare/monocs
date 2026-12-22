// カーネルのコマンド: 様子を見る・変えるもの（mem・usb・svc・sync・date・uptime・dmesg）

#define _DEFAULT_SOURCE
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include "lock.h"
#include "../libc/heap.h"
#include "irq.h"
#include "timer.h"
#include "usb.h"
#include "../net/net.h"
#include "svc.h"
#include "../net/tcp_api.h"
#include "sd.h"
#include "../fs/writeback.h"
#include "memory.h"
#include "../fs/vfs.h"
#include "../slimcc/cache.h"
#include "clock.h"
#include "klog.h"
#include "kcmd_int.h"

// mem [-r]: メモリ・ファイルのキャッシュ・SD カードの様子。-r は「いちばん多かったとき」を今の量に戻す
int cmd_mem(int argc, char **argv)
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
    printf("  FILE locks: %d of 64 in use\n", lock_pool_used());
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
    printf("      slowest read %llu ms; reads over 10 ms %u, 50 ms %u, 100 ms %u, 250 ms %u\n",
           (unsigned long long)st.read_max_us / 1000, st.read_slow[0], st.read_slow[1], st.read_slow[2], st.read_slow[3]);
    unsigned dirty;
    uint64_t flushes, rewrites, trimmed;
    diskio_writeback_info(&dirty, &flushes, &rewrites, &trimmed);
    printf("      write-back: %u sectors pending, %llu flushes, %llu rewrites merged, %llu dropped (deleted files); "
           "errors: read %llu, write %llu\n",
           dirty, (unsigned long long)flushes, (unsigned long long)rewrites, (unsigned long long)trimmed,
           (unsigned long long)st.read_errors, (unsigned long long)st.write_errors);
    return 0;
}

int cmd_usb(int, char **)
{
    usb_status();
    net_status();
    tcp_api_status();
    return 0;
}

int cmd_svc(int argc, char **argv)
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

int cmd_sync(int, char **)
{
    sync();     // 開いているファイルも書き出す（os/fs/vfs.c）
    return 0;
}

// date: 日時の表示と設定（os/kernel/clock.c）。Monocs には時計がないので、nos.py がつなぐたびに Pi 5 の日時を送る
//   date                 今の日時（GNU の date と同じ形）
//   date -s @秒          UNIX 時間で設定（小数も可）
//   date -s '年-月-日 時:分[:秒]'  地方時で設定
//   date -z +0900        タイムゾーン（UTC からの差）
int cmd_date(int argc, char **argv)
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

int cmd_uptime(int, char **)
{
    uint64_t now = timer_now_us(), s = now / 1000000;
    // idle: コア 0 が入力などを待って眠っていた（cpu_idle）時間の割合
    printf("%llu:%02llu:%02llu, core 0 idle %llu%%", (unsigned long long)(s / 3600),
           (unsigned long long)(s / 60 % 60), (unsigned long long)(s % 60),
           (unsigned long long)(now ? timer_idle_us() * 100 / now : 0));
    // 要因のなかった割り込み（os/board/rpi3/irq.c。Wi-Fi の受信をサービスのコアでするときに、まれに起きる）
    unsigned long sp = irq_spurious();
    if (sp)
        printf(", spurious irqs %lu", sp);
    printf("\n");
    return 0;
}

// dmesg [-c|-C]: カーネルの記録（os/kernel/klog.c）
int cmd_dmesg(int argc, char **argv)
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
            kcmd_report_errno("dmesg");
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
