// プログラムを動かす: コンパイルしてつないだもの（または実行ファイル）の main を呼び、終わったら後始末をする
// 
// コンパイル（build.c → cc/libslimcc.c）→ メモリ上のリンク（cc/memlink.c）→ main の呼び出し。
// アプリの終わり方（return、exit、例外、Ctrl-C）の扱いは os/kernel/app.c。

#define _DEFAULT_SOURCE     // open_memstream・fmemopen（実行ファイルの読み書き）
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../libc/pthread_os.h"
#include "../kernel/waitprof.h"
#include "../kernel/klog.h"
#include "../libc/heap.h"
#include "../libc/termios_os.h"
#include "pmu.h"
#include "../net/udp_api.h"
#include "../net/capture.h"
#include "cmd.h"
#include "run.h"
#include "../kernel/contap.h"
#include "cache.h"
#include "wifi.h"
#include "led.h"
#include "../fs/vfs.h"
#include "../kernel/app.h"
#include "../net/tcp_api.h"
#include "uart.h"
#include "../libc/posix.h"
#include "../libc/pipe_os.h"
#include "../libc/epoll_os.h"
#include "../libc/socket_os.h"
#include "fault.h"
#include "qpu.h"
#include "../kernel/klog_file.h"
#include "sd.h"
#include "timer.h"
#include "../kernel/apptls.h"
#include "../kernel/execmem.h"
#include "../libc/env.h"
#include "run_int.h"

static int run_image(SlimccImage *img, const char *path, int argc, char **argv);

void *slimcc_program_symbol(SlimccImage *img, const char *name)
{
    return slimcc_symbol(img, name);
}

void slimcc_unload_program(SlimccImage *img)
{
    slimcc_free_image(img);
}

// 時間のかかった起動・終わりを dmesg に書く（2026-11-16。「たまに開くのが遅い」を後から調べるため）。
// 内訳: SD カードの読み書きの時間。残りはロックの待ちなど（どこで待っていたかも付ける）
#define SLOW_APP_US 1000000
typedef struct {
    uint64_t us;
    struct sd_stats sd;
} AppMark;

static void app_now(AppMark *m)
{
    m->us = timer_now_us();
    sd_get_stats(&m->sd);
}

// 測り始める
static void app_mark(AppMark *m)
{
    app_now(m);
}

// 起動の段階ごとの時間（slimcc_run_source が入れ、app_slow_log が付ける。2026-11-20、vim の起動を調べるため）
static char slow_phases[96];

static void app_slow_log(const char *what, const char *path, const AppMark *a)
{
    AppMark b;
    app_now(&b);
    uint64_t us = b.us - a->us;
    // 基準は環境変数 MONOCS_SLOW_MS（ミリ秒）で変えられる（なければ 1 秒）
    uint64_t limit = SLOW_APP_US;
    const char *env = getenv("MONOCS_SLOW_MS");
    if (env && *env >= '0' && *env <= '9')
        limit = (uint64_t)strtoull(env, nullptr, 10) * 1000;
    if (us < limit)
        return;
    uint64_t rd = b.sd.read_us - a->sd.read_us, wr = b.sd.write_us - a->sd.write_us;
    uint64_t sd_us = rd + wr;
    klog_printf("app %s: slow %s %llu.%03llu s (%ssd read %llu ms %llu KB, write %llu ms %llu KB; other %llu ms)",
                path ? path : "-", what, (unsigned long long)(us / 1000000), (unsigned long long)(us % 1000000 / 1000),
                slow_phases, (unsigned long long)(rd / 1000), (unsigned long long)((b.sd.read_sectors - a->sd.read_sectors) / 2),
                (unsigned long long)(wr / 1000), (unsigned long long)((b.sd.write_sectors - a->sd.write_sectors) / 2),
                (unsigned long long)(us > sd_us ? (us - sd_us) / 1000 : 0));
}

