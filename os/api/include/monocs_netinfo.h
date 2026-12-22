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

// IPv6 のアドレスと、既定のルーター（monocs_netif6_list。2026-12-22）
typedef struct {
    int ifindex;                // 口の番号（monocs_netif_list の並びで 1 から。if_nametoindex と同じ）
    bool router;                // 偽 = 口のアドレス、真 = ルーターの知らせで覚えた既定のルーター
    uint8_t addr[16];
    int prefix;                 // 64・128
    int scope;                  // 0 = global、0x20 = link、0x10 = host（Linux の /proc/net/if_inet6 と同じ値）
    bool dynamic;               // ルーターの知らせで作った（lft が残り時間）
    bool tentative, duplicated, deprecated;
    uint32_t valid_lft, preferred_lft;  // 残りの秒（dynamic・router のとき）
} monocs_netif6;
int monocs_netif6_list(monocs_netif6 *out, int max);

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

// 接続のうち IPv6 のもの（IPv4 と両方で待つものも）。monocs_netconn_list には入らない
typedef struct {
    int proto, state;           // monocs_netconn と同じ
    bool dual;                  // IPv4 と IPv6 の両方で待っている（AF_INET6 の :: で、IPV6_V6ONLY なし）
    uint8_t laddr[16], raddr[16];   // ネットワークの順。全部 0 = どこでも
    uint32_t lscope;            // リンクローカルの口の番号（0 = なし）
    uint32_t rscope;
    uint16_t lport, rport;
    uint32_t sendq, recvq;
} monocs_netconn6;
int monocs_netconn6_list(monocs_netconn6 *out, int max);

// 接続の一覧を out に（max 個まで）書き、数を返す（ネットワークがなければ 0）
int monocs_netconn_list(monocs_netconn *out, int max);
