// 名前からアドレス: getaddrinfo freeaddrinfo gai_strerror getnameinfo gethostbyname hstrerror と gethostname
// （2026-11-14。IPv6 は 2026-12-22）。アドレスの文字列は inet.c、サービスとプロトコルの名前は protodb.c。
// 名前は DNS で引く（os/net/dns_api.c。サーバーは内蔵 Wi-Fi の DHCP から。10 秒で諦める）。"localhost" は
// ::1 と 127.0.0.1。名前は A と AAAA を同時に引き、インターネットに出られる IPv6 のアドレスがあれば IPv6 を先に返す。
// 逆引きはしない（getnameinfo は数字の形を返す。NI_NAMEREQD なら EAI_NONAME）。
// 動きは glibc に合わせた: getaddrinfo の hints の ai_socktype が 0 なら、TCP・UDP・RAW の 3 つを返す。エラーの番号と
// 文字列も glibc と同じ

#define _DEFAULT_SOURCE
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../api/include/netdb.h"
#include "../api/include/arpa/inet.h"
#include "../api/include/net/if.h"
#include "../net/net.h"
#include "inet6.h"
#include "netdb_int.h"

// 名前から IP アドレス（os/net/dns_api.c）。dns_api.h は lwIP のヘッダー（htons などを決める）を読むので、宣言だけ
int dns_api_resolve_na(const char *name, bool want4, bool want6, net_addr out[2], int timeout_ms);

const struct in6_addr in6addr_any = IN6ADDR_ANY_INIT;
const struct in6_addr in6addr_loopback = IN6ADDR_LOOPBACK_INIT;

int h_errno;

#define RESOLVE_MS 10000

int gethostname(char *name, size_t len)
{
    const char *host = net_hostname();      // /etc/hostname、なければ monocs（os/net/net.c）
    size_t n = strlen(host) + 1;
    if (len < n) {
        errno = ENAMETOOLONG;
        return -1;
    }
    memcpy(name, host, n);
    return 0;
}

// "fe80::1%wlan0"・"fe80::1%3"（glibc と同じく、口の名前か番号）
static bool parse_v6_scope(const char *name, net_addr *a)
{
    char buf[INET6_ADDRSTRLEN];
    const char *pct = strchr(name, '%');
    size_t n = pct ? (size_t)(pct - name) : strlen(name);
    if (n >= sizeof buf)
        return false;
    memcpy(buf, name, n);
    buf[n] = '\0';
    *a = (net_addr){.family = 6};
    if (!inet6_parse(buf, a->b))
        return false;
    if (pct) {
        bool link = IN6_IS_ADDR_LINKLOCAL(a->b) || IN6_IS_ADDR_MC_LINKLOCAL(a->b);
        a->scope = link ? if_nametoindex(pct + 1) : 0;
        if (!a->scope) {
            char *end;
            unsigned long v = strtoul(pct + 1, &end, 10);
            if (!isdigit((unsigned char)pct[1]) || *end || v > 0xffffffffUL)
                return false;
            a->scope = (uint32_t)v;
        }
    }
    return true;
}

static net_addr v4_addr(uint32_t host_order)
{
    net_addr a = {.family = 4};
    uint32_t n = htonl(host_order);
    memcpy(a.b, &n, 4);
    return a;
}

static const net_addr loopback6 = {.family = 6, .b = {[15] = 1}};

