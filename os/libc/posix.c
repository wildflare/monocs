// picolibc にない（または Monocs では意味の違う）POSIX の関数。アプリには OS API 表（os/api/api.def）で渡す。
// 端末のエディタ（curses のアプリ）などを、Linux 向けのソースのまま動かすため。
//
// Monocs にはプロセスがない（アプリは 1 つずつ、カーネルと同じ空間で動く）ので:
//   getpid: アプリを動かすたびに変わる番号（起動したときのタイマーの値から作る）。動いている間は同じ
//   kill:   今のアプリの番号に信号 0（生きているかの確認）なら成功、ほかは ESRCH・EPERM
//   popen:  一時ファイルと system()（下の popen の説明）
// picolibc の getpid（いつも 1 を返す）・popen（fork と execve を使う）より先にリンクされる（ldtoa.c と同じ）。

// カーネルは -std=c23（ISO）でビルドするので、POSIX の宣言（PATH_MAX、clockid_t など）を見えるようにする
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <langinfo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/utime.h>
#include <pwd.h>
#include <grp.h>
#include <time.h>
#include <unistd.h>
#include "../kernel/clock.h"
#include "posix.h"
#include "env.h"
#include "signal_os.h"
#include "heap.h"
#include "../kernel/app.h"
#include "../kernel/kshell.h"
#include "timer.h"
#include "../kernel/smp.h"
#include "../kernel/sched.h"
#include "../fs/vfs.h"
#include <malloc.h>
#include "cpu.h"
// アプリ用のヘッダー（Linux と同じ形。picolibc のものを置き換える）を、カーネルも同じものを読むようにパスで
#include "../api/include/sys/resource.h"
#include "../api/include/dlfcn.h"

// ---- プロセスの番号 ----

static pid_t app_pid = 1;

// アプリの CPU 時間（getrusage）。アプリが使えるコア（コア 0〜2。起きていないコア・サービスのコアは除く）が
// 眠っていなかった時間の、起動からの合計。シェルの time の user と同じ数え方（os/shell/shell.c）
static uint64_t app_cpu_base;
static uint64_t cpu_busy_us(void);
static mode_t app_umask = 022;  // umask（下の「プロセス」）

// getopt の状態（picolibc の libc/stdlib/getopt.c。optind が 0 以下なら、次の getopt が初めから読み直す）
extern char *optarg;
extern int optind, opterr, optopt;

// アプリを始める: 外側（シェル、または system() を呼んだアプリ）の状態を控えて、新しいプロセスと同じ状態にする
static void locale_names_reset(const char *name);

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
    app_cpu_base = cpu_busy_us();
    outer->umask = app_umask;
    app_umask = 022;
    signal_app_begin(&outer->sig);  // シグナルの関数は SIG_DFL から（os/libc/signal.c）
    setlocale(LC_ALL, "C");     // Linux の新しいプロセスと同じく「C」から（前のアプリの setlocale は残さない）
    locale_names_reset("C");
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

// アプリが終わった: 環境変数（os/libc/env.c）と、外側の状態に戻す
static void popen_app_end(void);
static void tmpfile_app_end(void);

void posix_app_end(const PosixApp *outer)
{
    __argv = outer->argv;
    error_message_count = outer->err_count;
    error_one_per_line = outer->err_one;
    error_print_progname = outer->err_prog;
    popen_app_end();
    tmpfile_app_end();
    env_app_end();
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
        locale_names_reset(outer->locale);
    }
}

// LC_CTYPE と LC_ALL のほかの分類の名前（app_setlocale）。アプリを始めるとき・終わったときに全体の名前にそろえる
#define LOCALE_CATS 7       // LC_ALL（0）〜 LC_MESSAGES（6）
static char cat_names[LOCALE_CATS][32];

static void locale_names_reset(const char *name)
{
    for (int i = 0; i < LOCALE_CATS; i++)
        snprintf(cat_names[i], sizeof cat_names[0], "%s", name ? name : "C");
}

// nl_langinfo: CODESET は glibc と同じく文字の種類の名前（UTF-8 か、C の ANSI_X3.4-1968）。picolibc はロケールの
// 名前（C.UTF-8）を返していた。ほかは picolibc のまま
char *app_nl_langinfo(nl_item item)
{
    if (item == CODESET)
        return MB_CUR_MAX > 1 ? "UTF-8" : "ANSI_X3.4-1968";
    return nl_langinfo(item);
}

static bool locale_name_ok(const char *name)
{
    if (!strcmp(name, "C") || !strcmp(name, "POSIX"))
        return true;
    const char *dot = strchr(name, '.');
    if (!dot)
        return false;
    // 文字の種類（. の後、@ の前）が UTF-8・utf8（大文字・小文字は問わない）
    char cs[8];
    size_t n = strcspn(dot + 1, "@");
    if (n >= sizeof cs)
        return false;
    for (size_t i = 0; i < n; i++)
        cs[i] = (char)tolower((unsigned char)dot[1 + i]);
    cs[n] = '\0';
    return !strcmp(cs, "utf-8") || !strcmp(cs, "utf8");
}

