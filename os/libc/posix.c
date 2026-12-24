// picolibc にない（または Monocs では意味の違う）POSIX の関数。アプリには OS API 表（os/api/api.def）で渡す。
// 端末のエディタ（curses のアプリ）などを、Linux 向けのソースのまま動かすため。
//
// Monocs にはプロセスがない（アプリは 1 つずつ、カーネルと同じ空間で動く）ので:
//   getpid: アプリを動かすたびに変わる番号（起動したときのタイマーの値から作る）。動いている間は同じ
//   kill:   今のアプリの番号に信号 0（生きているかの確認）なら成功、ほかは ESRCH・EPERM
//   popen:  一時ファイルと system()（下の popen の説明）
// picolibc の getpid（いつも 1 を返す）・popen（fork と execve を使う）より先にリンクされる（ldtoa.c と同じ）。

#define _GNU_SOURCE
#include <errno.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include "posix.h"
#include "env.h"
#include "cpu.h"
#include <getopt.h>
#include "posix_int.h"
#include "heap.h"
#include "../kernel/lock.h"
#include "../kernel/svc.h"
#include <stddef.h>

// ---- プロセスの番号 ----

static pid_t app_pid = 1;

// アプリの CPU 時間（getrusage）。アプリが使えるコア（コア 0〜2。起きていないコア・サービスのコアは除く）が
// 眠っていなかった時間の、起動からの合計。シェルの time の user と同じ数え方（bin/sh/sh.c）
uint64_t app_cpu_base;
mode_t app_umask = 022;  // umask（下の「プロセス」）

// getopt の状態（picolibc の libc/stdlib/getopt.c。optind が 0 以下なら、次の getopt が初めから読み直す）
extern char *optarg;
extern int optind, opterr, optopt;

// __argv: picolibc の <stdlib.h> が宣言する、プログラムの argv（gnulib の getprogname が使う。2026-12-04）。
// アプリを始めるときに posix_app_argv で入れる（入れ子のアプリが終わったら外側のものに戻す）
char **__argv;

void posix_app_argv(char **argv)
{
    __argv = argv;
}

extern unsigned int error_message_count;     // os/libc/linuxextra.c
extern int error_one_per_line;
extern void (*error_print_progname)(void);

void posix_app_begin(PosixApp *outer)
{
    outer->argv = __argv;
    outer->err_count = error_message_count;
    outer->err_one = error_one_per_line;
    outer->err_prog = error_print_progname;
    error_message_count = 0;
    error_one_per_line = 0;
    error_print_progname = nullptr;
    outer->pid = app_pid;
    outer->optarg = optarg;
    outer->optind = optind;
    outer->opterr = opterr;
    outer->optopt = optopt;
    outer->locale = setlocale(LC_ALL, nullptr);
    outer->cpu_base = app_cpu_base;
    app_cpu_base = posix_cpu_busy_us();
    outer->umask = app_umask;
    app_umask = 022;
    signal_app_begin(&outer->sig);  // シグナルの関数は SIG_DFL から（os/libc/signal.c）
    setlocale(LC_ALL, "C");     // Linux の新しいプロセスと同じく「C」から（前のアプリの setlocale は残さない）
    posix_locale_names_reset("C");
    // 31 ビットの正の数。0・1 は避ける（1 は picolibc の getpid が返していた値）
    uint64_t t = cpu_counter();
    t ^= t >> 17;
    t *= 0x9E3779B97F4A7C15ULL;
    app_pid = (pid_t)(t >> 33) | 2;
    // getopt: optind を 0 にして（picolibc の「初めから」）、空の引数で 1 回呼ぶと、内部の状態も初めに戻り、
    // optind は 1 になる（Linux の新しいプロセスと同じ）
    optind = 0;
    getopt(0, nullptr, "");
    optarg = nullptr;
    opterr = 1;
    optopt = '?';
    env_app_begin();
}

void posix_app_end(const PosixApp *outer)
{
    __argv = outer->argv;
    error_message_count = outer->err_count;
    error_one_per_line = outer->err_one;
    error_print_progname = outer->err_prog;
    popen_app_end();
    tmpfile_app_end();
    signal_app_end(&outer->sig);
    app_pid = outer->pid;
    app_cpu_base = outer->cpu_base;
    app_umask = outer->umask;
    optarg = outer->optarg;
    optind = outer->optind;
    opterr = outer->opterr;
    optopt = outer->optopt;
    if (outer->locale) {
        setlocale(LC_ALL, outer->locale);
        posix_locale_names_reset(outer->locale);
    }
}