// name を want4・want6 のアドレスに（out に 2 つまで、使うとよい順）。引けた数か EAI_*
static int lookup(const char *name, bool numeric_only, bool want4, bool want6, net_addr out[2])
{
    struct in_addr in;
    if (inet_aton(name, &in)) {
        out[0] = v4_addr(ntohl(in.s_addr));
        return want4 ? 1 : EAI_ADDRFAMILY;
    }
    if (parse_v6_scope(name, &out[0])) {
        if (!want6 && IN6_IS_ADDR_V4MAPPED(out[0].b)) {
            memcpy(&in, out[0].b + 12, 4);
            out[0] = v4_addr(ntohl(in.s_addr));
            return 1;
        }
        return want6 ? 1 : EAI_ADDRFAMILY;
    }
    if (numeric_only || !*name)
        return EAI_NONAME;
    int n = 0;
    if (!strcmp(name, "localhost")) {
        if (want6)
            out[n++] = loopback6;
        if (want4)
            out[n++] = v4_addr(INADDR_LOOPBACK);
        return n;
    }
    n = dns_api_resolve_na(name, want4, want6, out, RESOLVE_MS);
    if (n == 2 && !net_has_global6()) {     // IPv6 では外に出られないので IPv4 を先に
        net_addr t = out[0];
        out[0] = out[1];
        out[1] = t;
    }
    return n ? n : EAI_NONAME;
}

// サービス（数字か名前）→ ポート。名前で指定したら *named を立てる（RAW を返さない。glibc と同じ）
static int parse_service(const char *service, int flags, int socktype, int *port, bool *named)
{
    *port = 0;
    *named = false;
    if (!service || !*service)
        return 0;
    char *end;
    unsigned long v = strtoul(service, &end, 10);
    if (*end == '\0') {
        *port = (uint16_t)v;    // glibc と同じく、範囲を調べずに下の 16 ビット
        return 0;
    }
    if (flags & AI_NUMERICSERV)
        return EAI_NONAME;
    if (socktype == SOCK_RAW || (*port = service_port(service)) < 0)
        return EAI_SERVICE;
    *named = true;
    return 0;
}

// node がないときのアドレス。AI_PASSIVE は 0.0.0.0 が先、そうでなければ ::1 が先（glibc と同じ）
static int local_addrs(int family, bool passive, net_addr addrs[2])
{
    bool want4 = family != AF_INET6, want6 = family != AF_INET;
    int n = 0;
    if (want4 && passive)
        addrs[n++] = v4_addr(INADDR_ANY);
    if (want6)
        addrs[n++] = passive ? (net_addr){.family = 6} : loopback6;
    if (want4 && !passive)
        addrs[n++] = v4_addr(INADDR_LOOPBACK);
    return n;
}

// node のアドレス（数か、負の EAI_*）。mapped は AI_V4MAPPED: IPv6 のアドレスがなければ（AI_ALL なら、あっても）
// IPv4 のアドレスを ::ffff:a.b.c.d の形で返す
static int node_addrs(const char *node, int family, int flags, bool mapped, bool have_hints, net_addr addrs[2])
{
    bool want4 = family != AF_INET6, want6 = family != AF_INET, numeric = flags & AI_NUMERICHOST;
    // AI_ADDRCONFIG（hints がないときも。glibc と同じ）: 外に出られる IPv6 のアドレスがなければ AAAA を引かない
    if (want4 && want6 && (!have_hints || (flags & AI_ADDRCONFIG)) && !strchr(node, ':') && strcmp(node, "localhost"))
        want6 = net_has_global6();
    bool also4 = mapped && ((flags & AI_ALL) || inet_aton(node, nullptr));
    int n = lookup(node, numeric, want4 || also4, want6, addrs);
    struct in6_addr lit;
    if (n < 0 && mapped && inet_pton(AF_INET6, node, &lit) != 1)
        n = lookup(node, numeric, true, false, addrs);
    return n;
}

