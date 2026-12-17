// pipe・pipe2（2026-11-20。QuickJS が poll で待つ間に自分を起こすのに使う self-pipe など、同じプログラムの中の
// pipe）。Monocs にはプロセスがないので、ほかのプログラムへの pipe ではない（シェルの | は一時ファイル）。
// 同じアプリのスレッド（pthread）の間・自分自身で使う。
//   - 輪のバッファ（PIPE_SIZE）に、読む口と書く口の 2 つの fd（ファイル・ソケットと同じ番号の並び。
//     vfs_fd_take_socket で取る）
//   - 待つ（既定）・待たない（O_NONBLOCK: EAGAIN）。書く口がすべて閉じたら読む側は 0（終わり）、読む口がすべて
//     閉じたら書く側は EPIPE と SIGPIPE（Linux と同じ）。PIPE_BUF（4096）以下の書き込みは分かれない
//   - poll・select（os/libc/select.c）、fstat（S_IFIFO）、fcntl（O_NONBLOCK）、ioctl（FIONREAD）
//   - アプリ・サービスが終わったら、その持ち主のものを閉じる（pipe_close_owner）
//   - socketpair(AF_UNIX, SOCK_STREAM)（2026-12-13）: 向きごとに 1 つの pipe を持つ 2 つの口（どちらも読み書き）。
//     sendmsg の SCM_RIGHTS で渡す fd は、送る側で dup して pipe に覚え、そのバイトを読んだ recvmsg が受け取る
//     （プロセスが 1 つなので、渡すのは同じ fd の表の中の番号。読み終わる前に閉じたら、覚えた fd も閉じる）
//   - 名前を付ける AF_UNIX の SOCK_STREAM（2026-12-18）: socket・bind・listen・accept・connect。つながった口は
//     socketpair と同じ 2 つの pipe。同じプログラムのスレッドの間でも、アプリとサービス（コア 3）の間でも使える。
//     パスの名前は bind で空のファイルを作る（Linux と同じく、あれば EADDRINUSE。閉じても消えないので、使う前に
//     unlink する。/tmp は起動のたびに空になる）。connect はファイルがなければ ENOENT、待ち受けがなければ
//     ECONNREFUSED。頭が \0 の名前（抽象の名前）はメモリの中だけ。名前は realpath で比べる
// POSIX の宣言（realpath・strnlen・PATH_MAX）も見えるようにする（カーネルは -std=c23。2026-12-18）
#define _DEFAULT_SOURCE 1
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "pipe_os.h"
#include "epoll_os.h"
#include "../fs/vfs.h"
#include "signal_os.h"
#include "timer.h"
#include "../kernel/svc.h"
#include "../kernel/lock.h"
#include "heap.h"
#include "../api/include/sys/socket.h"
#include "cpu.h"
#include <unistd.h>

#ifndef PIPE_BUF
#define PIPE_BUF    4096        // Linux と同じ
#endif
#define PIPE_SIZE   65536       // Linux の既定と同じ
#define PIPE_MAX    128         // 同時に開ける pipe（QuickJS の test_rw_handler は 100 個）

#define FDPASS_MAX    16          // 1 つの向きで渡している途中の fd（SCM_RIGHTS）
// sockaddr_un（os/api/include/sys/un.h と同じ形。カーネルは <sys/socket.h> を読まない）
struct sockaddr_un {
    sa_family_t sun_family;
    char sun_path[108];
};

#define BACKLOG_MAX 128         // 名前を付けた AF_UNIX の待ち受けにたまる接続

typedef struct {
    bool used;
    int owner;
    unsigned char *buf;         // PIPE_SIZE（カーネル用のヒープ）
    size_t head, len;           // 読む位置、たまっている量
    int readers, writers;       // 開いている口の数
    uint32_t events;            // 書いた・閉じた回数（epoll の EPOLLET）
    uint64_t wtotal, rtotal;    // 書いた・読んだバイトの通し番号（SCM_RIGHTS の位置）
    struct { uint64_t pos, end; int fd; } pass[FDPASS_MAX];   // pos〜end のバイトと一緒に届く fd（送る側で dup したもの）
    int npass;
} Pipe;

// fd 1 つ: pipe の読む口（rp）か書く口（wp）、socketpair の口は両方（rp で読み、相手の rp を wp で書く）
typedef struct {
    bool used;
    int owner;                  // svc_owner（pipe_close_owner）
    int rp, wp;                 // pipes の番号 + 1（0 = なし。socketpair の口は shutdown で 0 になる）
    bool nonblock;
    bool sock;                  // AF_UNIX の SOCK_STREAM（socketpair・socket）の口
    uint8_t ustate;             // U_PAIR（つながっている）・U_NEW（socket の後）・U_LISTEN（sock のとき）
    struct Listener *ls;        // U_LISTEN の待ち受け
    char *lname, *pname;        // 自分・相手の名前（sun_path の中身。カーネル用のヒープ。なければ NULL）
    uint8_t llen, plen;
    char *key;                  // bind した名前の比べる形（パスなら realpath、抽象の名前はそのまま）
    uint8_t klen;
} PipeFd;

enum { U_PAIR, U_NEW, U_LISTEN };

