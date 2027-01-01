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
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "pipe_os.h"
#include "epoll_os.h"
#include "signal_os.h"
#include "timer.h"
#include "pthread_os.h"
#include "../kernel/svc.h"
#include "../kernel/lock.h"
#include "heap.h"
#include "cpu.h"
#include "pipe_int.h"

#ifndef PIPE_BUF
#define PIPE_BUF    4096        // Linux と同じ
#endif

Pipe pipes[PIPE_MAX];

// 待っているほかのコア（cpu_wait の wfe）を起こす（2026-12-04）
void pipe_wake(void)
{
    cpu_wake_waiters();
}

PipeFd pipe_fds[VFS_MAX_FILES];
struct klock pipe_lock = KLOCK_INIT;

PipeFd *pipe_get(int fd)
{
    fd = vfs_fd_slot(fd);   // dup した番号（os/fs/vfs.h）
    if (fd < 0 || fd >= VFS_MAX_FILES || !pipe_fds[fd].used)
        return nullptr;
    return &pipe_fds[fd];
}

bool pipe_is_fd(int fd)
{
    return pipe_get(fd) != nullptr;
}

bool pipe_is_sock(int fd)
{
    PipeFd *f = pipe_get(fd);
    return f && f->sock;
}

// pipe_lock の中で: 空いている pipe を 1 つ取る（buf はカーネル用のヒープ）。なければ -1
int pipe_alloc_locked(unsigned char *buf)
{
    for (int i = 0; i < PIPE_MAX; i++)
        if (!pipes[i].used) {
            pipes[i] = (Pipe){.used = true, .owner = svc_owner(), .buf = buf, .readers = 1, .writers = 1};
            return i;
        }
    return -1;
}

// n 個の pipe と、2 つの fd を作る（pipe2・socketpair）。fds の中身は呼ぶ側が決める（mk）
int pipe_make_pair(int n, int out[2], void (*mk)(int p[2], int fd[2], bool nb), bool nb)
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
    klock_acquire(&pipe_lock);
    int p[2] = {-1, -1};
    for (int i = 0; i < n; i++)
        p[i] = pipe_alloc_locked(buf[i]);
    if (p[0] < 0 || (n == 2 && p[1] < 0)) {
        for (int i = 0; i < n; i++)
            if (p[i] >= 0)
                pipes[p[i]] = (Pipe){0};
        klock_release(&pipe_lock);
        vfs_fd_put_socket(fd[0]);
        vfs_fd_put_socket(fd[1]);
        free(buf[0]);
        free(buf[1]);
        errno = ENFILE;
        return -1;
    }
    mk(p, fd, nb);
    klock_release(&pipe_lock);
    out[0] = fd[0];
    out[1] = fd[1];
    return 0;
}

static void mk_pipe(int p[2], int fd[2], bool nb)
{
    pipe_fds[fd[0]] = (PipeFd){.used = true, .owner = svc_owner(), .rp = p[0] + 1, .nonblock = nb};
    pipe_fds[fd[1]] = (PipeFd){.used = true, .owner = svc_owner(), .wp = p[0] + 1, .nonblock = nb};
}

int pipe2(int out[2], int flags)
{
    // O_CLOEXEC などは受け付けるだけ（exec がない）。使うのは O_NONBLOCK だけ
    return pipe_make_pair(1, out, mk_pipe, (flags & O_NONBLOCK) != 0);
}

int pipe(int out[2])
{
    return pipe2(out, 0);
}

