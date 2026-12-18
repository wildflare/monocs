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
    uint32_t src, dst, ports;
    uint32_t seq, ack, wnd;
} lo_acks[LO_ACKS];
static uint64_t lo_dup_acks;

static bool loop_dup_ack(const struct pbuf *q)
{
    const uint8_t *b = q->payload;
    if (q->len < 20 || (b[0] >> 4) != 4 || b[9] != 6)
        return false;
    unsigned ihl = (b[0] & 15) * 4u;
    unsigned total = (unsigned)(b[2] << 8 | b[3]);
    if (q->len < ihl + 20 || total > q->len)
        return false;
    const uint8_t *t = b + ihl;
    unsigned doff = (t[12] >> 4) * 4u;
    if ((t[13] & 0x3f) != 0x10 || total != ihl + doff)   // ACK だけ（SYN・FIN・RST・PSH・URG なし）、データなし
        return false;
    uint32_t src, dst;
    memcpy(&src, b + 12, 4);
    memcpy(&dst, b + 16, 4);
    uint32_t ports = (uint32_t)(t[0] << 24 | t[1] << 16 | t[2] << 8 | t[3]);
    uint32_t seq = (uint32_t)t[4] << 24 | (uint32_t)t[5] << 16 | (uint32_t)t[6] << 8 | t[7];
    uint32_t ack = (uint32_t)t[8] << 24 | (uint32_t)t[9] << 16 | (uint32_t)t[10] << 8 | t[11];
    uint32_t wnd = (uint32_t)(t[14] << 8 | t[15]);
    unsigned h = (src ^ dst ^ ports ^ (ports >> 13)) % LO_ACKS;
    if (lo_acks[h].src == src && lo_acks[h].dst == dst && lo_acks[h].ports == ports &&
        lo_acks[h].seq == seq && lo_acks[h].ack == ack && lo_acks[h].wnd == wnd)
        return true;
    lo_acks[h].src = src;
    lo_acks[h].dst = dst;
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
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET | NETIF_FLAG_IGMP;
    netif->output = etharp_output;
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
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET | NETIF_FLAG_IGMP;
    netif->output = etharp_output;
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
        if (mdns_on)
            mdns_add(&wifi_netif);
    }
    memcpy(wifi_netif.hwaddr, mac, 6);
    wifi_set_rx_hook(wifi_rx);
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
        netif_set_up(&wifi_netif);
        netif_set_link_up(&wifi_netif);
        netif_set_default(&wifi_netif);
        dhcp_start(&wifi_netif);
    } else {
        dhcp_release_and_stop(&wifi_netif);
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

int net_netconn_list(monocs_netconn *out, int max)
{
    if (!ready || !out || max <= 0)
        return 0;
    uint64_t daif = net_lock();
    int n = 0;
    for (struct tcp_pcb_listen *l = tcp_listen_pcbs.listen_pcbs; l && n < max; l = l->next) {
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
        conn_tcp(&out[n++], p);
    for (struct tcp_pcb *p = tcp_tw_pcbs; p && n < max; p = p->next)
        conn_tcp(&out[n++], p);
    for (struct udp_pcb *u = udp_pcbs; u && n < max; u = u->next) {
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
