// Linux（glibc）の小さな関数: getrandom（sys/random.h）、if_nametoindex など（net/if.h）、syslog（syslog.h）。
// 2026-12-04（libevent をソースのまま動かすため）。ヘッダーは os/api/include（mkimg.sh が /usr/include に）
#define _GNU_SOURCE
#include "../api/include/sys/random.h"
#include "../api/include/net/if.h"
#include "../api/include/syslog.h"
#include "../api/include/monocs_netinfo.h"
#include "../kernel/klog.h"
#include "../kernel/app.h"
#include "../fs/vfs.h"
#include <fcntl.h>
#include <stdarg.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

int net_netif_list(monocs_netif *out, int max);

// ---- getrandom ----

ssize_t getrandom(void *buf, size_t buflen, unsigned int flags)
{
    (void)flags;
    uint8_t *p = buf;
    size_t done = 0;
    while (done < buflen) {
        size_t n = buflen - done < 256 ? buflen - done : 256;     // getentropy は 1 回 256 バイトまで
        if (getentropy(p + done, n) != 0)
            return done ? (ssize_t)done : -1;
        done += n;
    }
    return (ssize_t)done;
}

// ---- 口の名前と番号（1 から。monocs_netif_list の順）----

unsigned int if_nametoindex(const char *ifname)
{
    monocs_netif l[MONOCS_NETIF_MAX];
    int n = net_netif_list(l, MONOCS_NETIF_MAX);
    for (int i = 0; i < n; i++)
        if (!strcmp(l[i].name, ifname))
            return (unsigned)i + 1;
    errno = ENODEV;
    return 0;
}

char *if_indextoname(unsigned int ifindex, char *ifname)
{
    monocs_netif l[MONOCS_NETIF_MAX];
    int n = net_netif_list(l, MONOCS_NETIF_MAX);
    if (ifindex < 1 || ifindex > (unsigned)n) {
        errno = ENXIO;
        return nullptr;
    }
    snprintf(ifname, IF_NAMESIZE, "%s", l[ifindex - 1].name);
    return ifname;
}

struct if_nameindex *if_nameindex(void)
{
    monocs_netif l[MONOCS_NETIF_MAX];
    int n = net_netif_list(l, MONOCS_NETIF_MAX);
    struct if_nameindex *r = calloc((size_t)n + 1, sizeof *r);
    if (!r)
        return nullptr;
    for (int i = 0; i < n; i++) {
        r[i].if_index = (unsigned)i + 1;
        size_t k = strlen(l[i].name) + 1;
        r[i].if_name = malloc(k);
        if (r[i].if_name)
            memcpy(r[i].if_name, l[i].name, k);
    }
    return r;
}

void if_freenameindex(struct if_nameindex *ptr)
{
    if (!ptr)
        return;
    for (struct if_nameindex *p = ptr; p->if_name; p++)
        free(p->if_name);
    free(ptr);
}

// ---- syslog: カーネルの記録（dmesg）に「名前[番号]: 文」で ----

static char log_ident[64];
static int log_option, log_mask = 0xff;

void openlog(const char *ident, int option, int facility)
{
    (void)facility;
    snprintf(log_ident, sizeof log_ident, "%s", ident ? ident : "");
    log_option = option;
}

void closelog(void)
{
    log_ident[0] = '\0';
    log_option = 0;
}

int setlogmask(int mask)
{
    int old = log_mask;
    if (mask)
        log_mask = mask;
    return old;
}

void vsyslog(int priority, const char *format, va_list ap)
{
    if (!(log_mask & LOG_MASK(LOG_PRI(priority))))
        return;
    char msg[512];
    vsnprintf(msg, sizeof msg, format, ap);
    size_t n = strlen(msg);
    while (n && msg[n - 1] == '\n')
        msg[--n] = '\0';
    const char *who = log_ident[0] ? log_ident : "app";
    if (log_option & LOG_PID)
        klog_printf("%s[%d]: %s", who, (int)getpid(), msg);
    else
        klog_printf("%s: %s", who, msg);
    if (log_option & LOG_PERROR)
        fprintf(stderr, "%s: %s\n", who, msg);
}

void syslog(int priority, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    vsyslog(priority, format, ap);
    va_end(ap);
}

// ---- glibc の小さな関数（2026-12-04。nano・gnulib）----

// *at: dirfd の値（os/libc/dirent.c）か AT_FDCWD から
const char *posix_at_path(int dfd, const char *path, char *out, size_t size);

int openat(int dfd, const char *path, int flags, ...)
{
    char buf[1024];
    const char *p = posix_at_path(dfd, path, buf, sizeof buf);
    if (!p)
        return -1;
    va_list ap;
    va_start(ap, flags);
    int mode = (flags & O_CREAT) ? va_arg(ap, int) : 0;
    va_end(ap);
    return open(p, flags, mode);
}

int faccessat(int dfd, const char *path, int mode, int flags)
{
    (void)flags;        // AT_EACCESS・AT_SYMLINK_NOFOLLOW: 持ち主もリンクもないので同じ
    char buf[1024];
    const char *p = posix_at_path(dfd, path, buf, sizeof buf);
    return p ? access(p, mode) : -1;
}

int mkdirat(int dfd, const char *path, mode_t mode)
{
    char buf[1024];
    const char *p = posix_at_path(dfd, path, buf, sizeof buf);
    return p ? mkdir(p, mode) : -1;
}

