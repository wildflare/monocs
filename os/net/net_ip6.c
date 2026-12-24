// IPv6 のアドレスと守り: 番地の決め方、LAN の外から来たものを捨てる、net_addr と lwIP の形の変換

#include <string.h>
#include "net.h"
#include "../libc/inet6.h"
#include "lwip/dns.h"
#include "lwip/priv/tcp_priv.h"
#include "timer.h"
#include "net_int.h"

uint8_t net_wifi_iid[8];     // Wi-Fi のアドレスの後ろ半分
uint64_t net_v6_filtered;    // net_ip6_filter が捨てた数

void net_set_linklocal(struct netif *n, const uint8_t iid[8])
{
    ip6_addr_t *a = (ip6_addr_t *)netif_ip6_addr(n, 0);
    a->addr[0] = PP_HTONL(0xfe800000UL);
    a->addr[1] = 0;
    memcpy(&a->addr[2], iid, 8);
    IP_SET_TYPE_VAL(n->ip6_addr[0], IPADDR_TYPE_V6);
    ip6_addr_assign_zone(a, IP6_UNICAST, n);
}

// 送り元が、同じ LAN（リンクローカルか、自分のアドレスと頭の 64 ビットが同じ）か
static bool same_lan6(const ip6_addr_t *src, struct netif *n)
{
    if (ip6_addr_islinklocal(src))
        return true;
    for (int i = 1; i < LWIP_IPV6_NUM_ADDRESSES; i++)
        if (ip6_addr_isvalid(netif_ip6_addr_state(n, i)) && netif_ip6_addr(n, i)->addr[0] == src->addr[0] &&
            netif_ip6_addr(n, i)->addr[1] == src->addr[1])
            return true;
    return false;
}

// 最近 LAN の外へ UDP を送った相手（その返事だけを通す）
#define UDP6_PEERS 32
#define UDP6_PEER_US (180 * 1000000ull)
static struct { uint8_t addr[16]; uint16_t port; uint64_t us; } udp6_peers[UDP6_PEERS];

void net_note_udp6(const ip_addr_t *ip, uint16_t port)
{
    if (!IP_IS_V6(ip) || ip6_addr_islinklocal(ip_2_ip6(ip)))
        return;
    int at = 0;
    for (int i = 0; i < UDP6_PEERS; i++) {
        if (udp6_peers[i].port == port && !memcmp(udp6_peers[i].addr, ip_2_ip6(ip)->addr, 16)) {
            at = i;
            break;
        }
        if (udp6_peers[i].us < udp6_peers[at].us)
            at = i;     // いちばん古いもの
    }
    memcpy(udp6_peers[at].addr, ip_2_ip6(ip)->addr, 16);
    udp6_peers[at].port = port;
    udp6_peers[at].us = timer_now_us();
}

static bool known_udp6(const uint8_t *addr, uint16_t port)
{
    if (port == 53)     // DNS のサーバーの返事（lwIP の dns.c が直接送るので、上の表には入らない）
        for (u8_t i = 0; i < DNS_MAX_SERVERS; i++) {
            const ip_addr_t *s = dns_getserver(i);
            if (IP_IS_V6(s) && !memcmp(ip_2_ip6(s)->addr, addr, 16))
                return true;
        }
    for (int i = 0; i < UDP6_PEERS; i++)
        if (udp6_peers[i].us && udp6_peers[i].port == port && !memcmp(udp6_peers[i].addr, addr, 16))
            return timer_now_us() - udp6_peers[i].us < UDP6_PEER_US;
    return false;
}

// lwIP の入口（lwipopts.h の LWIP_HOOK_IP6_INPUT）。1 = 捨てた。IPv4 はルーターの NAT の内側だが、IPv6 のアドレスは
// ルーターの設定しだいで外から直接届くので、Wi-Fi に LAN の外から届いたもののうち、新しくつなぎに来た TCP（SYN）、
// こちらから送っていない相手の UDP、ICMPv6 のほかの断片・拡張の頭（中に SYN を隠せる）を捨てる。自分からつないだものの
// 返事と ping は通す
int net_ip6_filter(struct pbuf *p, struct netif *inp)
{
    const uint8_t *b = p->payload;
    if (net_in_loop_poll || inp != &net_wifi_if || p->len < 40)
        return 0;
    ip6_addr_t src;
    memcpy(src.addr, b + 8, 16);
    ip6_addr_clear_zone(&src);
    if (ip6_addr_isany(&src) || same_lan6(&src, inp))
        return 0;
    bool drop;
    switch (b[6]) {
    case IP6_NEXTH_ICMP6: drop = false; break;
    case IP6_NEXTH_TCP: drop = p->len < 40 + 14 || (b[40 + 13] & (TCP_SYN | TCP_ACK)) == TCP_SYN; break;
    case IP6_NEXTH_UDP: drop = p->len < 40 + 8 || !known_udp6(b + 8, (uint16_t)(b[40] << 8 | b[41])); break;
    case IP6_NEXTH_FRAGMENT: drop = p->len < 48 || b[40] != IP6_NEXTH_ICMP6; break;
    default: drop = true;
    }
    if (!drop)
        return 0;
    net_v6_filtered++;
    pbuf_free(p);
    return 1;
}