// 答えの 1 つ。canon は ai_canonname（なければ NULL）。freeaddrinfo が 1 回の free で済むよう、ひと続きに取る
static struct addrinfo *make_info(const net_addr *a, bool v6, int port, int socktype, int protocol, const char *canon)
{
    size_t clen = canon ? strlen(canon) + 1 : 0;
    struct addrinfo *ai = calloc(1, sizeof *ai + sizeof(struct sockaddr_in6) + clen);
    if (!ai)
        return nullptr;
    ai->ai_addr = (struct sockaddr *)(ai + 1);
    if (v6) {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)(ai + 1);
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons((uint16_t)port);
        in6->sin6_scope_id = a->scope;
        if (a->family == 6) {
            memcpy(&in6->sin6_addr, a->b, 16);
        } else {
            in6->sin6_addr.s6_addr[10] = in6->sin6_addr.s6_addr[11] = 0xff;
            memcpy(&in6->sin6_addr.s6_addr[12], a->b, 4);
        }
        ai->ai_addrlen = sizeof *in6;
    } else {
        struct sockaddr_in *in = (struct sockaddr_in *)(ai + 1);
        in->sin_family = AF_INET;
        in->sin_port = htons((uint16_t)port);
        memcpy(&in->sin_addr, a->b, 4);
        ai->ai_addrlen = sizeof *in;
    }
    ai->ai_family = v6 ? AF_INET6 : AF_INET;
    ai->ai_socktype = socktype;
    ai->ai_protocol = protocol;
    if (canon) {
        ai->ai_canonname = (char *)(ai + 1) + sizeof(struct sockaddr_in6);
        memcpy(ai->ai_canonname, canon, clen);
    }
    return ai;
}

int getaddrinfo(const char *restrict node, const char *restrict service, const struct addrinfo *restrict hints,
                struct addrinfo **restrict res)
{
    int flags = hints ? hints->ai_flags : 0;
    int family = hints ? hints->ai_family : AF_UNSPEC;
    int socktype = hints ? hints->ai_socktype : 0;
    int protocol = hints ? hints->ai_protocol : 0;
    *res = nullptr;
    if (!node && !service)
        return EAI_NONAME;
    if (family != AF_UNSPEC && family != AF_INET && family != AF_INET6)
        return EAI_FAMILY;
    if (socktype != 0 && socktype != SOCK_STREAM && socktype != SOCK_DGRAM && socktype != SOCK_RAW)
        return EAI_SOCKTYPE;
    if (flags & ~(AI_PASSIVE | AI_CANONNAME | AI_NUMERICHOST | AI_V4MAPPED | AI_ALL | AI_ADDRCONFIG | AI_NUMERICSERV))
        return EAI_BADFLAGS;
    if ((flags & AI_CANONNAME) && !node)
        return EAI_BADFLAGS;

    int port;
    bool named_service;
    int r = parse_service(service, flags, socktype, &port, &named_service);
    if (r)
        return r;
    bool mapped = node && family == AF_INET6 && (flags & AI_V4MAPPED);
    net_addr addrs[2];
    int naddr = node ? node_addrs(node, family, flags, mapped, hints, addrs)
                     : local_addrs(family, flags & AI_PASSIVE, addrs);
    if (naddr < 0)
        return naddr;

    // ai_socktype が 0 なら、TCP・UDP・RAW の 3 つ（glibc と同じ。サービスを名前で指定したときは RAW を除く）
    static const int types[][2] = {{SOCK_STREAM, IPPROTO_TCP}, {SOCK_DGRAM, IPPROTO_UDP}, {SOCK_RAW, 0}};
    struct addrinfo **tail = res;
    for (int k = 0; k < naddr * 3; k++) {
        const net_addr *a = &addrs[k / 3];
        int type = types[k % 3][0], proto = types[k % 3][1];
        if (socktype ? type != socktype : (type == SOCK_RAW && named_service))
            continue;
        if (protocol && proto && protocol != proto)
            continue;
        *tail = make_info(a, a->family == 6 || mapped, port, type, socktype == SOCK_RAW && protocol ? protocol : proto,
                          (flags & AI_CANONNAME) && !*res ? node : nullptr);
        if (!*tail) {
            freeaddrinfo(*res);
            *res = nullptr;
            return EAI_MEMORY;
        }
        tail = &(*tail)->ai_next;
    }
    return *res ? 0 : EAI_SOCKTYPE;
}

void freeaddrinfo(struct addrinfo *res)
{
    while (res) {
        struct addrinfo *next = res->ai_next;
        free(res);
        res = next;
    }
}

