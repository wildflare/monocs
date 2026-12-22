// ソケット（Monocs の実装は os/libc/socket.c）。picolibc にないので、Linux（glibc 2.41、aarch64）と同じ形
// （構造体の並び・定数の値）で書いた。IPv4・IPv6 の TCP・UDP と ping のソケット
// （SOCK_DGRAM の IPPROTO_ICMP・IPPROTO_ICMPV6）と、AF_UNIX の SOCK_STREAM。socketpair(AF_UNIX, SOCK_STREAM) は同じプログラムの中で使える（2026-12-13）。
// ソケットは fd（16 から）で、read・write・close・fcntl・select・poll でも使える
#ifndef _SYS_SOCKET_H
#define _SYS_SOCKET_H 1

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "uio.h"        // struct iovec（sendmsg・recvmsg）
// struct timeval（glibc では sys/types.h から見える。SO_RCVTIMEO など。2026-12-13）。Linux のヘッダーと一緒に読む試験
// （tools/tls/files.sh）では picolibc の sys/_timeval.h がないので sys/time.h
#if __has_include(<sys/_timeval.h>)
#include <sys/_timeval.h>
#else
#include <sys/time.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t socklen_t;
typedef unsigned short sa_family_t;

struct sockaddr {
    sa_family_t sa_family;
    char sa_data[14];
};

struct sockaddr_storage {
    sa_family_t ss_family;
    char __ss_padding[118];
    unsigned long __ss_align;
};

struct linger {
    int l_onoff;
    int l_linger;
};

#define AF_UNSPEC   0
#define AF_UNIX     1
#define AF_LOCAL    AF_UNIX
#define AF_INET     2
#define AF_INET6    10
#define PF_UNSPEC   AF_UNSPEC
#define PF_UNIX     AF_UNIX
#define PF_LOCAL    AF_LOCAL
#define PF_INET     AF_INET
#define PF_INET6    AF_INET6

#define SOCK_STREAM     1
#define SOCK_DGRAM      2
#define SOCK_RAW        3
#define SOCK_SEQPACKET  5
#define SOCK_NONBLOCK   04000
#define SOCK_CLOEXEC    02000000

#define SOL_SOCKET      1
#define SO_DEBUG        1
#define SO_REUSEADDR    2
#define SO_TYPE         3
#define SO_ERROR        4
#define SO_DONTROUTE    5
#define SO_BROADCAST    6
#define SO_SNDBUF       7
#define SO_RCVBUF       8
#define SO_KEEPALIVE    9
#define SO_OOBINLINE    10
#define SO_LINGER       13
#define SO_REUSEPORT    15
#define SO_RCVLOWAT     18
#define SO_SNDLOWAT     19
#define SO_RCVTIMEO     20
#define SO_SNDTIMEO     21
#define SO_ACCEPTCONN   30

#define MSG_OOB         0x01
#define MSG_PEEK        0x02
#define MSG_DONTROUTE   0x04
#define MSG_CTRUNC      0x08
#define MSG_TRUNC       0x20
#define MSG_DONTWAIT    0x40
#define MSG_EOR         0x80
#define MSG_WAITALL     0x100
#define MSG_NOSIGNAL    0x4000

// sendmsg・recvmsg（2026-11-27。制御の情報は IP_RECVTTL の IP_TTL と IPV6_RECVHOPLIMIT の IPV6_HOPLIMIT だけ）
struct msghdr {
    void *msg_name;
    socklen_t msg_namelen;
    struct iovec *msg_iov;
    size_t msg_iovlen;
    void *msg_control;
    size_t msg_controllen;
    int msg_flags;
};

struct cmsghdr {
    size_t cmsg_len;
    int cmsg_level;
    int cmsg_type;
};

#define CMSG_ALIGN(len)     (((len) + sizeof(size_t) - 1) & (size_t)~(sizeof(size_t) - 1))
#define CMSG_DATA(cmsg)     ((unsigned char *)((struct cmsghdr *)(cmsg) + 1))
#define CMSG_SPACE(len)     (CMSG_ALIGN(len) + CMSG_ALIGN(sizeof(struct cmsghdr)))
#define CMSG_LEN(len)       (CMSG_ALIGN(sizeof(struct cmsghdr)) + (len))
#define CMSG_FIRSTHDR(mhdr) \
    ((size_t)(mhdr)->msg_controllen >= sizeof(struct cmsghdr) ? (struct cmsghdr *)(mhdr)->msg_control \
                                                              : (struct cmsghdr *)0)
static inline struct cmsghdr *__monocs_cmsg_nxthdr(struct msghdr *mhdr, struct cmsghdr *cmsg)
{
    if ((size_t)cmsg->cmsg_len < sizeof(struct cmsghdr))
        return (struct cmsghdr *)0;
    cmsg = (struct cmsghdr *)((unsigned char *)cmsg + CMSG_ALIGN(cmsg->cmsg_len));
    unsigned char *end = (unsigned char *)mhdr->msg_control + mhdr->msg_controllen;
    if ((unsigned char *)(cmsg + 1) > end || (unsigned char *)cmsg + CMSG_ALIGN(cmsg->cmsg_len) > end)
        return (struct cmsghdr *)0;
    return cmsg;
}
#define CMSG_NXTHDR(mhdr, cmsg) __monocs_cmsg_nxthdr(mhdr, cmsg)

#define SCM_RIGHTS  1
#define SOL_IP      0

#define SHUT_RD     0
#define SHUT_WR     1
#define SHUT_RDWR   2

#define SOMAXCONN   4096

// ioctl（Linux の値。picolibc の sys/ioctl.h にないもの）
#ifndef FIONREAD
#define FIONREAD    0x541B
#endif
#ifndef FIONBIO
#define FIONBIO     0x5421
#endif

int socket(int domain, int type, int protocol);
int bind(int fd, const struct sockaddr *addr, socklen_t len);
int listen(int fd, int backlog);
int accept(int fd, struct sockaddr *restrict addr, socklen_t *restrict len);
int accept4(int fd, struct sockaddr *restrict addr, socklen_t *restrict len, int flags);
int connect(int fd, const struct sockaddr *addr, socklen_t len);
ssize_t send(int fd, const void *buf, size_t len, int flags);
ssize_t recv(int fd, void *buf, size_t len, int flags);
ssize_t sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t tolen);
ssize_t recvfrom(int fd, void *restrict buf, size_t len, int flags, struct sockaddr *restrict from,
                 socklen_t *restrict fromlen);
ssize_t sendmsg(int fd, const struct msghdr *msg, int flags);
ssize_t recvmsg(int fd, struct msghdr *msg, int flags);
int shutdown(int fd, int how);
// AF_UNIX の SOCK_STREAM だけ（同じプログラムの中の 2 つの向きの pipe。sendmsg の SCM_RIGHTS で fd も渡せる。
// 2026-12-13）。ほかは EOPNOTSUPP
int socketpair(int domain, int type, int protocol, int sv[2]);
int getsockname(int fd, struct sockaddr *restrict addr, socklen_t *restrict len);
int getpeername(int fd, struct sockaddr *restrict addr, socklen_t *restrict len);
int setsockopt(int fd, int level, int name, const void *val, socklen_t len);
int getsockopt(int fd, int level, int name, void *restrict val, socklen_t *restrict len);

#ifdef __cplusplus
}
#endif

#endif
