// アプリから使える TCP の API（待つ形。monocs.h の monocs_tcp_*）: 待ち受け・つなぐ・送る・受ける・閉じる
//
// lwIP の raw API（コールバック。net_lock の中、主に割り込みから呼ばれる）と、アプリ（普通の文脈。どのコアからも）
// の間をつなぐ。接続ごとに受信バッファ（128KB）を持ち、コールバックはそこに書くだけ。TCP の窓は、アプリが読んだ分
// だけ開ける（tcp_recved）ので、受信バッファは TCP_WND を超えてあふれない。
// 待つ関数は、条件を調べて少し待つことを繰り返す（lwIP は割り込みで進む）。アプリが終わると（Ctrl-C でも）、
// そのアプリが開いた接続は tcp_api_close_owner で閉じる。
// コールバックの中では malloc しない（割り込みが C ライブラリのロックを持つ処理を止めていることがあるため）。
// 様子を調べる関数は tcp_info.c、続けて落ちたパケットの送り直しは tcp_loss.c

#include <string.h>
#include "tcp_int.h"
#include "dns_api.h"
#include "lwip/ip_addr.h"
#include "timer.h"
#include "../kernel/svc.h"
#include "cpu.h"

Conn tcp_conns[MAX_CONNS];
static uint8_t rx_bufs[MAX_CONNS][RX_SIZE];

// net_lock の中で
static int alloc_conn(int owner)
{
    for (int i = 0; i < MAX_CONNS; i++)
        if (tcp_conns[i].state == C_FREE) {
            Conn *c = &tcp_conns[i];
            memset(c, 0, sizeof(*c));
            c->state = C_CLOSED;
            c->owner = owner;
            c->rx = rx_bufs[i];
            return i;
        }
    return -1;
}

// ---- lwIP のコールバック（net_lock の中） ----

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    (void)pcb;
    (void)err;
    Conn *c = &tcp_conns[(int)(intptr_t)arg];
    if (!p) {
        c->peer_closed = true;
        c->events++;
        cpu_wake_waiters();
        return ERR_OK;
    }
    if (RX_SIZE - 1 - tcp_rx_used(c) < p->tot_len)
        return ERR_MEM;     // 窓を超えて届くことはないはずだが、念のため（lwIP があとで渡し直す）
    for (struct pbuf *q = p; q; q = q->next) {
        // 輪の終わりまでと、先頭に回る分の 2 つに分けて写す
        uint32_t first = RX_SIZE - c->rx_head;
        if (first > q->len)
            first = q->len;
        memcpy(c->rx + c->rx_head, q->payload, first);
        memcpy(c->rx, (const uint8_t *)q->payload + first, q->len - first);
        c->rx_head = (c->rx_head + q->len) % RX_SIZE;
    }
    pbuf_free(p);   // 窓は、アプリが読んだときに開ける
    c->events++;
    cpu_wake_waiters();
    return ERR_OK;
}

static void on_err(void *arg, err_t err)
{
    Conn *c = &tcp_conns[(int)(intptr_t)arg];
    c->refused = err == ERR_RST;
    c->pcb = nullptr;   // lwIP が接続を捨てた（pcb はもうない）
    c->error = true;
    c->peer_closed = true;
    c->events++;
    cpu_wake_waiters();
}

static void attach(int h, struct tcp_pcb *pcb)
{
    Conn *c = &tcp_conns[h];
    c->pcb = pcb;
    c->state = C_CONNECTED;
    tcp_arg(pcb, (void *)(intptr_t)h);
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    tcp_sent(pcb, tcp_loss_on_sent);
    tcp_nagle_disable(pcb);
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    Conn *l = &tcp_conns[(int)(intptr_t)arg];
    if (err != ERR_OK || !pcb)
        return ERR_VAL;
    int h = l->nbacklog < BACKLOG ? alloc_conn(l->owner) : -1;
    if (h < 0) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    attach(h, pcb);
    tcp_conns[h].netif = net_input_kind();  // 今処理しているパケット（ハンドシェイクの最後の ACK）が届いた口
    l->backlog[l->nbacklog++] = h;
    l->events++;
    cpu_wake_waiters();
    return ERR_OK;
}