static bool run_as_shell;   // 次の run_image はシェル（slimcc_run_as_shell_next）

void slimcc_run_as_shell_next(void)
{
    run_as_shell = true;
}

static bool debug_next;     // 次の run_image をデバッガーで（run -d）

// 実行ファイル path を動かす（make・cc -o が作ったもの。Linux と同じ）
static int run_program(const char *path, int argc, char **argv)
{
    if (!slimcc_is_executable(path)) {
        fprintf(stderr, "%s: not an executable (make it with make or cc -o)\n", path);
        return -1;
    }
    AppMark start;
    app_mark(&start);
    SlimccImage *img = load_executable(path, false);
    app_slow_log("start", path, &start);
    if (!img)
        return -1;
    return run_image(img, path, argc, argv);
}

// ソース（.c・フォルダ）か src の文字列をコンパイルして、OS の関数とつなぐ。前につないだ結果があれば、それを使う。
// 失敗したら NULL。使い終わったら img_release。
// debug（run -d。os/arch/aarch64/debug.c）はコードに BRK を書くので、つないだ結果を覚えない
static SlimccImage *source_image_once(const char *path, const char *src, const char *const *flags, bool debug, bool *again)
{
    AppMark start;
    app_mark(&start);
    // つないだ結果の覚え（外側のアプリのときだけ。シェル /usr/bin/sh が動かすものは外側。os/kernel/app.c）
    char key[1024], root[512];
    bool cacheable = !debug && !src && !app_user_running() && img_key(path, flags, key, sizeof key, root, sizeof root);
    SlimccImage *img = cacheable ? img_take(key) : nullptr;
    if (img) {
        snprintf(slow_phases, sizeof slow_phases, "reused the linked program; ");
    } else {
        unsigned gen = cache_src_gen();     // つなぐ前（間にファイルが変われば、次は使わない）
        int n;
        progress_begin(src ? nullptr : path);
        SlimccObj **objs = run_compile_program(path, src, flags, true, &n);
        uint64_t t1 = timer_now_us();
        progress_end();
        bool shown = atomic_load(&run_prog.shown);
        if (objs && shown) {
            atomic_store(&run_prog.done, n);
            progress_write("linking");
        }
        img = objs ? run_link_objs(objs, n, false, EXEC_KEEP, again) : nullptr;
        if (shown)
            fputs("\r\033[K", stderr);
        uint64_t t2 = timer_now_us();
        if (objs)
            run_free_objs(objs, n);
        uint64_t t3 = timer_now_us();
        if (img && cacheable)
            img_put(key, root, gen, img);
        snprintf(slow_phases, sizeof slow_phases, "compile or cache %llu ms, link %llu ms, free %llu ms; ",
                 (unsigned long long)((t1 - start.us) / 1000), (unsigned long long)((t2 - t1) / 1000),
                 (unsigned long long)((t3 - t2) / 1000));
    }
    app_slow_log("start", path, &start);
    slow_phases[0] = '\0';
    return img;
}

static SlimccImage *source_image(const char *path, const char *src, const char *const *flags, bool debug)
{
    bool again = false;
    SlimccImage *img = source_image_once(path, src, flags, debug, &again);
    return again && run_link_again() ? source_image_once(path, src, flags, debug, nullptr) : img;
}

// run: ソースをその場でコンパイルして動かす（ファイルは作らない。2 回目からはコンパイルのキャッシュ
// /var/cache/slimcc で速い。2026-11-19 に戻した。tcc -run と同じ使い方）。path が実行ファイルなら、それを動かす
int slimcc_last_signal;
unsigned slimcc_interrupted_apps;

