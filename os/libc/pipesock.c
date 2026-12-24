// socketpair と、つながった AF_UNIX の口のソケットの関数（send・recv・sendmsg・recvmsg・shutdown。os/libc/socket.c から）

#define _DEFAULT_SOURCE 1
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "pipe_os.h"
#include "../kernel/svc.h"
#include "../kernel/lock.h"
#include "../api/include/sys/socket.h"
#include "pipe_int.h"

// socketpair(AF_UNIX, SOCK_STREAM)（2026-12-13。Telescope の UI とネットワークの係が imsg でやりとりする）:
// 向きごとに 1 つの pipe。口 0 は p[0] を読み p[1] に書き、口 1 はその逆。同じプログラムの中だけ
static void mk_sock(int p[2], int fd[2], bool nb)
{
    pipe_fds[fd[0]] = (PipeFd){.used = true, .owner = svc_owner(), .rp = p[0] + 1, .wp = p[1] + 1, .nonblock = nb, .sock = true};
    pipe_fds[fd[1]] = (PipeFd){.used = true, .owner = svc_owner(), .rp = p[1] + 1, .wp = p[0] + 1, .nonblock = nb, .sock = true};
}

int pipe_socketpair(int out[2], bool nonblock)
{
    return pipe_make_pair(2, out, mk_sock, nonblock);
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
    return pipe_write_common(fd, buf, len, flags & MSG_DONTWAIT, flags & MSG_NOSIGNAL, nullptr, 0, nullptr);
}

ssize_t pipe_sock_recv(int fd, void *buf, size_t len, int flags)
{
    if (flags & MSG_PEEK) {
        errno = EOPNOTSUPP;
        return -1;
    }
    return pipe_read_common(fd, buf, len, flags & MSG_DONTWAIT, nullptr, nullptr);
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
    ssize_t n = pipe_write_common(fd, buf, total, flags & MSG_DONTWAIT, flags & MSG_NOSIGNAL, pass, npass, &passed);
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
    ssize_t n = pipe_read_common(fd, buf, total, flags & MSG_DONTWAIT, got, &ngot);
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
    klock_acquire(&pipe_lock);
    PipeFd *f = pipe_get(fd);
    if (!f || f->ustate != U_PAIR) {
        klock_release(&pipe_lock);
        errno = f ? ENOTCONN : EBADF;
        return -1;
    }
    unsigned char *buf[2] = {nullptr, nullptr};
    int lost[2 * FDPASS_MAX], nlost = 0;
    // 閉じた向きは、その口の分の読み手・書き手を減らす（相手は終わり・EPIPE を見る）
    if (how != SHUT_WR && f->rp) {
        pipe_drop_locked(f->rp - 1, false, &buf[0], lost, &nlost);
        f->rp = 0;
    }
    if (how != SHUT_RD && f->wp) {
        pipe_drop_locked(f->wp - 1, true, &buf[1], lost, &nlost);
        f->wp = 0;
    }
    klock_release(&pipe_lock);
    pipe_wake();
    free(buf[0]);
    free(buf[1]);
    for (int i = 0; i < nlost; i++)
        close(lost[i]);
    return 0;
}