static err_t on_connected(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)pcb;
    Conn *c = &tcp_conns[(int)(intptr_t)arg];
    if (err == ERR_OK)
        c->state = C_CONNECTED;
    c->events++;
    cpu_wake_waiters();
    return ERR_OK;
}

// ---- API ----

static int listen_on(const ip_addr_t *addr, int port);

// どの口からも、IPv4 と IPv6 の両方で（IPv6 は 2026-12-22 から。LAN の外からの IPv6 は os/net/net_ip6.c の net_ip6_filter
// が入口で捨てる）
int tcp_api_listen(int port)
{
    return listen_on(IP_ANY_TYPE, port);
}

// ip のアドレスに届いた接続だけを受ける（NULL ならどこでも。Linux の bind と同じ）。ip が自分の口（USB・Wi-Fi）の
// アドレスなら、その口から届いたものだけにする（tcp_bind_netif。lwIP は、ほかの口のアドレスあてのパケットも
// 受け取るので、アドレスだけでは Wi-Fi の側から USB のアドレスあてに送ったものを受けてしまう）
int tcp_api_listen_addr(const char *ip, int port)
{
    ip_addr_t addr;
    if (ip && !ipaddr_aton(ip, &addr))
        return -1;
    return listen_on(ip ? &addr : IP4_ADDR_ANY, port);
}

int tcp_api_listen_na(const net_addr *a, bool v6only, int port)
{
    ip_addr_t addr;
    if (!net_addr_to_ip(a, &addr))
        return -1;
    // AF_INET6 の :: は、IPV6_V6ONLY でなければ IPv4 からも受ける（Linux と同じ）
    if (a->family == 6 && ip_addr_isany(&addr) && !v6only)
        ip_addr_copy(addr, *IP_ANY_TYPE);
    return listen_on(&addr, port);
}

// IPv4 と IPv6 の両方で待つ口と、どちらかだけの口（0.0.0.0・IPV6_V6ONLY の ::）が同じポートか（Linux では EADDRINUSE。
// lwIP は種類が違うと別のアドレスとみなして通し、後から待った自分のプログラムが httpd などの接続を取ってしまう）
static bool dual_conflict(const ip_addr_t *addr, int port)
{
    for (int h = 0; h < MAX_CONNS; h++) {
        if (tcp_conns[h].state != C_LISTENING || !tcp_conns[h].pcb || tcp_conns[h].pcb->local_port != port)
            continue;
        const ip_addr_t *o = &tcp_conns[h].pcb->local_ip;
        if (IP_IS_ANY_TYPE_VAL(*addr) != IP_IS_ANY_TYPE_VAL(*o) && ip_addr_isany(addr) && ip_addr_isany(o))
            return true;
    }
    return false;
}

static int listen_on(const ip_addr_t *addr, int port)
{
    uint64_t daif = net_lock();
    int h = port && dual_conflict(addr, port) ? -1 : alloc_conn(svc_owner());
    struct tcp_pcb *pcb = h >= 0 ? tcp_new_ip_type(IP_GET_TYPE(addr)) : nullptr;
    if (pcb)    // 閉じたばかりの接続（TIME_WAIT）が残っていても、同じポートで待ち受けられるように
        ip_set_option(pcb, SOF_REUSEADDR);
    if (pcb && tcp_bind(pcb, addr, (u16_t)port) == ERR_OK) {
        struct netif *nif = IP_IS_V4(addr) ? net_netif_of_addr(ip_2_ip4(addr)) : nullptr;
        if (nif)
            tcp_bind_netif(pcb, nif);
        struct tcp_pcb *lpcb = tcp_listen_with_backlog(pcb, BACKLOG);
        if (lpcb) {
            tcp_conns[h].pcb = lpcb;
            tcp_conns[h].state = C_LISTENING;
            tcp_arg(lpcb, (void *)(intptr_t)h);
            tcp_accept(lpcb, on_accept);
            net_unlock(daif);
            return h;
        }
    }
    if (pcb)
        tcp_close(pcb);
    if (h >= 0)
        tcp_conns[h].state = C_FREE;
    net_unlock(daif);
    return -1;
}

