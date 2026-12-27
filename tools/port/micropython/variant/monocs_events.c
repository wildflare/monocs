// Pin.irq と Timer: Monocs の Python に割り込みはないので、次のところで「起きたこと」を調べて、関数を予約する
//   - Python を動かしている間: GIL を取り直すとき（分岐 256 回ごと。mpthreadport.c の gil_take）
//   - 待つ間（time.sleep・asyncio・select.poll・ソケットの受信・REPL と input）: 0.5ms ごと
// main のスレッドだけが呼ぶ。ロック（_thread の acquire）で待つ間は呼ばれない
// ピンのエッジはハードウェアが覚えているので、間に起きたものも落とさない（同じピンで続けて起きたものは 1 回になる）
#include "py/runtime.h"
#include "py/mphal.h"

#if MICROPY_MONOCS_HW

#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <time.h>
#include "shared/runtime/softtimer.h"

#undef poll
#undef select

void monocs_pin_events(uint32_t pins);  // machine_pin.c
extern uint32_t monocs_pin_watching;

static bool timer_on;
static uint32_t timer_next;
static volatile bool in_poll;

static bool active(void) {
    return (timer_on || monocs_pin_watching) && monocs_is_main_thread();
}

uint32_t soft_timer_get_ms(void) {
    return (uint32_t)mp_hal_ticks_ms();
}

void soft_timer_schedule_at_ms(uint32_t ticks_ms) {
    timer_next = ticks_ms;
    timer_on = true;
}

static bool timer_due(void) {
    return timer_on && soft_timer_ticks_diff(timer_next, soft_timer_get_ms()) <= 0;
}

static bool due(void) {
    return timer_due() || (monocs_pin_watching && (gpio_watch_pending() & monocs_pin_watching));
}

// GIL を持つ main から
void monocs_events_poll(void) {
    if (!active() || in_poll) {
        return;
    }
    in_poll = true;
    if (monocs_pin_watching) {
        uint32_t pins = gpio_watch_pending() & monocs_pin_watching;
        if (pins) {
            gpio_watch_clear(pins);
            monocs_pin_events(pins);
        }
    }
    if (timer_due()) {
        timer_on = false;           // 残っていれば、soft_timer_handler が次の時刻を入れ直す
        soft_timer_handler();
    }
    in_poll = false;
}

// ---- 待つ ----

static uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

void monocs_delay_us_fast(mp_uint_t us) {
    uint64_t end = now_us() + us;
    while (now_us() < end) {
    }
}

void monocs_delay_us(mp_uint_t us) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    uint64_t ns = (uint64_t)t.tv_nsec + (uint64_t)us * 1000;
    t.tv_sec += ns / 1000000000;
    t.tv_nsec = ns % 1000000000;
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR) {
    }
}

#define SLICE_US 500

// 1 回分待つ。起きたことがあれば（かシグナルなら）false
static bool slice(uint64_t left_us) {
    if (due()) {
        return false;
    }
    struct timespec t = {0, (left_us < SLICE_US ? left_us : SLICE_US) * 1000};
    return nanosleep(&t, NULL) == 0;
}

// time.sleep が、待つためだけに使う（n は 0）
int monocs_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv) {
    if (n != 0 || !tv || !active()) {
        return select(n, r, w, e, tv);
    }
    uint64_t end = now_us() + (uint64_t)tv->tv_sec * 1000000 + tv->tv_usec, now;
    while ((now = now_us()) < end) {
        if (!slice(end - now)) {
            now = now_us();
            uint64_t left = now < end ? end - now : 0;
            tv->tv_sec = left / 1000000;
            tv->tv_usec = left % 1000000;
            errno = EINTR;
            return -1;
        }
    }
    return 0;
}

int monocs_poll(struct pollfd *fds, nfds_t n, int timeout_ms) {
    if (timeout_ms == 0 || !active()) {
        return poll(fds, n, timeout_ms);
    }
    uint64_t end = now_us() + (uint64_t)(timeout_ms < 0 ? 0 : timeout_ms) * 1000;
    for (;;) {
        int k = poll(fds, n, 0);
        if (k != 0) {
            return k;
        }
        uint64_t now = now_us();
        if (timeout_ms > 0 && now >= end) {
            return 0;
        }
        if (!slice(timeout_ms < 0 ? SLICE_US : end - now)) {
            errno = EINTR;
            return -1;
        }
    }
}

// fd を読む前に、読めるようになるまで待つ。false なら errno が EINTR（起きたことがある）か EAGAIN（ソケットの時間切れ）。
// *deadline は 1 つの操作の間持つ（EINTR の後の続きで、時間切れを数え直さないように。初めは 0）
bool monocs_wait_in(int fd, uint64_t *deadline) {
    if (!active() || (fcntl(fd, F_GETFL) & O_NONBLOCK)) {
        return true;
    }
    if (*deadline == 0) {
        struct timeval tv;
        socklen_t len = sizeof tv;
        bool limited = getsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, &len) == 0 && (tv.tv_sec || tv.tv_usec);
        *deadline = limited ? now_us() + (uint64_t)tv.tv_sec * 1000000 + tv.tv_usec : UINT64_MAX;
    }
    for (;;) {
        struct pollfd p = {.fd = fd, .events = POLLIN};
        if (poll(&p, 1, 0) != 0) {
            return true;            // 誤りも、読む関数に知らせてもらう
        }
        if (now_us() >= *deadline) {
            errno = EAGAIN;
            return false;
        }
        if (!slice(SLICE_US)) {
            errno = EINTR;
            return false;
        }
    }
}

// ---- 時間の決まった波 ----

mp_uint_t monocs_quiet_enter(void) {
    mp_uint_t s;
    __asm__ volatile ("mrs %0, daif" : "=r" (s));
    __asm__ volatile ("msr daifset, #2");
    return s;
}

void monocs_quiet_exit(mp_uint_t s) {
    __asm__ volatile ("msr daif, %0" : : "r" (s));
}

#endif
