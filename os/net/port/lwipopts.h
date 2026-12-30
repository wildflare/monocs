// lwIP の設定（third_party/lwip の src/include/lwip/opt.h の既定を上書きする）
// OS の仕組み（スレッド・セマフォ）を使わない NO_SYS=1 で、raw API（コールバック）だけを使う。
// lwIP を呼ぶのは os/net/net.c のロック（net_lock）の中だけ
#pragma once

#define NO_SYS                  1
#define LWIP_SOCKET             0
#define LWIP_NETCONN            0
#define SYS_LIGHTWEIGHT_PROT    0       // net_lock で守る

// メモリ（静的に確保する）
#define MEM_ALIGNMENT           8
#define MEM_SIZE                (512 * 1024)
#define MEMP_NUM_PBUF           64
#define MEMP_NUM_TCP_PCB        16
#define MEMP_NUM_TCP_PCB_LISTEN 8
#define MEMP_NUM_TCP_SEG        512     // 1 つの接続で TCP_SND_QUEUELEN（352）まで
#define MEMP_NUM_UDP_PCB        23      // os/net/udp_api.c の MAX_SOCKS（8）+ DHCP（1）+ DNS（問い合わせごと、DNS_TABLE_SIZE まで）+ mDNS（1）+ DHCPv6（1）
#define PBUF_POOL_SIZE          128

// プロトコル
#define LWIP_ETHERNET           1
#define LWIP_ARP                1
// 相手の MAC アドレスを調べている間（ARP）に送るパケットを、最後の 1 つだけでなく 3 つまで待たせる（ARP_QUEUE_LEN
// の既定）。内蔵 Wi-Fi では、つないでしばらくの間、最初の ARP の要求に応答が来ず、1 秒以内の再送で通ることが
// ある。その間のパケット（ping の応答など）を捨てずに、応答が来てから送る
#define ARP_QUEUEING            1
#define LWIP_IPV4               1
// IPv6（2026-12-22）: アドレスはルーターの知らせ（RA）から自動で（SLAAC）。DNS のサーバーは DHCP（IPv4）、
// ルーターの知らせ（RDNSS）、DHCPv6（情報だけ。RFC 8415 の stateless）から（os/net/net_dns.c の dns_merge）。待ち受けは IPv4 と IPv6 の両方（os/net/tcp_api.c）
#define LWIP_IPV6               1
#define LWIP_IPV6_NUM_ADDRESSES 4       // リンクローカル 1 つと、知らされた頭（プレフィックス）3 つ
#define MEMP_NUM_MLD6_GROUP     16      // 口ごとに、近隣探索（solicited-node）と mDNS
#define IPV6_FRAG_COPYHEADER    1       // 64 ビットでは、組み立ての控えが断片の頭に収まらない
#define LWIP_ICMP6_HL           64      // echo の応答（Linux と同じ）
#define LWIP_ND6_RDNSS_MAX_DNS_SERVERS 2
#define LWIP_IPV6_DHCP6         1       // stateless（アドレスは SLAAC で作り、DNS のサーバーだけを聞く）
#define LWIP_ND6_NUM_NEIGHBORS  16
#define LWIP_ND6_NUM_DESTINATIONS 16
// 届いた IPv6 のパケットの入口（os/net/net_ip6.c の net_ip6_filter）: LAN の外から新しくつなぎに来たものを捨てる
struct pbuf;
struct netif;
int net_ip6_filter(struct pbuf *p, struct netif *inp);
#define LWIP_HOOK_IP6_INPUT(p, inp) net_ip6_filter((p), (inp))
// 届いた TCP のパケットを、接続に渡す前に見る（os/net/tcp_api.c: 続けて落ちたパケットの送り直し）
struct tcp_pcb;
struct tcp_hdr;
int tcp_api_hook_in(struct tcp_pcb *pcb, const struct tcp_hdr *hdr);
#define LWIP_TCP_PCB_NUM_EXT_ARGS 11
#define LWIP_HOOK_TCP_INPACKET_PCB(pcb, hdr, optlen, opt1len, opt2, p) tcp_api_hook_in((pcb), (hdr))
#define LWIP_ICMP               1
#define LWIP_RAW                1       // ping のソケット（os/net/icmp_api.c。2026-11-27）
#define LWIP_UDP                1
#define LWIP_TCP                1
#define LWIP_DHCP               1       // 内蔵 Wi-Fi のアドレス
#define LWIP_DHCP_DOES_ACD_CHECK 0
#define LWIP_NETIF_HOSTNAME     1
#define LWIP_AUTOIP             0
#define LWIP_DNS                1       // 名前を引く（サーバーは Wi-Fi の DHCP から。os/net/dns_api.c）
#define DNS_MAX_SERVERS         4       // IPv4 と IPv6 で 2 つずつ（os/net/net.c）
#define DNS_TABLE_SIZE          8       // A と AAAA を同時に引くので、既定の 4 の倍
#define LWIP_IGMP               1       // mDNS の 224.0.0.251 に入る（2026-12-18）
#define LWIP_MDNS_RESPONDER     1       // monocs.local（os/net/net_mdns.c の net_mdns_start。lwIP の apps/mdns）
#define LWIP_NUM_NETIF_CLIENT_DATA 1    // mDNS が口ごとの状態を持つ
#define LWIP_NETIF_EXT_STATUS_CALLBACK 1    // アドレスが変わったら mDNS が知らせ直す
#define MDNS_MAX_SERVICES       2       // _ssh._tcp と _http._tcp
#define LWIP_DNS_SUPPORT_MDNS_QUERIES 1 // Monocs から NAME.local を引く（224.0.0.251:5353 に聞く）
// lwIP の決まったタイマーの数に、mDNS の分（口ごとに遅らせた答え・1 秒の間を空ける・調べる・知らせるなど約 10）を
// 足す（足りないと sys_timeout が黙って失敗し、遅らせて送る答え（サービスの PTR）が出なかった。2026-12-18）
#define MEMP_NUM_SYS_TIMEOUT    (LWIP_NUM_SYS_TIMEOUT_INTERNAL + 40)    // IPv6 の mDNS の分も
#define IP_REASSEMBLY           1
#define IP_FRAG                 1
#define LWIP_SINGLE_NETIF       0       // USB イーサネットと内蔵 Wi-Fi
#define SO_REUSE                1       // 待ち受けを SOF_REUSEADDR にする（TIME_WAIT の接続があっても同じポートで）
// ループバック（2026-12-11）: 口 lo（127.0.0.1/8）と、自分のアドレス（192.168.7.2・Wi-Fi）あてを自分の中で折り返す。
// 折り返すパケットは待ち行列に入り、os/net/net_lock.c の net_unlock がいちばん外のロックを外す前に渡す（netif_poll）。
// LWIP_HAVE_LOOPIF は LWIP_NETIF_LOOPBACK && !LWIP_SINGLE_NETIF で 1 になる
#define LWIP_NETIF_LOOPBACK     1

