// ネットワークのつなぎの中だけの宣言: net.c・net_lock.c・net_ip6.c・net_dns.c・net_wifi.c・net_mdns.c・net_info.c
// ほかの部分は net.h を読む

#pragma once

#include "netif/ethernet.h"

// DNS のサーバーを並べる。lwIP は、DHCP（IPv4）・RDNSS・DHCPv6 のどれもが枠の 0 番から書くので、上書きし合う。
// 届いたパケットの処理が終わるたびに枠を見て、変わったもの（だれかが新しく書いたもの）を IPv4 と IPv6 に分けて覚え、
// IPv4 を先に、IPv6 を後に（答えがなければ lwIP が次に聞く）並べ直す。IPv4 のないネットワークでは IPv6 だけになる
#define DNS_PER_FAMILY (DNS_MAX_SERVERS / 2)

// ---- net.c ----
extern struct netif net_usb_if;
extern bool net_started, net_wifi_attached, net_usb_attached;
extern uint64_t net_rx_frames, net_tx_frames, net_rx_nomem, net_tx_fail;
extern uint64_t net_wifi_rx_frames, net_wifi_tx_frames, net_wifi_tx_fail;
extern uint64_t net_rx_bytes, net_tx_bytes, net_wifi_rx_bytes, net_wifi_tx_bytes;

// ---- net_lock.c ----
void net_tick(bool offload);    // 10ms ごとの仕事（offload ならサービスのコアに任せる）
extern bool net_in_loop_poll;
extern uint64_t net_lo_rx, net_lo_rx_bytes;

// ---- net_ip6.c ----
extern uint8_t net_wifi_iid[8];
extern uint64_t net_v6_filtered;
void net_set_linklocal(struct netif *n, const uint8_t iid[8]);
int net_ifindex_of(const struct netif *n);
struct netif *netif_of_ifindex(uint32_t idx);
uint32_t net_scope_of(const ip6_addr_t *a);

// ---- net_dns.c ----
extern ip_addr_t net_dns_known[2][DNS_PER_FAMILY];
void net_dns_apply(void);
void net_dns_merge(void);
void net_dns_forget(void);

// ---- net_wifi.c ----
extern struct netif net_wifi_if;

// ---- net_mdns.c ----
extern bool net_mdns_on;
extern char net_host_name[64];
void net_mdns_add(struct netif *n);
extern uint64_t net_tcp_probes;         // 終わりの 1 個を早めに送り直した数（tcp_loss.c）
extern uint64_t net_tcp_again;          // 送り直した 1 個を、もう一度送り直した数（tcp_loss.c）
extern uint64_t net_tcp_rexmits;        // 続けて落ちた分をすぐ送り直した数（tcp_loss.c）
