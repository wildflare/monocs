// IPv6 の試験（2026-12-22）。Linux（gcc・glibc）と Monocs で同じ出力になること（tools/test/ipv6/run.sh）。
// ::1 で TCP・UDP・ping、AF_INET6 の口で IPv4（::ffff:a.b.c.d）、アドレスの文字列、getaddrinfo・getnameinfo
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/icmp6.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define PORT 47126
#define BIG (1024 * 1024)

static unsigned char *bigbuf;

// strerror の文は C ライブラリで違うので、名前で比べる
static const char *ename(int e)
{
    static const struct { int e; const char *n; } t[] = {
        {EAGAIN, "EAGAIN"}, {EINVAL, "EINVAL"}, {ENOTCONN, "ENOTCONN"}, {ECONNREFUSED, "ECONNREFUSED"},
        {EINPROGRESS, "EINPROGRESS"}, {EAFNOSUPPORT, "EAFNOSUPPORT"}, {EPROTONOSUPPORT, "EPROTONOSUPPORT"},
        {ENETUNREACH, "ENETUNREACH"}, {ENOPROTOOPT, "ENOPROTOOPT"}, {ENOSPC, "ENOSPC"}, {EADDRINUSE, "EADDRINUSE"},
        {ETIMEDOUT, "ETIMEDOUT"}, {EPIPE, "EPIPE"}, {EBADF, "EBADF"},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++)
        if (t[i].e == e)
            return t[i].n;
    static char b[24];
    snprintf(b, sizeof b, "errno %d", e);
    return b;
}

static struct sockaddr_in6 v6(const char *ip, int port)
{
    struct sockaddr_in6 a = {.sin6_family = AF_INET6, .sin6_port = htons((unsigned short)port)};
    if (inet_pton(AF_INET6, ip, &a.sin6_addr) != 1)
        printf("bad address %s\n", ip);
    return a;
}

static struct sockaddr_in v4(const char *ip, int port)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((unsigned short)port)};
    inet_pton(AF_INET, ip, &a.sin_addr);
    return a;
}

static const char *text(const void *sa)
{
    static char buf[4][80];
    static int k;
    char *b = buf[k++ & 3], ip[INET6_ADDRSTRLEN] = "";
    const struct sockaddr_in6 *a6 = sa;
    const struct sockaddr_in *a4 = sa;
    if (a6->sin6_family == AF_INET6)
        inet_ntop(AF_INET6, &a6->sin6_addr, ip, sizeof ip);
    else
        inet_ntop(AF_INET, &a4->sin_addr, ip, sizeof ip);
    int port = ntohs(a4->sin_port);
    snprintf(b, 80, "%s%s scope %d", ip, port == PORT ? ":PORT" : port ? ":n" : ":0",
             a6->sin6_family == AF_INET6 ? (int)a6->sin6_scope_id : -1);
    return b;
}

static void names(const char *what, int fd)
{
    struct sockaddr_storage a = {0}, b = {0};
    socklen_t l = sizeof a, m = sizeof b;
    int r = getsockname(fd, (struct sockaddr *)&a, &l);
    printf("%s: local %d %s len %d", what, r, text(&a), (int)l);
    r = getpeername(fd, (struct sockaddr *)&b, &m);
    if (r)
        printf(", peer %s\n", ename(errno));
    else
        printf(", peer %s len %d\n", text(&b), (int)m);
}

static int listener(int family, const void *sa, socklen_t len, int v6only)
{
    int s = socket(family, SOCK_STREAM, 0), on = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    if (v6only >= 0 && setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof v6only))
        printf("V6ONLY %s\n", ename(errno));
    if (bind(s, sa, len) || listen(s, 4))
        printf("listen failed %s\n", ename(errno));
    return s;
}

// つないで 1 行やりとりする
static void talk(const char *what, int ls, const void *sa, socklen_t len)
{
    int c = socket(((const struct sockaddr *)sa)->sa_family, SOCK_STREAM, 0);
    int r = connect(c, sa, len);
    if (r) {
        printf("%s: connect %s\n", what, ename(errno));
        close(c);
        return;
    }
    struct sockaddr_storage pa = {0};
    socklen_t pl = sizeof pa;
    int s = accept(ls, (struct sockaddr *)&pa, &pl);
    printf("%s: accepted from %s len %d\n", what, text(&pa), (int)pl);
    names("  server", s);
    names("  client", c);
    char b[16] = {0};
    write(c, "hello", 5);
    read(s, b, sizeof b - 1);
    write(s, b, 5);
    memset(b, 0, sizeof b);
    read(c, b, sizeof b - 1);
    printf("  got %s\n", b);
    close(c);
    close(s);
}

