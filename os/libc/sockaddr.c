// ソケットのアドレス: struct sockaddr と中の形（net_addr）の変換、getsockname・getpeername

#define _DEFAULT_SOURCE
#include <errno.h>
#include <string.h>
#include "../net/tcp_api.h"
#include "../net/udp_api.h"
#include "pipe_os.h"
#include "socket_int.h"

// ---- アドレス ----

// addr（sockaddr_in・sockaddr_in6）を a と port に。0 か errno（どれを返すかは Linux と同じ）
int sock_get_addr(const Sock *s, const struct sockaddr *addr, socklen_t len, net_addr *a, int *port)
{
    memset(a, 0, sizeof *a);
    if (!addr || len < sizeof(sa_family_t))
        return EINVAL;
    if (addr->sa_family == AF_INET && (s->family == AF_INET || s->type == SOCK_DGRAM)) {    // UDP の AF_INET6 は IPv4 の形も
        if (len < sizeof(struct sockaddr_in))
            return EINVAL;
        const struct sockaddr_in *in = (const struct sockaddr_in *)addr;
        a->family = 4;
        memcpy(a->b, &in->sin_addr, 4);
        *port = ntohs(in->sin_port);
        return s->v6only || (s->family == AF_INET6 && s->icmp) ? ENETUNREACH : 0;
    }
    if (s->family == AF_INET)
        return addr->sa_family == AF_INET ? EINVAL : EAFNOSUPPORT;
    if (len < 24)       // sin6_scope_id のない古い形まで受ける（Linux の SIN6_LEN_RFC2133）
        return EINVAL;
    if (addr->sa_family != AF_INET6)
        return EAFNOSUPPORT;
    struct sockaddr_in6 in6 = {0};
    memcpy(&in6, addr, len < sizeof in6 ? len : sizeof in6);
    *port = ntohs(in6.sin6_port);
    if (IN6_IS_ADDR_V4MAPPED(&in6.sin6_addr)) {
        a->family = 4;
        memcpy(a->b, &in6.sin6_addr.s6_addr[12], 4);
        return s->v6only || s->icmp ? ENETUNREACH : 0;
    }
    a->family = 6;
    memcpy(a->b, &in6.sin6_addr, 16);
    if (IN6_IS_ADDR_LINKLOCAL(&in6.sin6_addr) || IN6_IS_ADDR_MC_LINKLOCAL(&in6.sin6_addr)) {
        a->scope = in6.sin6_scope_id;
        if (!a->scope)
            return EINVAL;      // どの口かわからない
    }
    return 0;
}

// つなぐ・送る相手。:: は自分（::1。Linux と同じ）
int sock_get_peer(const Sock *s, const struct sockaddr *addr, socklen_t len, net_addr *a, int *port)
{
    int e = sock_get_addr(s, addr, len, a, port);
    if (!e && a->family == 6 && IN6_IS_ADDR_UNSPECIFIED(a->b))
        a->b[15] = 1;
    return e;
}

bool sock_addr_eq(const net_addr *a, const net_addr *b)
{
    return a->family == b->family && a->scope == b->scope && !memcmp(a->b, b->b, sizeof a->b);
}

// a（family 0 は 0.0.0.0・::）と port を addr に、ソケットの形で（*len は書ける大きさ。切り詰めて、本当の大きさを返す。
// POSIX と同じ）
void sock_put_addr(int family, struct sockaddr *addr, socklen_t *len, const net_addr *a, int port)
{
    if (!addr || !len)
        return;
    union {
        struct sockaddr_in in;
        struct sockaddr_in6 in6;
    } u;
    memset(&u, 0, sizeof u);    // = {0} では、最初のメンバー（in）の後ろが 0 とは限らない
    socklen_t size;
    if (family == AF_INET6) {
        u.in6.sin6_family = AF_INET6;
        u.in6.sin6_port = htons((uint16_t)port);
        if (a->family == 4) {       // ::ffff:a.b.c.d
            u.in6.sin6_addr.s6_addr[10] = u.in6.sin6_addr.s6_addr[11] = 0xff;
            memcpy(&u.in6.sin6_addr.s6_addr[12], a->b, 4);
        } else {
            memcpy(&u.in6.sin6_addr, a->b, 16);
            u.in6.sin6_scope_id = a->scope;
        }
        size = sizeof u.in6;
    } else {
        u.in.sin_family = AF_INET;
        u.in.sin_port = htons((uint16_t)port);
        memcpy(&u.in.sin_addr, a->b, 4);
        size = sizeof u.in;
    }
    memcpy(addr, &u, *len < size ? *len : size);
    *len = size;
}

int getsockname(int fd, struct sockaddr *restrict addr, socklen_t *restrict len)
{
    if (pipe_is_sock(fd))
        return pipe_unix_name(fd, addr, len, false);
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    net_addr ip = {0};
    int port = 0;
    bool ok = s->h >= 0 && !s->icmp &&
              (s->type == SOCK_STREAM ? tcp_api_local(s->h, &ip, &port) : udp_api_local(s->h, &ip, &port)) == 0;
    if (s->icmp && s->h >= 0) {     // ping のソケット: ポートの代わりに ICMP の識別子（Linux と同じ）
        ok = true;
        ip = s->bind_ip;
        port = icmp_api_id(s->h);
    }
    if (!ok && s->bound) {
        ip = s->bind_ip;
        port = s->bind_port;
    }
    sock_put_addr(s->family, addr, len, &ip, port);
    return 0;
}

int getpeername(int fd, struct sockaddr *restrict addr, socklen_t *restrict len)
{
    if (pipe_is_sock(fd))
        return pipe_unix_name(fd, addr, len, true);
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    net_addr ip = {0};
    int port = 0;
    if (s->type == SOCK_DGRAM) {
        if (!s->has_peer)
            return sock_fail(ENOTCONN);
        ip = s->peer_ip;
        port = s->peer_port;
    } else {
        sock_update_connecting(s);
        if (s->state != S_CONNECTED || tcp_api_peer_na(s->h, &ip, &port) != 0)
            return sock_fail(ENOTCONN);
    }
    sock_put_addr(s->family, addr, len, &ip, port);
    return 0;
}
