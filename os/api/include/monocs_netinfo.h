// monocs_netinfo.h: ネットワークの口の様子（monocs_netif_list。/usr/bin/ip が使う。os/net/net.c。2026-11-27）
#pragma once

#include <stdint.h>

#define MONOCS_NETIF_MAX  4

typedef struct {
    char name[16];              // Linux と同じ名前: "lo"（ループバック）、"usb0"（USB イーサネット）、"wlan0"（内蔵 Wi-Fi）
    int kind;                   // MONOCS_NETIF_LOOPBACK・MONOCS_NETIF_USB・MONOCS_NETIF_WIFI（monocs.h）
    uint8_t mac[6];
    int mtu;
    bool up;                    // 使える（管理の上で UP）
    bool link;                  // 線・電波がつながっている（Linux の LOWER_UP）
    bool dhcp;                  // アドレスを DHCP でもらった
    bool is_default;            // 既定の経路がこの口
    uint32_t addr, netmask, gw; // ネットワークの順（struct in_addr の s_addr と同じ）。0 = なし
    uint64_t rx_packets, tx_packets, tx_errors, rx_dropped;
    uint64_t rx_bytes, tx_bytes;    // イーサネットのフレームの大きさの合計
} monocs_netif;

// 口の様子を out に（max 個まで）書き、口の数を返す（ネットワークがなければ 0。QEMU など）
int monocs_netif_list(monocs_netif *out, int max);

// TCP・UDP の接続と待ち受け（monocs_netconn_list。/usr/bin/ss が使う。2026-11-27）
enum {
    MONOCS_TCP_CLOSED, MONOCS_TCP_LISTEN, MONOCS_TCP_SYN_SENT, MONOCS_TCP_SYN_RCVD, MONOCS_TCP_ESTABLISHED,
    MONOCS_TCP_FIN_WAIT_1, MONOCS_TCP_FIN_WAIT_2, MONOCS_TCP_CLOSE_WAIT, MONOCS_TCP_CLOSING,
    MONOCS_TCP_LAST_ACK, MONOCS_TCP_TIME_WAIT,      // lwIP の enum tcp_state と同じ並び。UDP はいつも CLOSED
};
typedef struct {
    int proto;                  // 6（TCP）・17（UDP）
    int state;                  // MONOCS_TCP_*
    uint32_t laddr, raddr;      // ネットワークの順。0 = どこでも（*）
    uint16_t lport, rport;      // ホストの順
    uint32_t sendq;             // 送ってまだ確かめられていないバイト（TCP）。待ち受けは backlog
    uint32_t recvq;             // 待ち受けで、受け付けを待っている接続の数
} monocs_netconn;

// 接続の一覧を out に（max 個まで）書き、数を返す（ネットワークがなければ 0）
int monocs_netconn_list(monocs_netconn *out, int max);
