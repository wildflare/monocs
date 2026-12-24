// ネットワーク: USB イーサネット（os/board/rpi3/usb.c の CDC-ECM）と lwIP（third_party/lwip）のつなぎ。
// lwIP は NO_SYS=1（OS の仕組みを使わない）で、raw API（コールバック）を使う。
// lwIP を呼べるのは一度に 1 か所だけなので、すべて net_lock の中で呼ぶ（USB の割り込みの受信、
// タイマー割り込みの lwIP のタイマー、アプリやコンソールからの送信）。
// 出典: lwIP の doc/NO_SYS_SampleCode.c、src/netif/ethernet.c、include/lwip/netif.h

#include <string.h>
#include "net.h"
#include "lwip/etharp.h"
#include "lwip/ethip6.h"
#include "lwip/init.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/timeouts.h"
#include "usb.h"
#include "wifi.h"
#include "net_int.h"
#include "tcp_int.h"
#include "capture.h"

struct netif net_usb_if;
bool net_started, net_wifi_attached, net_usb_attached;
uint64_t net_rx_frames, net_tx_frames, net_rx_nomem, net_tx_fail;
uint64_t net_wifi_rx_frames, net_wifi_tx_frames, net_wifi_tx_fail;
uint64_t net_rx_bytes, net_tx_bytes, net_wifi_rx_bytes, net_wifi_tx_bytes;   // ip -s link

// ---- ネットワークのインターフェース（USB イーサネット） ----

static err_t usb_linkoutput(struct netif *netif, struct pbuf *p)
{
    (void)netif;
    static uint8_t frame[1514];
    if (p->tot_len > sizeof(frame))
        return ERR_IF;
    pbuf_copy_partial(p, frame, p->tot_len, 0);
    net_capture(net_ifindex_of(&net_usb_if), true, frame, p->tot_len);
    if (!usb_eth_send(frame, p->tot_len)) {
        net_tx_fail++;
        return ERR_IF;
    }
    net_tx_frames++;
    net_tx_bytes += p->tot_len;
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
    if (!net_started)
        return;
    uint64_t daif = net_lock();
    net_capture(net_ifindex_of(&net_usb_if), false, frame, len);
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (!p) {
        net_rx_nomem++;
    } else {
        pbuf_take(p, frame, (u16_t)len);
        net_rx_frames++;
        net_rx_bytes += len;
        if (net_usb_if.input(p, &net_usb_if) != ERR_OK)
            pbuf_free(p);
    }
    net_unlock(daif);
}

void net_timer(void)
{
    if (!net_started)
        return;
    uint64_t daif = net_lock();
    sys_check_timeouts();
    tcp_loss_timer();
    net_unlock(daif);
    wifi_net_poll();        // Wi-Fi のチップから届いたものを読み、待たせている送信を送る（バスが空いていれば）
    if (net_wifi_attached && netif_is_link_up(&net_wifi_if) && !wifi_link_up())
        net_wifi_link(false);   // アクセスポイントから切られた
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
    if (!pcb || tcp_bind(pcb, netif_ip_addr4(&net_usb_if), 7) != ERR_OK)
        return;
    tcp_bind_netif(pcb, &net_usb_if);
    pcb = tcp_listen(pcb);
    tcp_accept(pcb, echo_accept);
}

struct netif *net_netif_of_addr(const struct ip4_addr *addr)
{
    if (ip4_addr_isany(addr))
        return nullptr;
    if (ip4_addr_eq(addr, netif_ip4_addr(&net_usb_if)))
        return &net_usb_if;
    if (net_wifi_attached && ip4_addr_eq(addr, netif_ip4_addr(&net_wifi_if)))
        return &net_wifi_if;
    return nullptr;
}

int net_input_kind(void)
{
    // 折り返したもの（lo と、自分のアドレスあて）は、この機械の中のプログラムから。USB と同じく認証なし
    // （2026-12-11、ユーザーと合意）。送り元のアドレスでは決めない（Wi-Fi から偽れるため）
    if (net_in_loop_poll)
        return NET_IF_USB;
    return net_wifi_attached && ip_current_input_netif() == &net_wifi_if ? NET_IF_WIFI : NET_IF_USB;
}

void net_init(bool usb)
{
    uint64_t daif = net_lock();
    lwip_init();            // 口 lo（127.0.0.1/8）もここで（lwipopts.h の LWIP_NETIF_LOOPBACK）
    if (!usb) {
        // USB の機器がない（QEMU など）: ループバックだけ（2026-12-11。QEMU でもソケットの試験ができる）
        net_started = true;
        net_unlock(daif);
        return;
    }
    net_usb_attached = true;
    ip4_addr_t ip, mask, gw;
    // NET_IP_ADDR は「a, b, c, d」なので、展開してから IP4_ADDR に渡す
#define SET_ADDR(addr, ...) IP4_ADDR(addr, __VA_ARGS__)
    SET_ADDR(&ip, NET_IP_ADDR);
    SET_ADDR(&mask, NET_NETMASK);
#undef SET_ADDR
    ip4_addr_set_zero(&gw);
    netif_add(&net_usb_if, &ip, &mask, &gw, nullptr, usb_netif_init, ethernet_input);
    netif_set_default(&net_usb_if);
    netif_create_ip6_linklocal_address(&net_usb_if, 1);
    netif_set_up(&net_usb_if);
    netif_set_link_up(&net_usb_if);
    echo_init();
    net_started = true;
    net_unlock(daif);
}