// TCP（USB の上なので、窓と送信バッファを大きめにする）
#define TCP_MSS                 1460
// 受信の窓: 窓の拡大（window scale）なしの上限に近い 44 × MSS = 64,240（os/net/tcp_api.c の接続ごとの受信
// バッファ 64KB に収まる）。遠いサーバーからの受信の速さは「窓 ÷ 往復の時間」で頭打ちになる（16 × MSS では、
// 往復 0.25 秒のサーバーから約 95KB/s だった）
// 2026-11-22: 窓の拡大（RFC 7323）を使い、128KB に（Wi-Fi は負荷がかかると往復が 10〜25ms に延び、64KB の窓では
// 3.5〜4MB/s で頭打ちになっていた）。TCP_RCV_SCALE 1 で 0xFFFF << 1 まで
#define LWIP_WND_SCALE          1
#define TCP_RCV_SCALE           1
#define TCP_WND                 (88 * TCP_MSS)
// 送信バッファは受信の窓と同じにする（カーネルの TCP エコーは、受け取った分を送信バッファに入るだけ送り返し、
// 入らなければ受け取りを断る。窓のほうが大きいと、断った分を相手が送り直すまで止まり、5MB のエコーが時間切れに
// なった）
#define TCP_SND_BUF             (44 * TCP_MSS)
#define TCP_SND_QUEUELEN        ((4 * TCP_SND_BUF) / TCP_MSS)
// 既定（送信バッファの半分）は 128KB の送信バッファで u16 の決まり（0xFFFF - 4 × MSS 未満）を超えるので、4 分の 1 に
#define TCP_SNDLOWAT            (TCP_SND_BUF / 4)
// TCP の時計の刻み（既定 250ms。再送の時間切れは 2 倍の 500ms 刻みで数え、往復が短くても最小で約 3 刻み =
// 1〜1.5 秒止まった。Wi-Fi で切れ端を 1 つ落とすたびに ssh の画面が止まって見えた。2026-11-20）。50ms なら
// 刻み 100ms で、最小 約 0.3 秒（Linux の最小 0.2 秒に近い）
#define TCP_TMR_INTERVAL        50
#define LWIP_TCP_RTO_TIME       1000    // 往復の時間を測る前の、送り直しまでの時間（RFC 6298・Linux と同じ 1 秒。lwIP の既定は 3 秒）

#define LWIP_STATS              0
#define LWIP_RAND()             ((u32_t)rand())