// つながって accept を待つ接続: サーバーの口は p[1] を読み p[0] に書く
typedef struct {
    int p[2];
    char *name;                 // つないだ側の名前（bind していれば）
    uint8_t len;
} Pending;

typedef struct Listener {
    int limit, n;               // たまってよい数（backlog + 1。Linux と同じ）・たまっている数
    uint32_t events;            // 接続が来た回数（epoll の EPOLLET）
    Pending q[BACKLOG_MAX];
} Listener;

static Pipe pipes[PIPE_MAX];

// 待っているほかのコア（cpu_wait の wfe）を起こす（2026-12-04）
static void wake(void)
{
    cpu_wake_others();
}
static PipeFd fds[VFS_MAX_FILES];
static struct klock lock = KLOCK_INIT;

static PipeFd *get(int fd)
{
    fd = vfs_fd_slot(fd);   // dup した番号（os/fs/vfs.h）
    if (fd < 0 || fd >= VFS_MAX_FILES || !fds[fd].used)
        return nullptr;
    return &fds[fd];
}

bool pipe_is_fd(int fd)
{
    return get(fd) != nullptr;
}

bool pipe_is_sock(int fd)
{
    PipeFd *f = get(fd);
    return f && f->sock;
}

// lock の中で: 空いている pipe を 1 つ取る（buf はカーネル用のヒープ）。なければ -1
static int alloc_locked(unsigned char *buf)
{
    for (int i = 0; i < PIPE_MAX; i++)
        if (!pipes[i].used) {
            pipes[i] = (Pipe){.used = true, .owner = svc_owner(), .buf = buf, .readers = 1, .writers = 1};
            return i;
        }
    return -1;
}

// n 個の pipe と、2 つの fd を作る（pipe2・socketpair）。fds の中身は呼ぶ側が決める（mk）
static int make_pair(int n, int out[2], void (*mk)(int p[2], int fd[2], bool nb), bool nb)
{
    unsigned char *buf[2] = {nullptr, nullptr};
    malloc_kernel_begin();      // アプリの終わりまで持つ（pipe_close_owner が解放する）
    for (int i = 0; i < n; i++)
        buf[i] = malloc(PIPE_SIZE);
    malloc_kernel_end();
    if (!buf[0] || (n == 2 && !buf[1])) {
        free(buf[0]);
        free(buf[1]);
        errno = ENFILE;
        return -1;
    }
    int fd[2];
    fd[0] = vfs_fd_take_socket();
    fd[1] = fd[0] >= 0 ? vfs_fd_take_socket() : -1;
    if (fd[0] < 0 || fd[1] < 0) {
        if (fd[0] >= 0)
            vfs_fd_put_socket(fd[0]);
        free(buf[0]);
        free(buf[1]);
        errno = EMFILE;
        return -1;
    }
    klock_acquire(&lock);
    int p[2] = {-1, -1};
    for (int i = 0; i < n; i++)
        p[i] = alloc_locked(buf[i]);
    if (p[0] < 0 || (n == 2 && p[1] < 0)) {
        for (int i = 0; i < n; i++)
            if (p[i] >= 0)
                pipes[p[i]] = (Pipe){0};
        klock_release(&lock);
        vfs_fd_put_socket(fd[0]);
        vfs_fd_put_socket(fd[1]);
        free(buf[0]);
        free(buf[1]);
        errno = ENFILE;
        return -1;
    }
    mk(p, fd, nb);
    klock_release(&lock);
    out[0] = fd[0];
    out[1] = fd[1];
    return 0;
}

static void mk_pipe(int p[2], int fd[2], bool nb)
{
    fds[fd[0]] = (PipeFd){.used = true, .owner = svc_owner(), .rp = p[0] + 1, .nonblock = nb};
    fds[fd[1]] = (PipeFd){.used = true, .owner = svc_owner(), .wp = p[0] + 1, .nonblock = nb};
}

int pipe2(int out[2], int flags)
{
    // O_CLOEXEC などは受け付けるだけ（exec がない）。使うのは O_NONBLOCK だけ
    return make_pair(1, out, mk_pipe, (flags & O_NONBLOCK) != 0);
}

int pipe(int out[2])
{
    return pipe2(out, 0);
}

// socketpair(AF_UNIX, SOCK_STREAM)（2026-12-13。Telescope の UI とネットワークの係が imsg でやりとりする）:
// 向きごとに 1 つの pipe。口 0 は p[0] を読み p[1] に書き、口 1 はその逆。同じプログラムの中だけ
static void mk_sock(int p[2], int fd[2], bool nb)
{
    fds[fd[0]] = (PipeFd){.used = true, .owner = svc_owner(), .rp = p[0] + 1, .wp = p[1] + 1, .nonblock = nb, .sock = true};
    fds[fd[1]] = (PipeFd){.used = true, .owner = svc_owner(), .rp = p[1] + 1, .wp = p[0] + 1, .nonblock = nb, .sock = true};
}

int pipe_socketpair(int out[2], bool nonblock)
{
    return make_pair(2, out, mk_sock, nonblock);
}