// timeout_ms: 0 = 待たない、負 = いつまでも
static bool expired(uint64_t start, int timeout_ms)
{
    return timeout_ms >= 0 && timer_now_us() - start >= (uint64_t)timeout_ms * 1000;
}

int tcp_api_accept(int lh, int timeout_ms)
{
    uint64_t start = timer_now_us();
    for (;;) {
        uint64_t daif = net_lock();
        if (!tcp_valid(lh, C_LISTENING)) {
            net_unlock(daif);
            return -1;
        }
        Conn *l = &tcp_conns[lh];
        if (l->nbacklog) {
            int h = l->backlog[0];
            memmove(l->backlog, l->backlog + 1, sizeof(int) * --l->nbacklog);
            net_unlock(daif);
            return h;
        }
        net_unlock(daif);
        if (expired(start, timeout_ms))
            return -1;
        cpu_wait(); // 次の割り込み（USB の受信・タイマー）まで眠る
    }
}

// つなぎ始める（待たない。ip は "192.168.7.1" の形）。ハンドルか -1。つながったかは tcp_api_connect_state
static int connect_start(const ip_addr_t *addr, int port)
{
    uint64_t daif = net_lock();
    int h = alloc_conn(svc_owner());
    struct tcp_pcb *pcb = h >= 0 && net_reachable(addr) ? tcp_new_ip_type(IP_GET_TYPE(addr)) : nullptr;
    if (!pcb) {
        if (h >= 0)
            tcp_conns[h].state = C_FREE;
        net_unlock(daif);
        return -1;
    }
    attach(h, pcb);
    tcp_conns[h].state = C_CONNECTING;
    if (tcp_connect(pcb, addr, (u16_t)port, on_connected) != ERR_OK) {
        tcp_abort(pcb);
        tcp_conns[h].state = C_FREE;
        net_unlock(daif);
        return -1;
    }
    net_unlock(daif);
    return h;
}

int tcp_api_connect_start_na(const net_addr *a, int port)
{
    ip_addr_t addr;
    return net_addr_to_ip(a, &addr) ? connect_start(&addr, port) : -1;
}

// 1 = つながった、0 = つないでいる途中、-1 = つながらなかった（断られた・ハンドルが違う）
int tcp_api_connect_state(int h)
{
    if (h < 0 || h >= MAX_CONNS)
        return -1;
    uint64_t daif = net_lock();
    int st = tcp_conns[h].state;
    bool err = tcp_conns[h].error;
    net_unlock(daif);
    if (err)
        return -1;
    return st == C_CONNECTED ? 1 : st == C_CONNECTING ? 0 : -1;
}

int tcp_api_connect(const char *ip, int port, int timeout_ms)
{
    ip_addr_t addr;
    uint64_t start = timer_now_us();
    if (dns_api_lookup(ip, &addr, timeout_ms) != 0)    // 名前なら引く（待つのは timeout_ms まで）
        return -1;
    int h = connect_start(&addr, port);
    if (h < 0)
        return -1;
    for (;;) {
        int st = tcp_api_connect_state(h);
        if (st == 1)
            return h;
        if (st < 0 || expired(start, timeout_ms)) {
            tcp_api_close(h);
            return -1;
        }
        cpu_wait();
    }
}

// 送る側だけ閉じる（shutdown(SHUT_WR)。相手には終わりが届き、受け取りは続けられる）。0 で成功
int tcp_api_shutdown_write(int h)
{
    uint64_t daif = net_lock();
    bool ok = tcp_valid(h, C_CONNECTED) && tcp_conns[h].pcb && tcp_shutdown(tcp_conns[h].pcb, 0, 1) == ERR_OK;
    net_unlock(daif);
    return ok ? 0 : -1;
}

