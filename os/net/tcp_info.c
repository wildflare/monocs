// TCP の API: 接続の様子を調べる（待たない）。select・poll・epoll・getsockname などと、一覧の表示

#include <stdio.h>
#include "tcp_int.h"

// 待たずに調べる（select・poll。os/libc/select.c）: 読めるか（データ・相手が閉じた・エラー、待ち受けなら受け付けた
// 接続がある）と、書けるか（送信バッファに空きがある・エラー、つないでいる途中なら、つながったか断られた）。
// ハンドルが違えば -1
int tcp_api_ready(int h, bool *readable, bool *writable)
{
    if (h < 0 || h >= MAX_CONNS)
        return -1;
    uint64_t daif = net_lock();
    Conn *c = &tcp_conns[h];
    int r = 0;
    switch (c->state) {
    case C_LISTENING:
        *readable = c->nbacklog > 0;
        *writable = false;
        break;
    case C_CONNECTING:
        *readable = c->error;
        *writable = c->error;
        break;
    case C_CONNECTED:
        *readable = tcp_rx_used(c) > 0 || c->peer_closed || c->error;
        *writable = c->error || !c->pcb ||
                    (tcp_sndbuf(c->pcb) > 0 && tcp_sndqueuelen(c->pcb) < TCP_SND_QUEUELEN - 4);
        break;
    default:
        r = -1;
    }
    net_unlock(daif);
    return r;
}

uint32_t tcp_api_events(int h)
{
    return h >= 0 && h < MAX_CONNS ? __atomic_load_n(&tcp_conns[h].events, __ATOMIC_RELAXED) : 0;
}

bool tcp_api_peer_closed(int h)
{
    if (h < 0 || h >= MAX_CONNS)
        return false;
    uint64_t daif = net_lock();
    bool r = tcp_conns[h].state == C_CONNECTED && tcp_conns[h].peer_closed;
    net_unlock(daif);
    return r;
}

// エラーで終わった接続が、相手に断られた（RST）のか。connect の errno（ECONNREFUSED か ETIMEDOUT）のため
bool tcp_api_refused(int h)
{
    return h >= 0 && h < MAX_CONNS && tcp_conns[h].refused;
}

// 受信バッファにあって、まだ読んでいないバイト数（ioctl の FIONREAD）。ハンドルが違えば -1
int tcp_api_available(int h)
{
    uint64_t daif = net_lock();
    int n = tcp_valid(h, C_CONNECTED) ? (int)tcp_rx_used(&tcp_conns[h]) : -1;
    net_unlock(daif);
    return n;
}

// 自分のアドレスとポート。0 で成功
int tcp_api_local(int h, net_addr *a, int *port)
{
    uint64_t daif = net_lock();
    bool ok = h >= 0 && h < MAX_CONNS && tcp_conns[h].state != C_FREE && tcp_conns[h].pcb;
    if (ok) {
        net_addr_from_ip(a, &tcp_conns[h].pcb->local_ip);
        *port = tcp_conns[h].pcb->local_port;
    }
    net_unlock(daif);
    return ok ? 0 : -1;
}

// 受け付けた接続が届いた口（NET_IF_USB・NET_IF_WIFI）。ハンドルが違うときは -1（自分からつないだものは意味がない）
int tcp_api_netif(int h)
{
    uint64_t daif = net_lock();
    int r = tcp_valid(h, C_CONNECTED) ? tcp_conns[h].netif : -1;
    net_unlock(daif);
    return r;
}

// 相手のアドレス（ip は 16 バイト以上。NULL 可）とポート（NULL 可）。0 で成功
int tcp_api_peer(int h, char *ip, int *port)
{
    uint64_t daif = net_lock();
    bool ok = tcp_valid(h, C_CONNECTED) && tcp_conns[h].pcb;
    if (ok) {
        // 16 バイトに入るのは IPv4 だけ（IPv6 は空の文字列。ソケットの getpeername ならどちらも）
        if (ip && !ipaddr_ntoa_r(&tcp_conns[h].pcb->remote_ip, ip, 16))
            ip[0] = '\0';
        if (port)
            *port = tcp_conns[h].pcb->remote_port;
    }
    net_unlock(daif);
    return ok ? 0 : -1;
}

int tcp_api_peer_na(int h, net_addr *a, int *port)
{
    uint64_t daif = net_lock();
    bool ok = tcp_valid(h, C_CONNECTED) && tcp_conns[h].pcb;
    if (ok) {
        net_addr_from_ip(a, &tcp_conns[h].pcb->remote_ip);
        *port = tcp_conns[h].pcb->remote_port;
    }
    net_unlock(daif);
    return ok ? 0 : -1;
}

void tcp_api_status(void)
{
    static const char *const names[] = { "free", "listen", "connecting", "connected", "closed" };
    uint64_t daif = net_lock();
    for (int h = 0; h < MAX_CONNS; h++) {
        Conn *c = &tcp_conns[h];
        if (c->state == C_FREE)
            continue;
        int port = c->pcb ? c->pcb->local_port : 0;
        printf("  tcp[%d] %-10s port %-5d owner %d%s\n", h, names[c->state], port, c->owner,
               c->peer_closed ? " (peer closed)" : "");
    }
    net_unlock(daif);
}
