// AF_UNIX のアドレス（glibc 2.41・aarch64 と同じ形。2026-12-13）。Monocs の AF_UNIX は SOCK_STREAM だけ
// （socketpair と、2026-12-18 から名前を付ける socket・bind・listen・accept・connect。os/libc/pipe.c）
#ifndef _SYS_UN_H
#define _SYS_UN_H 1

#include <string.h>
#include <sys/socket.h>

struct sockaddr_un {
    sa_family_t sun_family;
    char sun_path[108];
};

#define SUN_LEN(ptr) (offsetof(struct sockaddr_un, sun_path) + strlen((ptr)->sun_path))

#endif