int tcp_api_send(int h, const void *buf, int len, int timeout_ms)
{
    const uint8_t *p = buf;
    int sent = 0;
    uint64_t start = timer_now_us();
    while (sent < len) {
        uint64_t daif = net_lock();
        if (!tcp_valid(h, C_CONNECTED) || !tcp_conns[h].pcb || tcp_conns[h].error) {
            net_unlock(daif);
            return sent ? sent : -1;
        }
        struct tcp_pcb *pcb = tcp_conns[h].pcb;
        int n = len - sent;
        if (n > tcp_sndbuf(pcb))
            n = tcp_sndbuf(pcb);
        if (n > 0 && tcp_sndqueuelen(pcb) < TCP_SND_QUEUELEN - 4 &&
            tcp_write(pcb, p + sent, (u16_t)n, TCP_WRITE_FLAG_COPY) == ERR_OK) {
            sent += n;
            tcp_output(pcb);
            n = -1;
        } else {
            tcp_output(pcb);
        }
        net_unlock(daif);
        if (sent < len && expired(start, timeout_ms))
            break;
        if (n >= 0 && sent < len)
            cpu_wait(); // 送信バッファが空く（ACK が届く）まで眠る
    }
    return sent;
}

static int recv_common(int h, void *buf, int len, int timeout_ms, bool peek)
{
    uint8_t *p = buf;
    uint64_t start = timer_now_us();
    for (;;) {
        uint64_t daif = net_lock();
        if (!tcp_valid(h, C_CONNECTED)) {
            net_unlock(daif);
            return -2;
        }
        Conn *c = &tcp_conns[h];
        uint32_t n = tcp_rx_used(c);
        if (n > (uint32_t)len)
            n = (uint32_t)len;
        if (n) {
            uint32_t first = RX_SIZE - c->rx_tail;  // 輪の終わりまでと、先頭に回る分
            if (first > n)
                first = n;
            memcpy(p, c->rx + c->rx_tail, first);
            memcpy(p + first, c->rx, n - first);
            if (!peek) {
                c->rx_tail = (c->rx_tail + n) % RX_SIZE;
                // 読んだ分だけ窓を開ける（tcp_recved は 1 回に 16 ビットまで）
                for (uint32_t left = c->pcb ? n : 0; left;) {
                    u16_t k = left > 0xffff ? 0xffff : (u16_t)left;
                    tcp_recved(c->pcb, k);
                    left -= k;
                }
            }
            net_unlock(daif);
            return (int)n;
        }
        bool closed = c->peer_closed, err = c->error;
        net_unlock(daif);
        if (closed)
            return err ? -2 : 0;
        if (expired(start, timeout_ms))
            return -1;
        cpu_wait();
    }
}

int tcp_api_recv(int h, void *buf, int len, int timeout_ms)
{
    return recv_common(h, buf, len, timeout_ms, false);
}

// 受け取るが、受信バッファから取り除かない（recv の MSG_PEEK）
int tcp_api_recv_peek(int h, void *buf, int len, int timeout_ms)
{
    return recv_common(h, buf, len, timeout_ms, true);
}

void tcp_api_close(int h)
{
    if (h < 0 || h >= MAX_CONNS)
        return;
    uint64_t daif = net_lock();
    Conn *c = &tcp_conns[h];
    if (c->state != C_FREE) {
        if (c->state == C_LISTENING) {
            // net_lock は同じコアなら重ねて取れる。外すと、閉じている間に届いた接続（on_accept）が一覧に足されて残る
            for (int i = 0; i < c->nbacklog; i++)
                tcp_api_close(c->backlog[i]);
            c->nbacklog = 0;
        }
        if (c->pcb) {
            tcp_arg(c->pcb, nullptr);
            if (c->state != C_LISTENING) {
                tcp_recv(c->pcb, nullptr);
                tcp_err(c->pcb, nullptr);
            } else {
                tcp_accept(c->pcb, nullptr);
            }
            if (tcp_close(c->pcb) != ERR_OK)
                tcp_abort(c->pcb);
        }
        c->state = C_FREE;
    }
    net_unlock(daif);
}

// owner が開いたままの接続を閉じる（0 = アプリ: アプリが終わった後に。os/slimcc/run.c。
// 1〜 = サービス: サービスを止めたとき）。カーネルが開いたもの（owner 0 で、アプリが動く前）は
// アプリの終わりで閉じられてしまうので、カーネルはこの API で待ち受けない
void tcp_api_close_owner(int owner)
{
    for (int h = 0; h < MAX_CONNS; h++)
        if (tcp_conns[h].state != C_FREE && tcp_conns[h].owner == owner)
            tcp_api_close(h);
}
