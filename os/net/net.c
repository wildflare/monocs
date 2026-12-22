// ネットワーク: USB イーサネット（os/drivers/usb.c の CDC-ECM）と lwIP（third_party/lwip）のつなぎ。
// lwIP は NO_SYS=1（OS の仕組みを使わない）で、raw API（コールバック）を使う。
// lwIP を呼べるのは一度に 1 か所だけなので、すべて net_lock の中で呼ぶ（USB の割り込みの受信、
// タイマー割り込みの lwIP のタイマー、アプリやコンソールからの送信）。
// 出典: lwIP の doc/NO_SYS_SampleCode.c、src/netif/ethernet.c、include/lwip/netif.h

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "net.h"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/ethip6.h"
#include "lwip/dhcp6.h"
#include "../libc/inet6.h"
#include "lwip/dns.h"
#include "lwip/icmp6.h"
#include "lwip/ip6.h"
#include "lwip/nd6.h"
#include "lwip/prot/ip6.h"
#include "lwip/prot/tcp.h"
#include "lwip/priv/nd6_priv.h"
#include "lwip/init.h"
#include "lwip/ip.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/apps/mdns.h"
#include "lwip/timeouts.h"
#include "netif/ethernet.h"
#include "timer.h"
#include "usb.h"
#include "wifi.h"
#include "cpu.h"
#include "../kernel/klog.h"

static struct netif usb_netif;
static struct netif wifi_netif;
static bool ready, wifi_attached, usb_attached;
static bool mdns_on;            // net_mdns_start の後
static char host_name[64] = "monocs";   // /etc/hostname（net_mdns_start。gethostname・DHCP・mDNS）
static void mdns_add(struct netif *n);
static uint64_t rx_frames, tx_frames, rx_nomem, tx_fail;
static uint64_t wifi_rx_frames, wifi_tx_frames, wifi_tx_fail;
static uint64_t rx_bytes, tx_bytes, wifi_rx_bytes, wifi_tx_bytes;   // ip -s link

// ---- ロック ----

static atomic_int lock_owner = -1;
int net_lock_owner(void) { return atomic_load_explicit(&lock_owner, memory_order_relaxed); }
static int lock_depth;
// 折り返したパケットを渡している間（net_input_kind: 自分の中から届いたもの）
static bool in_loop_poll;
static uint64_t lo_rx, lo_rx_bytes;     // ip -s link の lo

// 折り返した TCP の、データのない ACK だけの枠で、同じ接続の前のものとまったく同じ（seq・ack・窓）ものは渡さない。
// lwIP は、自分の受信の窓が 0 のときに届いた長さ 0 の枠を「窓の外」として、すぐ ACK を返す（tcp_in.c の
// tcp_receive の終わり）。両側の窓が 0（どちらのアプリも読まずに送り続けている）だと、ACK を返し合い続け、
// 折り返しでは間がないので net_lock の中で止まらなくなった（2026-12-11）。折り返しでは枠が失われないので、
// 同じ ACK を 2 回渡しても何も伝わらない（窓が開いた知らせ・新しいデータは値が変わるので渡る）
#define LO_ACKS 32
static struct {
    uint8_t src[16], dst[16];   // IPv4 は頭の 4 バイト
    uint32_t ports;
    uint32_t seq, ack, wnd;
} lo_acks[LO_ACKS];
static uint64_t lo_dup_acks;

static bool loop_dup_ack(const struct pbuf *q)
{
    const uint8_t *b = q->payload;
    if (q->len < 20)
        return false;
    unsigned ihl, total;
    uint8_t src[16] = {0}, dst[16] = {0};
    if ((b[0] >> 4) == 4 && b[9] == 6) {
        ihl = (b[0] & 15) * 4u;
        total = (unsigned)(b[2] << 8 | b[3]);
        memcpy(src, b + 12, 4);
        memcpy(dst, b + 16, 4);
    } else if ((b[0] >> 4) == 6 && q->len >= 40 && b[6] == 6) {     // IPv6（拡張の頭なしの TCP）
        ihl = 40;
        total = 40 + (unsigned)(b[4] << 8 | b[5]);
        memcpy(src, b + 8, 16);
        memcpy(dst, b + 24, 16);
    } else {
        return false;
    }
    if (q->len < ihl + 20 || total > q->len)
        return false;
    const uint8_t *t = b + ihl;
    unsigned doff = (t[12] >> 4) * 4u;
    if ((t[13] & 0x3f) != 0x10 || total != ihl + doff)   // ACK だけ（SYN・FIN・RST・PSH・URG なし）、データなし
        return false;
    uint32_t ports = (uint32_t)(t[0] << 24 | t[1] << 16 | t[2] << 8 | t[3]);
    uint32_t seq = (uint32_t)t[4] << 24 | (uint32_t)t[5] << 16 | (uint32_t)t[6] << 8 | t[7];
    uint32_t ack = (uint32_t)t[8] << 24 | (uint32_t)t[9] << 16 | (uint32_t)t[10] << 8 | t[11];
    uint32_t wnd = (uint32_t)(t[14] << 8 | t[15]);
    unsigned h = (ports ^ (ports >> 13)) % LO_ACKS;
    if (!memcmp(lo_acks[h].src, src, 16) && !memcmp(lo_acks[h].dst, dst, 16) && lo_acks[h].ports == ports &&
        lo_acks[h].seq == seq && lo_acks[h].ack == ack && lo_acks[h].wnd == wnd)
        return true;
    memcpy(lo_acks[h].src, src, 16);
    memcpy(lo_acks[h].dst, dst, 16);
    lo_acks[h].ports = ports;
    lo_acks[h].seq = seq;
    lo_acks[h].ack = ack;
    lo_acks[h].wnd = wnd;
    return false;
}

