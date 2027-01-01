// ソケットで送る・受け取る: send・recv・sendto・recvfrom・sendmsg・recvmsg・read・write

#define _DEFAULT_SOURCE
#include <errno.h>
#include <signal.h>
#include <string.h>
#include "socket_os.h"
#include "../net/tcp_api.h"
#include "../net/udp_api.h"
#include "epoll_os.h"
#include "pipe_os.h"
#include <stdlib.h>
#include "socket_int.h"

static ssize_t dgram_recv(Sock *s, void *buf, size_t len, int flags, struct sockaddr *from, socklen_t *fromlen, int *ttl);

// ---- 送る・受け取る ----

static ssize_t tcp_send(Sock *s, const void *buf, size_t len, int flags)
{
    epoll_note_io(s->fd);
    sock_update_connecting(s);
    if (s->state == S_CONNECTING)
        return sock_fail(EAGAIN);
    if (s->state != S_CONNECTED) {
        if (!(flags & MSG_NOSIGNAL))
            raise(SIGPIPE);
        return sock_fail(EPIPE);     // つないでいない TCP でも EPIPE（Linux と同じ）
    }
    if (len > 0x7fffffff)
        len = 0x7fffffff;
    const char *p = buf;
    size_t sent = 0;
    Wait w = sock_wait_begin(sock_wait_ms(s, flags, true));
    while (sent < len) {
        int n = tcp_api_send(s->h, p + sent, (int)(len - sent), 0);
        if (n < 0) {
            if (sent)
                break;
            if (!(flags & MSG_NOSIGNAL))
                raise(SIGPIPE);
            return sock_fail(EPIPE);
        }
        sent += (size_t)n;
        if (sent == len)
            break;
        int e = sock_wait_more(&w);
        if (e) {
            if (sent)
                break;
            return sock_fail(e);
        }
    }
    return (ssize_t)sent;
}

static ssize_t tcp_recv(Sock *s, void *buf, size_t len, int flags)
{
    epoll_note_io(s->fd);
    sock_update_connecting(s);
    if (s->state != S_CONNECTED)
        return sock_fail(s->state == S_CONNECTING ? EAGAIN : ENOTCONN);
    if (len == 0)
        return 0;
    if (len > 0x7fffffff)
        len = 0x7fffffff;
    char *p = buf;
    size_t got = 0;
    Wait w = sock_wait_begin(sock_wait_ms(s, flags, false));
    for (;;) {
        int n = (flags & MSG_PEEK) ? tcp_api_recv_peek(s->h, p + got, (int)(len - got), 0)
                                   : tcp_api_recv(s->h, p + got, (int)(len - got), 0);
        if (n > 0) {
            got += (size_t)n;
            if (!(flags & MSG_WAITALL) || (flags & MSG_PEEK) || got == len)
                return (ssize_t)got;
            continue;
        }
        if (n == 0)
            return (ssize_t)got;    // 相手が閉じた
        if (n == -2)
            return got ? (ssize_t)got : sock_fail(ECONNRESET);
        if (s->shut_rd)     // 自分で shutdown した（ほかのスレッドが、待っている間にも）。届いていた分は上で渡した
            return (ssize_t)got;
        int e = sock_wait_more(&w);
        if (e)
            return got ? (ssize_t)got : sock_fail(e);
    }
}

ssize_t sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t tolen)
{
    if (pipe_is_sock(fd))
        return to ? sock_fail(EISCONN) : pipe_sock_send(fd, buf, len, flags);
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    if (s->type == SOCK_STREAM)
        return tcp_send(s, buf, len, flags);    // つながった TCP では、宛先は使わない
    net_addr ip;
    int port;
    if (to) {
        int e = sock_get_peer(s, to, tolen, &ip, &port);
        if (e)
            return sock_fail(e);
    } else if (s->has_peer) {
        ip = s->peer_ip;
        port = s->peer_port;
    } else {
        return sock_fail(EDESTADDRREQ);
    }
    if (len > 1472)
        return sock_fail(EMSGSIZE);  // 1 つのデータグラム（os/net/udp_api.c の UDP_MAX）
    if (!sock_udp_open(s))
        return sock_fail(s->icmp ? ENETUNREACH : ENOBUFS);  // ping のソケットはネットワークがないとき（QEMU）
    if (s->icmp) {
        int n = icmp_api_sendto(s->h, &ip, buf, (int)len, s->ttl);
        return n == -2 ? sock_fail(EINVAL) : n < 0 ? sock_fail(ENETUNREACH) : n;
    }
    int n = udp_api_sendto_na(s->h, &ip, port, buf, (int)len);
    return n < 0 ? sock_fail(ENETUNREACH) : n;
}

ssize_t send(int fd, const void *buf, size_t len, int flags)
{
    return sendto(fd, buf, len, flags, nullptr, 0);
}

ssize_t recvfrom(int fd, void *restrict buf, size_t len, int flags, struct sockaddr *restrict from,
                 socklen_t *restrict fromlen)
{
    if (pipe_is_sock(fd)) {
        if (fromlen)
            *fromlen = 0;
        return pipe_sock_recv(fd, buf, len, flags);
    }
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    if (s->type == SOCK_STREAM) {
        ssize_t n = tcp_recv(s, buf, len, flags);
        if (n >= 0 && from) {
            net_addr ip = {0};
            int port = 0;
            tcp_api_peer_na(s->h, &ip, &port);
            sock_put_addr(s->family, from, fromlen, &ip, port);
        }
        return n;
    }
    int ttl;
    return dgram_recv(s, buf, len, flags, from, fromlen, &ttl);
}