const char *gai_strerror(int code)
{
    switch (code) {
    case 0: return "Success";
    case EAI_BADFLAGS: return "Bad value for ai_flags";
    case EAI_NONAME: return "Name or service not known";
    case EAI_AGAIN: return "Temporary failure in name resolution";
    case EAI_FAIL: return "Non-recoverable failure in name resolution";
    case EAI_NODATA: return "No address associated with hostname";
    case EAI_FAMILY: return "ai_family not supported";
    case EAI_SOCKTYPE: return "ai_socktype not supported";
    case EAI_SERVICE: return "Servname not supported for ai_socktype";
    case EAI_ADDRFAMILY: return "Address family for hostname not supported";
    case EAI_MEMORY: return "Memory allocation failure";
    case EAI_SYSTEM: return "System error";
    case EAI_OVERFLOW: return "Result too large for supplied buffer";
    default: return "Unknown error";
    }
}

int getnameinfo(const struct sockaddr *restrict addr, socklen_t addrlen, char *restrict host, socklen_t hostlen,
                char *restrict serv, socklen_t servlen, int flags)
{
    if (!addr || addrlen < sizeof(sa_family_t) || (addr->sa_family != AF_INET && addr->sa_family != AF_INET6) ||
        addrlen < (addr->sa_family == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6)))
        return EAI_FAMILY;
    const struct sockaddr_in *in = (const struct sockaddr_in *)addr;    // ポートの場所は sockaddr_in6 も同じ
    const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)addr;
    if (host && hostlen) {
        if (flags & NI_NAMEREQD)
            return EAI_NONAME;  // 逆引きはしない
        const void *a = addr->sa_family == AF_INET6 ? (const void *)&in6->sin6_addr : (const void *)&in->sin_addr;
        if (!inet_ntop(addr->sa_family, a, host, hostlen))
            return EAI_OVERFLOW;
        if (addr->sa_family == AF_INET6 && in6->sin6_scope_id) {    // fe80::1%wlan0
            char name[IF_NAMESIZE];
            bool link = IN6_IS_ADDR_LINKLOCAL(&in6->sin6_addr) || IN6_IS_ADDR_MC_LINKLOCAL(&in6->sin6_addr);
            size_t n = strlen(host);
            int m = link && if_indextoname(in6->sin6_scope_id, name)
                        ? snprintf(host + n, hostlen - n, "%%%s", name)
                        : snprintf(host + n, hostlen - n, "%%%u", (unsigned)in6->sin6_scope_id);
            if ((size_t)m >= hostlen - n)
                return EAI_OVERFLOW;
        }
    }
    if (serv && servlen) {
        int port = ntohs(in->sin_port);
        const char *name = (flags & NI_NUMERICSERV) ? nullptr : service_name(port);
        int n = name ? snprintf(serv, servlen, "%s", name) : snprintf(serv, servlen, "%d", port);
        if (n < 0 || (socklen_t)n >= servlen)
            return EAI_OVERFLOW;
    }
    return 0;
}

struct hostent *gethostbyname2(const char *name, int af)
{
    static struct hostent he;
    static net_addr addr[2];
    static char *addrs[2], *aliases[1];
    static char hname[256];
    if (af != AF_INET && af != AF_INET6) {
        errno = EAFNOSUPPORT;
        h_errno = NO_RECOVERY;
        return nullptr;
    }
    if (!name || lookup(name, false, af == AF_INET, af == AF_INET6, addr) < 1) {
        h_errno = HOST_NOT_FOUND;
        return nullptr;
    }
    addrs[0] = (char *)addr[0].b;
    addrs[1] = nullptr;
    aliases[0] = nullptr;
    snprintf(hname, sizeof hname, "%s", name);
    he = (struct hostent){hname, aliases, af, af == AF_INET ? 4 : 16, addrs};
    return &he;
}

struct hostent *gethostbyname(const char *name)
{
    return gethostbyname2(name, AF_INET);
}

const char *hstrerror(int err)
{
    switch (err) {
    case 0: return "Resolver Error 0 (no error)";
    case HOST_NOT_FOUND: return "Unknown host";
    case TRY_AGAIN: return "Host name lookup failure";
    case NO_RECOVERY: return "Unknown server error";
    case NO_DATA: return "No address associated with name";
    default: return "Unknown resolver error";
    }
}
