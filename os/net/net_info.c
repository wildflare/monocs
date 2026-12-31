// 口と接続の一覧（/usr/bin/ip・ss、usb コマンドの表示）

#include <string.h>
#include "net.h"
#include "lwip/dhcp.h"
#include "lwip/priv/nd6_priv.h"
#include "lwip/priv/tcp_priv.h"
#include "usb.h"
#include "net_int.h"

void net_status(void)
{
    printf("net: %s, rx %llu frames (no memory %llu), tx %llu frames (failed %llu)\n",
           ipaddr_ntoa(&net_usb_if.ip_addr), (unsigned long long)net_rx_frames,
           (unsigned long long)net_rx_nomem, (unsigned long long)net_tx_frames, (unsigned long long)net_tx_fail);
    if (net_v6_filtered)
        printf("net: dropped %llu IPv6 packets from outside the LAN\n", (unsigned long long)net_v6_filtered);
    if (net_tcp_probes)
        printf("net: tcp probed %llu times for a lost last segment\n", (unsigned long long)net_tcp_probes);
    if (net_tcp_again)
        printf("net: tcp resent a lost resend %llu times\n", (unsigned long long)net_tcp_again);
    if (net_tcp_rexmits)
        printf("net: tcp resent %llu segments lost in a row\n", (unsigned long long)net_tcp_rexmits);
    if (net_wifi_attached)
        printf("net: wifi %s, rx %llu frames, tx %llu frames (failed %llu)\n", ipaddr_ntoa(&net_wifi_if.ip_addr),
               (unsigned long long)net_wifi_rx_frames, (unsigned long long)net_wifi_tx_frames,
               (unsigned long long)net_wifi_tx_fail);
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
    return net_started;
}

int net_netif_list(monocs_netif *out, int max)
{
    if (!net_started || !out || max <= 0)
        return 0;
    uint64_t daif = net_lock();
    int n = 0;
    struct netif *lo = netif_find("lo0");      // lwIP の口 lo（127.0.0.1/8。lwipopts.h の LWIP_NETIF_LOOPBACK）
    if (lo) {
        netif_info(&out[n], lo, "lo", 2 /* MONOCS_NETIF_LOOPBACK */, true, net_lo_rx, net_lo_rx, 0, 0, net_lo_rx_bytes,
                   net_lo_rx_bytes);
        out[n++].mtu = 65536;   // lwIP の lo は大きさの上限がない（0）。Linux と同じ値を見せる
    }
    // USB の線がつながっている = ホストがデータのインターフェースを使っている（ECM の代替設定 1）
    if (net_usb_attached && n < max)
        netif_info(&out[n++], &net_usb_if, "usb0", NET_IF_USB, usb_eth_active(), net_rx_frames, net_tx_frames, net_tx_fail,
                   net_rx_nomem, net_rx_bytes, net_tx_bytes);
    if (net_wifi_attached && n < max)
        netif_info(&out[n++], &net_wifi_if, "wlan0", NET_IF_WIFI, true, net_wifi_rx_frames, net_wifi_tx_frames,
                   net_wifi_tx_fail, 0, net_wifi_rx_bytes, net_wifi_tx_bytes);
    net_unlock(daif);
    return n;
}

int net_netif6_list(monocs_netif6 *out, int max)
{
    if (!net_started || !out || max <= 0)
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
        o->ifindex = net_ifindex_of(e->netif);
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
    if (!net_started || !out || max <= 0)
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
    o->lscope = o->dual ? 0 : net_scope_of(ip_2_ip6(l));
    if (r && IP_IS_V6(r)) {
        memcpy(o->raddr, ip_2_ip6(r)->addr, 16);
        o->rscope = net_scope_of(ip_2_ip6(r));
    }
    o->lport = lp;
    o->rport = rp;
}

int net_netconn6_list(monocs_netconn6 *out, int max)
{
    if (!net_started || !out || max <= 0)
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
