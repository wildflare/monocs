// アプリ・サービスから使える UDP の API（待つ形。monocs.h の monocs_udp_*）。TCP の API（tcp_api.c）と同じ作り
//
// ソケットごとに受信の枠（UDP_SLOTS 個のデータグラム）を持ち、lwIP のコールバック（net_lock の中、主に割り込み）は
// そこに写すだけ。枠がいっぱいなら捨てる（UDP なので届かないこともある）。コールバックの中では malloc しない。
// アプリが終わると（Ctrl-C でも）、そのアプリが開いたソケットは udp_api_close_owner で閉じる（サービスのものは
// サービスを止めたとき）。

#include <stdio.h>
#include <string.h>
#include "udp_api.h"
#include "net.h"
#include "dns_api.h"
#include "lwip/ip_addr.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "timer.h"
#include "../kernel/svc.h"
#include "cpu.h"

#define MAX_SOCKS   8
#define UDP_SLOTS   8
#define UDP_MAX     1472    // 1 つのデータグラムの上限（イーサネットの 1500 - IP 20 - UDP 8）

typedef struct {
    uint16_t len;
    uint16_t port;
    ip_addr_t from;
    uint8_t data[UDP_MAX];
} Datagram;

typedef struct {
    bool used;
    int owner;                      // 開いたもの（0 = アプリ・カーネル、1〜 = サービス。os/kernel/svc.c）
    struct udp_pcb *pcb;
    Datagram slots[UDP_SLOTS];
    int head, count;                // 受け取って、まだ渡していないもの
    uint32_t dropped;
    uint32_t events;                // 届いたデータグラムの数（epoll の EPOLLET）
} Sock;

static Sock socks[MAX_SOCKS];

static bool valid(int h)
{
    return h >= 0 && h < MAX_SOCKS && socks[h].used;
}

// lwIP のコールバック（net_lock の中）
static void on_recv(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    (void)pcb;
    Sock *s = &socks[(int)(intptr_t)arg];
    if (s->count == UDP_SLOTS || p->tot_len > UDP_MAX) {
        s->dropped++;
        pbuf_free(p);
        return;
    }
    Datagram *d = &s->slots[(s->head + s->count) % UDP_SLOTS];
    d->len = (uint16_t)pbuf_copy_partial(p, d->data, p->tot_len, 0);
    d->port = port;
    ip_addr_copy(d->from, *addr);
    s->count++;
    s->events++;
    pbuf_free(p);
    cpu_wake_others();     // 待っているほかのコアを起こす（2026-12-04）
}

static int open_on(const ip_addr_t *local, int port);

// どの口からも、IPv4 と IPv6 の両方で（IPv6 は 2026-12-22）
int udp_api_open(int port)
{
    return open_on(IP_ANY_TYPE, port);
}

// ip のアドレスで受ける（NULL ならどこでも。bind）。ハンドルか -1
int udp_api_open_addr(const char *ip, int port)
{
    ip_addr_t local;
    if (ip && !ipaddr_aton(ip, &local))
        return -1;
    return open_on(ip ? &local : IP4_ADDR_ANY, port);
}

int udp_api_open_na(const net_addr *a, bool v6only, int port)
{
    ip_addr_t local;
    uint64_t daif = net_lock();
    bool ok = net_addr_to_ip(a, &local);
    net_unlock(daif);
    if (!ok)
        return -1;
    if (a->family == 6 && ip_addr_isany(&local) && !v6only)
        ip_addr_copy(local, *IP_ANY_TYPE);      // IPv4 も（tcp_api_listen_na と同じ）
    return open_on(&local, port);
}

static int open_on(const ip_addr_t *local, int port)
{
    uint64_t daif = net_lock();
    int h = -1;
    for (int i = 0; i < MAX_SOCKS; i++)
        if (!socks[i].used) {
            h = i;
            break;
        }
    struct udp_pcb *pcb = h >= 0 ? udp_new_ip_type(IP_GET_TYPE(local)) : nullptr;
    if (!pcb || udp_bind(pcb, local, (u16_t)port) != ERR_OK) {
        if (pcb)
            udp_remove(pcb);
        net_unlock(daif);
        return -1;
    }
    memset(&socks[h], 0, sizeof(Sock));
    socks[h].used = true;
    socks[h].owner = svc_owner();
    socks[h].pcb = pcb;
    udp_recv(pcb, on_recv, (void *)(intptr_t)h);
    net_unlock(daif);
    return h;
}

