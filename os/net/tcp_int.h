// TCP の API（tcp_api.c・tcp_info.c・tcp_loss.c）の中だけの宣言。読み書きは net_lock の中で
#pragma once
#include <stdint.h>
#include "tcp_api.h"
#include "net.h"
#include "lwip/tcp.h"

#define MAX_CONNS   16
#define RX_SIZE     (128 * 1024)     // 受信の窓（lwipopts.h の TCP_WND、128KB 近く）が入る大きさ
#define BACKLOG     4

enum { C_FREE, C_LISTENING, C_CONNECTING, C_CONNECTED, C_CLOSED };

typedef struct {
    int state;
    int owner;                      // 開いたもの（0 = アプリ・カーネル、1〜 = サービス。os/kernel/svc.c）
    struct tcp_pcb *pcb;
    // 受信（C_CONNECTED）
    uint8_t *rx;                    // rx_bufs[添字]
    uint32_t rx_head, rx_tail;
    bool peer_closed, error;
    bool refused;                   // 相手に断られた（RST。lwIP の ERR_RST）。ほかのエラーは時間切れなど
    int netif;                      // 受け付けた接続が届いた口（NET_IF_*）
    // 待ち受け（C_LISTENING）: 受け付けたが、まだ accept で渡していない接続
    int backlog[BACKLOG];
    int nbacklog;
    uint32_t events;                // 届いたもの（データ・閉じた・接続）の数（epoll の EPOLLET。2026-12-04）
} Conn;

extern Conn tcp_conns[MAX_CONNS];

static inline uint32_t tcp_rx_used(const Conn *c)
{
    return (c->rx_head - c->rx_tail) % RX_SIZE;
}

static inline bool tcp_valid(int h, int state)
{
    return h >= 0 && h < MAX_CONNS && tcp_conns[h].state == state;
}

err_t tcp_loss_on_sent(void *arg, struct tcp_pcb *pcb, u16_t len);    // tcp_sent に渡す（tcp_loss.c）
void tcp_loss_timer(void);         // 10ms ごとに（net.c の net_timer。tcp_loss.c）
