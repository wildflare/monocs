// コンソール（stdin・stdout・stderr）と、その向け先（リダイレクト・ssh の exec・アプリの dup2）
// stdout・stdin はシェルのリダイレクト・パイプ（>、>>、<、|。bin/sh/sh.c）の間、ファイルに向けられる
// （console_redirect_*）。stderr の向け先（2> など）は、シェルが番号 2 を付け替える（os/fs/vfs.c の monocs_fd_put）。
// サービス（コア 3。svc_owner が 0 でない）の出力は向けない。ファイルへはまとめて書く（out_buf）

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "console.h"
#include "termios_os.h"
#include "timer.h"
#include "uart.h"
#include "cpu.h"
#include "../fs/vfs.h"
#include "../kernel/lock.h"
#include "../kernel/rexec.h"
#include "../kernel/svc.h"
#include "../kernel/ttydev.h"

#define REDIR_BUF   4096

static int out_fd = -1, in_fd = -1;
static bool out_null, in_null;                          // /dev/null（捨てる・すぐ終わり）
static bool out_rexec, in_rexec, err_rexec;             // ssh の exec の輪（os/kernel/rexec.c。行の土台だけが立てる）
static char out_buf[REDIR_BUF];
static int out_len;
static int out_buf_fd = -1;     // out_buf の中身を書く先（out_fd か、dup2(fd, 1) の fd）
static char in_buf[REDIR_BUF];
static int in_len, in_pos;
static int in_buf_fd = -1;     // in_buf の中身を読んだ先（dup2(fd, 0) の枠。違う枠を読むときは捨てる）
// アプリは複数のコアから printf することがある。カーネルのロック（持っている間は Ctrl-C・timeout で止めるのを後回しに
// する。os/kernel/lock.c）にする（2026-11-19。前はただのフラグで、ssh の exec の出力の輪がいっぱいで待つ間に
// timeout・Ctrl-C でアプリが止められると、持ったまま残り、シェルが次の出力で止まった）
static struct klock out_lock = KLOCK_INIT;
#define OUT_LOCK()   klock_acquire(&out_lock)
#define OUT_UNLOCK() klock_release(&out_lock)

static int out_errno;           // 最後に書けなかった理由（stdout の __SERR と組。console_error_*）

// 書けなければ false（SD カードがいっぱいなど。errno と out_errno に理由。残りは捨てる: Linux の stdio と同じ）
static bool out_flush_locked(void)
{
    int fd = out_buf_fd;
    int n = out_len;
    out_len = 0;
    if (fd < 0)
        return true;
    for (int done = 0; done < n;) {
        ssize_t w = write(fd, out_buf + done, (size_t)(n - done));
        if (w > 0) {
            done += (int)w;
        } else if (w == 0 || errno != EINTR) {
            if (w == 0)
                errno = EIO;
            out_errno = errno;
            stdout->flags |= __SERR;
            return false;
        }
    }
    return true;
}

// out_buf にまとめて fd へ書く。書き出しに失敗したら false
static bool out_buffer(int fd, const char *p, size_t n)
{
    OUT_LOCK();
    bool ok = out_len == 0 || out_buf_fd == fd || out_flush_locked();
    out_buf_fd = fd;
    if (n == 1 && out_len < REDIR_BUF - 1) {    // printf など（1 文字ずつ来る）の近道
        out_buf[out_len++] = *p;
        n = 0;
    }
    while (n > 0) {
        size_t k = (size_t)(REDIR_BUF - out_len);
        if (k > n)
            k = n;
        memcpy(out_buf + out_len, p, k);
        out_len += (int)k;
        p += k;
        n -= k;
        if (out_len == REDIR_BUF)
            ok = out_flush_locked() && ok;
    }
    OUT_UNLOCK();
    return ok;
}

// fflush(stdout): ファイルに向いていれば、まとめていた分を書き出す
static int stdout_flush(FILE *file)
{
    (void)file;
    if (out_len == 0 || svc_owner() > 0)
        return 0;
    OUT_LOCK();
    bool ok = out_flush_locked();
    OUT_UNLOCK();
    return ok ? 0 : EOF;
}