static int send_to(int h, const ip_addr_t *addr, int port, const void *buf, int len);

int udp_api_sendto(int h, const char *ip, int port, const void *buf, int len)
{
    ip_addr_t addr;
    // 名前のときは待たない: まだ引けていなければ問い合わせを始めて -1（引けたら覚えているので、次は送れる）
    if (len < 0 || len > UDP_MAX || dns_api_lookup(ip, &addr, 0) != 0)
        return -1;
    return send_to(h, &addr, port, buf, len);
}

int udp_api_sendto_na(int h, const net_addr *a, int port, const void *buf, int len)
{
    ip_addr_t addr;
    uint64_t daif = net_lock();
    bool ok = net_addr_to_ip(a, &addr);
    net_unlock(daif);
    return ok && len >= 0 && len <= UDP_MAX ? send_to(h, &addr, port, buf, len) : -1;
}

static int send_to(int h, const ip_addr_t *addr, int port, const void *buf, int len)
{
    uint64_t daif = net_lock();
    if (!valid(h) || !net_reachable(addr)) {
        net_unlock(daif);
        return -1;
    }
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)len, PBUF_RAM);
    err_t err = ERR_MEM;
    if (p) {
        pbuf_take(p, buf, (u16_t)len);
        net_note_udp6(addr, (uint16_t)port);
        err = udp_sendto(socks[h].pcb, p, addr, (u16_t)port);
        pbuf_free(p);
    }
    net_unlock(daif);
    return err == ERR_OK ? len : -1;
}

int udp_api_recvfrom(int h, void *buf, int len, char *ip, int *port, int timeout_ms)
{
    net_addr a;
    int n = udp_api_recvfrom_na(h, buf, len, &a, port, timeout_ms);
    if (n >= 0 && ip) {     // 16 バイトに入るのは IPv4 だけ（IPv6 は空の文字列）
        ip[0] = '\0';
        if (a.family == 4)
            snprintf(ip, 16, "%u.%u.%u.%u", a.b[0], a.b[1], a.b[2], a.b[3]);
    }
    return n;
}

int udp_api_recvfrom_na(int h, void *buf, int len, net_addr *from, int *port, int timeout_ms)
{
    uint64_t start = timer_now_us();
    for (;;) {
        uint64_t daif = net_lock();
        if (!valid(h)) {
            net_unlock(daif);
            return -2;
        }
        Sock *s = &socks[h];
        if (s->count) {
            Datagram *d = &s->slots[s->head];
            int n = d->len < len ? d->len : len;
            memcpy(buf, d->data, (size_t)n);
            net_addr_from_ip(from, &d->from);
            if (port)
                *port = d->port;
            s->head = (s->head + 1) % UDP_SLOTS;
            s->count--;
            net_unlock(daif);
            return n;
        }
        net_unlock(daif);
        if (timeout_ms >= 0 && timer_now_us() - start >= (uint64_t)timeout_ms * 1000)
            return -1;
        cpu_idle(); // 次の割り込み（USB の受信・タイマー）まで眠る（コア 0 だけ）
    }
}

// 待たずに調べる（select・poll）: 受け取ったものがあるか。ハンドルが違えば -1
uint32_t udp_api_events(int h)
{
    return valid(h) ? __atomic_load_n(&socks[h].events, __ATOMIC_RELAXED) : 0;
}

int udp_api_ready(int h, bool *readable)
{
    uint64_t daif = net_lock();
    int r = valid(h) ? 0 : -1;
    if (r == 0)
        *readable = socks[h].count > 0;
    net_unlock(daif);
    return r;
}

// 自分のアドレスとポート。0 で成功
int udp_api_local(int h, net_addr *a, int *port)
{
    uint64_t daif = net_lock();
    bool ok = valid(h);
    if (ok) {
        net_addr_from_ip(a, &socks[h].pcb->local_ip);
        *port = socks[h].pcb->local_port;
    }
    net_unlock(daif);
    return ok ? 0 : -1;
}

void udp_api_close(int h)
{
    uint64_t daif = net_lock();
    if (valid(h)) {
        udp_remove(socks[h].pcb);
        socks[h].used = false;
    }
    net_unlock(daif);
}

void udp_api_close_owner(int owner)
{
    for (int i = 0; i < MAX_SOCKS; i++)
        if (socks[i].used && socks[i].owner == owner)
            udp_api_close(i);
}