int slimcc_run_source(const char *path, const char *src, const char *const *flags, int argc, char **argv)
{
    bool as_shell = run_as_shell;   // make --plan・コンパイルの間に動くものには付けない（run_image の直前に戻す）
    run_as_shell = false;
    if (path && !src && slimcc_plan_hook)
        slimcc_plan_hook(path);     // Makefile が変わっていれば .monocs-plan を書き直させる（os/slimcc/plan.c）
    if (path && !src && slimcc_is_executable(path)) {
        run_as_shell = as_shell;
        return run_program(path, argc, argv);
    }
    bool debug = false;     // run -d
    for (int i = 0; flags && flags[i]; i++)
        if (!strcmp(flags[i], "-d"))
            debug = true;
    SlimccImage *img = source_image(path, src, flags, debug);
    if (!img)
        return -1;
    debug_next = debug && !app_user_running();
    run_as_shell = as_shell;
    return run_image(img, path ? path : "-", argc, argv);
}

// run -n: 動かさずに、コンパイルしてつなぐところまで（結果は run と同じキャッシュに残る）
bool slimcc_check_source(const char *path, const char *const *flags)
{
    if (slimcc_plan_hook)
        slimcc_plan_hook(path);
    SlimccImage *img = slimcc_is_executable(path) ? load_executable(path, false)
                                                  : source_image(path, nullptr, flags, false);
    if (!img)
        return false;
    img_release(img);
    return true;
}

// アプリを動かす前の様子。終わったら、すべて戻す（Linux で、子のプロセスの変更が親に残らないのと同じ）
typedef struct {
    bool nested;            // ほかのアプリ（シェルも）の中: ヒープ・端末の設定などを積む
    bool user_outer;        // 人から見て外側のアプリ（シェルが動かしたもの。perf・Wi-Fi など）
    int owner;              // このアプリが開くファイル・接続の持ち主（app_owner。os/kernel/app.c）
    unsigned blink;         // LED の点滅（アプリが led_set を使うと止まる）
    TermModes term;         // 端末のモード（代わりの画面・マウスなど。os/kernel/contap.c）
    const TermModes *outer_term;
    PosixApp posix;         // getopt の状態・シグナル・ロケール・環境変数など（os/libc/posix.c）
    PthreadApp pthread;     // main のスレッドの優先度など（os/libc/pthread.c）
    char cwd[512];
    bool have_cwd;
    int16_t fdmap[3];       // dup2 で向けた 0〜2（os/fs/vfs.c）
} AppState;

// 動かす前の用意。ヒープを積めなければ（入れ子が深すぎる）false
static bool app_enter(AppState *a, char **argv)
{
    a->nested = app_is_running();
    a->user_outer = !app_user_running();
    a->blink = led_get_blink();
    a->owner = a->nested ? -app_depth() : 0;
    term_modes_save(&a->term);
    a->outer_term = term_modes_base(&a->term);
    if (a->nested)
        termios_push();
    a->have_cwd = getcwd(a->cwd, sizeof a->cwd) != nullptr;
    fflush(stdout);
    posix_app_begin(&a->posix);
    posix_app_argv(argv);
    // 前のアプリが stdin に押し戻した文字（scanf などの ungetc）と EOF の印を消す（Linux では、プログラムごとに
    // stdin は新しい。消さないと、前のアプリが読み残した文字が次のアプリの最初の文字になる）
    stdin->unget = 0;
    clearerr(stdin);
    if (!malloc_app_begin(a->user_outer)) {     // アプリの確保はアプリ用のヒープから（os/libc/malloc.c）
        fprintf(stderr, "slimcc: too many nested programs\n");
        env_app_end();
        posix_app_end(&a->posix);
        term_modes_base(a->outer_term);
        termios_pop();
        return false;
    }
    if (a->user_outer) {
        waitprof_app_begin();   // perf wait（os/kernel/waitprof.c）
        pmu_app_begin();    // perf の間なら、アプリの実行中だけを数える（pmu.c。外側のアプリだけ）
        wifi_offload_for_app(true); // アプリの間は Wi-Fi の受信をサービスのコアで（wifi.c）
    }
    pthread_app_begin(&a->pthread);
    vfs_fd_console_save(a->fdmap);
    fault_clear();
    return true;
}

