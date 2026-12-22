// run -w: ソースが書き換わったら動かし直す

#define _DEFAULT_SOURCE     // open_memstream・fmemopen（実行ファイルの読み書き）
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "run.h"
#include <ctype.h>
#include "../kernel/app.h"
#include "uart.h"
#include "timer.h"
#include "run_int.h"

// ---- run -w（2026-12-03）: ソースが書き換わったら動かし直す ----
// 書き換わったことは、VFS がファイルを書き込みで開く・閉じる・名前を変える・消すたびに呼ぶ cache_file_changed
// （os/slimcc/cache.c）から知る（ファイルを読み直して調べ続けない）。見るのは、FILE.c ならそのファイルと同じフォルダ
// （とその下）のヘッダー、フォルダならその下の .c・ヘッダー・Makefile・compile_flags.txt・.runignore。
// 最後の書き換えから WATCH_QUIET_US たってから動かし直す（エディタ・sftp・sshfs は何回かに分けて書くため）
#define WATCH_QUIET_US 300000
#define WATCH_PATH 512
static struct {
    atomic_bool active;
    bool is_dir;
    char dir[WATCH_PATH];   // 小文字の絶対パス（VFS の鍵と同じ形。終わりの / なし）
    char file[WATCH_PATH];  // FILE.c のとき、その鍵
    atomic_bool changed;    // 前に動かし始めてから、見ているファイルが書き換わった
    atomic_bool fired;      // 書き換わったのでアプリを止めた
    _Atomic uint64_t last_us;
    char what[64];          // 書き換わったファイルの名前（表示用）
} watch;

static bool ends_with(const char *s, const char *suffix)
{
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && !strcasecmp(s + n - m, suffix);
}

static bool watch_match(const char *key)
{
    size_t dl = strlen(watch.dir);
    if (strncasecmp(key, watch.dir, dl) || (key[dl] != '/' && dl > 1))
        return false;
    const char *base = strrchr(key, '/');
    base = base ? base + 1 : key;
    if (ends_with(base, ".h") || ends_with(base, ".inc"))
        return true;
    if (!watch.is_dir)
        return !strcasecmp(key, watch.file);
    return ends_with(base, ".c") || !strcasecmp(base, "makefile") || !strcasecmp(base, "gnumakefile") ||
           !strcasecmp(base, "compile_flags.txt") || !strcasecmp(base, ".runignore");
}

// VFS から（どのコアからも）
void watch_note(const char *key)
{
    if (!atomic_load(&watch.active) || !key || !watch_match(key))
        return;
    const char *base = strrchr(key, '/');
    snprintf(watch.what, sizeof watch.what, "%s", base ? base + 1 : key);
    atomic_store(&watch.last_us, timer_now_us());
    atomic_store(&watch.changed, true);
    cpu_wake_others();
}

static bool watch_quiet_change(void)
{
    return atomic_load(&watch.changed) && timer_now_us() - atomic_load(&watch.last_us) >= WATCH_QUIET_US;
}

// タイマー割り込みから（os/arch/aarch64/exception.c）: 書き換わって静かになったので、動いているアプリを止めるか
bool slimcc_watch_due(void)
{
    if (!atomic_load(&watch.active) || !app_is_running() || !watch_quiet_change())
        return false;
    atomic_store(&watch.fired, true);
    return true;
}

// run -w [オプション] FILE.c|DIR [引数]（bin/sh/sh.c の run から）
int slimcc_run_watch(const char *path, const char *const *flags, int argc, char **argv)
{
    char abs[WATCH_PATH];
    struct stat st;
    if (!realpath(path, abs) || stat(abs, &st) != 0) {
        fprintf(stderr, "run: %s: No such file or directory\n", path);
        return 1;
    }
    watch.is_dir = S_ISDIR(st.st_mode);
    for (char *p = abs; *p; p++)
        *p = (char)tolower((unsigned char)*p);
    snprintf(watch.file, sizeof watch.file, "%s", abs);
    snprintf(watch.dir, sizeof watch.dir, "%s", abs);
    if (!watch.is_dir) {
        char *slash = strrchr(watch.dir, '/');
        if (slash)
            slash[slash == watch.dir ? 1 : 0] = '\0';
    }
    atomic_store(&watch.changed, false);
    atomic_store(&watch.active, true);
    int status = 0;
    for (;;) {
        atomic_store(&watch.changed, false);
        atomic_store(&watch.fired, false);
        status = slimcc_run_source(path, nullptr, flags, argc, argv);
        if (atomic_load(&watch.fired)) {
            fprintf(stderr, "\nrun -w: %s changed; running %s again\n", watch.what, path);
            continue;
        }
        if (status == 130 || status == 131)     // Ctrl-C・Ctrl-\: run -w ごと終わる
            break;
        if (status < 0)
            fprintf(stderr, "run -w: could not run %s; waiting for changes (Ctrl-C to quit)\n", path);
        else
            fprintf(stderr, "run -w: exited with status %d; waiting for changes (Ctrl-C to quit)\n", status);
        uint32_t intr = uart_shell_interrupts();
        bool expired = false;
        while (!watch_quiet_change() && uart_shell_interrupts() == intr && !(expired = app_timeout_expired()))
            cpu_idle();
        if (expired) {      // timeout の期限（Linux の timeout と同じく 124）
            status = 124;
            break;
        }
        if (uart_shell_interrupts() != intr) {
            fprintf(stderr, "^C\n");
            status = 130;
            break;
        }
        fprintf(stderr, "run -w: %s changed; running %s again\n", watch.what, path);
    }
    atomic_store(&watch.active, false);
    return status;
}
