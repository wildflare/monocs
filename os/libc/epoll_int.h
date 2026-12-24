// epoll と timerfd（epoll.c・timerfd.c）の中だけの宣言。どちらも同じ表 Obj に入る

#pragma once
#include <errno.h>
#include <stdint.h>
#include "../api/include/sys/epoll.h"
#include "../kernel/lock.h"
#include "epoll_os.h"

#define OBJ_MAX     128         // 同時に開ける epoll と timerfd

enum { K_EPOLL = 1, K_TIMER };

typedef struct {
    int fd;
    uint32_t events;            // 頼まれたもの（EPOLLIN など、EPOLLET・EPOLLONESHOT も）
    epoll_data_t data;
    bool off;                   // EPOLLONESHOT で知らせた（MOD まで止める）
    uint32_t last;              // EPOLLET: 前に知らせたもの（まだ用意できているもの）
    uint32_t gen;               // EPOLLET: 前に知らせたときの io_gen[fd]
    uint32_t arr;               // EPOLLET: 前に知らせたときの届いたものの数（arrivals）
} Item;

typedef struct {
    int kind;                   // 0 = 空き
    int owner;
    int fd;
    bool nonblock;
    // epoll
    Item *items;
    int n, cap;
    int next;                   // 次に調べ始める位置（maxevents より多く用意できているときの順番）
    // timerfd
    int clock;
    uint64_t due;               // 次の満了（timer_count。0 = 止まっている）
    uint64_t interval;          // 繰り返しの間隔（0 = 1 回だけ）
    uint64_t expired;           // まだ読まれていない満了の数
    uint32_t fired;             // 満了の通しの数（EPOLLET）
} Obj;

extern struct klock epoll_lock;             // 表と中身を守る

static inline int epoll_fail(int e)
{
    errno = e;
    return -1;
}

Obj *epoll_obj_locked(int fd);              // fd の中身（epoll_lock の中で）。違えば NULL
int epoll_make(int kind, bool nonblock);     // 新しい fd。だめなら -1（errno）
void timerfd_advance(Obj *o);               // 今までの満了を数える（epoll_lock の中で）