// 折り返しの待ち行列（ループバック: lo と、自分のアドレスあて。lwipopts.h）に何かあれば渡す。渡したものへの返事
// （TCP の ACK など）がまた入るので、空になるまで（念のため 256 回まで。残りは次の net_unlock か 10ms ごとの
// タイマーで）。net_lock の中で
static void loop_poll(void)
{
    for (int round = 0; round < 256; round++) {
        bool any = false;
        struct netif *n;
        NETIF_FOREACH(n)
            any = any || n->loop_first;
        if (!any)
            return;
        in_loop_poll = true;
        NETIF_FOREACH(n) {
            // 今たまっている分だけを渡す（渡したものへの返事は、次の回に。lwIP の netif_poll は空になるまで
            // 渡し続ける）。折り返すパケットは 1 つの pbuf（netif_loop_output が PBUF_RAM に写す）
            struct pbuf *q = n->loop_first;
            n->loop_first = n->loop_last = nullptr;
            while (q) {
                struct pbuf *next = q->next;
                q->next = nullptr;
                if (loop_dup_ack(q)) {
                    lo_dup_acks++;
                    pbuf_free(q);
                } else {
                    lo_rx++;
                    lo_rx_bytes += q->tot_len;
                    q->if_idx = netif_get_index(n);
                    // lo（127.0.0.1/8）は、Linux と同じく 127.0.0.0/8 のどのアドレスあても受け取る。lwIP は口の
                    // アドレスあてしか受け取らないので、渡す間だけ口のアドレスをあて先にする（lwIP は無改造。
                    // netif_set_ipaddr は、そのアドレスの接続を閉じる知らせを出すので使わない）
                    ip4_addr_t *own = (ip4_addr_t *)netif_ip_addr4(n);
                    ip4_addr_t saved = *own;
                    const struct ip_hdr *h = q->len >= sizeof(struct ip_hdr) ? q->payload : nullptr;
                    bool other127 = h && IPH_V(h) == 4 && ip4_addr_isloopback(&saved) &&
                                    ip4_addr_isloopback(&h->dest) && !ip4_addr_eq(&h->dest, &saved);
                    if (other127)
                        ip4_addr_copy(*own, h->dest);
                    if (ip_input(q, n) != ERR_OK)
                        pbuf_free(q);
                    if (other127)
                        *own = saved;
                }
                q = next;
            }
        }
        in_loop_poll = false;
    }
}

uint64_t net_lock(void)
{
    uint64_t daif = cpu_irq_save();
    int me = cpu_id();
    if (atomic_load_explicit(&lock_owner, memory_order_relaxed) == me) {
        lock_depth++;
        return daif;
    }
    int expected = -1;
    while (!atomic_compare_exchange_weak_explicit(&lock_owner, &expected, me, memory_order_acquire,
                                                  memory_order_relaxed)) {
        expected = -1;
        cpu_relax();
    }
    lock_depth = 1;
    return daif;
}

void net_unlock(uint64_t daif)
{
    if (lock_depth == 1 && ready)
        loop_poll();    // 折り返したパケットを、すぐ相手に渡す（タイマーを待つと、往復ごとに最大 10ms 遅れる）
    if (--lock_depth == 0)
        atomic_store_explicit(&lock_owner, -1, memory_order_release);
    cpu_irq_restore(daif);
}

// lwIP の時刻（ミリ秒）
u32_t sys_now(void)
{
    return (u32_t)(timer_now_us() / 1000);
}

// ---- IPv6（2026-12-22） ----
// 口のアドレスは、リンクローカル（fe80::）を自分で作り、インターネットに出られるアドレスはルーターの知らせ（RA）の頭
// （プレフィックス）に、リンクローカルと同じ後ろ半分を付けて lwIP が作る（SLAAC）。Wi-Fi の後ろ半分は起動ごとの乱数
// （MAC アドレスから作ると、通信の相手に MAC アドレスが見えるため）。USB は MAC アドレスから（いつも同じ）

int getentropy(void *buf, size_t len);  // os/board の rng.c（unistd.h は lwIP の ssize_t とぶつかる）
static uint8_t wifi_iid[8];     // Wi-Fi のアドレスの後ろ半分
static uint64_t v6_filtered;    // net_ip6_filter が捨てた数

static void set_linklocal(struct netif *n, const uint8_t iid[8])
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
    if (in_loop_poll || inp != &wifi_netif || p->len < 40)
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
    v6_filtered++;
    pbuf_free(p);
    return 1;
}