// アプリの始めと終わり（os/kernel/app.c）: stdout の書けなかった印はアプリごと。stdout の FILE は 1 つなので、
// 始めに控えて消し、終わりに外側のものに戻す
struct console_error console_error_begin(void)
{
    struct console_error e = {(stdout->flags & __SERR) != 0, out_errno};
    stdout->flags &= (uint8_t)~__SERR;
    return e;
}

int console_error(void)
{
    return stdout->flags & __SERR ? out_errno ? out_errno : EIO : 0;
}

void console_error_end(struct console_error outer)
{
    fflush(stdout);
    stdout->flags = (uint8_t)((stdout->flags & ~__SERR) | (outer.failed ? __SERR : 0));
    out_errno = outer.err;
}

void console_flush_for(int fd)
{
    if (out_len == 0 || out_buf_fd != fd)
        return;
    OUT_LOCK();
    if (out_buf_fd == fd)
        out_flush_locked();
    OUT_UNLOCK();
}

void console_fd_changing(int fd)
{
    if (fd == 0) {
        // 0 の向け先が変わる: 前の向け先から先読みした残りは捨てる（同じ番号の枠が別のファイルに使い回されても
        // 読まないように。Linux でも、プログラムの stdio の読み残しはそのプログラムのもの）
        in_len = in_pos = 0;
        in_buf_fd = -1;
    }
    fflush(stdout);
    fflush(stderr);
    OUT_LOCK();
    out_flush_locked();
    OUT_UNLOCK();
}

static bool redirected_here(int fd)
{
    return fd >= 0 && svc_owner() <= 0;
}

static void screen_write1(const char *p, size_t n)
{
    // Ctrl-S で止められていれば、Ctrl-Q（か Ctrl-C）まで待つ（os/board/rpi3/uart.c）。割り込みを止めている所・
    // サービス（コア 3）では待たない（固まるため）。コア 0 は眠って待つので、Ctrl-C で止められる
    if (uart_output_paused() && svc_owner() <= 0 && !cpu_irqs_off()) {
        while (uart_output_paused())
            cpu_idle();
    }
    if ((n == 1 && *p != '\n') || !term_onlcr()) {      // 1 文字（printf）は近道
        ttydev_write(p, n);
        return;
    }
    while (n > 0) {                     // termios の OPOST・ONLCR（既定はあり。os/libc/termios.c）
        const char *nl = memchr(p, '\n', n);
        size_t k = nl ? (size_t)(nl - p) : n;
        if (k > 0)
            ttydev_write(p, k);
        if (!nl)
            return;
        ttydev_write("\r\n", 2);
        p += k + 1;
        n -= k + 1;
    }
}

static void screen_write(const char *p, size_t n)
{
    if (n == 1) {
        screen_write1(p, 1);
        return;
    }
    for (size_t k; n > 0; p += k, n -= k) {
        k = n < 4096 ? n : 4096;        // Ctrl-S がすぐ効くように、少しずつ
        screen_write1(p, k);
    }
}

int tty_write(const void *buf, size_t count)
{
    fflush(stdout);     // 画面へまとめていた分を先に（順が入れ替わらないように）
    screen_write(buf, count);
    return (int)count;
}

// 画面か、ssh の exec の輪へ
static void default_write(bool rexec, const char *p, size_t n)
{
    if (rexec && svc_owner() <= 0)
        rexec_write_locked(p, n, &out_lock);
    else
        screen_write(p, n);
}

// stdout の既定の向け先（シェルのリダイレクト・ssh の exec・画面）。書けなければ false
static bool out_default_write(const char *p, size_t n)
{
    if (out_null && svc_owner() <= 0)
        return true;
    if (redirected_here(out_fd))
        return out_buffer(out_fd, p, n);
    default_write(out_rexec, p, n);
    return true;
}