// lock の中で: 片側の口を閉じる。両方とも閉じたら pipe を捨てる（解放するバッファと、届かなかった fd を返す）
static void drop_locked(int pi, bool write_end, unsigned char **buf, int *lost, int *nlost)
{
    Pipe *p = &pipes[pi];
    if (write_end)
        p->writers--;
    else
        p->readers--;
    p->events++;
    if (p->readers == 0 && p->writers == 0) {
        *buf = p->buf;
        for (int i = 0; i < p->npass; i++)
            lost[(*nlost)++] = p->pass[i].fd;
        *p = (Pipe){0};
    }
}

int pipe_close(int fd)
{
    klock_acquire(&lock);
    PipeFd *f = get(fd);
    if (!f) {
        klock_release(&lock);
        errno = EBADF;
        return -1;
    }
    unsigned char *buf[2] = {nullptr, nullptr};
    int lost[2 * FDPASS_MAX], nlost = 0;
    if (f->rp)
        drop_locked(f->rp - 1, false, &buf[0], lost, &nlost);
    if (f->wp)
        drop_locked(f->wp - 1, true, &buf[1], lost, &nlost);
    // 名前と、accept されなかった接続（つないだ側は終わり・EPIPE を見る）
    char *names[3] = {f->lname, f->pname, f->key};
    Listener *ls = f->ls;
    unsigned char *qbuf[2 * BACKLOG_MAX];
    char *qname[BACKLOG_MAX];
    int nq = 0, nqn = 0;
    for (int i = 0; ls && i < ls->n; i++) {
        unsigned char *b0 = nullptr, *b1 = nullptr;
        drop_locked(ls->q[i].p[1], false, &b0, lost, &nlost);
        drop_locked(ls->q[i].p[0], true, &b1, lost, &nlost);
        qbuf[nq++] = b0;
        qbuf[nq++] = b1;
        qname[nqn++] = ls->q[i].name;
    }
    *f = (PipeFd){0};
    klock_release(&lock);
    wake();
    free(buf[0]);
    free(buf[1]);
    for (int i = 0; i < 3; i++)
        free(names[i]);
    for (int i = 0; i < nq; i++)
        free(qbuf[i]);
    for (int i = 0; i < nqn; i++)
        free(qname[i]);
    free(ls);
    vfs_fd_put_socket(fd);
    for (int i = 0; i < nlost; i++)     // 渡す途中で相手がいなくなった fd（送る側で dup したもの）
        close(lost[i]);
    return 0;
}

// 待つ（次の割り込みまで眠る）。SA_RESTART のないシグナルの関数が呼ばれたら EINTR
static int wait_more(uint32_t sigs)
{
    cpu_wait();
    if (signal_delivered_norestart() != sigs)
        return EINTR;
    return 0;
}

// 読む（pipe_read・recv・recvmsg）。got・ngot があれば、読んだバイトと一緒に届いた fd も受け取る
// （その fd のついたバイトの前で止め、そこから読むときは次の fd のついたバイトの前まで。Linux と同じく、
// fd のついたメッセージをまたいで読まない）。dontwait は MSG_DONTWAIT
static ssize_t read_common(int fd, void *buf, size_t len, bool dontwait, int *got, int *ngot)
{
    epoll_note_io(fd);
    uint32_t sigs = signal_delivered_norestart();
    if (ngot)
        *ngot = 0;
    for (;;) {
        klock_acquire(&lock);
        PipeFd *f = get(fd);
        if (f && f->sock && f->ustate != U_PAIR) {     // つないでいない・待ち受けの AF_UNIX のソケット（Linux と同じ）
            klock_release(&lock);
            errno = EINVAL;
            return -1;
        }
        if (!f || !f->rp) {
            bool shut = f && f->sock;   // SHUT_RD した socketpair の口: 終わり
            klock_release(&lock);
            if (shut)
                return 0;
            errno = EBADF;
            return -1;
        }
        Pipe *p = &pipes[f->rp - 1];
        if (p->len > 0 || len == 0) {
            size_t n = len < p->len ? len : p->len;
            // 渡している途中の fd: 読む範囲に fd のついたメッセージがあれば、その fd を受け取り、そのメッセージの
            // 終わりで止める（その前のデータは一緒に読む。Linux の unix_stream_read_generic と同じ）
            int take = 0;
            if (p->npass && p->pass[0].pos - p->rtotal < n) {
                while (take < p->npass && p->pass[take].pos == p->pass[0].pos)
                    take++;
                if (p->pass[0].end - p->rtotal < n)
                    n = (size_t)(p->pass[0].end - p->rtotal);
            }
            int drop[FDPASS_MAX], ndrop = 0;
            for (int i = 0; i < take; i++) {
                if (got)
                    got[(*ngot)++] = p->pass[i].fd;
                else
                    drop[ndrop++] = p->pass[i].fd;      // read で読んだ: 受け取る口がないので閉じる
            }
            if (take) {
                memmove(p->pass, p->pass + take, (size_t)(p->npass - take) * sizeof p->pass[0]);
                p->npass -= take;
            }
            for (size_t done = 0; done < n;) {
                size_t chunk = PIPE_SIZE - p->head < n - done ? PIPE_SIZE - p->head : n - done;
                memcpy((char *)buf + done, p->buf + p->head, chunk);
                p->head = (p->head + chunk) % PIPE_SIZE;
                done += chunk;
            }
            p->len -= n;
            p->rtotal += n;
            klock_release(&lock);
            wake();
            for (int i = 0; i < ndrop; i++)
                close(drop[i]);
            return (ssize_t)n;
        }
        bool eof = p->writers == 0, nb = f->nonblock || dontwait;
        klock_release(&lock);
        if (eof)
            return 0;
        if (nb) {
            errno = EAGAIN;
            return -1;
        }
        int e = wait_more(sigs);
        if (e) {
            errno = e;
            return -1;
        }
    }
}

