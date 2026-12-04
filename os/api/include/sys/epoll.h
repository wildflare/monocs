// sys/epoll.h: Linux（glibc、AArch64）と同じ形と値（2026-12-04）。中身は os/libc/epoll.c（poll と同じ調べ方の上に）。
// 使えるもの: ソケット・pipe・timerfd・ほかの epoll・端末（fd 0）。ふつうのファイルは EPERM（Linux と同じ）
#pragma once

#include <stdint.h>
#include <signal.h>

#define EPOLL_CLOEXEC   02000000

#define EPOLL_CTL_ADD   1
#define EPOLL_CTL_DEL   2
#define EPOLL_CTL_MOD   3

enum EPOLL_EVENTS {
    EPOLLIN = 0x001,
    EPOLLPRI = 0x002,
    EPOLLOUT = 0x004,
    EPOLLRDNORM = 0x040,
    EPOLLRDBAND = 0x080,
    EPOLLWRNORM = 0x100,
    EPOLLWRBAND = 0x200,
    EPOLLMSG = 0x400,
    EPOLLERR = 0x008,
    EPOLLHUP = 0x010,
    EPOLLRDHUP = 0x2000,
    EPOLLEXCLUSIVE = 1u << 28,
    EPOLLWAKEUP = 1u << 29,
    EPOLLONESHOT = 1u << 30,
    EPOLLET = 1u << 31
};
#define EPOLLIN         EPOLLIN
#define EPOLLPRI        EPOLLPRI
#define EPOLLOUT        EPOLLOUT
#define EPOLLRDNORM     EPOLLRDNORM
#define EPOLLRDBAND     EPOLLRDBAND
#define EPOLLWRNORM     EPOLLWRNORM
#define EPOLLWRBAND     EPOLLWRBAND
#define EPOLLMSG        EPOLLMSG
#define EPOLLERR        EPOLLERR
#define EPOLLHUP        EPOLLHUP
#define EPOLLRDHUP      EPOLLRDHUP
#define EPOLLEXCLUSIVE  EPOLLEXCLUSIVE
#define EPOLLWAKEUP     EPOLLWAKEUP
#define EPOLLONESHOT    EPOLLONESHOT
#define EPOLLET         EPOLLET

typedef union epoll_data {
    void *ptr;
    int fd;
    uint32_t u32;
    uint64_t u64;
} epoll_data_t;

struct epoll_event {        // AArch64 では詰めない（16 バイト。x86-64 だけ packed）
    uint32_t events;
    epoll_data_t data;
};

int epoll_create(int size);
int epoll_create1(int flags);
int epoll_ctl(int epfd, int op, int fd, struct epoll_event *event);
int epoll_wait(int epfd, struct epoll_event *events, int maxevents, int timeout);
int epoll_pwait(int epfd, struct epoll_event *events, int maxevents, int timeout, const sigset_t *ss);