// 口の番号（if_nametoindex・monocs_netif_list の並び）
static int ifindex_of(const struct netif *n)
{
    if (n == &usb_netif)
        return 2;
    if (n == &wifi_netif)
        return usb_attached ? 3 : 2;
    return 1;
}

static struct netif *netif_of_ifindex(uint32_t idx)
{
    struct netif *n;
    NETIF_FOREACH(n)
        if ((uint32_t)ifindex_of(n) == idx)
            return n;
    return nullptr;
}

static uint32_t scope_of(const ip6_addr_t *a)
{
    struct netif *n = ip6_addr_has_zone(a) ? netif_get_by_index((u8_t)ip6_addr_zone(a)) : nullptr;
    return n ? (uint32_t)ifindex_of(n) : 0;
}

bool net_addr_to_ip(const net_addr *a, ip_addr_t *ip)
{
    if (a->family == 6) {
        ip6_addr_t v6;
        memcpy(v6.addr, a->b, 16);
        ip6_addr_clear_zone(&v6);
        if (a->scope && ip6_addr_has_scope(&v6, IP6_UNKNOWN)) {
            struct netif *n = netif_of_ifindex(a->scope);
            if (!n)
                return false;
            ip6_addr_assign_zone(&v6, IP6_UNKNOWN, n);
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
        a->scope = scope_of(ip_2_ip6(ip));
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

// DNS のサーバーを並べる。lwIP は、DHCP（IPv4）・RDNSS・DHCPv6 のどれもが枠の 0 番から書くので、上書きし合う。
// 届いたパケットの処理が終わるたびに枠を見て、変わったもの（だれかが新しく書いたもの）を IPv4 と IPv6 に分けて覚え、
// IPv4 を先に、IPv6 を後に（答えがなければ lwIP が次に聞く）並べ直す。IPv4 のないネットワークでは IPv6 だけになる
#define DNS_PER_FAMILY (DNS_MAX_SERVERS / 2)
static ip_addr_t dns_last[DNS_MAX_SERVERS];                 // 最後に並べたもの
static ip_addr_t dns_known[2][DNS_PER_FAMILY];              // [0] IPv4、[1] IPv6

static void dns_apply(void)
{
    int n = 0;
    for (int f = 0; f < 2; f++)
        for (int i = 0; i < DNS_PER_FAMILY; i++)
            if (!ip_addr_isany(&dns_known[f][i]))
                dns_last[n++] = dns_known[f][i];
    for (; n < DNS_MAX_SERVERS; n++)
        ip_addr_set_any(false, &dns_last[n]);
    for (int i = 0; i < DNS_MAX_SERVERS; i++)
        dns_setserver((u8_t)i, &dns_last[i]);
}

static void dns_merge(void)
{
    bool changed = false;
    for (int i = 0; i < DNS_MAX_SERVERS; i++) {
        const ip_addr_t *s = dns_getserver((u8_t)i);
        if (ip_addr_eq(s, &dns_last[i]))
            continue;
        changed = true;
        if (ip_addr_isany(s)) {     // 取り消された（RDNSS の寿命 0）
            for (int k = 0; k < DNS_PER_FAMILY; k++)
                if (ip_addr_eq(&dns_known[1][k], &dns_last[i]))
                    ip_addr_set_any(false, &dns_known[1][k]);
        } else if (i < DNS_PER_FAMILY) {
            dns_known[IP_IS_V6(s) ? 1 : 0][i] = *s;
        }
    }
    if (changed)
        dns_apply();
}

static void dns_forget(void)
{
    memset(dns_known, 0, sizeof dns_known);
    dns_apply();
}

int net_dns_servers(net_addr *out, int max)
{
    uint64_t daif = net_lock();
    int n = 0;
    for (u8_t i = 0; i < DNS_MAX_SERVERS && n < max; i++)
        if (!ip_addr_isany(dns_getserver(i)))
            net_addr_from_ip(&out[n++], dns_getserver(i));
    net_unlock(daif);
    return n;
}

bool net_wifi_address6(net_addr *out)
{
    uint64_t daif = net_lock();
    bool r = false;
    for (int i = 1; wifi_attached && !r && i < LWIP_IPV6_NUM_ADDRESSES; i++)
        if (ip6_addr_isvalid(netif_ip6_addr_state(&wifi_netif, i)) && ip6_addr_isglobal(netif_ip6_addr(&wifi_netif, i))) {
            net_addr_from_ip(out, netif_ip_addr6(&wifi_netif, i));
            r = true;
        }
    net_unlock(daif);
    return r;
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

// ---- ネットワークのインターフェース（USB イーサネット） ----

static err_t usb_linkoutput(struct netif *netif, struct pbuf *p)
{
    (void)netif;
    static uint8_t frame[1514];
    if (p->tot_len > sizeof(frame))
        return ERR_IF;
    pbuf_copy_partial(p, frame, p->tot_len, 0);
    if (!usb_eth_send(frame, p->tot_len)) {
        tx_fail++;
        return ERR_IF;
    }
    tx_frames++;
    tx_bytes += p->tot_len;
    return ERR_OK;
}

static err_t usb_netif_init(struct netif *netif)
{
    static const uint8_t mac[6] = NET_MAC_ADDR;
    netif->name[0] = 'u';
    netif->name[1] = '0';
    netif->hwaddr_len = 6;
    memcpy(netif->hwaddr, mac, 6);
    netif->mtu = 1500;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET | NETIF_FLAG_IGMP |
                   NETIF_FLAG_MLD6;
    netif->output = etharp_output;
    netif->output_ip6 = ethip6_output;
    netif->linkoutput = usb_linkoutput;
    return ERR_OK;
}

void net_input(const uint8_t *frame, uint32_t len)
{
    if (!ready)
        return;
    uint64_t daif = net_lock();
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (!p) {
        rx_nomem++;
    } else {
        pbuf_take(p, frame, (u16_t)len);
        rx_frames++;
        rx_bytes += len;
        if (usb_netif.input(p, &usb_netif) != ERR_OK)
            pbuf_free(p);
    }
    net_unlock(daif);
}

void net_timer(void)
{
    if (!ready)
        return;
    uint64_t daif = net_lock();
    sys_check_timeouts();
    net_unlock(daif);
    wifi_net_poll();        // Wi-Fi のチップから届いたものを読み、待たせている送信を送る（バスが空いていれば）
    if (wifi_attached && netif_is_link_up(&wifi_netif) && !wifi_link_up())
        net_wifi_link(false);   // アクセスポイントから切られた
}

// ---- ネットワークのインターフェース（内蔵 Wi-Fi。os/drivers/wifi.c。アドレスは DHCP）----

static err_t wifi_linkoutput(struct netif *netif, struct pbuf *p)
{
    (void)netif;
    static uint8_t frame[1514];
    if (p->tot_len > sizeof(frame))
        return ERR_IF;
    uint64_t daif = net_lock();     // frame を共有するので（lwIP からはいつもロックの中だが念のため）
    pbuf_copy_partial(p, frame, p->tot_len, 0);
    bool ok = wifi_send_eth(frame, p->tot_len);
    net_unlock(daif);
    if (!ok) {
        wifi_tx_fail++;
        return ERR_IF;
    }
    wifi_tx_frames++;
    wifi_tx_bytes += p->tot_len;
    return ERR_OK;
}

static err_t wifi_netif_init(struct netif *netif)
{
    netif->name[0] = 'w';
    netif->name[1] = '0';
    netif->hwaddr_len = 6;
    netif->mtu = 1500;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET | NETIF_FLAG_IGMP |
                   NETIF_FLAG_MLD6;
    netif->output = etharp_output;
    netif->output_ip6 = ethip6_output;
    netif->linkoutput = wifi_linkoutput;
#if LWIP_NETIF_HOSTNAME
    netif->hostname = host_name;    // DHCP で知らせる名前
#endif
    return ERR_OK;
}

static void wifi_rx(const uint8_t *frame, uint32_t len)
{
    if (!ready || !wifi_attached)
        return;
    uint64_t daif = net_lock();
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (!p) {
        rx_nomem++;
    } else {
        pbuf_take(p, frame, (u16_t)len);
        wifi_rx_frames++;
        wifi_rx_bytes += len;
        if (wifi_netif.input(p, &wifi_netif) != ERR_OK)
            pbuf_free(p);
        dns_merge();
    }
    net_unlock(daif);
}

// ---- 機械の名前と mDNS（2026-12-18。NAME.local の名前でつながる。lwIP の apps/mdns）----
// 名前は /etc/hostname の 1 行目（Linux と同じ。なければ monocs）。USB と Wi-Fi の口で、NAME.local の A のレコード
// と、_ssh._tcp（22）・_http._tcp（80）を知らせる。同じ名前の機械がいれば、lwIP が調べて（probing）知らせてくる
// ので、NAME-2・NAME-3… に変える（dmesg に書く）。Monocs から NAME.local を引くのは lwIP の dns.c
// （LWIP_DNS_SUPPORT_MDNS_QUERIES）

const char *net_hostname(void)
{
    return host_name;
}

static int mdns_suffix = 1;

static void mdns_result(struct netif *netif, u8_t result, s8_t slot)
{
    if (result != MDNS_PROBING_CONFLICT || slot >= 0 || mdns_suffix >= 9)
        return;
    char name[sizeof host_name + 4];
    snprintf(name, sizeof name, "%s-%d", host_name, ++mdns_suffix);
    klog_printf("mdns: %s.local is used by another machine; using %s.local on %c%c", host_name, name,
                netif->name[0], netif->name[1]);
    mdns_resp_rename_netif(netif, name);
    for (s8_t i = 0; i < MDNS_MAX_SERVICES; i++)
        mdns_resp_rename_service(netif, (u8_t)i, name);
}

// net_lock の中で
static void mdns_add(struct netif *n)
{
    if (mdns_resp_add_netif(n, host_name) != ERR_OK)
        return;
    mdns_resp_add_service(n, host_name, "_ssh", DNSSD_PROTO_TCP, 22, nullptr, nullptr);
    mdns_resp_add_service(n, host_name, "_http", DNSSD_PROTO_TCP, 80, nullptr, nullptr);
}

void net_mdns_start(void)
{
    FILE *fp = fopen("/etc/hostname", "r");
    if (fp) {
        char buf[sizeof host_name];
        long n = (long)fread(buf, 1, sizeof buf - 1, fp);
        fclose(fp);
        size_t len = 0;
        // 1 行目の、名前に使える文字（英数字と -）だけ（RFC 1123）
        while (n > 0 && len < (size_t)n && ((buf[len] >= 'a' && buf[len] <= 'z') || (buf[len] >= 'A' && buf[len] <= 'Z') ||
                                            (buf[len] >= '0' && buf[len] <= '9') || buf[len] == '-'))
            len++;
        if (len > 0 && (len == (size_t)n || buf[len] == '\n' || buf[len] == '\r')) {
            memcpy(host_name, buf, len);
            host_name[len] = '\0';
        }
    }
    if (!ready || mdns_on)
        return;
    uint64_t daif = net_lock();
    mdns_resp_init();
    mdns_resp_register_name_result_cb(mdns_result);
    mdns_on = true;
    if (usb_attached)
        mdns_add(&usb_netif);
    if (wifi_attached)
        mdns_add(&wifi_netif);
    net_unlock(daif);
}

void net_wifi_attach(const uint8_t mac[6])
{
    uint64_t daif = net_lock();
    if (!wifi_attached) {
        ip4_addr_t zero;
        ip4_addr_set_zero(&zero);
        netif_add(&wifi_netif, &zero, &zero, &zero, nullptr, wifi_netif_init, ethernet_input);
        wifi_attached = true;
        memcpy(wifi_netif.hwaddr, mac, 6);
        if (getentropy(wifi_iid, sizeof wifi_iid) != 0)
            memcpy(wifi_iid + 2, mac, 6);
        wifi_iid[0] &= 0xFC;    // u・g のビットは 0（世界で 1 つの番号ではない）
        set_linklocal(&wifi_netif, wifi_iid);
        dhcp6_enable_stateless(&wifi_netif);    // ルーターの知らせに O の印があれば聞く
        if (mdns_on)
            mdns_add(&wifi_netif);
    }
    memcpy(wifi_netif.hwaddr, mac, 6);
    wifi_set_rx_hook(wifi_rx);
    net_unlock(daif);
}

int net_wifi_multicast(uint8_t list[][6], int max)
{
    // mDNS（224.0.0.251・ff02::fb）、全ホスト（224.0.0.1・ff02::1 = ルーターの知らせ）、近隣探索（ff02::1:ffXX:XXXX。
    // Wi-Fi のアドレスは後ろ半分がどれも同じなので 1 つ）
    const uint8_t m[][6] = {{0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb}, {0x01, 0x00, 0x5e, 0x00, 0x00, 0x01},
                            {0x33, 0x33, 0x00, 0x00, 0x00, 0x01}, {0x33, 0x33, 0x00, 0x00, 0x00, 0xfb},
                            {0x33, 0x33, 0xff, wifi_iid[5], wifi_iid[6], wifi_iid[7]}};
    int n = (int)(sizeof m / sizeof m[0]);
    n = n < max ? n : max;
    memcpy(list, m, (size_t)n * 6);
    return n;
}

static bool ipv4_off;

// wifi ipv4 off|on: Wi-Fi の IPv4 をやめる・使う（IPv6 だけのネットワークと同じ状態を試す）。再起動すると戻る
void net_wifi_ipv4(bool on)
{
    uint64_t daif = net_lock();
    if (wifi_attached && on == ipv4_off) {
        ipv4_off = !on;
        if (!on) {
            dhcp_release_and_stop(&wifi_netif);
            memset(dns_known[0], 0, sizeof dns_known[0]);
            dns_apply();
        } else if (netif_is_link_up(&wifi_netif)) {
            dhcp_start(&wifi_netif);
        }
    }
    net_unlock(daif);
}

// アクセスポイントにつながった・切れた。つながったら DHCP でアドレスをもらい、インターネットへの道（既定の
// 経路）を Wi-Fi にする。USB の 192.168.7.0/24 はそのまま USB を通る
void net_wifi_link(bool up)
{
    if (!wifi_attached)
        return;
    uint64_t daif = net_lock();
    if (up) {
        netif_ip6_addr_set_state(&wifi_netif, 0, IP6_ADDR_TENTATIVE);   // 同じアドレスがないか調べてから使う
        netif_set_up(&wifi_netif);
        netif_set_link_up(&wifi_netif);
        netif_set_default(&wifi_netif);
        if (!ipv4_off)
            dhcp_start(&wifi_netif);
    } else {
        dhcp_release_and_stop(&wifi_netif);
        dns_forget();   // 前のネットワークのサーバー
        for (int i = 0; i < LWIP_IPV6_NUM_ADDRESSES; i++)   // 次につなぐ先では、別の頭を知らされる
            netif_ip6_addr_set_state(&wifi_netif, (s8_t)i, IP6_ADDR_INVALID);
        netif_set_link_down(&wifi_netif);
        netif_set_down(&wifi_netif);
        netif_set_default(usb_attached ? &usb_netif : nullptr);
    }
    net_unlock(daif);
}

bool net_wifi_address(char *ip, char *mask, char *gw, int size)
{
    if (!wifi_attached)
        return false;
    uint64_t daif = net_lock();
    bool bound = dhcp_supplied_address(&wifi_netif);
    if (ip)
        snprintf(ip, size, "%s", ip4addr_ntoa(netif_ip4_addr(&wifi_netif)));
    if (mask)
        snprintf(mask, size, "%s", ip4addr_ntoa(netif_ip4_netmask(&wifi_netif)));
    if (gw)
        snprintf(gw, size, "%s", ip4addr_ntoa(netif_ip4_gw(&wifi_netif)));
    net_unlock(daif);
    return bound;
}

// ---- TCP のエコー（RFC 862、ポート 7）。USB イーサネットの速さと一致を確かめるためのもの（tools/test/echotest.py、hwcheck.sh）----

static err_t echo_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    (void)arg;
    (void)err;
    if (!p) {   // 相手が閉じた
        tcp_close(pcb);
        return ERR_OK;
    }
    // 送信バッファに入る分だけ送り返す（入らなければ、受け取りを遅らせて相手を待たせる）
    u16_t n = p->tot_len;
    if (n > tcp_sndbuf(pcb))
        return ERR_MEM;     // lwIP があとでもう一度渡してくれる
    for (struct pbuf *q = p; q; q = q->next)
        tcp_write(pcb, q->payload, q->len, TCP_WRITE_FLAG_COPY);
    tcp_output(pcb);
    tcp_recved(pcb, n);
    pbuf_free(p);
    return ERR_OK;
}

static err_t echo_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK || !pcb)
        return ERR_VAL;
    tcp_recv(pcb, echo_recv);
    return ERR_OK;
}

static void echo_init(void)
{
    struct tcp_pcb *pcb = tcp_new();
    // USB からだけ受ける（確認用で、認証がない。Wi-Fi からは受けない）。アドレスだけでなく口も決める:
    // lwIP は、ほかの口のアドレスあてのパケットも受け取るので（Wi-Fi の側から 192.168.7.2 あてに送れる）
    if (!pcb || tcp_bind(pcb, netif_ip_addr4(&usb_netif), 7) != ERR_OK)
        return;
    tcp_bind_netif(pcb, &usb_netif);
    pcb = tcp_listen(pcb);
    tcp_accept(pcb, echo_accept);
}

struct netif *net_netif_of_addr(const struct ip4_addr *addr)
{
    if (ip4_addr_isany(addr))
        return nullptr;
    if (ip4_addr_eq(addr, netif_ip4_addr(&usb_netif)))
        return &usb_netif;
    if (wifi_attached && ip4_addr_eq(addr, netif_ip4_addr(&wifi_netif)))
        return &wifi_netif;
    return nullptr;
}

int net_input_kind(void)
{
    // 折り返したもの（lo と、自分のアドレスあて）は、この機械の中のプログラムから。USB と同じく認証なし
    // （2026-12-11、ユーザーと合意）。送り元のアドレスでは決めない（Wi-Fi から偽れるため）
    if (in_loop_poll)
        return NET_IF_USB;
    return wifi_attached && ip_current_input_netif() == &wifi_netif ? NET_IF_WIFI : NET_IF_USB;
}

void net_init(bool usb)
{
    uint64_t daif = net_lock();
    lwip_init();            // 口 lo（127.0.0.1/8）もここで（lwipopts.h の LWIP_NETIF_LOOPBACK）
    if (!usb) {
        // USB の機器がない（QEMU など）: ループバックだけ（2026-12-11。QEMU でもソケットの試験ができる）
        ready = true;
        net_unlock(daif);
        return;
    }
    usb_attached = true;
    ip4_addr_t ip, mask, gw;
    // NET_IP_ADDR は「a, b, c, d」なので、展開してから IP4_ADDR に渡す
#define SET_ADDR(addr, ...) IP4_ADDR(addr, __VA_ARGS__)
    SET_ADDR(&ip, NET_IP_ADDR);
    SET_ADDR(&mask, NET_NETMASK);
#undef SET_ADDR
    ip4_addr_set_zero(&gw);
    netif_add(&usb_netif, &ip, &mask, &gw, nullptr, usb_netif_init, ethernet_input);
    netif_set_default(&usb_netif);
    netif_create_ip6_linklocal_address(&usb_netif, 1);
    netif_set_up(&usb_netif);
    netif_set_link_up(&usb_netif);
    echo_init();
    ready = true;
    net_unlock(daif);
}

void net_status(void)
{
    printf("net: %s, rx %llu frames (no memory %llu), tx %llu frames (failed %llu)\n",
           ipaddr_ntoa(&usb_netif.ip_addr), (unsigned long long)rx_frames,
           (unsigned long long)rx_nomem, (unsigned long long)tx_frames, (unsigned long long)tx_fail);
    if (v6_filtered)
        printf("net: dropped %llu IPv6 packets from outside the LAN\n", (unsigned long long)v6_filtered);
    if (wifi_attached)
        printf("net: wifi %s, rx %llu frames, tx %llu frames (failed %llu)\n", ipaddr_ntoa(&wifi_netif.ip_addr),
               (unsigned long long)wifi_rx_frames, (unsigned long long)wifi_tx_frames,
               (unsigned long long)wifi_tx_fail);
}

// ---- 口の様子（monocs_netif_list。/usr/bin/ip。2026-11-27）----

static void netif_info(monocs_netif *o, struct netif *n, const char *name, int kind, bool link, uint64_t rx,
                       uint64_t tx, uint64_t txerr, uint64_t drop, uint64_t rxb, uint64_t txb)
{
    memset(o, 0, sizeof(*o));
    snprintf(o->name, sizeof o->name, "%s", name);
    o->kind = kind;
    memcpy(o->mac, n->hwaddr, 6);
    o->mtu = n->mtu;
    o->up = netif_is_up(n);
    o->link = link && netif_is_link_up(n);
    o->dhcp = kind == NET_IF_WIFI && dhcp_supplied_address(n);
    o->is_default = netif_default == n;
    o->addr = ip4_addr_get_u32(netif_ip4_addr(n));
    o->netmask = ip4_addr_get_u32(netif_ip4_netmask(n));
    o->gw = ip4_addr_get_u32(netif_ip4_gw(n));
    o->rx_packets = rx;
    o->tx_packets = tx;
    o->tx_errors = txerr;
    o->rx_dropped = drop;
    o->rx_bytes = rxb;
    o->tx_bytes = txb;
}

bool net_ready(void)
{
    return ready;
}

int net_netif_list(monocs_netif *out, int max)
{
    if (!ready || !out || max <= 0)
        return 0;
    uint64_t daif = net_lock();
    int n = 0;
    struct netif *lo = netif_find("lo0");      // lwIP の口 lo（127.0.0.1/8。lwipopts.h の LWIP_NETIF_LOOPBACK）
    if (lo) {
        netif_info(&out[n], lo, "lo", 2 /* MONOCS_NETIF_LOOPBACK */, true, lo_rx, lo_rx, 0, 0, lo_rx_bytes,
                   lo_rx_bytes);
        out[n++].mtu = 65536;   // lwIP の lo は大きさの上限がない（0）。Linux と同じ値を見せる
    }
    // USB の線がつながっている = ホストがデータのインターフェースを使っている（ECM の代替設定 1）
    if (usb_attached && n < max)
        netif_info(&out[n++], &usb_netif, "usb0", NET_IF_USB, usb_eth_active(), rx_frames, tx_frames, tx_fail,
                   rx_nomem, rx_bytes, tx_bytes);
    if (wifi_attached && n < max)
        netif_info(&out[n++], &wifi_netif, "wlan0", NET_IF_WIFI, true, wifi_rx_frames, wifi_tx_frames,
                   wifi_tx_fail, 0, wifi_rx_bytes, wifi_tx_bytes);
    net_unlock(daif);
    return n;
}

int net_netif6_list(monocs_netif6 *out, int max)
{
    if (!ready || !out || max <= 0)
        return 0;
    uint64_t daif = net_lock();
    int n = 0;
    for (int idx = 1; idx <= MONOCS_NETIF_MAX; idx++) {
        struct netif *nif = netif_of_ifindex((uint32_t)idx);
        if (!nif || !netif_is_up(nif))
            continue;
        // Linux の ip と同じく、新しく作ったもの（インターネットに出られるもの）が先、リンクローカルが最後
        for (int k = 1; k <= LWIP_IPV6_NUM_ADDRESSES && n < max; k++) {
            int i = k % LWIP_IPV6_NUM_ADDRESSES;
            u8_t st = netif_ip6_addr_state(nif, i);
            if (ip6_addr_isinvalid(st))
                continue;
            const ip6_addr_t *a = netif_ip6_addr(nif, i);
            monocs_netif6 *o = &out[n++];
            memset(o, 0, sizeof *o);
            o->ifindex = idx;
            memcpy(o->addr, a->addr, 16);
            bool lo = ip6_addr_isloopback(a);
            o->prefix = lo ? 128 : 64;
            o->scope = lo ? 0x10 : ip6_addr_islinklocal(a) ? 0x20 : 0;
            o->dynamic = !netif_ip6_addr_isstatic(nif, i);
            o->tentative = ip6_addr_istentative(st);
            o->duplicated = ip6_addr_isduplicated(st);
            o->deprecated = o->dynamic && ip6_addr_isdeprecated(st);     // lo の ::1 も同じ値を使う
            o->valid_lft = netif_ip6_addr_valid_life(nif, i);
            o->preferred_lft = netif_ip6_addr_pref_life(nif, i);
        }
    }
    for (int i = 0; i < LWIP_ND6_NUM_ROUTERS && n < max; i++) {
        const struct nd6_neighbor_cache_entry *e = default_router_list[i].neighbor_entry;
        if (!e || !e->netif || default_router_list[i].invalidation_timer == 0)
            continue;
        monocs_netif6 *o = &out[n++];
        memset(o, 0, sizeof *o);
        o->ifindex = ifindex_of(e->netif);
        o->router = o->dynamic = true;
        memcpy(o->addr, e->next_hop_address.addr, 16);
        o->valid_lft = default_router_list[i].invalidation_timer;
    }
    net_unlock(daif);
    return n;
}

// ---- 接続の一覧（monocs_netconn_list。/usr/bin/ss。2026-11-27）----

static void conn_tcp(monocs_netconn *o, const struct tcp_pcb *p)
{
    memset(o, 0, sizeof(*o));
    o->proto = 6;
    o->state = (int)p->state;
    o->laddr = ip4_addr_get_u32(ip_2_ip4(&p->local_ip));
    o->raddr = ip4_addr_get_u32(ip_2_ip4(&p->remote_ip));
    o->lport = p->local_port;
    o->rport = p->remote_port;
    o->sendq = p->snd_lbb - p->lastack;
}

// IPv4 だけの口（ほかは net_netconn6_list）
#define ONLY_V4(p) (IP_GET_TYPE(&(p)->local_ip) == IPADDR_TYPE_V4)

int net_netconn_list(monocs_netconn *out, int max)
{
    if (!ready || !out || max <= 0)
        return 0;
    uint64_t daif = net_lock();
    int n = 0;
    for (struct tcp_pcb_listen *l = tcp_listen_pcbs.listen_pcbs; l && n < max; l = l->next) {
        if (!ONLY_V4(l))
            continue;
        monocs_netconn *o = &out[n++];
        memset(o, 0, sizeof(*o));
        o->proto = 6;
        o->state = (int)LISTEN;
        o->laddr = ip4_addr_get_u32(ip_2_ip4(&l->local_ip));
        o->lport = l->local_port;
#if TCP_LISTEN_BACKLOG
        o->sendq = l->backlog;
        o->recvq = l->accepts_pending;
#endif
    }
    for (struct tcp_pcb *p = tcp_active_pcbs; p && n < max; p = p->next)
        if (ONLY_V4(p))
            conn_tcp(&out[n++], p);
    for (struct tcp_pcb *p = tcp_tw_pcbs; p && n < max; p = p->next)
        if (ONLY_V4(p))
            conn_tcp(&out[n++], p);
    for (struct udp_pcb *u = udp_pcbs; u && n < max; u = u->next) {
        if (!ONLY_V4(u))
            continue;
        monocs_netconn *o = &out[n++];
        memset(o, 0, sizeof(*o));
        o->proto = 17;
        o->state = MONOCS_TCP_CLOSED;
        o->laddr = ip4_addr_get_u32(ip_2_ip4(&u->local_ip));
        o->raddr = ip4_addr_get_u32(ip_2_ip4(&u->remote_ip));
        o->lport = u->local_port;
        o->rport = u->remote_port;
    }
    net_unlock(daif);
    return n;
}

static void conn6(monocs_netconn6 *o, int proto, int state, const ip_addr_t *l, const ip_addr_t *r, u16_t lp, u16_t rp)
{
    memset(o, 0, sizeof *o);
    o->proto = proto;
    o->state = state;
    o->dual = IP_IS_ANY_TYPE_VAL(*l);
    memcpy(o->laddr, ip_2_ip6(l)->addr, 16);
    o->lscope = o->dual ? 0 : scope_of(ip_2_ip6(l));
    if (r && IP_IS_V6(r)) {
        memcpy(o->raddr, ip_2_ip6(r)->addr, 16);
        o->rscope = scope_of(ip_2_ip6(r));
    }
    o->lport = lp;
    o->rport = rp;
}

int net_netconn6_list(monocs_netconn6 *out, int max)
{
    if (!ready || !out || max <= 0)
        return 0;
    uint64_t daif = net_lock();
    int n = 0;
    for (struct tcp_pcb_listen *l = tcp_listen_pcbs.listen_pcbs; l && n < max; l = l->next)
        if (!ONLY_V4(l)) {
            conn6(&out[n], 6, (int)LISTEN, &l->local_ip, nullptr, l->local_port, 0);
#if TCP_LISTEN_BACKLOG
            out[n].sendq = l->backlog;
            out[n].recvq = l->accepts_pending;
#endif
            n++;
        }
    struct tcp_pcb *lists[] = {tcp_active_pcbs, tcp_tw_pcbs};
    for (int k = 0; k < 2; k++)
        for (struct tcp_pcb *p = lists[k]; p && n < max; p = p->next)
            if (!ONLY_V4(p)) {
                conn6(&out[n], 6, (int)p->state, &p->local_ip, &p->remote_ip, p->local_port, p->remote_port);
                out[n++].sendq = p->snd_lbb - p->lastack;
            }
    for (struct udp_pcb *u = udp_pcbs; u && n < max; u = u->next)
        if (!ONLY_V4(u))
            conn6(&out[n++], 17, MONOCS_TCP_CLOSED, &u->local_ip, &u->remote_ip, u->local_port, u->remote_port);
    net_unlock(daif);
    return n;
}