ssize_t pipe_read(int fd, void *buf, size_t len)
{
    return read_common(fd, buf, len, false, nullptr, nullptr);
}

// 書く（pipe_write・send・sendmsg）。pass・npass は最初のバイトと一緒に渡す fd（dup したもの。渡せたら
// pipe が持つ。*passed が真になる）。nosig は MSG_NOSIGNAL
static ssize_t write_common(int fd, const void *buf, size_t len, bool dontwait, bool nosig, const int *pass,
                            int npass, bool *passed)
{
    epoll_note_io(fd);
    uint32_t sigs = signal_delivered_norestart();
    size_t done = 0;
    for (;;) {
        klock_acquire(&lock);
        PipeFd *f = get(fd);
        if (f && f->sock && f->ustate != U_PAIR) {     // つないでいない AF_UNIX のソケット（SIGPIPE なし。Linux と同じ）
            klock_release(&lock);
            errno = ENOTCONN;
            return -1;
        }
        if (!f || !f->wp) {
            bool shut = f && f->sock;   // SHUT_WR した socketpair の口: EPIPE
            klock_release(&lock);
            if (!shut) {
                errno = EBADF;
                return -1;
            }
            if (!nosig)
                raise(SIGPIPE);
            errno = EPIPE;
            return -1;
        }
        Pipe *p = &pipes[f->wp - 1];
        if (p->readers == 0) {
            klock_release(&lock);
            if (!nosig)
                raise(SIGPIPE);
            errno = EPIPE;
            return done ? (ssize_t)done : -1;
        }
        if (npass && done == 0 && p->npass + npass > FDPASS_MAX) {
            klock_release(&lock);
            errno = ETOOMANYREFS;
            return -1;
        }
        size_t room = PIPE_SIZE - p->len;
        // PIPE_BUF 以下は分けずに（入りきらなければ待つ）、それより大きいものは入る分ずつ
        size_t want = len - done;
        size_t n = want <= PIPE_BUF ? (room >= want ? want : 0) : (room < want ? room : want);
        if (n > 0) {
            if (npass && done == 0) {
                for (int i = 0; i < npass; i++) {
                    p->pass[p->npass].pos = p->wtotal;
                    p->pass[p->npass].end = p->wtotal + n;
                    p->pass[p->npass++].fd = pass[i];
                }
                *passed = true;
            }
            size_t tail = (p->head + p->len) % PIPE_SIZE;
            for (size_t k = 0; k < n;) {
                size_t chunk = PIPE_SIZE - tail < n - k ? PIPE_SIZE - tail : n - k;
                memcpy(p->buf + tail, (const char *)buf + done + k, chunk);
                tail = (tail + chunk) % PIPE_SIZE;
                k += chunk;
            }
            p->len += n;
            p->wtotal += n;
            done += n;
            p->events++;
        }
        bool nb = f->nonblock || dontwait;
        klock_release(&lock);
        if (n > 0)
            wake();
        if (done == len)
            return (ssize_t)done;
        if (nb) {
            if (done)
                return (ssize_t)done;
            errno = EAGAIN;
            return -1;
        }
        int e = wait_more(sigs);
        if (e) {
            if (done)
                return (ssize_t)done;
            errno = e;
            return -1;
        }
    }
}

ssize_t pipe_write(int fd, const void *buf, size_t len)
{
    return write_common(fd, buf, len, false, false, nullptr, 0, nullptr);
}

// ---- socketpair の口のソケットの関数（os/libc/socket.c から） ----

static size_t iov_len(const struct msghdr *m)
{
    size_t t = 0;
    for (size_t i = 0; i < m->msg_iovlen; i++)
        t += m->msg_iov[i].iov_len;
    return t;
}

ssize_t pipe_sock_send(int fd, const void *buf, size_t len, int flags)
{
    return write_common(fd, buf, len, flags & MSG_DONTWAIT, flags & MSG_NOSIGNAL, nullptr, 0, nullptr);
}

ssize_t pipe_sock_recv(int fd, void *buf, size_t len, int flags)
{
    if (flags & MSG_PEEK) {
        errno = EOPNOTSUPP;
        return -1;
    }
    return read_common(fd, buf, len, flags & MSG_DONTWAIT, nullptr, nullptr);
}