// 口の番号（if_nametoindex・monocs_netif_list の並び）
int net_ifindex_of(const struct netif *n)
{
    if (n == &net_usb_if)
        return 2;
    if (n == &net_wifi_if)
        return net_usb_attached ? 3 : 2;
    return 1;
}

struct netif *netif_of_ifindex(uint32_t idx)
{
    struct netif *n;
    NETIF_FOREACH(n)
        if ((uint32_t)net_ifindex_of(n) == idx)
            return n;
    return nullptr;
}

uint32_t net_scope_of(const ip6_addr_t *a)
{
    struct netif *n = ip6_addr_has_zone(a) ? netif_get_by_index((u8_t)ip6_addr_zone(a)) : nullptr;
    return n ? (uint32_t)net_ifindex_of(n) : 0;
}

bool net_addr_to_ip(const net_addr *a, ip_addr_t *ip)
{
    if (a->family == 6) {
        ip6_addr_t v6;
        memcpy(v6.addr, a->b, 16);
        ip6_addr_clear_zone(&v6);
        if (a->scope && ip6_addr_has_scope(&v6, IP6_UNKNOWN)) {
            uint64_t daif = net_lock();
            struct netif *n = netif_of_ifindex(a->scope);
            if (n)
                ip6_addr_assign_zone(&v6, IP6_UNKNOWN, n);
            net_unlock(daif);
            if (!n)
                return false;
        }
        ip_addr_copy_from_ip6(*ip, v6);
        return true;
    }
    ip4_addr_t v4;
    memcpy(&v4.addr, a->b, 4);
    ip_addr_copy_from_ip4(*ip, v4);
    return true;
}

void net_addr_from_ip(net_addr *a, const ip_addr_t *ip)
{
    memset(a, 0, sizeof *a);
    if (!IP_IS_V4(ip)) {    // IPv4 と IPv6 の両方で待つ口（IPADDR_TYPE_ANY）は ::
        a->family = 6;
        memcpy(a->b, ip_2_ip6(ip)->addr, 16);
        a->scope = net_scope_of(ip_2_ip6(ip));
    } else {
        a->family = 4;
        memcpy(a->b, &ip_2_ip4(ip)->addr, 4);
    }
}

bool net_reachable(const ip_addr_t *ip)
{
    if (!IP_IS_V6(ip))
        return true;
    const ip6_addr_t *d = ip_2_ip6(ip);
    struct netif *n = ip6_route(IP6_ADDR_ANY6, d);
    const ip_addr_t *src = n ? ip6_select_source_address(n, d) : nullptr;
    if (!src)
        return false;
    // 外のアドレスへ、リンクローカル・::1 からは送れない（lwIP は既定の口に送って、答えを待ち続ける）
    if (ip6_addr_isloopback(ip_2_ip6(src)) && !ip6_addr_isloopback(d))
        return false;
    return !ip6_addr_islinklocal(ip_2_ip6(src)) || ip6_addr_islinklocal(d) || ip6_addr_ismulticast(d);
}

// Linux と同じ形（小文字。os/libc/inet6.c）。口の番号（%wlan0）は付けない
void net_addr_text(const net_addr *a, char *buf, int size)
{
    char t[46];
    if (a->family == 4)
        snprintf(t, sizeof t, "%u.%u.%u.%u", a->b[0], a->b[1], a->b[2], a->b[3]);
    else
        inet6_format(a->b, t);
    snprintf(buf, size, "%s", t);
}

bool net_has_ipv4_route(void)
{
    uint64_t daif = net_lock();
    bool r = netif_default && netif_is_link_up(netif_default) && !ip4_addr_isany_val(*netif_ip4_gw(netif_default));
    net_unlock(daif);
    return r;
}

bool net_has_global6(void)
{
    uint64_t daif = net_lock();
    bool r = false;
    struct netif *n;
    NETIF_FOREACH(n)
        for (int i = 1; i < LWIP_IPV6_NUM_ADDRESSES; i++)
            r |= netif_is_up(n) && ip6_addr_isvalid(netif_ip6_addr_state(n, i)) &&
                 ip6_addr_isglobal(netif_ip6_addr(n, i));
    net_unlock(daif);
    return r;
}
