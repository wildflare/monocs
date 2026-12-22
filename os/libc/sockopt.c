// ソケットのオプション: setsockopt・getsockopt

#define _DEFAULT_SOURCE
#include <errno.h>
#include <string.h>
#include "../api/include/netinet/tcp.h"
#include "pipe_os.h"
#include "socket_int.h"

// ---- アドレスとオプション ----

// AF_UNIX の口のオプション: 読み書きの大きさ・種類・エラーだけ（ほかは受け付けて何もしない）
static int unix_opt(int fd, int name, void *restrict val, socklen_t *restrict len)
{
    if (!val || !len)
        return sock_fail(EFAULT);
    int v;
    switch (name) {
    case SO_TYPE: v = SOCK_STREAM; break;
    case SO_ERROR: v = 0; break;
    case SO_RCVBUF: case SO_SNDBUF: v = 65536; break;
    case SO_ACCEPTCONN: v = pipe_unix_listening(fd); break;
    default: return sock_fail(ENOPROTOOPT);
    }
    memcpy(val, &v, *len < sizeof v ? *len : sizeof v);
    *len = sizeof v;
    return 0;
}

static int timeval_ms(const void *val, socklen_t len)
{
    if (len < sizeof(struct timeval))
        return -2;
    const struct timeval *tv = val;
    if (tv->tv_sec == 0 && tv->tv_usec == 0)
        return -1;      // 0 は「いつまでも」（Linux と同じ）
    long long ms = (long long)tv->tv_sec * 1000 + (tv->tv_usec + 999) / 1000;
    return ms > 0x7fffffff ? 0x7fffffff : (int)ms;
}

static int int_opt(const void *val, socklen_t len)
{
    return val && len >= sizeof(int) ? *(const int *)val : 0;
}

int setsockopt(int fd, int level, int name, const void *val, socklen_t len)
{
    if (pipe_is_sock(fd))
        return level == SOL_SOCKET ? 0 : sock_fail(ENOPROTOOPT);
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    if (level == SOL_SOCKET) {
        switch (name) {
        case SO_RCVTIMEO:
        case SO_SNDTIMEO: {
            int ms = timeval_ms(val, len);
            if (ms == -2)
                return sock_fail(EINVAL);
            if (name == SO_RCVTIMEO)
                s->rcvtimeo = ms;
            else
                s->sndtimeo = ms;
            return 0;
        }
        case SO_REUSEADDR: s->reuseaddr = int_opt(val, len) != 0; return 0;    // いつも再利用できる
        case SO_KEEPALIVE: s->keepalive = int_opt(val, len) != 0; return 0;
        case SO_BROADCAST: s->broadcast = int_opt(val, len) != 0; return 0;
        case SO_REUSEPORT: s->reuseport = int_opt(val, len) != 0; return 0;
        case SO_LINGER: case SO_RCVBUF: case SO_SNDBUF: case SO_DEBUG:
        case SO_OOBINLINE: case SO_DONTROUTE: case SO_RCVLOWAT: case SO_SNDLOWAT:
            return 0;   // 受け取るだけ
        default:
            return sock_fail(ENOPROTOOPT);
        }
    }
    if (level == IPPROTO_TCP && s->type == SOCK_STREAM) {
        switch (name) {
        case TCP_NODELAY: case TCP_MAXSEG: case TCP_CORK: case TCP_KEEPIDLE: case TCP_KEEPINTVL: case TCP_KEEPCNT:
            return 0;   // Monocs の TCP はいつも Nagle を使わない（TCP_NODELAY と同じ）
        default:
            return sock_fail(ENOPROTOOPT);
        }
    }
    if (level == IPPROTO_IPV6 && s->family == AF_INET6) {
        int v = int_opt(val, len);
        if (len < sizeof(int))
            return sock_fail(EINVAL);
        switch (name) {
        case IPV6_V6ONLY:
            if (s->bound || s->h >= 0)
                return sock_fail(EINVAL);
            s->v6only = v != 0;
            return 0;
        case IPV6_UNICAST_HOPS:
            if (v < -1 || v > 255)
                return sock_fail(EINVAL);
            s->ttl = v < 0 ? 0 : v;
            return 0;
        case IPV6_RECVHOPLIMIT: s->recvttl = v != 0; return 0;
        case IPV6_TCLASS: case IPV6_RECVERR: case IPV6_MTU_DISCOVER: return 0;      // 受け取るだけ
        default: return sock_fail(ENOPROTOOPT);      // マルチキャストなど
        }
    }
    if (level == IPPROTO_IP && name == IP_TTL) {
        int v = int_opt(val, len);
        if (v < -1 || v == 0 || v > 255)
            return sock_fail(EINVAL);
        s->ttl = v < 0 ? 0 : v;
        return 0;
    }
    if (level == IPPROTO_IP && name == IP_RECVTTL) {
        s->recvttl = int_opt(val, len) != 0;
        return 0;
    }
    if (level == IPPROTO_IP && name == IP_TOS)
        return 0;
    return sock_fail(ENOPROTOOPT);   // マルチキャストなど
}

int getsockopt(int fd, int level, int name, void *restrict val, socklen_t *restrict len)
{
    if (pipe_is_sock(fd))
        return level == SOL_SOCKET ? unix_opt(fd, name, val, len) : sock_fail(ENOPROTOOPT);
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    if (!val || !len)
        return sock_fail(EFAULT);
    int v;
    if (level == SOL_SOCKET && (name == SO_RCVTIMEO || name == SO_SNDTIMEO)) {
        int ms = name == SO_RCVTIMEO ? s->rcvtimeo : s->sndtimeo;
        struct timeval tv = {0};
        if (ms > 0)
            tv = (struct timeval){ms / 1000, (ms % 1000) * 1000};
        memcpy(val, &tv, *len < sizeof tv ? *len : sizeof tv);
        *len = sizeof tv;
        return 0;
    }
    if (level == SOL_SOCKET) {
        switch (name) {
        case SO_ERROR:
            sock_update_connecting(s);
            v = s->so_error;
            s->so_error = 0;
            break;
        case SO_TYPE: v = s->type; break;
        case SO_ACCEPTCONN: v = s->state == S_LISTEN; break;
        case SO_REUSEADDR: v = s->reuseaddr; break;
        case SO_REUSEPORT: v = s->reuseport; break;
        case SO_KEEPALIVE: v = s->keepalive; break;
        case SO_BROADCAST: v = s->broadcast; break;
        case SO_RCVBUF: case SO_SNDBUF: v = 65536; break;
        default: return sock_fail(ENOPROTOOPT);
        }
    } else if (level == IPPROTO_TCP && name == TCP_NODELAY) {
        v = 1;
    } else if (level == IPPROTO_IP && name == IP_TTL) {
        v = s->ttl ? s->ttl : 64;
    } else if (level == IPPROTO_IP && name == IP_RECVTTL) {
        v = s->recvttl;
    } else if (level == IPPROTO_IPV6 && s->family == AF_INET6 && name == IPV6_V6ONLY) {
        v = s->v6only;
    } else if (level == IPPROTO_IPV6 && s->family == AF_INET6 && name == IPV6_UNICAST_HOPS) {
        v = s->ttl ? s->ttl : 64;
    } else if (level == IPPROTO_IPV6 && s->family == AF_INET6 && name == IPV6_RECVHOPLIMIT) {
        v = s->recvttl;
    } else {
        return sock_fail(ENOPROTOOPT);
    }
    memcpy(val, &v, *len < sizeof v ? *len : sizeof v);
    *len = sizeof v;
    return 0;
}