pid_t getpid(void)
{
    return app_pid;
}

// kill: 今のアプリ（getpid の番号、0 は自分の組）にだけ送れる。0 は生きているかの確認。ほかは raise と同じ
// （os/libc/signal.c）
int kill(pid_t pid, int sig)
{
    if (pid != app_pid && pid != 0) {
        errno = ESRCH;
        return -1;
    }
    if (sig < 0 || sig >= NSIG) {
        errno = EINVAL;
        return -1;
    }
    return sig == 0 ? 0 : raise(sig);
}

// fflush（アプリから。OS API の表）: fflush(NULL) は、picolibc のこの設定（__STDIO_EXIT_FLUSH なし）では NULL を
// FILE として錠前を取りに行って落ちる（2026-11-16、Lua の io.popen の前の fflush(NULL) で見つけた）。Linux と同じく
// 書き出しの途中のものを全部（標準出力・標準エラーと、アプリが開いている FILE）書き出す
// 2026-12-24 から（それまでは標準出力と標準エラーだけで、exit のときも fopen したものは書き出さなかった。
// tcpdump -w は fclose しないで終わる）。picolibc のこの設定には開いた FILE の一覧がないので、FILE ごとの
// ロックの表（os/kernel/lock.c）をたどる
static void flush_file(_LOCK_T *where)
{
    FILE *f = (FILE *)((char *)where - offsetof(FILE, lock));
    if (malloc_is_app(f) && (f->flags & __SWR))
        fflush(f);
}

void posix_flush_files(void)
{
    if (svc_owner() <= 0)       // サービスの FILE は、アプリのものではない
        lock_pool_each(flush_file);
}

// fopen・fdopen（OS API の表）: ロックは最初に使うときに配られるので、ここで配って印を付ける（*_unlocked だけで書く
// ものも上でたどれるように）。印のないもの（open_memstream など）は書き出さない: 結果を書く変数が main の
// スタックにあり、main から戻った後ではもう別のものが使っている
static FILE *with_lock(FILE *f)
{
    if (f) {
        flockfile(f);
        funlockfile(f);
        lock_pool_mark(f->lock);
    }
    return f;
}

FILE *app_fopen(const char *path, const char *mode) { return with_lock(fopen(path, mode)); }
FILE *app_fdopen(int fd, const char *mode) { return with_lock(fdopen(fd, mode)); }

int app_fflush(FILE *f)
{
    if (f)
        return fflush(f);
    fflush(stdout);
    fflush(stderr);
    posix_flush_files();
    return 0;
}

// fileno: 標準入力・標準出力・標準エラーは 0・1・2（Linux と同じ）。Monocs のこの 3 つは picolibc の fd のない FILE
// （os/libc/syscalls.c）で、picolibc の fileno は EBADF を返していた。ncurses は fileno(stdout) の fd で端末を
// 設定する（tcsetattr・TIOCGWINSZ）ので、raw にできなかった（nano。2026-12-04）
int app_fileno(FILE *f)
{
    if (f == stdin)
        return 0;
    if (f == stdout)
        return 1;
    if (f == stderr)
        return 2;
    return fileno(f);
}

static char dash_mark[] = "\x7f";
static char dash_str[] = "-";

static void dash_hide(int argc, char *const argv[])
{
    char **v = (char **)argv;
    for (int i = 0; i < argc && v; i++)
        if (v[i] && v[i][0] == '-' && !v[i][1])
            v[i] = dash_mark;
}

static void dash_show(int argc, char *const argv[])
{
    char **v = (char **)argv;
    for (int i = 0; i < argc && v; i++)
        if (v[i] == dash_mark)
            v[i] = dash_str;
    if (optarg == dash_mark)
        optarg = dash_str;
}

int app_getopt(int argc, char *const argv[], const char *opts)
{
    dash_hide(argc, argv);
    int r = getopt(argc, argv, opts);
    dash_show(argc, argv);
    return r;
}

int app_getopt_long(int argc, char *const argv[], const char *opts, const struct option *longs, int *idx)
{
    dash_hide(argc, argv);
    int r = getopt_long(argc, argv, opts, longs, idx);
    dash_show(argc, argv);
    return r;
}

int app_getopt_long_only(int argc, char *const argv[], const char *opts, const struct option *longs, int *idx)
{
    dash_hide(argc, argv);
    int r = getopt_long_only(argc, argv, opts, longs, idx);
    dash_show(argc, argv);
    return r;
}