// main を呼ぶ（デバッガーの中でも）
static enum app_result app_main(SlimccImage *img, const char *path, const AppTls *tls, bool as_shell, int argc,
                                char **argv, int *status)
{
    bool debugging = debug_next;
    debug_next = false;
    if (debugging && !debug_session_begin(img, path)) {
        *status = 0;        // (mdb) の quit: 動かさない
        return APP_EXITED;
    }
    const AppTls *outer_tls = apptls_cur;
    if (tls)
        apptls_enter(tls);  // TLS の変数を持たないアプリは、親のものを残す（その子が親の後ろに積むように）
    if (as_shell)
        app_call_shell_next();
    app_term_signal = 0;
    enum app_result result = app_call((app_main_t)slimcc_symbol(img, "main"), argc, argv, status);
    apptls_cur = outer_tls;
    if (debugging)
        debug_session_end(*status, result == APP_FAULTED);
    return result;
}

// 止まったところを出す（標準エラーに。Linux のシェルの「Segmentation fault」と同じく、出力のファイルに混ぜない）
static void print_stopped(SlimccImage *img, const char *what, char *where, size_t size)
{
    fflush(stdout);
    const FaultRecord *r = fault_get();
    fprintf(stderr, "\n%s", what);
    if (r && r->cause)      // 例外の原因。レジスタの値は dmesg に（os/arch/aarch64/exception.c）
        fprintf(stderr, ": %s", r->cause);
    if (r && r->cause && r->has_addr)
        fprintf(stderr, " (address 0x%llx)", (unsigned long long)r->addr);
    fputc('\n', stderr);
    run_print_fault(img, where, size);
}

// 終わり方から終了の値を決める。止められたときは Linux のシェルと同じ 128 + シグナルの番号（Ctrl-C は SIGINT で
// 130、Ctrl-\ は SIGQUIT で 131、例外は SIGSEGV で 139）。timeout の期限は 124（Linux の timeout と同じ）
static int exit_status(SlimccImage *img, const char *path, enum app_result result, int status)
{
    char where[96];
    slimcc_last_signal = 0;
    switch (result) {
    case APP_RETURNED:
        break;
    case APP_EXITED:
        slimcc_last_signal = app_term_signal;   // シグナルの既定の動きで終わった（os/libc/signal.c）
        app_term_signal = 0;                    // 外側のアプリの終わりに残さない
        break;
    case APP_FAULTED:
        slimcc_last_signal = 11;
        print_stopped(img, "*** program stopped by exception", where, sizeof where);
        klog_printf("app %s: stopped by exception%s%s", path ? path : "-", where[0] ? " at " : "", where);
        status = 128 + 11;
        break;
    case APP_INTERRUPTED:
        slimcc_last_signal = uart_interrupt_is_quit() ? 3 : 2;
        print_stopped(img, uart_interrupt_key_name(), where, sizeof where);
        status = 128 + slimcc_last_signal;
        slimcc_interrupted_apps++;
        break;
    case APP_TIMEDOUT:
        status = 124;
        break;
    }
    return status;
}

// 動かした後の片付けの前半: アプリの設定を戻す（ヒープはまだある）
static void app_restore(const AppState *a, SlimccImage *img, int depth)
{
    pthread_app_end(&a->pthread, depth); // このアプリのスレッドの記録・キーを消す（コアは app_call が止めた）
    vfs_fd_console_restore(a->fdmap);
    if (a->user_outer) {
        pmu_app_end();
        waitprof_app_end();
        wifi_offload_for_app(false);
    }
    malloc_app_stop();
    if (pmu_recording() && a->user_outer)
        run_name_samples(img);
    if (a->user_outer)
        run_name_waits(img);
    // curses のアプリが endwin を呼ばずに終わった・止められたとき、端末のモードを始めのものに戻す（2026-12-15 まで
    // は Monocs の小さな curses がしていた）。止まった場所を出す前に（ncurses が ONLCR を外したままだと行が崩れる）
    term_modes_restore(&a->term);
    term_modes_base(a->outer_term);
    if (a->nested)
        termios_pop();      // 外側のアプリの端末の設定に戻す（os/libc/termios.c）
    else
        termios_reset();    // 端末の設定（tcsetattr）を既定に戻す（uart_set_raw も）
}