// dup2 で 0〜2 を向けたとき（os/fs/vfs.c の vfs_fd_map）: 中身 t（0〜2 は既定の向け先、3〜 は枠）へ。
// buffered なら out_buf にまとめる（stdout）
static bool route_write(int t, const char *p, size_t n, bool buffered)
{
    if (t == 1)
        return out_default_write(p, n);
    if (t == 2) {
        default_write(err_rexec, p, n);
    } else if (t == 0) {
        if (!console_in_is_file())  // 端末の stdin は書ける（Linux の端末も O_RDWR）
            screen_write(p, n);
    } else if (t > 0) {             // t < 0 は閉じた（Linux なら EBADF。捨てる）
        if (buffered)
            return out_buffer(t, p, n);
        console_flush_for(t);
        return write(t, p, n) == (ssize_t)n;
    }
    return true;
}

static int stdout_putc(char c, FILE *file)
{
    (void)file;
    bool ok = !vfs_fd_map[1] || svc_owner() > 0 ? out_default_write(&c, 1) : route_write(vfs_fd_slot(1), &c, 1, true);
    return ok ? (unsigned char)c : _FDEV_ERR;
}

static int stderr_putc(char c, FILE *file)
{
    (void)file;
    int t = vfs_fd_map[2] && svc_owner() <= 0 ? vfs_fd_slot(2) : 2;
    return route_write(t, &c, 1, false) ? (unsigned char)c : _FDEV_ERR;
}

// in_buf を fd から満たして 1 文字。
// 終わりは _FDEV_EOF（picolibc の stdio。EOF（-1）は _FDEV_ERR と同じ値で、読み出しの誤りになる: feof が偽で
// ferror が真になり、Lua の「lua - < FILE」が「cannot read stdin」で止まった。2026-11-20）
static int buffered_getc(int fd)
{
    if (in_buf_fd != fd)
        in_len = in_pos = 0;    // ほかのファイルの読み残し（2026-12-17。/usr/bin/sh の dup2 で、前の段の残りを読んだ）
    in_buf_fd = fd;
    if (in_pos == in_len) {
        ssize_t n = read(fd, in_buf, sizeof(in_buf));
        if (n < 0)
            return _FDEV_ERR;
        if (n == 0)
            return _FDEV_EOF;
        in_len = (int)n;
        in_pos = 0;
    }
    return (unsigned char)in_buf[in_pos++];
}

static int in_default_getc(void);

// 端末から（termios の行の扱い。既定は 1 行ずつ、エコーあり。os/libc/termios.c）。シグナルで戻ったら、Linux と同じく
// 読み出しの誤り（ferror、errno は EINTR）
static int tty_getc(void)
{
    int c = term_getc();
    return c == TERM_INTR ? _FDEV_ERR : c == TERM_EOF ? _FDEV_EOF : c;
}

static int stdin_getc(FILE *file)
{
    (void)file;
    if (vfs_fd_map[0] && svc_owner() <= 0) {
        // dup2 で 0 を向けた（os/fs/vfs.c の vfs_fd_map）
        int t = vfs_fd_slot(0);
        if (t == 0)
            return in_default_getc();
        if (t == 1 || t == 2) {
            // stdout・stderr の既定の向け先が端末なら、端末から読む（vim の「close(0); dup(2)」）
            if (t == 1 ? console_out_is_file() : console_err_is_file())
                return _FDEV_ERR;
            return tty_getc();
        }
        return t < 0 ? _FDEV_ERR : buffered_getc(t);
    }
    return in_default_getc();
}

// stdin の既定の向け先
static int in_default_getc(void)
{
    if (in_null && svc_owner() <= 0)
        return _FDEV_EOF;
    if (!redirected_here(in_fd)) {
        if (in_rexec && svc_owner() <= 0) {
            int c = rexec_getc();
            return c < 0 ? _FDEV_EOF : c;
        }
        return tty_getc();
    }
    return buffered_getc(in_fd);
}