static void *big_client(void *arg)
{
    (void)arg;
    int c = socket(AF_INET6, SOCK_STREAM, 0);
    struct sockaddr_in6 a = v6("::1", PORT);
    if (connect(c, (struct sockaddr *)&a, sizeof a))
        printf("connect failed %s\n", ename(errno));
    for (size_t off = 0; off < BIG;) {
        ssize_t n = send(c, bigbuf + off, BIG - off > 7000 ? 7000 : BIG - off, 0);
        if (n <= 0)
            break;
        off += (size_t)n;
    }
    shutdown(c, SHUT_WR);
    unsigned char *back = malloc(BIG);
    size_t got = 0;
    ssize_t n;
    while ((n = recv(c, back + got, BIG - got, 0)) > 0)
        got += (size_t)n;
    printf("big: client got %zu same %d\n", got, got == BIG && !memcmp(back, bigbuf, BIG));
    free(back);
    close(c);
    return NULL;
}

static void gai(const char *what, const char *node, const char *serv, int flags, int family, int type)
{
    struct addrinfo h = {.ai_flags = flags, .ai_family = family, .ai_socktype = type}, *ai = NULL;
    int e = getaddrinfo(node, serv, &h, &ai);
    printf("gai %s:", what);
    if (e)
        printf(" %s", gai_strerror(e));
    for (struct addrinfo *p = ai; p; p = p->ai_next)
        printf(" [%d %d %d %d %s]", p->ai_family, p->ai_socktype, p->ai_protocol, (int)p->ai_addrlen, text(p->ai_addr));
    printf("\n");
    if (ai)
        freeaddrinfo(ai);
}

static void gni(const void *sa, socklen_t len, socklen_t hostlen)
{
    char h[NI_MAXHOST] = "", s[NI_MAXSERV] = "";
    int e = getnameinfo(sa, len, h, hostlen, s, sizeof s, NI_NUMERICHOST | NI_NUMERICSERV);
    printf("gni: %s %s %s\n", e ? gai_strerror(e) : "ok", e ? "" : h, e ? "" : s);
}