// 片付けの後半: アプリが開いたままのものを閉じ、コードとヒープを捨てる。アプリ用のヒープのものを持っている
// カーネルの後始末を先に済ませ、ヒープは最後に丸ごと捨てる
static void app_leave(const AppState *a, SlimccImage *img, const char *path)
{
    char now[512];
    if (a->have_cwd && (!getcwd(now, sizeof now) || strcmp(now, a->cwd) != 0))
        chdir(a->cwd);
    vfs_close_owner(a->owner);  // サービス（os/kernel/svc.c）と、外側のアプリが開いたものは閉じない
    AppMark end;
    app_mark(&end);
    // アプリが書いたものの SD カードへの書き出しは待たない（2026-12-03。Linux と同じ。最初の書き込みから約 1 秒で、
    // シェルが待つ間・ファイル操作のついでに書き出す: os/fs/writeback.c。確実に残したいアプリは fsync、人は sync）
    app_slow_log("end", path, &end);
    if (a->user_outer)
        klog_file_sync(true);   // アプリの例外などの記録を /var/log/dmesg に（os/kernel/klog_file.c）
    socket_close_owner(a->owner);   // ソケットを先に（中の TCP・UDP のハンドルも閉じる）
    pipe_close_owner(a->owner);
    epoll_close_owner(a->owner);    // epoll・timerfd
    mman_close_owner(a->owner);
    slimcc_app_cache_close_owner(a->owner);     // monocs_cc_cache の覚え
    qpu_close_owner(a->owner);      // GPU の QPU（電源を切り、動いたままのものも止める。ヒープを捨てる前に）
    tcp_api_close_owner(a->owner);
    udp_api_close_owner(a->owner);
    capture_close_owner(a->owner);  // パケットの写し（tcpdump）
    led_set_blink(a->blink);
    img_release(img);
    exec_free_owner(a->owner);  // monocs_cc_load で読み込んだまま外さなかったもの
    if (a->user_outer)
        exec_unmark();          // mmap・mprotect の PROT_EXEC で実行できるようにしたところ
    env_app_end();              // 環境変数を親のものに戻す（自分用のものはアプリのヒープにある。捨てる前に）
    malloc_app_discard();
    posix_app_end(&a->posix);
}

static int run_image(SlimccImage *img, const char *path, int argc, char **argv)
{
    bool as_shell = run_as_shell;
    run_as_shell = false;
    if (!slimcc_symbol(img, "main")) {
        fprintf(stderr, "slimcc: main() がありません\n");
        img_release(img);
        return -1;
    }
    // TLS の変数（_Thread_local。os/kernel/apptls.c）: つないだときの位置が今のアプリの後ろで、コアの TLS に入ること
    AppTls tls;
    bool has_tls = slimcc_image_tls(img, &tls.init, &tls.init_size, &tls.size, &tls.off);
    if (has_tls && ((int64_t)tls.off < apptls_next_base() || tls.off + tls.size > apptls_limit())) {
        fprintf(stderr, "%s: thread-local variables are too large (%zu bytes)\n", path, tls.size);
        img_release(img);
        return -1;
    }
    AppState a;
    if (!app_enter(&a, argv)) {
        img_release(img);
        return -1;
    }
    int depth = app_depth() + 1, status;
    enum app_result result = app_main(img, path, has_tls ? &tls : nullptr, as_shell, argc, argv, &status);
    app_restore(&a, img, depth);
    status = exit_status(img, path, result, status);
    app_leave(&a, img, path);
    return status;
}