// setlocale（アプリから。OS API 表）: picolibc の setlocale は "" をいつも「C」にするので、Linux（POSIX）と同じく
// 環境変数 LC_ALL、LC_CTYPE（LC_ALL・LC_CTYPE を選ぶとき）、LANG の順に見る。Monocs の既定は LANG=C.UTF-8
// （os/libc/syscalls.c）。picolibc が区別するのは文字の種類（LC_CTYPE）だけで、ほかの分類は名前を受け取るだけ
char *app_setlocale(int category, const char *name)
{
    if (name && !*name) {
        const char *v = getenv("LC_ALL");
        if ((!v || !*v) && (category == LC_ALL || category == LC_CTYPE))
            v = getenv("LC_CTYPE");
        if (!v || !*v)
            v = getenv("LANG");
        name = v && *v ? v : "C";
    }
    // 名前を受け付けるのは、Linux の glibc にいつもあるもの（C・POSIX）と、文字の種類が UTF-8 のもの
    // （C.UTF-8 と同じに扱う: 小数点・日付の形などは C のまま）だけ。ほかは Linux でその言語のロケールを入れて
    // いないときと同じく NULL（picolibc の setlocale はどんな名前でも受け付け、Lua のテストが pt_BR を受け付けたと
    // 見て「3,4」を数として読めず止まった。2026-11-20）
    if (name && !locale_name_ok(name)) {
        errno = ENOENT;
        return nullptr;
    }
    // picolibc が区別するのは LC_CTYPE だけで、ほかの分類を聞くと全体の名前を返す。glibc と同じく、分類ごとに
    // 最後に選んだ名前を返す（setlocale(LC_NUMERIC, "C") は "C"）
    if (category != LC_ALL && category != LC_CTYPE && category > 0 && category < LOCALE_CATS) {
        if (!setlocale(category, name ? name : nullptr))
            return nullptr;
        if (name)   // glibc と同じく、POSIX は C と同じ名前にする
            snprintf(cat_names[category], sizeof cat_names[0], "%s", strcmp(name, "POSIX") ? name : "C");
        return cat_names[category][0] ? cat_names[category] : (char *)"C";
    }
    char *r = setlocale(category, name);
    if (r && name && category == LC_ALL)
        locale_names_reset(r);
    return r;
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

// popen・pclose（2026-11-14）: Monocs のパイプ（a | b）と同じく、一時ファイルを使う（同時には動かない）。
//   "r": その場でコマンドを最後まで動かして、標準出力を一時ファイルに書き、それを読む FILE を返す
//   "w": 一時ファイルに書く FILE を返し、pclose のときに、それを標準入力にしてコマンドを動かす
// pclose は system() と同じ形の終了状態。一時ファイルは /.popenN（入れ子の段とで別の名前）。アプリが pclose せずに
// 終わったら、一時ファイルを消す（posix_app_end）。コア 0 のアプリからだけ（ほかは NULL、ENOSYS）
#define POPEN_MAX 8
static struct {
    FILE *f;
    int depth;          // popen したアプリの入れ子の段（app_depth）
    bool write;
    int status;         // "r" のときの終了状態
    char *cmd;          // "w" のときに pclose で動かすコマンド（カーネル用のヒープ）
    char path[32];
} pops[POPEN_MAX];

FILE *popen(const char *command, const char *mode)
{
    if (!command || !mode || (mode[0] != 'r' && mode[0] != 'w')) {
        errno = EINVAL;
        return nullptr;
    }
    if (cpu_id() != 0 || !app_is_running()) {
        errno = ENOSYS;
        return nullptr;
    }
    int i = 0;
    while (i < POPEN_MAX && pops[i].f)
        i++;
    if (i == POPEN_MAX) {
        errno = EMFILE;
        return nullptr;
    }
    snprintf(pops[i].path, sizeof pops[i].path, "/tmp/.popen%d", i + POPEN_MAX * app_depth());
    bool w = mode[0] == 'w';
    FILE *f;
    if (w) {
        malloc_kernel_begin();
        char *cmd = strdup(command);
        malloc_kernel_end();
        if (!cmd || !(f = fopen(pops[i].path, "w"))) {
            free(cmd);
            return nullptr;
        }
        pops[i].cmd = cmd;
        pops[i].status = 0;
    } else {
        pops[i].status = shell_system_redirect(command, nullptr, pops[i].path);
        f = fopen(pops[i].path, "r");
        if (!f) {
            remove(pops[i].path);
            return nullptr;
        }
        pops[i].cmd = nullptr;
    }
    pops[i].f = f;
    pops[i].depth = app_depth();
    pops[i].write = w;
    return f;
}

int pclose(FILE *stream)
{
    int i = 0;
    while (i < POPEN_MAX && (!stream || pops[i].f != stream))
        i++;
    if (i == POPEN_MAX) {
        errno = ECHILD;
        return -1;
    }
    pops[i].f = nullptr;
    fclose(stream);
    int status = pops[i].status;
    if (pops[i].write)
        status = shell_system_redirect(pops[i].cmd, pops[i].path, nullptr);
    free(pops[i].cmd);
    pops[i].cmd = nullptr;
    remove(pops[i].path);
    return status;
}

// アプリが pclose せずに終わった: 一時ファイルを消す（FILE はアプリの終わりに閉じている）
static void popen_app_end(void)
{
    int depth = app_depth() + 1;    // 終わったアプリの段（app_call はもう抜けている）
    for (int i = 0; i < POPEN_MAX; i++)
        if (pops[i].f && pops[i].depth >= depth) {
            pops[i].f = nullptr;
            free(pops[i].cmd);
            pops[i].cmd = nullptr;
            remove(pops[i].path);
        }
}

// fflush（アプリから。OS API の表）: fflush(NULL) は、picolibc のこの設定（__STDIO_EXIT_FLUSH なし）では NULL を
// FILE として錠前を取りに行って落ちる（2026-11-16、Lua の io.popen の前の fflush(NULL) で見つけた）。Linux と同じく
// 書き出しの途中のものを書き出す: 標準出力と標準エラー（picolibc には開いた FILE の一覧がないので、fopen した
// ファイルは書き出さない。popen・system の前に要るのは画面に出すもの）
int app_fflush(FILE *f)
{
    if (f)
        return fflush(f);
    fflush(stdout);
    fflush(stderr);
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

// ---- 一時ファイル（tmpnam・tmpfile。2026-11-16。Lua の os.tmpname・io.tmpfile） ----
// Linux と同じく /tmp に置く（なければ作る）。名前は /tmp/tmpNNNNNN（L_tmpnam は 20。アプリには run.c が
// __L_tmpnam=20 を渡す）。FAT は開いたままのファイルを消せないので、tmpfile のファイルはアプリの終わりに消す
// （popen の一時ファイルと同じ）。tmpnam で名前を取っただけのものは、アプリが消す（Linux と同じ）

#define TMP_DIR     "/tmp"
#define TMPFILE_MAX 16

static unsigned tmp_seq;
static struct {
    char path[24];
    int depth;          // tmpfile を呼んだアプリの入れ子の段
} tmps[TMPFILE_MAX];

char *tmpnam(char *s)
{
    static char buf[20];
    char *out = s ? s : buf;
    mkdir(TMP_DIR, 0777);
    for (int tries = 0; tries < 1000; tries++) {
        unsigned v = (unsigned)(timer_now_us() ^ (uint64_t)++tmp_seq * 2654435761u) % 1000000;
        snprintf(out, 20, TMP_DIR "/tmp%06u", v);
        struct stat st;
        if (stat(out, &st) != 0)
            return out;
    }
    return nullptr;
}

FILE *tmpfile(void)
{
    int i = 0;
    while (i < TMPFILE_MAX && tmps[i].path[0])
        i++;
    char name[20];
    if (i == TMPFILE_MAX || !tmpnam(name)) {
        errno = EMFILE;
        return nullptr;
    }
    FILE *f = fopen(name, "w+b");
    if (!f)
        return nullptr;
    snprintf(tmps[i].path, sizeof tmps[i].path, "%s", name);
    tmps[i].depth = app_depth();
    return f;
}

// アプリが終わった: tmpfile のファイルを消す（FILE はアプリの終わりに閉じている）
static void tmpfile_app_end(void)
{
    int depth = app_depth() + 1;    // 終わったアプリの段
    for (int i = 0; i < TMPFILE_MAX; i++)
        if (tmps[i].path[0] && tmps[i].depth >= depth) {
            remove(tmps[i].path);
            tmps[i].path[0] = '\0';
        }
}

// ---- ファイル ----

// FAT にはシンボリックリンクがないので、lstat は stat と同じ
int lstat(const char *restrict path, struct stat *restrict st)
{
    return stat(path, st);
}

// readlink: FAT にはシンボリックリンクがない（あるものはリンクでないので EINVAL。Linux と同じ）。symlink・link は
// 作れない（Linux の vfat と同じ EPERM）
ssize_t readlink(const char *restrict path, char *restrict buf, size_t size)
{
    (void)buf;
    (void)size;
    struct stat st;
    if (stat(path, &st) != 0)
        return -1;
    errno = EINVAL;
    return -1;
}

int symlink(const char *target, const char *path)
{
    (void)target;
    (void)path;
    errno = EPERM;
    return -1;
}

int link(const char *from, const char *to)
{
    (void)from;
    (void)to;
    errno = EPERM;
    return -1;
}

// utimes（マイクロ秒の形）: FAT は書き換えた日時を 2 秒の単位で持つだけ（utime と同じ。os/fs/vfs.c）
int utimes(const char *path, const struct timeval tv[2])
{
    if (!tv)
        return utime(path, nullptr);
    struct utimbuf t = {.actime = tv[0].tv_sec, .modtime = tv[1].tv_sec};
    return utime(path, &t);
}

// futimens・utimensat（ナノ秒の形。2026-11-27、fd のコピーが日時を写す）: FAT が持つのは書き換えた日時（2 秒の単位）
// だけなので、times[1] だけを使う（times[0] の読んだ日時は持てない）。UTIME_NOW・UTIME_OMIT は Linux と同じ値
// （picolibc の sys/stat.h にはない）
#ifndef UTIME_NOW
#define UTIME_NOW   ((1l << 30) - 1l)
#define UTIME_OMIT  ((1l << 30) - 2l)
#endif

static int utime_ts(const char *path, const struct timespec times[2])
{
    if (!times || times[1].tv_nsec == UTIME_NOW)
        return utime(path, nullptr);
    for (int i = 0; i < 2; i++) {
        long ns = times[i].tv_nsec;
        if (ns != UTIME_NOW && ns != UTIME_OMIT && (ns < 0 || ns >= 1000000000l)) {
            errno = EINVAL;
            return -1;
        }
    }
    if (times[1].tv_nsec == UTIME_OMIT) {
        struct stat st;
        return stat(path, &st);
    }
    struct utimbuf t = {.actime = times[1].tv_sec, .modtime = times[1].tv_sec};
    return utime(path, &t);
}

int futimens(int fd, const struct timespec times[2])
{
    char path[512];
    int r = vfs_fd_path_for_utime(fd, path, sizeof(path));
    if (r != 0)
        return r < 0 ? -1 : 0;
    return utime_ts(path, times);
}

// AT_SYMLINK_NOFOLLOW は何も変えない（シンボリックリンクがない）
int utimensat(int dfd, const char *path, const struct timespec times[2], int flags)
{
    (void)flags;
    char buf[1024];
    const char *p = posix_at_path(dfd, path, buf, sizeof(buf));
    return p ? utime_ts(p, times) : -1;
}

// lchown: chown と同じ（持ち主の印がない。os/fs/vfs.c）
int lchown(const char *path, uid_t owner, gid_t group)
{
    return chown(path, owner, group);
}

// mkfifo: FAT には名前付きパイプを作れない（Linux の vfat と同じ EPERM。同じプログラムの中の pipe は os/libc/pipe.c）
int mkfifo(const char *path, mode_t mode)
{
    (void)path;
    (void)mode;
    errno = EPERM;
    return -1;
}

// getopt・getopt_long・getopt_long_only（アプリの表。2026-11-27）: picolibc の getopt は「-」だけの語もオプションと
// みなし、sort - FILE・cmp - FILE などが「知らないオプション」になった（glibc と POSIX では「-」はオプションでない）。
// 呼ぶ前に「-」だけの語を、- で始まらない目印に置き換え、戻ったら「-」に戻す（optarg が目印なら、それも）
#include <getopt.h>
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

// uname（2026-11-27。<sys/utsname.h>。Linux のプログラム・Makefile が OS を見分けるのに使う）。release は Monocs の版
// （2026-12-15 から。Release のタグの日付 2026.12.11 など。os/kernel/version.c）
#include "../api/include/sys/utsname.h"
#include "../kernel/version.h"
int uname(struct utsname *u)
{
    if (!u) {
        errno = EFAULT;
        return -1;
    }
    memset(u, 0, sizeof(*u));
    snprintf(u->sysname, sizeof u->sysname, "Monocs");
    if (gethostname(u->nodename, sizeof u->nodename) != 0)
        snprintf(u->nodename, sizeof u->nodename, "monocs");
    snprintf(u->release, sizeof u->release, "%s", monocs_version);
    snprintf(u->version, sizeof u->version, "#1 SMP");
    snprintf(u->machine, sizeof u->machine, "aarch64");
    snprintf(u->domainname, sizeof u->domainname, "(none)");
    return 0;
}

// readv・writev（2026-11-27。<sys/uio.h>）: 1 つずつ read・write する。途中で短くなったらそこまで
#include "../api/include/sys/uio.h"
ssize_t readv(int fd, const struct iovec *iov, int iovcnt)
{
    if (iovcnt < 0 || iovcnt > UIO_MAXIOV) {
        errno = EINVAL;
        return -1;
    }
    ssize_t total = 0;
    for (int i = 0; i < iovcnt; i++) {
        ssize_t n = read(fd, iov[i].iov_base, iov[i].iov_len);
        if (n < 0)
            return total ? total : -1;
        total += n;
        if ((size_t)n < iov[i].iov_len)
            break;
    }
    return total;
}

ssize_t writev(int fd, const struct iovec *iov, int iovcnt)
{
    if (iovcnt < 0 || iovcnt > UIO_MAXIOV) {
        errno = EINVAL;
        return -1;
    }
    ssize_t total = 0;
    for (int i = 0; i < iovcnt; i++) {
        ssize_t n = write(fd, iov[i].iov_base, iov[i].iov_len);
        if (n < 0)
            return total ? total : -1;
        total += n;
        if ((size_t)n < iov[i].iov_len)
            break;
    }
    return total;
}

// ---- プロセス（2026-11-20、vim）----
// Monocs にはプロセスがない（同時に動くアプリは 1 つ。別のプログラムは system()・popen で、アプリの中で入れ子に動く）。
// fork・exec・wait は、Linux のプログラムがつながるように同じ名前で置き、いつも失敗する（ENOSYS）。pipe は
// 同じプログラムの中のもの（os/libc/pipe.c）。dup・dup2 は os/fs/vfs.c（2026-12-11）。
// picolibc をプロセスのない機械で使うときの代わりの関数と同じ考え
pid_t fork(void) { errno = ENOSYS; return -1; }
pid_t vfork(void) { errno = ENOSYS; return -1; }
int execv(const char *path, char *const argv[]) { (void)path; (void)argv; errno = ENOSYS; return -1; }
int execvp(const char *file, char *const argv[]) { (void)file; (void)argv; errno = ENOSYS; return -1; }
int execve(const char *path, char *const argv[], char *const envp[])
{
    (void)path;
    (void)argv;
    (void)envp;
    errno = ENOSYS;
    return -1;
}
int execl(const char *path, const char *arg, ...) { (void)path; (void)arg; errno = ENOSYS; return -1; }
int execlp(const char *file, const char *arg, ...) { (void)file; (void)arg; errno = ENOSYS; return -1; }
int execle(const char *path, const char *arg, ...) { (void)path; (void)arg; errno = ENOSYS; return -1; }
pid_t wait(int *status) { (void)status; errno = ECHILD; return -1; }   // 子のプロセスはない（Linux と同じ ECHILD）
pid_t waitpid(pid_t pid, int *status, int options)
{
    (void)pid;
    (void)status;
    (void)options;
    errno = ECHILD;
    return -1;
}

// umask: FAT には許可の印がないので、覚えて返すだけ（アプリごと。既定 022。Linux と同じ。posix_app_begin で 022）

mode_t umask(mode_t mask)
{
    mode_t old = app_umask;
    app_umask = mask & 0777;
    return old;
}

// ---- ユーザー ----
// ユーザーは root 1 人（番号 0、ホームは /root）。Linux で root として動かしたときと同じ答え
// setuid・setgid: root（0）にだけ変えられる（ほかのユーザーはいない。Linux の root の setuid(0) と同じく成功）
int setuid(uid_t uid) { if (uid == 0) return 0; errno = EPERM; return -1; }
int setgid(gid_t gid) { if (gid == 0) return 0; errno = EPERM; return -1; }
uid_t getuid(void) { return 0; }
uid_t geteuid(void) { return 0; }
gid_t getgid(void) { return 0; }
gid_t getegid(void) { return 0; }

static struct passwd root_pw;

static struct passwd *root_passwd(void)
{
    root_pw = (struct passwd){.pw_name = (char *)"root", .pw_uid = 0, .pw_gid = 0,
                              .pw_dir = (char *)"/root", .pw_shell = (char *)"/bin/sh"};
    return &root_pw;
}

struct passwd *getpwuid(uid_t uid)
{
    return uid == 0 ? root_passwd() : nullptr;
}

struct passwd *getpwnam(const char *name)
{
    return name && strcmp(name, "root") == 0 ? root_passwd() : nullptr;
}

// getpwent・setpwent・endpwent: 一覧は root だけ（2026-12-04。nano の ~ の補完）
static bool pwent_done;
struct passwd *getpwent(void)
{
    if (pwent_done)
        return nullptr;
    pwent_done = true;
    return root_passwd();
}
void setpwent(void) { pwent_done = false; }
void endpwent(void) { pwent_done = false; }

// グループも root（0）だけ
static char *root_members[] = {(char *)"root", nullptr};
static struct group root_gr;

static struct group *root_group(void)
{
    root_gr = (struct group){.gr_name = (char *)"root", .gr_gid = 0, .gr_mem = root_members};
    return &root_gr;
}

struct group *getgrgid(gid_t gid)
{
    return gid == 0 ? root_group() : nullptr;
}

struct group *getgrnam(const char *name)
{
    return name && strcmp(name, "root") == 0 ? root_group() : nullptr;
}

int access(const char *path, int mode)
{
    (void)mode;     // 読み書きの権限はない（FAT）。あれば何でもできる
    struct stat st;
    return stat(path, &st);
}

// 絶対パスにし、「.」「..」と重なった「/」を取り除く。ファイルがなければ NULL（POSIX と同じ）。
// シンボリックリンクはない（FAT）
char *realpath(const char *restrict path, char *restrict resolved)
{
    if (!path || !*path) {
        errno = ENOENT;
        return nullptr;
    }
    char buf[PATH_MAX];
    size_t len = 0;
    if (path[0] != '/') {
        if (!getcwd(buf, sizeof(buf)))
            return nullptr;
        len = strlen(buf);
        if (len == 1)
            len = 0;    // "/"
    }
    for (const char *p = path; *p;) {
        while (*p == '/')
            p++;
        const char *q = p;
        while (*q && *q != '/')
            q++;
        size_t n = (size_t)(q - p);
        if (n == 0 || (n == 1 && p[0] == '.')) {
            // 何もしない
        } else if (n == 2 && p[0] == '.' && p[1] == '.') {
            while (len > 0 && buf[len - 1] != '/')
                len--;
            if (len > 0)
                len--;  // 区切りも
        } else {
            if (len + 1 + n + 1 > sizeof(buf)) {
                errno = ENAMETOOLONG;
                return nullptr;
            }
            buf[len++] = '/';
            memcpy(buf + len, p, n);
            len += n;
        }
        p = q;
    }
    if (len == 0)
        buf[len++] = '/';
    buf[len] = '\0';
    struct stat st;
    if (stat(buf, &st) != 0)
        return nullptr;
    if (!resolved && !(resolved = malloc(len + 1))) {
        errno = ENOMEM;
        return nullptr;
    }
    memcpy(resolved, buf, len + 1);
    return resolved;
}

// ---- struct tm の tm_gmtoff・tm_zone（2026-11-20） ----
// アプリの struct tm は glibc と同じく tm_gmtoff・tm_zone を持つ（cc/slimcc_headers/include/time.h）。picolibc の
// localtime などは先頭の 9 個しか書かないので、アプリにはここの版を渡す（OS API の表で差し替える）。カーネルの
// GCC 版は picolibc の小さい struct tm を見るので、ここは自前の形 AppTm で書く（先頭は struct tm と同じ）
extern char *const tzname[2];

// 地方時の tm（t の時刻）に、UTC からのずれと時間帯の名前を入れる
static void fill_local_zone(AppTm *tm, time_t t)
{
    AppTm u = *tm;
    time_t as_utc = timegm((struct tm *)&u);
    tm->gmtoff = (long)(as_utc - t);
    tm->zone = tzname[tm->f[8] > 0];
}

AppTm *app_localtime_r(const time_t *t, AppTm *out)
{
    if (!localtime_r(t, (struct tm *)out))
        return nullptr;
    fill_local_zone(out, *t);
    return out;
}

AppTm *app_localtime(const time_t *t)
{
    static AppTm buf;
    return app_localtime_r(t, &buf);
}

AppTm *app_gmtime_r(const time_t *t, AppTm *out)
{
    if (!gmtime_r(t, (struct tm *)out))
        return nullptr;
    out->gmtoff = 0;
    out->zone = "GMT";      // glibc と同じ
    return out;
}

AppTm *app_gmtime(const time_t *t)
{
    static AppTm buf;
    return app_gmtime_r(t, &buf);
}

// mktime・timegm は tm を正規化して書き直すので、ずれと名前も書き直す（glibc と同じ）
time_t app_mktime(AppTm *tm)
{
    time_t t = mktime((struct tm *)tm);
    if (t != (time_t)-1)
        fill_local_zone(tm, t);
    return t;
}

time_t app_timegm(AppTm *tm)
{
    time_t t = timegm((struct tm *)tm);
    tm->gmtoff = 0;
    tm->zone = "GMT";
    return t;
}

// ---- 時刻と待ち ----

static uint64_t cpu_busy_us(void)
{
    uint64_t now = timer_now_us(), busy = 0, f = cpu_counter_hz();
    for (int c = 0; c < 4; c++) {
        uint64_t idle;
        if (c == 0) {
            idle = timer_idle_us();
        } else {
            int st = smp_core_state(c);
            if (st == 0 || st == 4)
                continue;   // 起きていない・サービスのコア
            uint64_t k = smp_idle_ticks(c);
            idle = k / f * 1000000 + k % f * 1000000 / f;
        }
        busy += idle < now ? now - idle : 0;
    }
    return busy;
}

// getrusage（Linux と同じ struct rusage。os/api/include/sys/resource.h）: RUSAGE_SELF・RUSAGE_THREAD の ru_utime は、
// アプリを始めてからのアプリのコアの CPU 時間（Monocs は OS とアプリを分けないので ru_stime は 0）。ru_maxrss は
// アプリ用のヒープの大きさ（KB）。ほかは 0。RUSAGE_CHILDREN はすべて 0（system() の子もアプリの中で動き、SELF に入る）
int getrusage(int who, struct rusage *ru)
{
    if (who != RUSAGE_SELF && who != RUSAGE_CHILDREN && who != RUSAGE_THREAD) {
        errno = EINVAL;
        return -1;
    }
    memset(ru, 0, sizeof *ru);
    if (who == RUSAGE_CHILDREN)
        return 0;
    uint64_t now = cpu_busy_us();
    uint64_t us = now > app_cpu_base ? now - app_cpu_base : 0;
    ru->ru_utime.tv_sec = (time_t)(us / 1000000);
    ru->ru_utime.tv_usec = (suseconds_t)(us % 1000000);
    struct mallinfo mi = mallinfo();
    ru->ru_maxrss = (long)(mi.arena / 1024);
    return 0;
}

// getrlimit・setrlimit: Monocs の決まった大きさを返す（開けるファイルは fd 0〜255（os/fs/vfs.h の VFS_MAX_FILES）、
// スタックはコアごとに 8MB（os/boot/linker.ld）。ほかは上限なし）。下げるのは受け付けるだけで、守らせはしない
static rlim_t rlimit_of(int resource)
{
    switch (resource) {
    case RLIMIT_NOFILE: return VFS_MAX_FILES;
    case RLIMIT_STACK:  return 8 * 1024 * 1024;
    case RLIMIT_CORE:   return 0;
    default:            return RLIM_INFINITY;
    }
}

int getrlimit(int resource, struct rlimit *rlim)
{
    if (resource < 0 || resource >= RLIMIT_NLIMITS) {
        errno = EINVAL;
        return -1;
    }
    rlim->rlim_cur = rlim->rlim_max = rlimit_of(resource);
    return 0;
}

int setrlimit(int resource, const struct rlimit *rlim)
{
    if (resource < 0 || resource >= RLIMIT_NLIMITS || rlim->rlim_cur > rlim->rlim_max) {
        errno = EINVAL;
        return -1;
    }
    if (rlim->rlim_max > rlimit_of(resource)) {
        errno = EPERM;
        return -1;
    }
    return 0;
}

// getpriority・setpriority（2026-12-18。zstd の --priority=rt）: スケジューラがなく、プロセスもアプリ 1 つなので、
// 優先度は覚えるだけ（スレッドの優先度と同じ扱い。os/libc/pthread.c）。who は 0（自分）だけ
static int nice_value;

int getpriority(int which, id_t who)
{
    if (which < PRIO_PROCESS || which > PRIO_USER || who != 0) {
        errno = which < PRIO_PROCESS || which > PRIO_USER ? EINVAL : ESRCH;
        return -1;
    }
    return nice_value;
}

int setpriority(int which, id_t who, int prio)
{
    if (which < PRIO_PROCESS || which > PRIO_USER || who != 0) {
        errno = which < PRIO_PROCESS || which > PRIO_USER ? EINVAL : ESRCH;
        return -1;
    }
    nice_value = prio < -20 ? -20 : prio > 19 ? 19 : prio;    // Linux と同じ範囲に丸める
    return 0;
}

// ---- 共有ライブラリ（dlfcn.h）----
// Monocs には共有ライブラリ（.so）を読み込む仕組みがない（ライブラリはソースのまま /usr/lib に置き、-l名前 で
// 一緒にコンパイルする）。Linux と同じ名前と形で用意し、dlopen はいつも失敗して理由を dlerror で返す
static const char *dl_error;

void *dlopen(const char *file, int mode)
{
    (void)file;
    (void)mode;
    dl_error = "dlopen: Monocs cannot load shared libraries (use a library from /usr/lib with -lNAME)";
    return nullptr;
}

void *dlsym(void *handle, const char *name)
{
    (void)handle;
    (void)name;
    dl_error = "dlsym: no shared library is loaded";
    return nullptr;
}

int dlclose(void *handle)
{
    (void)handle;
    dl_error = "dlclose: no shared library is loaded";
    return -1;
}

char *dlerror(void)
{
    const char *e = dl_error;
    dl_error = nullptr;     // Linux と同じく、読んだら消す
    return (char *)e;
}

// 細かい時計（CNTPCT_EL0。実機 19.2MHz = 52ns 刻み）とナノ秒の変換（2026-12-03。前の CLOCK_MONOTONIC はマイクロ秒刻み）
static uint64_t ns_of_count(uint64_t c)
{
    uint64_t f = timer_freq();
    return c / f * 1000000000ull + c % f * 1000000000ull / f;
}

static uint64_t count_of_ns(uint64_t ns)     // 切り上げ（早く起きないように）
{
    uint64_t f = timer_freq();
    return ns / 1000000000ull * f + (ns % 1000000000ull * f + 999999999ull) / 1000000000ull;
}

static bool clock_is_monotonic(clockid_t id)
{
    return id == CLOCK_MONOTONIC || id == CLOCK_MONOTONIC_RAW || id == CLOCK_MONOTONIC_COARSE;
}

int clock_gettime(clockid_t clock_id, struct timespec *tp)
{
    if (clock_id == CLOCK_REALTIME) {
        struct timeval tv;
        gettimeofday(&tv, nullptr);     // os/libc/syscalls.c（RTC がないので起動を 2026-01-01 とする）
        tp->tv_sec = tv.tv_sec;
        tp->tv_nsec = tv.tv_usec * 1000;
        return 0;
    }
    if (!clock_is_monotonic(clock_id)) {
        errno = EINVAL;
        return -1;
    }
    uint64_t ns = ns_of_count(timer_count());
    tp->tv_sec = (time_t)(ns / 1000000000ull);
    tp->tv_nsec = (long)(ns % 1000000000ull);
    return 0;
}

// 刻みの細かさ: CLOCK_MONOTONIC は時計の 1 刻み（実機 53ns に切り上げ）、CLOCK_REALTIME はマイクロ秒（gettimeofday）
int clock_getres(clockid_t clock_id, struct timespec *res)
{
    long ns;
    if (clock_is_monotonic(clock_id))
        ns = (long)((1000000000ull + timer_freq() - 1) / timer_freq());
    else if (clock_id == CLOCK_REALTIME)
        ns = 1000;
    else {
        errno = EINVAL;
        return -1;
    }
    if (res)
        *res = (struct timespec){0, ns};
    return 0;
}

// 日時を設定する（os/kernel/clock.c。CLOCK_REALTIME だけ。権限はない（単一特権））
int clock_settime(clockid_t clock_id, const struct timespec *tp)
{
    if (clock_id != CLOCK_REALTIME || tp->tv_nsec < 0 || tp->tv_nsec >= 1000000000L) {
        errno = EINVAL;
        return -1;
    }
    clock_set((int64_t)tp->tv_sec * 1000000 + tp->tv_nsec / 1000);
    return 0;
}

int settimeofday(const struct timeval *tv, const struct timezone *tz)
{
    (void)tz;
    if (tv)
        clock_set((int64_t)tv->tv_sec * 1000000 + tv->tv_usec);
    return 0;
}

// 待つ間は眠る（timer_delay_us。Ctrl-C で止められる）。シグナルはないので途中で起きない
// usleep（POSIX.1-2001 にあり、2008 で消えたが、Linux のプログラムでよく使う）。sleep は picolibc のもの
// （nanosleep を呼ぶ）
static int sleep_until_count(uint64_t end);

// usleep: nanosleep と同じ道（コア 1〜3 でも眠る。シグナルの関数が呼ばれたら EINTR。Linux と同じ。2026-12-04。
// 前は timer_delay_us で、スレッドの中では回り続けた）
int usleep(useconds_t us)
{
    uint64_t f = timer_freq();
    uint64_t end = timer_count() + (uint64_t)us / 1000000 * f + (uint64_t)us % 1000000 * f / 1000000;
    if (sleep_until_count(end)) {
        errno = EINTR;
        return -1;
    }
    return 0;
}

// 時計の値 end（timer_count）まで待つ。0 か、シグナルの関数が呼ばれたら EINTR（Linux と同じ。os/libc/signal.c）。
// 1 ティック（10ms）より長く残っていれば、次の割り込みまで眠る（cpu_idle がシグナルを渡す。コア 1〜3 では
// 何もしないので回る）。残りは時計を見て回る（起きる時刻の精度のため。2026-12-03 から時計の刻みで。前はマイクロ秒）
// コア 1〜3（pthread のスレッドなど）は割り込みが来ないので、cpu_idle では眠れない。タイマーのイベントストリーム
// （約 0.85ms ごとに wfe を起こす）を入れて wfe で眠る（2026-12-04。前は回り続けて、sleep(3600) のスレッドが
// コアを 1 つ使い続けた）。止める合図（メールボックスの割り込み）でも起きる。サービスのコアはもとから入っている
static int sleep_other_core(uint64_t end)
{
    bool had = cpu_event_stream_on();
    if (!had)
        cpu_event_stream(true);
    cpu_clear_events();     // 溜まったイベントを消す
    for (uint64_t t0 = timer_count(); t0 + timer_freq() / 1000 < end;) {
        if (sched_yield_wait()) {       // 同じコアのほかのスレッドに交代した（os/kernel/sched.c）
            t0 = timer_count();
            continue;
        }
        cpu_wait_event_fresh();
        uint64_t t1 = timer_count();
        cpu_idle_account(t1 - t0);      // 起きるたびに足す（眠ったまま止められても、それまでの分は top・time に出る）
        t0 = t1;
    }
    if (!had)
        cpu_event_stream(false);
    while (timer_count() < end)
        ;
    return 0;
}

static int sleep_until_count(uint64_t end)
{
    uint32_t sigs = signal_delivered();
    uint64_t tick = timer_freq() / TIMER_HZ;
    if (cpu_id() != 0)
        return sleep_other_core(end);
    for (;;) {
        uint64_t now = timer_count();
        if (now >= end)
            return 0;
        if (end - now > tick)
            cpu_idle();
        else
            while (timer_count() < end)
                ;
        if (signal_delivered() != sigs)
            return EINTR;
    }
}

static bool timespec_ok(const struct timespec *t)
{
    return t->tv_nsec >= 0 && t->tv_nsec < 1000000000L;
}

static uint64_t timespec_ns(const struct timespec *t)
{
    return (uint64_t)t->tv_sec * 1000000000ull + (uint64_t)t->tv_nsec;
}

// 残りの時間を rem に
static void set_rem(struct timespec *rem, uint64_t end)
{
    if (!rem)
        return;
    uint64_t now = timer_count();
    uint64_t left = now < end ? ns_of_count(end - now) : 0;
    *rem = (struct timespec){(time_t)(left / 1000000000ull), (long)(left % 1000000000ull)};
}

int nanosleep(const struct timespec *req, struct timespec *rem)
{
    if (req->tv_sec < 0 || !timespec_ok(req)) {
        errno = EINVAL;
        return -1;
    }
    uint64_t end = timer_count() + count_of_ns(timespec_ns(req));
    if (sleep_until_count(end)) {
        set_rem(rem, end);
        errno = EINTR;
        return -1;
    }
    if (rem)
        *rem = (struct timespec){0};
    return 0;
}

// clock_nanosleep（2026-12-03。POSIX。cyclictest などが TIMER_ABSTIME で決まった時刻まで眠るのに使う）。
// 戻り値は誤りの番号（errno は変えない。POSIX と同じ）。CLOCK_MONOTONIC と CLOCK_REALTIME
int clock_nanosleep(clockid_t clock_id, int flags, const struct timespec *req, struct timespec *rem)
{
    if (!timespec_ok(req))
        return EINVAL;
    if (!clock_is_monotonic(clock_id) && clock_id != CLOCK_REALTIME)
        return clock_id == CLOCK_PROCESS_CPUTIME_ID ? ENOTSUP : EINVAL;
    uint64_t now = timer_count(), end;
    if (flags & TIMER_ABSTIME) {
        if (req->tv_sec < 0)
            return 0;               // もう過ぎている
        if (clock_is_monotonic(clock_id)) {
            end = count_of_ns(timespec_ns(req));    // CLOCK_MONOTONIC は時計の値そのもの（ns_of_count）
        } else {
            struct timespec cur;    // CLOCK_REALTIME: 今の日時との差
            clock_gettime(CLOCK_REALTIME, &cur);
            now = timer_count();
            uint64_t want = timespec_ns(req), have = timespec_ns(&cur);
            end = want <= have ? now : now + count_of_ns(want - have);
        }
    } else {
        if (req->tv_sec < 0)
            return EINVAL;
        end = now + count_of_ns(timespec_ns(req));
    }
    int e = sleep_until_count(end);
    if (e && !(flags & TIMER_ABSTIME))
        set_rem(rem, end);
    return e;
}
