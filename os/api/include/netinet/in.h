// IPv4・IPv6 のアドレスとポート（Linux（glibc 2.41）と同じ形。os/api/include/sys/socket.h）
#ifndef _NETINET_IN_H
#define _NETINET_IN_H 1

#include <stdint.h>
#include "../sys/socket.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t in_addr_t;
typedef uint16_t in_port_t;

struct in_addr {
    in_addr_t s_addr;
};

struct sockaddr_in {
    sa_family_t sin_family;
    in_port_t sin_port;             // ネットワークの順（htons）
    struct in_addr sin_addr;        // ネットワークの順（htonl）
    unsigned char sin_zero[8];
};

// IPv6（2026-12-22）
struct in6_addr {
    union {
        uint8_t __u6_addr8[16];
        uint16_t __u6_addr16[8];
        uint32_t __u6_addr32[4];
    } __in6_u;
};
#define s6_addr   __in6_u.__u6_addr8
#define s6_addr16 __in6_u.__u6_addr16
#define s6_addr32 __in6_u.__u6_addr32

extern const struct in6_addr in6addr_any;       // ::
extern const struct in6_addr in6addr_loopback;  // ::1
#define IN6ADDR_ANY_INIT      {{{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}}}
#define IN6ADDR_LOOPBACK_INIT {{{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}}}

struct sockaddr_in6 {
    sa_family_t sin6_family;
    in_port_t sin6_port;
    uint32_t sin6_flowinfo;
    struct in6_addr sin6_addr;
    uint32_t sin6_scope_id;         // リンクローカル（fe80::）の口の番号（if_nametoindex）
};

struct ipv6_mreq {
    struct in6_addr ipv6mr_multiaddr;
    unsigned int ipv6mr_interface;
};

struct ip_mreq {
    struct in_addr imr_multiaddr;
    struct in_addr imr_interface;
};

#define IPPROTO_IP      0
#define IPPROTO_ICMP    1
#define IPPROTO_TCP     6
#define IPPROTO_UDP     17
#define IPPROTO_IPV6    41
#define IPPROTO_ICMPV6  58
#define IPPROTO_IGMP    2
#define IPPROTO_IPIP    4
#define IPPROTO_EGP     8
#define IPPROTO_DCCP    33
#define IPPROTO_RSVP    46
#define IPPROTO_GRE     47
#define IPPROTO_ESP     50
#define IPPROTO_AH      51
#define IPPROTO_PIM     103
#define IPPROTO_L2TP    115
#define IPPROTO_SCTP    132
#define IPPROTO_UDPLITE 136
#define IPPROTO_RAW     255
// IPv6 の拡張の頭
#define IPPROTO_HOPOPTS  0
#define IPPROTO_ROUTING  43
#define IPPROTO_FRAGMENT 44
#define IPPROTO_NONE     59
#define IPPROTO_DSTOPTS  60
#define IPPROTO_MH       135

#define IP_TOS              1
#define IP_TTL              2
#define IP_RECVTTL          12      // recvmsg で受け取った TTL を知らせる（cmsg の IP_TTL。ping）
#define IP_MULTICAST_TTL    33
#define IP_ADD_MEMBERSHIP   35
#define IP_DROP_MEMBERSHIP  36

// IPV6_* のうち使えるのは V6ONLY・UNICAST_HOPS・RECVHOPLIMIT（TCLASS・RECVERR・MTU_DISCOVER は受け取るだけ）
#define IPV6_UNICAST_HOPS   16
#define IPV6_MULTICAST_IF   17
#define IPV6_MULTICAST_HOPS 18
#define IPV6_MULTICAST_LOOP 19
#define IPV6_JOIN_GROUP     20
#define IPV6_LEAVE_GROUP    21
#define IPV6_ADD_MEMBERSHIP  IPV6_JOIN_GROUP
#define IPV6_DROP_MEMBERSHIP IPV6_LEAVE_GROUP
#define IPV6_MTU_DISCOVER   23
#define IPV6_MTU            24
#define IPV6_RECVERR        25
#define IPV6_V6ONLY         26
#define IPV6_RECVHOPLIMIT   51
#define IPV6_HOPLIMIT       52
#define IPV6_TCLASS         67
#define SOL_IPV6            41
#define SOL_ICMPV6          58

#define __MONOCS_IN6(a) ((const struct in6_addr *)(a))
#define IN6_IS_ADDR_UNSPECIFIED(a) (__MONOCS_IN6(a)->s6_addr32[0] == 0 && __MONOCS_IN6(a)->s6_addr32[1] == 0 && \
                                    __MONOCS_IN6(a)->s6_addr32[2] == 0 && __MONOCS_IN6(a)->s6_addr32[3] == 0)
#define IN6_IS_ADDR_LOOPBACK(a)    (__MONOCS_IN6(a)->s6_addr32[0] == 0 && __MONOCS_IN6(a)->s6_addr32[1] == 0 && \
                                    __MONOCS_IN6(a)->s6_addr32[2] == 0 && __MONOCS_IN6(a)->s6_addr32[3] == htonl(1))