// fd は 0〜2 の既定の向け先（os/fs/vfs.c が dup2 の向け先を引いた後。dup2 で向けた枠には来ない）
int console_write(int fd, const void *buf, size_t count)
{
    return route_write(fd, buf, count, true) ? (int)count : -1;
}

int console_read(int fd, void *buf, size_t count)
{
    if (count == 0)
        return 0;
    if (fd == 1 || fd == 2) {
        // stdout・stderr の番号から読む（dup(2) など）: 既定の向け先が端末なら端末から
        if (fd == 1 ? console_out_is_file() : console_err_is_file()) {
            errno = EBADF;
            return -1;
        }
        return term_read(buf, (int)(count < 65536 ? count : 65536));
    }
    if (!(in_null && svc_owner() <= 0) && !redirected_here(in_fd) && in_rexec && svc_owner() <= 0) {
        int c = rexec_getc();       // 届くまで待ち、届いている分をまとめて
        if (c < 0)
            return 0;
        char *p = buf;
        p[0] = (char)c;
        return 1 + rexec_read_in(p + 1, (int)(count - 1 < 65535 ? count - 1 : 65535));
    }
    if (!(in_null && svc_owner() <= 0) && !redirected_here(in_fd))
        return term_read(buf, (int)(count < 65536 ? count : 65536));   // 端末: 1 行（ICANON）まとめて
    int c = in_default_getc();
    if (c == _FDEV_ERR)
        return -1;
    if (c < 0)
        return 0;
    *(char *)buf = (char)c;
    return 1;
}

bool console_redirect_out(const char *path, bool append)
{
    // 今の向け先にまとめていた分を先に書き出す（2026-11-27。前は捨てていて、{ echo a; echo b | cat; } > f の
    // a が、パイプの最初の段が向け先を変えたときに消えた）
    fflush(stdout);
    OUT_LOCK();
    out_flush_locked();
    OUT_UNLOCK();
    vfs_fd_console_clear(1);    // シェルのリダイレクトは、外のアプリの dup2(f, 1) より勝つ（redirect_end で戻る）
    if (vfs_is_dev_null(path)) {
        out_null = true;
        return true;
    }
    int fd = open(path, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC), 0644);
    if (fd < 0)
        return false;
    vfs_keep_open(fd);  // 動かしたアプリの終わりに閉じない（まとめて書いた分を最後に書き出す）
    out_len = 0;
    out_fd = fd;
    out_null = false;   // 外側（土台）の > /dev/null より、このリダイレクトが勝つ
    return true;
}

