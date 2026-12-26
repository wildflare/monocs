// ネットワーク（USB イーサネットの上の IPv4。TCP/IP は lwIP）
#pragma once

#include <stdint.h>
#include "net_addr.h"

// Monocs のアドレス（Pi 5 側は 192.168.7.1/24。NetworkManager の monocs-usb）
#define NET_IP_ADDR     192, 168, 7, 2
#define NET_NETMASK     255, 255, 255, 0
#define NET_MAC_ADDR    { 0x02, 0x6E, 0x65, 0x77, 0x6F, 0x02 }

// lwIP を初期化する（起動時にコア 0 で 1 回）。usb が偽なら、口はループバック（lo）だけ
void net_init(bool usb);
// 受け取ったイーサネットのフレームを処理する（USB の割り込みから。USB のロックの外）
void net_input(const uint8_t *frame, uint32_t len);
// lwIP のタイマーを進める（タイマー割り込みから）
void net_timer(void);
void net_core_poll(void);      // サービスのコアから、回るたびに（アプリの間の、lwIP のタイマーの仕事）

// lwIP を呼ぶ間のロック（コア間のスピンロック。割り込みを止めて取る。同じコアなら重ねて取れる）
uint64_t net_lock(void);
int net_lock_owner(void);       // 今持っているコア（なければ -1。固まったときの記録）
void net_unlock(uint64_t daif);

// 機械の名前（/etc/hostname、なければ monocs）と mDNS（NAME.local）。起動のとき VFS の後で 1 回（os/kernel/kshell.c）
void net_mdns_start(void);
const char *net_hostname(void);

// 状態の表示（シェルの net）
void net_status(void);

// 内蔵 Wi-Fi の口（os/board/rpi3/wifi.c がつながったら）。アドレスは DHCP
void net_wifi_attach(const uint8_t mac[6]);
void net_wifi_link(bool up);
void net_wifi_ipv4(bool on);
// Wi-Fi のチップに受け取らせるマルチキャストの MAC アドレス（mDNS と、IPv6 の近隣探索・ルーターの知らせ）。数を返す
int net_wifi_multicast(uint8_t list[][6], int max);
bool net_wifi_address(char *ip, char *mask, char *gw, int size);   // DHCP でもらえたら true

// どの口か（アプリには monocs.h の MONOCS_NETIF_*）
#define NET_IF_USB      0
#define NET_IF_WIFI     1
struct netif;
struct ip4_addr;
// addr を自分のアドレスにしている口（なければ NULL）。net_lock の中で
struct netif *net_netif_of_addr(const struct ip4_addr *addr);
// net_addr と lwIP のアドレスの変換（IPv6 のリンクローカルの口の番号も）
struct ip_addr;
bool net_addr_to_ip(const net_addr *a, struct ip_addr *ip);
void net_addr_from_ip(net_addr *a, const struct ip_addr *ip);
// IPv6 のあて先に送る道があるか（なければ、待たせずに ENETUNREACH にする）。IPv4 はいつも真。net_lock の中で
bool net_reachable(const struct ip_addr *ip);
// IPv6 の UDP を送った相手を覚える（返事だけを通すため。os/net/net_ip6.c の net_ip6_filter）。net_lock の中で
void net_note_udp6(const struct ip_addr *ip, uint16_t port);
// 使っている DNS のサーバー（先に聞く順）。数を返す
int net_dns_servers(net_addr *out, int max);
// Wi-Fi のインターネットに出られる IPv6 のアドレス（なければ偽）
bool net_wifi_address6(net_addr *out);
// 文字列に（buf は 46 バイト以上）
void net_addr_text(const net_addr *a, char *buf, int size);
// IPv4 で外に出られるか（既定の経路がある）
bool net_has_ipv4_route(void);
// インターネットに出られる IPv6 のアドレスを持っているか（getaddrinfo の順番と AI_ADDRCONFIG）
bool net_has_global6(void);
// 今処理しているパケットが届いた口（lwIP のコールバックの中で。NET_IF_*）
int net_input_kind(void);

// 口の様子（アプリには monocs_netinfo.h の monocs_netif_list）
#include "../api/include/monocs_netinfo.h"
bool net_ready(void);    // lwIP が使える（USB の機器がない QEMU では偽）
int net_netif_list(monocs_netif *out, int max);
int net_netconn_list(monocs_netconn *out, int max);
int net_netif6_list(monocs_netif6 *out, int max);
int net_netconn6_list(monocs_netconn6 *out, int max);