#define IN6_IS_ADDR_MULTICAST(a)   (__MONOCS_IN6(a)->s6_addr[0] == 0xff)
#define IN6_IS_ADDR_LINKLOCAL(a)   (__MONOCS_IN6(a)->s6_addr[0] == 0xfe && (__MONOCS_IN6(a)->s6_addr[1] & 0xc0) == 0x80)
#define IN6_IS_ADDR_SITELOCAL(a)   (__MONOCS_IN6(a)->s6_addr[0] == 0xfe && (__MONOCS_IN6(a)->s6_addr[1] & 0xc0) == 0xc0)
#define IN6_IS_ADDR_V4MAPPED(a)    (__MONOCS_IN6(a)->s6_addr32[0] == 0 && __MONOCS_IN6(a)->s6_addr32[1] == 0 && \
                                    __MONOCS_IN6(a)->s6_addr32[2] == htonl(0xffff))
#define IN6_IS_ADDR_V4COMPAT(a)    (__MONOCS_IN6(a)->s6_addr32[0] == 0 && __MONOCS_IN6(a)->s6_addr32[1] == 0 && \
                                    __MONOCS_IN6(a)->s6_addr32[2] == 0 && ntohl(__MONOCS_IN6(a)->s6_addr32[3]) > 1)
#define IN6_ARE_ADDR_EQUAL(a, b)   (__MONOCS_IN6(a)->s6_addr32[0] == __MONOCS_IN6(b)->s6_addr32[0] && \
                                    __MONOCS_IN6(a)->s6_addr32[1] == __MONOCS_IN6(b)->s6_addr32[1] && \
                                    __MONOCS_IN6(a)->s6_addr32[2] == __MONOCS_IN6(b)->s6_addr32[2] && \
                                    __MONOCS_IN6(a)->s6_addr32[3] == __MONOCS_IN6(b)->s6_addr32[3])
#define IN6_IS_ADDR_MC_NODELOCAL(a) (IN6_IS_ADDR_MULTICAST(a) && (__MONOCS_IN6(a)->s6_addr[1] & 0xf) == 1)
#define IN6_IS_ADDR_MC_LINKLOCAL(a) (IN6_IS_ADDR_MULTICAST(a) && (__MONOCS_IN6(a)->s6_addr[1] & 0xf) == 2)
#define IN6_IS_ADDR_MC_SITELOCAL(a) (IN6_IS_ADDR_MULTICAST(a) && (__MONOCS_IN6(a)->s6_addr[1] & 0xf) == 5)
#define IN6_IS_ADDR_MC_ORGLOCAL(a)  (IN6_IS_ADDR_MULTICAST(a) && (__MONOCS_IN6(a)->s6_addr[1] & 0xf) == 8)
#define IN6_IS_ADDR_MC_GLOBAL(a)    (IN6_IS_ADDR_MULTICAST(a) && (__MONOCS_IN6(a)->s6_addr[1] & 0xf) == 14)

#define INADDR_ANY          ((in_addr_t)0x00000000)
#define INADDR_BROADCAST    ((in_addr_t)0xffffffff)
#define INADDR_NONE         ((in_addr_t)0xffffffff)
#define INADDR_LOOPBACK     ((in_addr_t)0x7f000001)

// 昔のクラス（今はマルチキャストかを見るときくらいしか使わない）
#define IN_CLASSA(a)        ((((in_addr_t)(a)) & 0x80000000) == 0)
#define IN_CLASSA_NET       0xff000000
#define IN_CLASSA_NSHIFT    24
#define IN_CLASSA_HOST      (0xffffffff & ~IN_CLASSA_NET)
#define IN_CLASSA_MAX       128
#define IN_CLASSB(a)        ((((in_addr_t)(a)) & 0xc0000000) == 0x80000000)
#define IN_CLASSB_NET       0xffff0000
#define IN_CLASSB_NSHIFT    16
#define IN_CLASSB_HOST      (0xffffffff & ~IN_CLASSB_NET)
#define IN_CLASSB_MAX       65536
#define IN_CLASSC(a)        ((((in_addr_t)(a)) & 0xe0000000) == 0xc0000000)
#define IN_CLASSC_NET       0xffffff00
#define IN_CLASSC_NSHIFT    8
#define IN_CLASSC_HOST      (0xffffffff & ~IN_CLASSC_NET)
#define IN_CLASSD(a)        ((((in_addr_t)(a)) & 0xf0000000) == 0xe0000000)
#define IN_MULTICAST(a)     IN_CLASSD(a)
#define IN_EXPERIMENTAL(a)  ((((in_addr_t)(a)) & 0xe0000000) == 0xe0000000)
#define IN_BADCLASS(a)      ((((in_addr_t)(a)) & 0xf0000000) == 0xf0000000)

#define INET_ADDRSTRLEN     16
#define INET6_ADDRSTRLEN    46

// バイトの順（ネットワークはビッグエンディアン、Monocs（AArch64）はリトルエンディアン）。picolibc の endian.h の
// __bswap32 は __builtin_bswap32 を使い、Monocs のコンパイラ（slimcc）にはないので、ここで書く。glibc と同じく関数の形
static inline uint16_t __monocs_bswap16(uint16_t x)
{
    return (uint16_t)(x << 8 | x >> 8);
}
static inline uint32_t __monocs_bswap32(uint32_t x)
{
    return x << 24 | (x & 0xff00) << 8 | (x >> 8 & 0xff00) | x >> 24;
}
#undef htons
#undef htonl
#undef ntohs
#undef ntohl
#define htons(x) __monocs_bswap16((uint16_t)(x))
#define ntohs(x) __monocs_bswap16((uint16_t)(x))
#define htonl(x) __monocs_bswap32((uint32_t)(x))
#define ntohl(x) __monocs_bswap32((uint32_t)(x))

#ifdef __cplusplus
}
#endif

#endif