ssize_t pipe_sock_sendmsg(int fd, const struct msghdr *msg, int flags)
{
    if (!msg || (msg->msg_iovlen && !msg->msg_iov)) {
        errno = EFAULT;
        return -1;
    }
    // 渡す fd（SOL_SOCKET の SCM_RIGHTS）。dup して、相手が受け取るまで持つ
    int pass[FDPASS_MAX], npass = 0;
    if (msg->msg_control && msg->msg_controllen) {
        for (struct cmsghdr *c = CMSG_FIRSTHDR(msg); c; c = CMSG_NXTHDR((struct msghdr *)msg, c)) {
            if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS)
                continue;
            size_t k = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t i = 0; i < k; i++) {
                int src;
                memcpy(&src, CMSG_DATA(c) + i * sizeof(int), sizeof src);
                int d = npass < FDPASS_MAX ? dup(src) : -1;
                if (d < 0) {
                    int e = npass < FDPASS_MAX ? errno : ETOOMANYREFS;
                    for (int j = 0; j < npass; j++)
                        close(pass[j]);
                    errno = e;
                    return -1;
                }
                pass[npass++] = d;
            }
        }
    }
    size_t total = iov_len(msg);
    if (npass && total == 0) {      // ストリームでは 1 バイト以上と一緒に送る（Linux も 0 バイトでは何も送らない）
        for (int j = 0; j < npass; j++)
            close(pass[j]);
        return 0;
    }
    char *buf = malloc(total ? total : 1);
    if (!buf) {
        for (int j = 0; j < npass; j++)
            close(pass[j]);
        errno = ENOBUFS;
        return -1;
    }
    size_t k = 0;
    for (size_t i = 0; i < msg->msg_iovlen; i++) {
        memcpy(buf + k, msg->msg_iov[i].iov_base, msg->msg_iov[i].iov_len);
        k += msg->msg_iov[i].iov_len;
    }
    bool passed = false;
    ssize_t n = write_common(fd, buf, total, flags & MSG_DONTWAIT, flags & MSG_NOSIGNAL, pass, npass, &passed);
    int e = errno;
    free(buf);
    if (!passed)
        for (int j = 0; j < npass; j++)
            close(pass[j]);
    errno = e;
    return n;
}

ssize_t pipe_sock_recvmsg(int fd, struct msghdr *msg, int flags)
{
    if (!msg || (msg->msg_iovlen && !msg->msg_iov)) {
        errno = EFAULT;
        return -1;
    }
    if (flags & MSG_PEEK) {
        errno = EOPNOTSUPP;
        return -1;
    }
    size_t total = iov_len(msg);
    char *buf = malloc(total ? total : 1);
    if (!buf) {
        errno = ENOBUFS;
        return -1;
    }
    int got[FDPASS_MAX], ngot = 0;
    ssize_t n = read_common(fd, buf, total, flags & MSG_DONTWAIT, got, &ngot);
    if (n < 0) {
        int e = errno;
        free(buf);
        errno = e;
        return -1;
    }
    size_t k = 0;
    for (size_t i = 0; i < msg->msg_iovlen && k < (size_t)n; i++) {
        size_t c = msg->msg_iov[i].iov_len < (size_t)n - k ? msg->msg_iov[i].iov_len : (size_t)n - k;
        memcpy(msg->msg_iov[i].iov_base, buf + k, c);
        k += c;
    }
    free(buf);
    msg->msg_flags = 0;
    msg->msg_namelen = 0;
    size_t used = 0;
    if (ngot) {
        size_t need = CMSG_SPACE((size_t)ngot * sizeof(int));
        if (msg->msg_control && msg->msg_controllen >= need) {
            struct cmsghdr *c = msg->msg_control;
            c->cmsg_len = CMSG_LEN((size_t)ngot * sizeof(int));
            c->cmsg_level = SOL_SOCKET;
            c->cmsg_type = SCM_RIGHTS;
            memcpy(CMSG_DATA(c), got, (size_t)ngot * sizeof(int));
            used = need;
        } else {            // 入れ物が足りない: 届いた fd は閉じる（Linux と同じ）
            for (int i = 0; i < ngot; i++)
                close(got[i]);
            msg->msg_flags |= MSG_CTRUNC;
        }
    }
    msg->msg_controllen = used;
    return n;
}

int pipe_sock_shutdown(int fd, int how)
{
    if (how < SHUT_RD || how > SHUT_RDWR) {
        errno = EINVAL;
        return -1;
    }
    klock_acquire(&lock);
    PipeFd *f = get(fd);
    if (!f || f->ustate != U_PAIR) {
        klock_release(&lock);
        errno = f ? ENOTCONN : EBADF;
        return -1;
    }
    unsigned char *buf[2] = {nullptr, nullptr};
    int lost[2 * FDPASS_MAX], nlost = 0;
    // 閉じた向きは、その口の分の読み手・書き手を減らす（相手は終わり・EPIPE を見る）
    if (how != SHUT_WR && f->rp) {
        drop_locked(f->rp - 1, false, &buf[0], lost, &nlost);
        f->rp = 0;
    }
    if (how != SHUT_RD && f->wp) {
        drop_locked(f->wp - 1, true, &buf[1], lost, &nlost);
        f->wp = 0;
    }
    klock_release(&lock);
    wake();
    free(buf[0]);
    free(buf[1]);
    for (int i = 0; i < nlost; i++)
        close(lost[i]);
    return 0;
}