// pipe_lock の中で: 片側の口を閉じる。両方とも閉じたら pipe を捨てる（解放するバッファと、届かなかった fd を返す）
void pipe_drop_locked(int pi, bool write_end, unsigned char **buf, int *lost, int *nlost)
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
    klock_acquire(&pipe_lock);
    PipeFd *f = pipe_get(fd);
    if (!f) {
        klock_release(&pipe_lock);
        errno = EBADF;
        return -1;
    }
    unsigned char *buf[2] = {nullptr, nullptr};
    int lost[2 * FDPASS_MAX], nlost = 0;
    if (f->rp)
        pipe_drop_locked(f->rp - 1, false, &buf[0], lost, &nlost);
    if (f->wp)
        pipe_drop_locked(f->wp - 1, true, &buf[1], lost, &nlost);
    // 名前と、accept されなかった接続（つないだ側は終わり・EPIPE を見る）
    char *names[3] = {f->lname, f->pname, f->key};
    Listener *ls = f->ls;
    unsigned char *qbuf[2 * BACKLOG_MAX];
    char *qname[BACKLOG_MAX];
    int nq = 0, nqn = 0;
    for (int i = 0; ls && i < ls->n; i++) {
        unsigned char *b0 = nullptr, *b1 = nullptr;
        pipe_drop_locked(ls->q[i].p[1], false, &b0, lost, &nlost);
        pipe_drop_locked(ls->q[i].p[0], true, &b1, lost, &nlost);
        qbuf[nq++] = b0;
        qbuf[nq++] = b1;
        qname[nqn++] = ls->q[i].name;
    }
    *f = (PipeFd){0};
    klock_release(&pipe_lock);
    pipe_wake();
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
int pipe_wait_more(uint32_t sigs)
{
    cpu_wait();
    pthr_cancel_point();
    if (signal_delivered_norestart() != sigs)
        return EINTR;
    return 0;
}

// 読む（pipe_read・recv・recvmsg）。got・ngot があれば、読んだバイトと一緒に届いた fd も受け取る
// （その fd のついたバイトの前で止め、そこから読むときは次の fd のついたバイトの前まで。Linux と同じく、
// fd のついたメッセージをまたいで読まない）。dontwait は MSG_DONTWAIT
ssize_t pipe_read_common(int fd, void *buf, size_t len, bool dontwait, int *got, int *ngot)
{
    epoll_note_io(fd);
    uint32_t sigs = signal_delivered_norestart();
    if (ngot)
        *ngot = 0;
    for (;;) {
        klock_acquire(&pipe_lock);
        PipeFd *f = pipe_get(fd);
        if (f && f->sock && f->ustate != U_PAIR) {     // つないでいない・待ち受けの AF_UNIX のソケット（Linux と同じ）
            klock_release(&pipe_lock);
            errno = EINVAL;
            return -1;
        }
        if (!f || !f->rp) {
            bool shut = f && f->sock;   // SHUT_RD した socketpair の口: 終わり
            klock_release(&pipe_lock);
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
            klock_release(&pipe_lock);
            pipe_wake();
            for (int i = 0; i < ndrop; i++)
                close(drop[i]);
            return (ssize_t)n;
        }
        bool eof = p->writers == 0, nb = f->nonblock || dontwait;
        klock_release(&pipe_lock);
        if (eof)
            return 0;
        if (nb) {
            errno = EAGAIN;
            return -1;
        }
        int e = pipe_wait_more(sigs);
        if (e) {
            errno = e;
            return -1;
        }
    }
}

ssize_t pipe_read(int fd, void *buf, size_t len)
{
    return pipe_read_common(fd, buf, len, false, nullptr, nullptr);
}

