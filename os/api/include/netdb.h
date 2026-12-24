// 名前とアドレス（Linux（glibc 2.41）と同じ形。Monocs の実装は os/libc/netdb.c）。IPv4 と IPv6。名前は DNS
// （内蔵 Wi-Fi の DHCP で知らされたサーバー）で引く。逆引き（アドレスから名前）はしない（getnameinfo は数字を返す）
#ifndef _NETDB_H
#define _NETDB_H 1

#include "netinet/in.h"

#ifdef __cplusplus
extern "C" {
#endif

struct addrinfo {
    int ai_flags;
    int ai_family;
    int ai_socktype;
    int ai_protocol;
    socklen_t ai_addrlen;
    struct sockaddr *ai_addr;
    char *ai_canonname;
    struct addrinfo *ai_next;
};

struct hostent {
    char *h_name;
    char **h_aliases;
    int h_addrtype;
    int h_length;
    char **h_addr_list;
};
#define h_addr h_addr_list[0]

struct servent {
    char *s_name;
    char **s_aliases;
    int s_port;         // ネットワークの順
    char *s_proto;
};

struct protoent {
    char *p_name;
    char **p_aliases;
    int p_proto;
};
struct netent {
    char *n_name;
    char **n_aliases;
    int n_addrtype;
    uint32_t n_net;     // ホストの順
};

#define AI_PASSIVE      0x0001
#define AI_CANONNAME    0x0002
#define AI_NUMERICHOST  0x0004
#define AI_V4MAPPED     0x0008
#define AI_ALL          0x0010
#define AI_ADDRCONFIG   0x0020
#define AI_NUMERICSERV  0x0400

#define EAI_BADFLAGS    -1
#define EAI_NONAME      -2
#define EAI_AGAIN       -3
#define EAI_FAIL        -4
#define EAI_NODATA      -5
#define EAI_FAMILY      -6
#define EAI_SOCKTYPE    -7
#define EAI_SERVICE     -8
#define EAI_ADDRFAMILY  -9
#define EAI_MEMORY      -10
#define EAI_SYSTEM      -11
#define EAI_OVERFLOW    -12

#define NI_NUMERICHOST  1
#define NI_NUMERICSERV  2
#define NI_NOFQDN       4
#define NI_NAMEREQD     8
#define NI_DGRAM        16
#define NI_MAXHOST      1025
#define NI_MAXSERV      32

#define HOST_NOT_FOUND  1
#define TRY_AGAIN       2
#define NO_RECOVERY     3
#define NO_DATA         4
#define NO_ADDRESS      NO_DATA

extern int h_errno;

int getaddrinfo(const char *restrict node, const char *restrict service, const struct addrinfo *restrict hints,
                struct addrinfo **restrict res);
void freeaddrinfo(struct addrinfo *res);
const char *gai_strerror(int code);
int getnameinfo(const struct sockaddr *restrict addr, socklen_t addrlen, char *restrict host, socklen_t hostlen,
                char *restrict serv, socklen_t servlen, int flags);
struct hostent *gethostbyname(const char *name);              // IPv4 だけ
struct hostent *gethostbyname2(const char *name, int af);     // AF_INET・AF_INET6
struct servent *getservbyname(const char *name, const char *proto);
struct servent *getservbyport(int port, const char *proto);
struct servent *getservent(void);                             // 小さな表（os/libc/netdb.c）を順に
void setservent(int stayopen);
void endservent(void);
struct protoent *getprotobyname(const char *name);            // os/libc/protodb.c
struct protoent *getprotobynumber(int proto);
struct netent *getnetbyname(const char *name);
struct hostent *gethostbyaddr(const void *addr, socklen_t len, int type);   // アドレスから名前は引かない（いつも NULL）
const char *hstrerror(int err);

#ifdef __cplusplus
}
#endif

#endif