// unlinkat（2026-12-18。zstd が元のファイルを消すとき）: AT_REMOVEDIR ならフォルダを消す
int unlinkat(int dfd, const char *path, int flags)
{
    char buf[1024];
    const char *p = posix_at_path(dfd, path, buf, sizeof buf);
    if (!p)
        return -1;
    if (flags & ~AT_REMOVEDIR) {
        errno = EINVAL;
        return -1;
    }
    // Monocs の unlink・rmdir はファイルとフォルダのどちらも消すので、Linux と同じ誤りをここで返す
    struct stat st;
    if (stat(p, &st) != 0)
        return -1;
    if (!(flags & AT_REMOVEDIR) && S_ISDIR(st.st_mode)) {
        errno = EISDIR;
        return -1;
    }
    if ((flags & AT_REMOVEDIR) && !S_ISDIR(st.st_mode)) {
        errno = ENOTDIR;
        return -1;
    }
    return flags & AT_REMOVEDIR ? rmdir(p) : unlink(p);
}

char *canonicalize_file_name(const char *path)
{
    return realpath(path, nullptr);
}

int getdtablesize(void)
{
    return VFS_MAX_FILES;
}

int getlogin_r(char *buf, size_t size)
{
    if (size < 5)
        return ERANGE;
    memcpy(buf, "root", 5);
    return 0;
}

// error・error_at_line（glibc の <error.h>）: 標準出力を書き出し、「プログラム: 文: strerror」を標準エラーへ。
// status が 0 でなければ exit
unsigned int error_message_count;
int error_one_per_line;
void (*error_print_progname)(void);

static void error_tail(int status, int errnum, const char *format, va_list ap)
{
    vfprintf(stderr, format, ap);
    if (errnum)
        fprintf(stderr, ": %s", strerror(errnum));
    fputc('\n', stderr);
    fflush(stderr);
    error_message_count++;
    if (status)
        exit(status);
}

static void error_head(void)
{
    fflush(stdout);
    if (error_print_progname)
        error_print_progname();
    else
        fprintf(stderr, "%s: ", app_argv0());
}

// カーネルの中のコンパイラ（slimcc）にも error があるので、カーネルでは app_error。アプリには error の名前で渡す（api.def）
void app_error(int status, int errnum, const char *format, ...)
{
    error_head();
    va_list ap;
    va_start(ap, format);
    error_tail(status, errnum, format, ap);
    va_end(ap);
}

void app_error_at_line(int status, int errnum, const char *file, unsigned int line, const char *format, ...)
{
    static const char *last_file;
    static unsigned int last_line;
    if (error_one_per_line && last_file && file && last_line == line && !strcmp(last_file, file))
        return;
    last_file = file;
    last_line = line;
    error_head();
    if (file)
        fprintf(stderr, "%s:%u: ", file, line);
    va_list ap;
    va_start(ap, format);
    error_tail(status, errnum, format, ap);
    va_end(ap);
}

// <err.h>（BSD と glibc の err・errx・warn・warnx とその v 版。2026-12-13。Telescope など）: 「プログラムの名前: 文」に、
// err・warn は「: strerror(errno)」を足して標準エラーへ。err・errx はその後 exit(eval)。glibc と同じ形。
// カーネルの名前とぶつからないよう app_ を付け、アプリには err などの名前で渡す（api.def）。名前は glibc の __progname
// と同じく、argv[0] の最後の部分（error は argv[0] のまま。glibc と同じ）
static const char *short_name(void)
{
    const char *n = app_argv0(), *slash = strrchr(n, '/');
    return slash ? slash + 1 : n;
}

void app_vwarn(const char *fmt, va_list ap)
{
    int e = errno;
    fflush(stdout);
    fprintf(stderr, "%s: ", short_name());
    if (fmt) {
        vfprintf(stderr, fmt, ap);
        fputs(": ", stderr);
    }
    fprintf(stderr, "%s\n", strerror(e));
    fflush(stderr);
}

void app_vwarnx(const char *fmt, va_list ap)
{
    fflush(stdout);
    fprintf(stderr, "%s: ", short_name());
    if (fmt)
        vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    fflush(stderr);
}

void app_warn(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    app_vwarn(fmt, ap);
    va_end(ap);
}

void app_warnx(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    app_vwarnx(fmt, ap);
    va_end(ap);
}

[[noreturn]] void app_verr(int eval, const char *fmt, va_list ap)
{
    app_vwarn(fmt, ap);
    exit(eval);
}

[[noreturn]] void app_verrx(int eval, const char *fmt, va_list ap)
{
    app_vwarnx(fmt, ap);
    exit(eval);
}

[[noreturn]] void app_err(int eval, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    app_verr(eval, fmt, ap);
}

[[noreturn]] void app_errx(int eval, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    app_verrx(eval, fmt, ap);
}

// ---- strsep ----（2026-12-22、FreeBSD の grep）
// picolibc のものは、空の文字列・終わりの空の項目（「a,」の 2 つ目）で NULL を返す。BSD・glibc は "" を返す

char *strsep(char **restrict sp, const char *restrict delim)
{
    char *s = *sp;
    if (!s)
        return nullptr;
    char *end = s + strcspn(s, delim);
    *sp = *end ? end + 1 : nullptr;
    *end = '\0';
    return s;
}