bool pipe_ready(int fd, bool *readable, bool *writable, bool *hangup)
{
    klock_acquire(&lock);
    PipeFd *f = get(fd);
    if (!f) {
        klock_release(&lock);
        return false;
    }
    if (f->sock && f->ustate != U_PAIR) {
        // 待ち受け: たまった接続があれば読める。つないでいないもの: 書けて hangup（Linux の unix_poll と同じ）
        bool lsn = f->ustate == U_LISTEN;
        *readable = lsn && f->ls && f->ls->n > 0;
        *writable = !lsn;
        *hangup = !lsn;
        klock_release(&lock);
        return true;
    }
    const Pipe *r = f->rp ? &pipes[f->rp - 1] : nullptr, *w = f->wp ? &pipes[f->wp - 1] : nullptr;
    bool rd_end = !r || r->writers == 0, wr_end = !w || w->readers == 0;
    // pipe の読む口: 空で書く口がないときは hangup だけ（poll は POLLHUP だけ。Linux と同じ）。
    // socketpair の口: 相手が閉じたら読める（0 が返る）。両方の向きが終わったら hangup（Linux と同じ）
    *readable = (r && r->len > 0) || (f->sock && rd_end);
    *writable = w && (w->readers == 0 || w->len < PIPE_SIZE);
    *hangup = f->sock ? rd_end && wr_end : (r ? rd_end : wr_end);
    klock_release(&lock);
    return true;
}

int pipe_get_flags(int fd)
{
    PipeFd *f = get(fd);
    int mode = f->sock ? O_RDWR : f->wp ? O_WRONLY : O_RDONLY;
    return mode | (f->nonblock ? O_NONBLOCK : 0);
}

int pipe_set_flags(int fd, int flags)
{
    PipeFd *f = get(fd);
    f->nonblock = (flags & O_NONBLOCK) != 0;
    return 0;
}

uint32_t pipe_events(int fd)
{
    PipeFd *f = get(fd);
    if (!f)
        return 0;
    uint32_t e = 0;
    if (f->ls)
        e += __atomic_load_n(&f->ls->events, __ATOMIC_RELAXED);
    if (f->rp)
        e += __atomic_load_n(&pipes[f->rp - 1].events, __ATOMIC_RELAXED);
    if (f->wp)
        e += __atomic_load_n(&pipes[f->wp - 1].events, __ATOMIC_RELAXED);
    return e;
}

size_t pipe_available(int fd)
{
    klock_acquire(&lock);
    PipeFd *f = get(fd);
    size_t n = f && f->rp ? pipes[f->rp - 1].len : 0;
    klock_release(&lock);
    return n;
}

void pipe_fstat(int fd, struct stat *st)
{
    PipeFd *f = get(fd);
    memset(st, 0, sizeof *st);
    st->st_mode = f && f->sock ? S_IFSOCK | 0777 : S_IFIFO | 0600;
    st->st_blksize = PIPE_BUF;
}

void pipe_close_owner(int owner)
{
    for (int fd = 0; fd < VFS_MAX_FILES; fd++) {
        klock_acquire(&lock);
        bool mine = fds[fd].used && fds[fd].owner == owner;
        klock_release(&lock);
        if (mine)
            pipe_close(fd);
    }
}

// ---- 名前を付ける AF_UNIX の SOCK_STREAM（2026-12-18。os/libc/socket.c から）----

static char *kdup(const void *s, size_t n)
{
    malloc_kernel_begin();      // 閉じるまで持つ（アプリの終わりの pipe_close_owner が閉じる）
    char *p = malloc(n ? n : 1);
    malloc_kernel_end();
    if (p && n)
        memcpy(p, s, n);
    return p;
}

int pipe_unix_socket(bool nonblock)
{
    int fd = vfs_fd_take_socket();
    if (fd < 0) {
        errno = EMFILE;
        return -1;
    }
    klock_acquire(&lock);
    fds[fd] = (PipeFd){.used = true, .owner = svc_owner(), .nonblock = nonblock, .sock = true, .ustate = U_NEW};
    klock_release(&lock);
    return fd;
}

// sockaddr_un から名前（sun_path の中身。抽象の名前は頭が \0）。*len が 0 なら名前なし（sun_family だけ）
static int un_parse(const struct sockaddr *a, socklen_t alen, const char **name, size_t *len)
{
    if (!a)
        return EFAULT;
    if (alen < sizeof(sa_family_t) || alen > sizeof(struct sockaddr_un) || a->sa_family != AF_UNIX)
        return EINVAL;
    const struct sockaddr_un *u = (const struct sockaddr_un *)a;
    size_t max = alen - offsetof(struct sockaddr_un, sun_path);
    *name = u->sun_path;
    *len = max == 0 ? 0 : u->sun_path[0] ? strnlen(u->sun_path, max) : max;
    return 0;
}

// パスの名前の比べる形（realpath。なければ NULL で errno）
static char *un_key(const char *name, size_t len, size_t *klen)
{
    char path[sizeof((struct sockaddr_un *)0)->sun_path + 1], full[PATH_MAX];
    memcpy(path, name, len);
    path[len] = '\0';
    if (!realpath(path, full))
        return nullptr;
    *klen = strlen(full);
    if (*klen > 255) {
        errno = ENAMETOOLONG;
        return nullptr;
    }
    return kdup(full, *klen);
}

