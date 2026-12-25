// シェル（/usr/bin/sh）を支える関数: コマンドの呼び出し、プログラムの実行、timeout、終了の値、入力待ちの間の仕事

#define _DEFAULT_SOURCE
#include <errno.h>
#include <sys/stat.h>
#include "../libc/heap.h"
#include "../slimcc/plan.h"
#include "timer.h"
#include "uart.h"
#include "svc.h"
#include "contap.h"
#include "rexec.h"
#include "ttydev.h"
#include "klog_file.h"
#include "app.h"
#include "lock.h"
#include "cpu.h"
#include "../fs/vfs.h"
#include "../slimcc/run.h"
#include "../slimcc/cache.h"
#include "../libc/console.h"
#include "clock.h"
#include "kcmd.h"
#include "../libc/termios_os.h"
#include "kcmd_int.h"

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
        ttydev_wait_input();    // 次の割り込み（キー入力か、タイマー）まで眠る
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
