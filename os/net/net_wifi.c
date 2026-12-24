// 内蔵 Wi-Fi の口（os/board/rpi3/wifi.c と lwIP のつなぎ）

#include <string.h>
#include "net.h"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/ethip6.h"
#include "lwip/dhcp6.h"
#include "wifi.h"
#include "net_int.h"
#include "capture.h"

struct netif net_wifi_if;

// ---- IPv6（2026-12-22） ----
// 口のアドレスは、リンクローカル（fe80::）を自分で作り、インターネットに出られるアドレスはルーターの知らせ（RA）の頭
// （プレフィックス）に、リンクローカルと同じ後ろ半分を付けて lwIP が作る（SLAAC）。Wi-Fi の後ろ半分は起動ごとの乱数
// （MAC アドレスから作ると、通信の相手に MAC アドレスが見えるため）。USB は MAC アドレスから（いつも同じ）

int getentropy(void *buf, size_t len);  // os/board の rng.c（unistd.h は lwIP の ssize_t とぶつかる）

bool net_wifi_address6(net_addr *out)
{
    uint64_t daif = net_lock();
    bool r = false;
    for (int i = 1; net_wifi_attached && !r && i < LWIP_IPV6_NUM_ADDRESSES; i++)
        if (ip6_addr_isvalid(netif_ip6_addr_state(&net_wifi_if, i)) && ip6_addr_isglobal(netif_ip6_addr(&net_wifi_if, i))) {
            net_addr_from_ip(out, netif_ip_addr6(&net_wifi_if, i));
            r = true;
        }
    net_unlock(daif);
    return r;
}

// ---- ネットワークのインターフェース（内蔵 Wi-Fi。os/board/rpi3/wifi.c。アドレスは DHCP）----

static err_t wifi_linkoutput(struct netif *netif, struct pbuf *p)
{
    (void)netif;
    static uint8_t frame[1514];
    if (p->tot_len > sizeof(frame))
        return ERR_IF;
    uint64_t daif = net_lock();     // frame を共有するので（lwIP からはいつもロックの中だが念のため）
    pbuf_copy_partial(p, frame, p->tot_len, 0);
    net_capture(net_ifindex_of(&net_wifi_if), true, frame, p->tot_len);
    bool ok = wifi_send_eth(frame, p->tot_len);
    net_unlock(daif);
    if (!ok) {
        net_wifi_tx_fail++;
        return ERR_IF;
    }
    net_wifi_tx_frames++;
    net_wifi_tx_bytes += p->tot_len;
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
    netif->hostname = net_host_name;    // DHCP で知らせる名前
#endif
    return ERR_OK;
}

static void wifi_rx(const uint8_t *frame, uint32_t len)
{
    if (!net_started || !net_wifi_attached)
        return;
    uint64_t daif = net_lock();
    net_capture(net_ifindex_of(&net_wifi_if), false, frame, len);
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (!p) {
        net_rx_nomem++;
    } else {
        pbuf_take(p, frame, (u16_t)len);
        net_wifi_rx_frames++;
        net_wifi_rx_bytes += len;
        if (net_wifi_if.input(p, &net_wifi_if) != ERR_OK)
            pbuf_free(p);
        net_dns_merge();
    }
    net_unlock(daif);
}

void net_wifi_attach(const uint8_t mac[6])
{
    uint64_t daif = net_lock();
    if (!net_wifi_attached) {
        ip4_addr_t zero;
        ip4_addr_set_zero(&zero);
        netif_add(&net_wifi_if, &zero, &zero, &zero, nullptr, wifi_netif_init, ethernet_input);
        net_wifi_attached = true;
        memcpy(net_wifi_if.hwaddr, mac, 6);
        if (getentropy(net_wifi_iid, sizeof net_wifi_iid) != 0)
            memcpy(net_wifi_iid + 2, mac, 6);
        net_wifi_iid[0] &= 0xFC;    // u・g のビットは 0（世界で 1 つの番号ではない）
        net_set_linklocal(&net_wifi_if, net_wifi_iid);
        dhcp6_enable_stateless(&net_wifi_if);    // ルーターの知らせに O の印があれば聞く
        if (net_mdns_on)
            net_mdns_add(&net_wifi_if);
    }
    memcpy(net_wifi_if.hwaddr, mac, 6);
    wifi_set_rx_hook(wifi_rx);
    net_unlock(daif);
}

int net_wifi_multicast(uint8_t list[][6], int max)
{
    // mDNS（224.0.0.251・ff02::fb）、全ホスト（224.0.0.1・ff02::1 = ルーターの知らせ）、近隣探索（ff02::1:ffXX:XXXX。
    // Wi-Fi のアドレスは後ろ半分がどれも同じなので 1 つ）
    const uint8_t m[][6] = {{0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb}, {0x01, 0x00, 0x5e, 0x00, 0x00, 0x01},
                            {0x33, 0x33, 0x00, 0x00, 0x00, 0x01}, {0x33, 0x33, 0x00, 0x00, 0x00, 0xfb},
                            {0x33, 0x33, 0xff, net_wifi_iid[5], net_wifi_iid[6], net_wifi_iid[7]}};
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
    if (net_wifi_attached && on == ipv4_off) {
        ipv4_off = !on;
        if (!on) {
            dhcp_release_and_stop(&net_wifi_if);
            memset(net_dns_known[0], 0, sizeof net_dns_known[0]);
            net_dns_apply();
        } else if (netif_is_link_up(&net_wifi_if)) {
            dhcp_start(&net_wifi_if);
        }
    }
    net_unlock(daif);
}

// アクセスポイントにつながった・切れた。つながったら DHCP でアドレスをもらい、インターネットへの道（既定の
// 経路）を Wi-Fi にする。USB の 192.168.7.0/24 はそのまま USB を通る
void net_wifi_link(bool up)
{
    if (!net_wifi_attached)
        return;
    uint64_t daif = net_lock();
    if (up) {
        netif_ip6_addr_set_state(&net_wifi_if, 0, IP6_ADDR_TENTATIVE);   // 同じアドレスがないか調べてから使う
        netif_set_up(&net_wifi_if);
        netif_set_link_up(&net_wifi_if);
        netif_set_default(&net_wifi_if);
        if (!ipv4_off)
            dhcp_start(&net_wifi_if);
    } else {
        dhcp_release_and_stop(&net_wifi_if);
        net_dns_forget();   // 前のネットワークのサーバー
        for (int i = 0; i < LWIP_IPV6_NUM_ADDRESSES; i++)   // 次につなぐ先では、別の頭を知らされる
            netif_ip6_addr_set_state(&net_wifi_if, (s8_t)i, IP6_ADDR_INVALID);
        netif_set_link_down(&net_wifi_if);
        netif_set_down(&net_wifi_if);
        netif_set_default(net_usb_attached ? &net_usb_if : nullptr);
    }
    net_unlock(daif);
}

bool net_wifi_address(char *ip, char *mask, char *gw, int size)
{
    if (!net_wifi_attached)
        return false;
    uint64_t daif = net_lock();
    bool bound = dhcp_supplied_address(&net_wifi_if);
    if (ip)
        snprintf(ip, size, "%s", ip4addr_ntoa(netif_ip4_addr(&net_wifi_if)));
    if (mask)
        snprintf(mask, size, "%s", ip4addr_ntoa(netif_ip4_netmask(&net_wifi_if)));
    if (gw)
        snprintf(gw, size, "%s", ip4addr_ntoa(netif_ip4_gw(&net_wifi_if)));
    net_unlock(daif);
    return bound;
}