bool console_redirect_in(const char *path)
{
    vfs_fd_console_clear(0);
    if (vfs_is_dev_null(path)) {
        in_null = true;
        return true;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    vfs_keep_open(fd);
    clearerr(stdin);    // 前のプログラムが stdin を終わりまで読んだ印を消す
    in_len = in_pos = 0;
    in_fd = fd;
    in_null = false;
    return true;
}

// 入れ子（アプリの中の system()）: 外側のリダイレクトを「土台」として覚える。子のコマンドはそれを引き継ぎ
// （Linux で、子のプロセスが親のファイルを引き継ぐのと同じ）、redirect_end は土台に戻す
// （土台のファイルは閉じない）。console_redirect_pop で外側に戻る
typedef struct {
    int out_fd, in_fd;
    bool out_null, in_null;
    bool out_rexec, in_rexec, err_rexec;
    char in_buf[REDIR_BUF];     // 外側が読み込んで、まだ渡していない分
    int in_len, in_pos;
    int16_t fdmap[3];           // アプリの dup2 で向けた 0〜2（os/fs/vfs.c の vfs_fd_map）
} Redirect;

#define REDIR_NEST_MAX 8
static Redirect bases[REDIR_NEST_MAX];
static int nbases;

static const Redirect *base(void)
{
    static const Redirect none = {.out_fd = -1, .in_fd = -1};
    return nbases ? &bases[nbases - 1] : &none;
}

bool console_redirect_push(void)
{
    if (nbases == REDIR_NEST_MAX)
        return false;
    fflush(stdout);
    OUT_LOCK();
    out_flush_locked();     // 外側がまとめていた出力を先に書く（子の出力と順が入れ替わらないように）
    OUT_UNLOCK();
    Redirect *b = &bases[nbases++];
    *b = (Redirect){.out_fd = out_fd, .in_fd = in_fd, .out_null = out_null, .in_null = in_null,
                    .out_rexec = out_rexec, .in_rexec = in_rexec, .err_rexec = err_rexec,
                    .in_len = in_len, .in_pos = in_pos};
    memcpy(b->in_buf, in_buf, (size_t)in_len);
    vfs_fd_console_save(b->fdmap);
    return true;
}

// 向け先を、いちばん近い土台に戻す（まとめて書いていた分を書き出して閉じる）
static void redirect_end(void)
{
    fflush(stdout);
    const Redirect *b = base();
    out_null = b->out_null;
    in_null = b->in_null;
    out_rexec = b->out_rexec;
    in_rexec = b->in_rexec;
    err_rexec = b->err_rexec;
    if (out_fd != b->out_fd) {
        out_flush_locked();
        close(out_fd);
        out_fd = b->out_fd;
    }
    if (in_fd != b->in_fd) {
        close(in_fd);
        in_fd = b->in_fd;
        in_len = b->in_len;
        in_pos = b->in_pos;
        memcpy(in_buf, b->in_buf, (size_t)in_len);
    }
    clearerr(stdin);
    vfs_fd_console_restore(b->fdmap);   // リダイレクトで外した外のアプリの dup2 に戻す
}

void console_redirect_pop(void)
{
    redirect_end();
    if (nbases > 0)
        nbases--;
}

bool console_out_is_file(void)
{
    return out_fd >= 0 || out_null || out_rexec;
}

bool console_in_is_file(void)
{
    return in_fd >= 0 || in_null || in_rexec;
}

// select・poll の fd 0。ssh の exec の入力の輪は、届いているか終わりのときだけ読める
// （前はいつも読めると答え、ncurses の待たない読み込み（Telescope など）が読み込みで止まった）
int console_in_ready(void)
{
    if (in_null && svc_owner() <= 0)
        return 1;
    if (redirected_here(in_fd))
        return 1;
    if (in_rexec && svc_owner() <= 0)
        return rexec_input_ready() ? 1 : 0;
    return console_in_is_file() ? 1 : -1;
}

bool console_err_is_file(void)
{
    return err_rexec;
}

// ssh の exec の行: 標準出力・標準エラーを出力の輪に、標準入力を入力の輪に向ける（os/kernel/rexec.c）。
// 行の土台にする（この後で console_redirect_push）。行の中のリダイレクトのほうが勝つ
void console_redirect_rexec(void)
{
    fflush(stdout);
    if (!rexec_on_tty())        // ssh -t の行は端末のまま（相手を替えるのは os/kernel/ttydev.c）
        out_rexec = in_rexec = err_rexec = true;
    clearerr(stdin);
}

// コンソールにはロックを付けない（getchar がキー入力を待つ間、ロックを持ち続けないように。
// コアどうしの出力は文字の単位で混ざりうる）。1 は picolibc の __LOCK_NONE（libc/stdio/local-stdio.h）
#ifdef __STDIO_LOCKING
#define CONSOLE_LOCK .lock = (_LOCK_RECURSIVE_T)(uintptr_t)1,
#else
#define CONSOLE_LOCK
#endif
static FILE console_in = {.flags = __SRD, .get = stdin_getc, CONSOLE_LOCK};
static FILE console_out = {.flags = __SWR, .put = stdout_putc, .flush = stdout_flush, CONSOLE_LOCK};
static FILE console_err = {.flags = __SWR, .put = stderr_putc, CONSOLE_LOCK};

FILE *const stdin = &console_in;
FILE *const stdout = &console_out;
FILE *const stderr = &console_err;