static void err(const char *what, int r)
{
    printf("%s: %d %s\n", what, r < 0 ? -1 : 0, r < 0 ? ename(errno) : "");
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    bigbuf = malloc(BIG);
    for (int i = 0; i < BIG; i++)
        bigbuf[i] = (unsigned char)(i * 7 + (i >> 9));

    // 1. TCP ::1 と、1MB の往復
    struct sockaddr_in6 a = v6("::1", PORT), any = v6("::", PORT);
    struct sockaddr_in a4 = v4("127.0.0.1", PORT);
    int ls = listener(AF_INET6, &a, sizeof a, -1);
    names("listen ::1", ls);
    talk("::1", ls, &a, sizeof a);
    talk("127.0.0.1 to ::1", ls, &a4, sizeof a4);
    talk("connect to ::", ls, &any, sizeof any);
    pthread_t th;
    pthread_create(&th, NULL, big_client, NULL);
    int s = accept(ls, NULL, NULL);
    unsigned char *in = malloc(BIG);
    size_t total = 0;
    ssize_t n;
    while (total < BIG && (n = recv(s, in + total, BIG - total, 0)) > 0)
        total += (size_t)n;
    for (size_t k = 0; k < total;) {
        ssize_t w = send(s, in + k, total - k, 0);
        if (w <= 0)
            break;
        k += (size_t)w;
    }
    printf("big: server got %zu\n", total);
    close(s);
    pthread_join(th, NULL);
    close(ls);
    talk("refused", -1, &a, sizeof a);

    // 2. :: で待つと IPv4 も（::ffff:127.0.0.1）。IPV6_V6ONLY なら IPv6 だけ
    ls = listener(AF_INET6, &any, sizeof any, 0);
    names("listen ::", ls);
    talk("dual, ::1", ls, &a, sizeof a);
    talk("dual, 127.0.0.1", ls, &a4, sizeof a4);
    struct sockaddr_in6 m = v6("::ffff:127.0.0.1", PORT);
    talk("dual, ::ffff:127.0.0.1", ls, &m, sizeof m);
    close(ls);
    ls = listener(AF_INET6, &any, sizeof any, 1);
    talk("v6only, ::1", ls, &a, sizeof a);
    talk("v6only, 127.0.0.1", ls, &a4, sizeof a4);
    close(ls);
    // IPv4 の待ち受けに、AF_INET6 の口から
    ls = listener(AF_INET, &a4, sizeof a4, -1);
    talk("v4 server, ::ffff:127.0.0.1", ls, &m, sizeof m);
    close(ls);

    // 同じポート: 両方で待つ口と、0.0.0.0・IPv6 だけの :: はぶつかる。0.0.0.0 と IPv6 だけの :: は一緒に待てる
    struct sockaddr_in any4 = v4("0.0.0.0", PORT);
    ls = listener(AF_INET6, &any, sizeof any, 0);
    printf("dual then 0.0.0.0: ");
    close(listener(AF_INET, &any4, sizeof any4, -1));
    printf("dual then v6only: ");
    close(listener(AF_INET6, &any, sizeof any, 1));
    close(ls);
    ls = listener(AF_INET, &any4, sizeof any4, -1);
    printf("0.0.0.0 then dual: ");
    close(listener(AF_INET6, &any, sizeof any, 0));
    printf("0.0.0.0 then v6only: ");
    int l6 = listener(AF_INET6, &any, sizeof any, 1);
    printf("ok\n");
    talk("both, ::1", l6, &a, sizeof a);
    talk("both, 127.0.0.1", ls, &a4, sizeof a4);
    close(l6);
    close(ls);

    // 3. 待たない connect
    ls = listener(AF_INET6, &any, sizeof any, 0);
    int c = socket(AF_INET6, SOCK_STREAM | SOCK_NONBLOCK, 0);
    err("nonblock connect", connect(c, (struct sockaddr *)&a, sizeof a));
    struct pollfd p = {.fd = c, .events = POLLOUT};
    printf("poll %d out %d\n", poll(&p, 1, 2000), (p.revents & POLLOUT) != 0);
    close(c);
    close(ls);

    // 4. UDP。両方で待つ口に IPv6・IPv4 から
    int u = socket(AF_INET6, SOCK_DGRAM, 0), on = 1, off = 0;
    err("udp bind", bind(u, (struct sockaddr *)&any, sizeof any));
    err("V6ONLY after bind", setsockopt(u, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof on));
    int u6 = socket(AF_INET6, SOCK_DGRAM, 0), u4 = socket(AF_INET, SOCK_DGRAM, 0);
    struct { int fd; const void *to; socklen_t len; const char *msg; } tx[] = {
        {u6, &a, sizeof a, "six"}, {u4, &a4, sizeof a4, "four"}, {u6, &m, sizeof m, "mapped"},
        {u6, &a4, sizeof a4, "sockaddr_in"},
    };
    for (int i = 0; i < 4; i++) {
        char b[32] = {0};
        struct sockaddr_storage from = {0};
        socklen_t fl = sizeof from;
        n = sendto(tx[i].fd, tx[i].msg, strlen(tx[i].msg), 0, tx[i].to, tx[i].len);
        if (n < 0) {
            printf("udp %s: %s\n", tx[i].msg, ename(errno));
            continue;
        }
        struct pollfd q = {.fd = u, .events = POLLIN};
        poll(&q, 1, 2000);
        n = recvfrom(u, b, sizeof b - 1, MSG_DONTWAIT, (struct sockaddr *)&from, &fl);
        printf("udp got %zd %s from %s len %d\n", n, b, text(&from), (int)fl);
        sendto(u, "back", 4, 0, (struct sockaddr *)&from, fl);
        q.fd = tx[i].fd;
        poll(&q, 1, 2000);
        memset(b, 0, sizeof b);
        fl = sizeof from;
        n = recvfrom(tx[i].fd, b, sizeof b - 1, MSG_DONTWAIT, (struct sockaddr *)&from, &fl);
        printf("  reply %zd %s from %s\n", n, b, text(&from));
    }
    err("udp connect", connect(u6, (struct sockaddr *)&a, sizeof a));
    printf("udp send %zd\n", send(u6, "x", 1, 0));
    close(u);
    close(u6);

    // 5. 誤り
    c = socket(AF_INET6, SOCK_STREAM, 0);
    err("connect6 sockaddr_in", connect(c, (struct sockaddr *)&a4, sizeof a4));
    err("connect6 sockaddr_in long", connect(c, (struct sockaddr *)&a4, sizeof a));
    err("bind6 sockaddr_in", bind(c, (struct sockaddr *)&a4, sizeof a4));
    err("bind6 short", bind(c, (struct sockaddr *)&a, 16));
    struct sockaddr_in6 ll = v6("fe80::1", PORT);
    err("connect fe80 without scope", connect(c, (struct sockaddr *)&ll, sizeof ll));
    close(c);
    c = socket(AF_INET, SOCK_STREAM, 0);
    err("connect4 sockaddr_in6", connect(c, (struct sockaddr *)&a, sizeof a));
    err("bind4 sockaddr_in6", bind(c, (struct sockaddr *)&a, sizeof a));
    err("V6ONLY on AF_INET", setsockopt(c, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof on));
    close(c);
    err("icmp in inet6", socket(AF_INET6, SOCK_DGRAM, IPPROTO_ICMP));
    err("udp proto on stream", socket(AF_INET6, SOCK_STREAM, IPPROTO_UDP));
    c = socket(AF_INET6, SOCK_STREAM, 0);
    setsockopt(c, IPPROTO_IPV6, IPV6_V6ONLY, &on, sizeof on);
    err("v6only to mapped", connect(c, (struct sockaddr *)&m, sizeof m));
    setsockopt(c, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof off);
    int v = -1;
    socklen_t vl = sizeof v;
    getsockopt(c, IPPROTO_IPV6, IPV6_V6ONLY, &v, &vl);
    printf("V6ONLY %d len %d", v, (int)vl);
    getsockopt(c, IPPROTO_IPV6, IPV6_UNICAST_HOPS, &v, &vl);
    printf(", hops %d", v);
    int hops = 33;
    setsockopt(c, IPPROTO_IPV6, IPV6_UNICAST_HOPS, &hops, sizeof hops);
    getsockopt(c, IPPROTO_IPV6, IPV6_UNICAST_HOPS, &v, &vl);
    printf(" -> %d\n", v);
    hops = 256;
    err("hops 256", setsockopt(c, IPPROTO_IPV6, IPV6_UNICAST_HOPS, &hops, sizeof hops));
    names("new socket", c);
    close(c);

    // 6. ping
    int i6 = socket(AF_INET6, SOCK_DGRAM, IPPROTO_ICMPV6);
    setsockopt(i6, IPPROTO_IPV6, IPV6_RECVHOPLIMIT, &on, sizeof on);
    struct { struct icmp6_hdr h; char data[16]; } e = {.h = {.icmp6_type = ICMP6_ECHO_REQUEST}, .data = "ping data"}, r = {0};
    e.h.icmp6_seq = htons(7);
    struct sockaddr_in6 to = v6("::1", 0), from = {0};
    printf("ping sent %zd\n", sendto(i6, &e, sizeof e, 0, (struct sockaddr *)&to, sizeof to));
    struct pollfd q = {.fd = i6, .events = POLLIN};
    printf("poll %d\n", poll(&q, 1, 2000));
    char ctl[256];
    struct iovec iov = {&r, sizeof r};
    struct msghdr mh = {.msg_name = &from, .msg_namelen = sizeof from, .msg_iov = &iov, .msg_iovlen = 1,
                        .msg_control = ctl, .msg_controllen = sizeof ctl};
    n = recvmsg(i6, &mh, MSG_DONTWAIT);
    printf("reply %zd type %d seq %d data %s from %s\n", n, r.h.icmp6_type, ntohs(r.h.icmp6_seq), r.data, text(&from));
    for (struct cmsghdr *cm = CMSG_FIRSTHDR(&mh); cm; cm = CMSG_NXTHDR(&mh, cm))
        if (cm->cmsg_level == IPPROTO_IPV6 && cm->cmsg_type == IPV6_HOPLIMIT)
            printf("hop limit %d\n", *(int *)CMSG_DATA(cm));
    e.h.icmp6_type = ICMP6_ECHO_REPLY;
    err("ping send a reply", (int)sendto(i6, &e, sizeof e, 0, (struct sockaddr *)&to, sizeof to));
    close(i6);

    // 7. アドレスの文字列
    static const char *const texts[] = {"::", "::1", "2001:db8::1", "1:0:0:2:0:0:0:3", "::ffff:1.2.3.4", "::1.2.3.4",
                                        "1:2:3:4:5:6:7::", "fe80::1%lo", "1::2::3", "12345::", "", "1.2.3.4"};
    for (size_t i = 0; i < sizeof texts / sizeof texts[0]; i++) {
        struct in6_addr x;
        char b[INET6_ADDRSTRLEN];
        int ok = inet_pton(AF_INET6, texts[i], &x);
        printf("pton \"%s\" %d %s\n", texts[i], ok, ok == 1 ? inet_ntop(AF_INET6, &x, b, sizeof b) : "");
    }
    char small[8];
    errno = 0;
    printf("ntop small %d %s\n", inet_ntop(AF_INET6, &m.sin6_addr, small, sizeof small) != NULL, ename(errno));
    printf("macros %d%d%d%d%d%d %d\n", IN6_IS_ADDR_LOOPBACK(&in6addr_loopback), IN6_IS_ADDR_UNSPECIFIED(&in6addr_any),
           IN6_IS_ADDR_V4MAPPED(&m.sin6_addr), IN6_IS_ADDR_LINKLOCAL(&ll.sin6_addr), IN6_IS_ADDR_MULTICAST(&ll.sin6_addr),
           IN6_ARE_ADDR_EQUAL(&a.sin6_addr, &in6addr_loopback), (int)sizeof(struct sockaddr_in6));

    // 8. getaddrinfo・getnameinfo
    gai("null", NULL, "80", 0, AF_UNSPEC, SOCK_STREAM);
    gai("null passive", NULL, "80", AI_PASSIVE, AF_UNSPEC, SOCK_STREAM);
    gai("null passive v6", NULL, "80", AI_PASSIVE, AF_INET6, SOCK_STREAM);
    gai("::1", "::1", "80", 0, AF_UNSPEC, 0);
    gai("::1 v4", "::1", "80", 0, AF_INET, SOCK_STREAM);
    gai("1.2.3.4 v6", "1.2.3.4", "80", 0, AF_INET6, SOCK_STREAM);
    gai("1.2.3.4 v6 mapped", "1.2.3.4", "80", AI_V4MAPPED, AF_INET6, SOCK_STREAM);
    gai("::ffff:1.2.3.4 v4", "::ffff:1.2.3.4", "80", 0, AF_INET, SOCK_STREAM);
    gai("::1 v6 mapped", "::1", "80", AI_V4MAPPED, AF_INET6, SOCK_STREAM);
    gai("fe80::1%lo", "fe80::1%lo", "80", 0, AF_UNSPEC, SOCK_STREAM);
    gai("fe80::1%1", "fe80::1%1", "80", 0, AF_UNSPEC, SOCK_STREAM);
    gai("fe80::1%nothing", "fe80::1%nothing", "80", AI_NUMERICHOST, AF_UNSPEC, SOCK_STREAM);
    gai("localhost v6", "localhost", "80", 0, AF_INET6, SOCK_STREAM);
    gai("localhost", "localhost", "80", 0, AF_UNSPEC, SOCK_STREAM);
    gai("name numeric", "example", "80", AI_NUMERICHOST, AF_INET6, SOCK_STREAM);
    ll.sin6_scope_id = if_nametoindex("lo");
    gni(&a, sizeof a, NI_MAXHOST);
    gni(&ll, sizeof ll, NI_MAXHOST);
    gni(&m, sizeof m, NI_MAXHOST);
    gni(&m, sizeof m, 8);
    gni(&a, 16, NI_MAXHOST);
    struct hostent *he = gethostbyname2("::1", AF_INET6);
    printf("gethostbyname2 %d %d\n", he ? he->h_addrtype : -1, he ? he->h_length : -1);
    printf("done\n");
    return 0;
}