// lock の中で: 抽象の名前を使っているソケットがあるか
static bool abstract_used_locked(const char *name, size_t len)
{
    for (int i = 0; i < VFS_MAX_FILES; i++)
        if (fds[i].used && fds[i].sock && fds[i].key && fds[i].key[0] == '\0' && fds[i].klen == len &&
            !memcmp(fds[i].key, name, len))
            return true;
    return false;
}

int pipe_unix_bind(int fd, const struct sockaddr *addr, socklen_t alen)
{
    const char *name;
    size_t len;
    int e = un_parse(addr, alen, &name, &len);
    if (e) {
        errno = e;
        return -1;
    }
    PipeFd *f = get(fd);
    if (!f || f->ustate != U_NEW || f->lname) {    // つないだ・もう名前がある
        errno = EINVAL;
        return -1;
    }
    char autoname[6];
    char *key = nullptr;
    size_t klen = 0;
    if (len == 0) {     // 名前なしの bind: 抽象の名前を選ぶ（Linux の autobind と同じく \0 と 16 進の 5 文字）
        static unsigned next;
        klock_acquire(&lock);
        for (int tries = 0; tries < 0x100000; tries++) {
            autoname[0] = '\0';
            snprintf(autoname + 1, sizeof autoname, "%05x", next++ & 0xFFFFF);
            if (!abstract_used_locked(autoname, 6))
                break;
        }
        klock_release(&lock);
        name = autoname;
        len = 6;
    }
    if (name[0] == '\0') {
        key = kdup(name, len);
        klen = len;
    } else {
        char path[sizeof((struct sockaddr_un *)0)->sun_path + 1];
        memcpy(path, name, len);
        path[len] = '\0';
        int nf = open(path, O_WRONLY | O_CREAT | O_EXCL, 0777);    // ソケットの名前のファイル（Linux と同じく残る）
        if (nf < 0) {
            if (errno == EEXIST)
                errno = EADDRINUSE;
            return -1;
        }
        close(nf);
        key = un_key(name, len, &klen);
        if (!key) {
            e = errno;
            unlink(path);
            errno = e;
            return -1;
        }
    }
    char *lname = kdup(name, len);
    if (!key || !lname) {
        free(key);
        free(lname);
        errno = ENOBUFS;
        return -1;
    }
    klock_acquire(&lock);
    f = get(fd);
    if (name[0] == '\0' && abstract_used_locked(key, klen)) {
        klock_release(&lock);
        free(key);
        free(lname);
        errno = EADDRINUSE;
        return -1;
    }
    f->lname = lname;
    f->llen = (uint8_t)len;
    f->key = key;
    f->klen = (uint8_t)klen;
    klock_release(&lock);
    return 0;
}

int pipe_unix_listen(int fd, int backlog)
{
    PipeFd *f = get(fd);
    if (!f || (f->ustate != U_NEW && f->ustate != U_LISTEN) || !f->key) {   // つないだ・名前がない（Linux も EINVAL）
        errno = EINVAL;
        return -1;
    }
    Listener *ls = nullptr;
    if (!f->ls) {
        malloc_kernel_begin();
        ls = calloc(1, sizeof *ls);
        malloc_kernel_end();
        if (!ls) {
            errno = ENOBUFS;
            return -1;
        }
    }
    int limit = backlog < 0 ? 1 : backlog >= BACKLOG_MAX ? BACKLOG_MAX : backlog + 1;
    klock_acquire(&lock);
    f = get(fd);
    if (!f->ls)
        f->ls = ls;
    else
        free(ls);
    f->ls->limit = limit;
    f->ustate = U_LISTEN;
    klock_release(&lock);
    wake();
    return 0;
}

