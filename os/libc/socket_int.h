// ソケットの中だけの宣言: socket.c・sockaddr.c・sockio.c・sockopt.c・sockpoll.c
// ほかの部分は socket_os.h を読む

#pragma once

#include "../api/include/netinet/in.h"
#include "../net/icmp_api.h"

enum { S_NEW, S_LISTEN, S_CONNECTING, S_CONNECTED, S_FAILED };
typedef struct {
    bool used;
    int owner;              // 開いたもの（svc_owner。0 = アプリ、負 = 入れ子のアプリ、1〜 = サービス）
    int family;             // AF_INET・AF_INET6
    bool v6only;            // IPV6_V6ONLY
    int type;               // SOCK_STREAM・SOCK_DGRAM
    bool icmp;              // ping のソケット（SOCK_DGRAM の IPPROTO_ICMP）
    bool recvttl;           // IP_RECVTTL・IPV6_RECVHOPLIMIT（recvmsg で TTL を知らせる）
    int ttl;                // IP_TTL・IPV6_UNICAST_HOPS（ping のソケットで送るとき。0 = 既定）
    int h;                  // TCP・UDP の API のハンドル（まだなければ -1）
    int state;              // TCP（S_*）
    bool nonblock;
    int rcvtimeo, sndtimeo; // ミリ秒（負 = いつまでも）
    bool bound;
    net_addr bind_ip;       // family 0 = どこでも（INADDR_ANY・in6addr_any）
    int bind_port;
    bool has_peer;          // UDP の connect
    net_addr peer_ip;
    int peer_port;
    int so_error;           // SO_ERROR で返すもの（つながらなかったとき）
    bool shut_rd;
    int reuseaddr, keepalive, broadcast;    // 受け取って返すだけのオプション
    int reuseport;          // SO_REUSEPORT: 同じアドレス・ポートの待ち受けを、ほかのソケットと分け合う
    int fd;
} Sock;

typedef struct {
    uint64_t start;
    int timeout_ms;
    uint32_t sigs;
} Wait;

// ---- socket.c ----
Sock *sock_of(int fd);      // socket_is_fd で確かめた後の fd
Sock *sock_get(int fd);     // 違えば errno を入れて NULL
int sock_fail(int e);
int sock_wait_ms(const Sock *s, int flags, bool sending);
Wait sock_wait_begin(int timeout_ms);
int sock_wait_more(Wait *w);
bool sock_udp_open(Sock *s);
void sock_update_connecting(Sock *s);

// ---- sockaddr.c ----
int sock_get_addr(const Sock *s, const struct sockaddr *addr, socklen_t len, net_addr *a, int *port);
int sock_get_peer(const Sock *s, const struct sockaddr *addr, socklen_t len, net_addr *a, int *port);
bool sock_addr_eq(const net_addr *a, const net_addr *b);
void sock_put_addr(int family, struct sockaddr *addr, socklen_t *len, const net_addr *a, int port);