// UDP・ping のソケットから 1 つ受け取る（ttl は ping のソケットのときだけ。UDP は 64）
static ssize_t dgram_recv(Sock *s, void *buf, size_t len, int flags, struct sockaddr *from, socklen_t *fromlen,
                          int *ttl)
{
    epoll_note_io(s->fd);
    if (!sock_udp_open(s))
        return sock_fail(ENOBUFS);
    if (flags & MSG_PEEK)
        return sock_fail(EOPNOTSUPP);
    Wait w = sock_wait_begin(sock_wait_ms(s, flags, false));
    for (;;) {
        net_addr ip;
        int port = 0;
        int ilen = len > 0x7fffffff ? 0x7fffffff : (int)len;
        *ttl = 64;
        int n = s->icmp ? icmp_api_recv(s->h, buf, ilen, &ip, ttl)
                        : udp_api_recvfrom_na(s->h, buf, ilen, &ip, &port, 0);
        if (n >= 0) {
            sock_put_addr(s->family, from, fromlen, &ip, port);
            return n;
        }
        if (n == -2)
            return sock_fail(EBADF);
        if (s->shut_rd && w.timeout_ms != 0)
            return 0;
        int e = sock_wait_more(&w);
        if (e)
            return sock_fail(e);
    }
}

ssize_t recv(int fd, void *buf, size_t len, int flags)
{
    return recvfrom(fd, buf, len, flags, nullptr, nullptr);
}

// sendmsg・recvmsg: iov を 1 つの入れ物に集めて送る・受けて配る。制御の情報は IP_RECVTTL の IP_TTL だけ
static size_t iov_total(const struct msghdr *m)
{
    size_t t = 0;
    for (size_t i = 0; i < m->msg_iovlen; i++)
        t += m->msg_iov[i].iov_len;
    return t;
}

ssize_t sendmsg(int fd, const struct msghdr *msg, int flags)
{
    if (pipe_is_sock(fd))
        return pipe_sock_sendmsg(fd, msg, flags);
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    if (!msg || (msg->msg_iovlen && !msg->msg_iov))
        return sock_fail(EFAULT);
    size_t total = iov_total(msg);
    char *buf = malloc(total ? total : 1);
    if (!buf)
        return sock_fail(ENOBUFS);
    size_t k = 0;
    for (size_t i = 0; i < msg->msg_iovlen; i++) {
        memcpy(buf + k, msg->msg_iov[i].iov_base, msg->msg_iov[i].iov_len);
        k += msg->msg_iov[i].iov_len;
    }
    ssize_t n = sendto(fd, buf, total, flags, msg->msg_name, msg->msg_namelen);
    free(buf);
    return n;
}

ssize_t recvmsg(int fd, struct msghdr *msg, int flags)
{
    if (pipe_is_sock(fd))
        return pipe_sock_recvmsg(fd, msg, flags);
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    if (!msg || (msg->msg_iovlen && !msg->msg_iov))
        return sock_fail(EFAULT);
    size_t total = iov_total(msg);
    // データグラムは切り詰めたかを知るため、1 つ分（1472 バイト）を受けられる入れ物で受ける
    size_t cap = s->type == SOCK_DGRAM && total < 1472 ? 1472 : total;
    char *buf = malloc(cap ? cap : 1);
    if (!buf)
        return sock_fail(ENOBUFS);
    int ttl = 64;
    socklen_t namelen = msg->msg_namelen;
    ssize_t n = s->type == SOCK_DGRAM
                    ? dgram_recv(s, buf, cap, flags, msg->msg_name, msg->msg_name ? &namelen : nullptr, &ttl)
                    : recvfrom(fd, buf, total, flags, msg->msg_name, msg->msg_name ? &namelen : nullptr);
    if (n < 0) {
        int e = errno;
        free(buf);
        errno = e;
        return -1;
    }
    msg->msg_flags = 0;
    msg->msg_namelen = msg->msg_name ? namelen : 0;
    size_t give = (size_t)n < total ? (size_t)n : total, k = 0;
    for (size_t i = 0; i < msg->msg_iovlen && k < give; i++) {
        size_t c = msg->msg_iov[i].iov_len < give - k ? msg->msg_iov[i].iov_len : give - k;
        memcpy(msg->msg_iov[i].iov_base, buf + k, c);
        k += c;
    }
    free(buf);
    if ((size_t)n > total) {
        msg->msg_flags |= MSG_TRUNC;
        if (!(flags & MSG_TRUNC))
            n = (ssize_t)total;
    }
    size_t used = 0;
    if (s->recvttl && s->type == SOCK_DGRAM) {
        if (msg->msg_control && msg->msg_controllen >= CMSG_SPACE(sizeof(int))) {
            struct cmsghdr *c = msg->msg_control;
            c->cmsg_len = CMSG_LEN(sizeof(int));
            c->cmsg_level = s->family == AF_INET6 ? IPPROTO_IPV6 : SOL_IP;
            c->cmsg_type = s->family == AF_INET6 ? IPV6_HOPLIMIT : IP_TTL;
            memcpy(CMSG_DATA(c), &ttl, sizeof(int));
            used = CMSG_SPACE(sizeof(int));
        } else {
            msg->msg_flags |= MSG_CTRUNC;
        }
    }
    msg->msg_controllen = used;
    return n;
}

ssize_t socket_read(int fd, void *buf, size_t len)
{
    return recv(fd, buf, len, 0);
}

ssize_t socket_write(int fd, const void *buf, size_t len)
{
    return send(fd, buf, len, 0);
}