int pipe_unix_connect(int fd, const struct sockaddr *addr, socklen_t alen)
{
    const char *name;
    size_t len;
    int e = un_parse(addr, alen, &name, &len);
    if (!e && len == 0)
        e = EINVAL;
    PipeFd *f = get(fd);
    if (!e && f && f->ustate != U_NEW)
        e = f->ustate == U_PAIR ? EISCONN : EINVAL;
    if (e) {
        errno = e;
        return -1;
    }
    size_t klen = len;
    char *key = name[0] ? un_key(name, len, &klen) : kdup(name, len);   // パスがなければ ENOENT（Linux と同じ）
    if (!key)
        return -1;
    unsigned char *buf[2];
    malloc_kernel_begin();
    buf[0] = malloc(PIPE_SIZE);
    buf[1] = malloc(PIPE_SIZE);
    malloc_kernel_end();
    char *cname = f->lname ? kdup(f->lname, f->llen) : nullptr;
    epoll_note_io(fd);
    uint32_t sigs = signal_delivered_norestart();
    e = !buf[0] || !buf[1] || (f->lname && !cname) ? ENOBUFS : 0;
    while (!e) {
        klock_acquire(&lock);
        f = get(fd);
        Listener *ls = nullptr;
        PipeFd *srv = nullptr;
        for (int i = 0; i < VFS_MAX_FILES && !ls; i++)
            if (fds[i].used && fds[i].ustate == U_LISTEN && fds[i].klen == klen && !memcmp(fds[i].key, key, klen)) {
                srv = &fds[i];
                ls = srv->ls;
            }
        if (!f || f->ustate != U_NEW) {
            e = f ? EISCONN : EBADF;
        } else if (!ls) {
            e = ECONNREFUSED;   // 名前はあるが待ち受けていない
        } else if (ls->n < ls->limit) {
            int p[2] = {alloc_locked(buf[0]), -1};
            p[1] = p[0] >= 0 ? alloc_locked(buf[1]) : -1;
            char *pname = kdup(srv->lname, srv->llen);
            if (p[1] < 0 || !pname) {
                if (p[0] >= 0)
                    pipes[p[0]] = (Pipe){0};
                if (p[1] >= 0)
                    pipes[p[1]] = (Pipe){0};
                klock_release(&lock);
                free(pname);
                e = ENFILE;
                break;
            }
            // つないだ側は p[0] を読み p[1] に書く。サーバーの口は accept で作る
            f->rp = p[0] + 1;
            f->wp = p[1] + 1;
            f->ustate = U_PAIR;
            f->pname = pname;
            f->plen = srv->llen;
            ls->q[ls->n++] = (Pending){.p = {p[0], p[1]}, .name = cname, .len = f->llen};
            ls->events++;
            klock_release(&lock);
            free(key);
            wake();
            return 0;
        } else if (f->nonblock) {
            e = EAGAIN;     // たまりがいっぱい（Linux と同じ）
        }
        klock_release(&lock);
        if (!e)
            e = wait_more(sigs);
    }
    free(buf[0]);
    free(buf[1]);
    free(cname);
    free(key);
    errno = e;
    return -1;
}

// 名前を sockaddr_un に（len は入れ物の大きさ → 名前の長さ。パスの名前は終わりの \0 も数える: Linux と同じ）
static void un_put(struct sockaddr *restrict addr, socklen_t *restrict alen, const char *name, size_t len)
{
    if (!addr || !alen)
        return;
    struct sockaddr_un u = {.sun_family = AF_UNIX};
    if (len)
        memcpy(u.sun_path, name, len);
    size_t n = offsetof(struct sockaddr_un, sun_path) + len + (len && name[0] ? 1 : 0);
    if (n > sizeof u)
        n = sizeof u;
    memcpy(addr, &u, *alen < n ? *alen : n);
    *alen = (socklen_t)n;
}

int pipe_unix_accept(int fd, struct sockaddr *restrict addr, socklen_t *restrict alen, int flags)
{
    PipeFd *f = get(fd);
    if (!f || f->ustate != U_LISTEN) {
        errno = EINVAL;
        return -1;
    }
    int nfd = vfs_fd_take_socket();
    if (nfd < 0) {
        errno = EMFILE;
        return -1;
    }
    char *lname = kdup(f->lname, f->llen);
    epoll_note_io(fd);
    uint32_t sigs = signal_delivered_norestart();
    for (;;) {
        klock_acquire(&lock);
        f = get(fd);
        int e = 0;
        if (!f || f->ustate != U_LISTEN) {
            e = EBADF;
        } else if (!lname) {
            e = ENOBUFS;
        } else if (f->ls->n > 0) {
            Pending c = f->ls->q[0];
            memmove(f->ls->q, f->ls->q + 1, (size_t)--f->ls->n * sizeof c);
            uint8_t llen = f->llen;
            fds[nfd] = (PipeFd){.used = true, .owner = svc_owner(), .rp = c.p[1] + 1, .wp = c.p[0] + 1,
                                .nonblock = (flags & SOCK_NONBLOCK) != 0, .sock = true, .ustate = U_PAIR,
                                .lname = lname, .llen = llen, .pname = c.name, .plen = c.len};
            klock_release(&lock);
            wake();
            un_put(addr, alen, c.name, c.name ? c.len : 0);
            return nfd;
        } else if (f->nonblock) {
            e = EAGAIN;
        }
        klock_release(&lock);
        if (!e)
            e = wait_more(sigs);
        if (e) {
            free(lname);
            vfs_fd_put_socket(nfd);
            errno = e;
            return -1;
        }
    }
}

int pipe_unix_name(int fd, struct sockaddr *restrict addr, socklen_t *restrict alen, bool peer)
{
    if (!addr || !alen) {
        errno = EFAULT;
        return -1;
    }
    klock_acquire(&lock);
    PipeFd *f = get(fd);
    if (peer && f && f->ustate != U_PAIR) {
        klock_release(&lock);
        errno = ENOTCONN;
        return -1;
    }
    char name[sizeof((struct sockaddr_un *)0)->sun_path];
    size_t len = 0;
    const char *s = f ? (peer ? f->pname : f->lname) : nullptr;
    if (s) {
        len = peer ? f->plen : f->llen;
        memcpy(name, s, len);
    }
    klock_release(&lock);
    un_put(addr, alen, name, len);
    return 0;
}

bool pipe_unix_listening(int fd)
{
    PipeFd *f = get(fd);
    return f && f->ustate == U_LISTEN;
}