// 書く（pipe_write・send・sendmsg）。pass・npass は最初のバイトと一緒に渡す fd（dup したもの。渡せたら
// pipe が持つ。*passed が真になる）。nosig は MSG_NOSIGNAL
ssize_t pipe_write_common(int fd, const void *buf, size_t len, bool dontwait, bool nosig, const int *pass,
                            int npass, bool *passed)
{
    epoll_note_io(fd);
    uint32_t sigs = signal_delivered_norestart();
    size_t done = 0;
    for (;;) {
        klock_acquire(&pipe_lock);
        PipeFd *f = pipe_get(fd);
        if (f && f->sock && f->ustate != U_PAIR) {     // つないでいない AF_UNIX のソケット（SIGPIPE なし。Linux と同じ）
            klock_release(&pipe_lock);
            errno = ENOTCONN;
            return -1;
        }
        if (!f || !f->wp) {
            bool shut = f && f->sock;   // SHUT_WR した socketpair の口: EPIPE
            klock_release(&pipe_lock);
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
            klock_release(&pipe_lock);
            if (!nosig)
                raise(SIGPIPE);
            errno = EPIPE;
            return done ? (ssize_t)done : -1;
        }
        if (npass && done == 0 && p->npass + npass > FDPASS_MAX) {
            klock_release(&pipe_lock);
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
        klock_release(&pipe_lock);
        if (n > 0)
            pipe_wake();
        if (done == len)
            return (ssize_t)done;
        if (nb) {
            if (done)
                return (ssize_t)done;
            errno = EAGAIN;
            return -1;
        }
        int e = pipe_wait_more(sigs);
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
    return pipe_write_common(fd, buf, len, false, false, nullptr, 0, nullptr);
}

bool pipe_ready(int fd, bool *readable, bool *writable, bool *hangup)
{
    klock_acquire(&pipe_lock);
    PipeFd *f = pipe_get(fd);
    if (!f) {
        klock_release(&pipe_lock);
        return false;
    }
    if (f->sock && f->ustate != U_PAIR) {
        // 待ち受け: たまった接続があれば読める。つないでいないもの: 書けて hangup（Linux の unix_poll と同じ）
        bool lsn = f->ustate == U_LISTEN;
        *readable = lsn && f->ls && f->ls->n > 0;
        *writable = !lsn;
        *hangup = !lsn;
        klock_release(&pipe_lock);
        return true;
    }
    const Pipe *r = f->rp ? &pipes[f->rp - 1] : nullptr, *w = f->wp ? &pipes[f->wp - 1] : nullptr;
    bool rd_end = !r || r->writers == 0, wr_end = !w || w->readers == 0;
    // pipe の読む口: 空で書く口がないときは hangup だけ（poll は POLLHUP だけ。Linux と同じ）。
    // socketpair の口: 相手が閉じたら読める（0 が返る）。両方の向きが終わったら hangup（Linux と同じ）
    *readable = (r && r->len > 0) || (f->sock && rd_end);
    *writable = w && (w->readers == 0 || w->len < PIPE_SIZE);
    *hangup = f->sock ? rd_end && wr_end : (r ? rd_end : wr_end);
    klock_release(&pipe_lock);
    return true;
}

int pipe_get_flags(int fd)
{
    PipeFd *f = pipe_get(fd);
    int mode = f->sock ? O_RDWR : f->wp ? O_WRONLY : O_RDONLY;
    return mode | (f->nonblock ? O_NONBLOCK : 0);
}

int pipe_set_flags(int fd, int flags)
{
    PipeFd *f = pipe_get(fd);
    f->nonblock = (flags & O_NONBLOCK) != 0;
    return 0;
}

uint32_t pipe_events(int fd)
{
    PipeFd *f = pipe_get(fd);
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
    klock_acquire(&pipe_lock);
    PipeFd *f = pipe_get(fd);
    size_t n = f && f->rp ? pipes[f->rp - 1].len : 0;
    klock_release(&pipe_lock);
    return n;
}

void pipe_fstat(int fd, struct stat *st)
{
    PipeFd *f = pipe_get(fd);
    memset(st, 0, sizeof *st);
    st->st_mode = f && f->sock ? S_IFSOCK | 0777 : S_IFIFO | 0600;
    st->st_blksize = PIPE_BUF;
}

void pipe_close_owner(int owner)
{
    for (int fd = 0; fd < VFS_MAX_FILES; fd++) {
        klock_acquire(&pipe_lock);
        bool mine = pipe_fds[fd].used && pipe_fds[fd].owner == owner;
        klock_release(&pipe_lock);
        if (mine)
            pipe_close(fd);
    }
}
