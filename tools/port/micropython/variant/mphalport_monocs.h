// ports/unix の mphalport.h に、ピンと正確な待ち時間を足したもの（MICROPY_MPHALPORT_H。本体は monocs_events.c・machine_pin.c）
#pragma once
#include <poll.h>
#include <sys/select.h>
#include "ports/unix/mphalport.h"

#if MICROPY_MONOCS_HW

// 待つ間も Pin.irq・Timer を動かす（monocs_events.c）
int monocs_poll(struct pollfd *fds, nfds_t n, int timeout_ms);
int monocs_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv);
#define poll(fds, n, ms) monocs_poll(fds, n, ms)
#define select(n, r, w, e, tv) monocs_select(n, r, w, e, tv)
void monocs_events_poll(void);
bool monocs_wait_in(int fd, uint64_t *deadline);
bool monocs_is_main_thread(void);           // mpthreadport.c

// 元の MP_HAL_RETRY_SYSCALL（mphalport.h）と同じで、読む関数だけは、読めるまで monocs_wait_in で待ってから呼ぶ。
// syscall の式の頭の名前（read など）に MONOCS_ を付けて、下のものに替える
#include <sys/socket.h>
#include <unistd.h>
static inline ssize_t monocs_read(uint64_t *dl, int fd, void *b, size_t n) {
    return monocs_wait_in(fd, dl) ? read(fd, b, n) : -1;
}
static inline ssize_t monocs_recvfrom(uint64_t *dl, int fd, void *b, size_t n, int flags, struct sockaddr *a, socklen_t *l) {
    return (flags & MSG_DONTWAIT) || monocs_wait_in(fd, dl) ? recvfrom(fd, b, n, flags, a, l) : -1;
}
static inline int monocs_accept(uint64_t *dl, int fd, struct sockaddr *a, socklen_t *l) {
    return monocs_wait_in(fd, dl) ? accept(fd, a, l) : -1;
}
#undef MP_HAL_RETRY_SYSCALL
#define MP_HAL_RETRY_SYSCALL(ret, syscall, raise) { \
        uint64_t monocs_deadline = 0; \
        for (;;) { \
            MP_THREAD_GIL_EXIT(); \
            ret = MONOCS_##syscall; \
            MP_THREAD_GIL_ENTER(); \
            if (ret == -1) { \
                int err = errno; \
                if (err == EINTR) { \
                    mp_handle_pending(MP_HANDLE_PENDING_CALLBACKS_AND_EXCEPTIONS); \
                    continue; \
                } \
                raise; \
            } \
            break; \
        } \
}
#define MONOCS_read(fd, b, n) monocs_read(&monocs_deadline, fd, b, n)
#define MONOCS_recv(fd, b, n, f) monocs_recvfrom(&monocs_deadline, fd, b, n, f, NULL, NULL)
#define MONOCS_recvfrom(fd, b, n, f, a, l) monocs_recvfrom(&monocs_deadline, fd, b, n, f, a, l)
#define MONOCS_accept(fd, a, l) monocs_accept(&monocs_deadline, fd, a, l)
#define MONOCS_write write
#define MONOCS_send send
#define MONOCS_sendto sendto
#define MONOCS_open open
#define MONOCS_fsync fsync
#define MONOCS_stat stat
#define MONOCS_STATVFS STATVFS

// 途中でシグナルが届いても、最後まで待つ
void monocs_delay_us(mp_uint_t us);
#define mp_hal_delay_us monocs_delay_us
#define mp_hal_delay_us_fast monocs_delay_us_fast
void monocs_delay_us_fast(mp_uint_t us);
// 時間の決まった波を読み書きする間、割り込みを止める
mp_uint_t monocs_quiet_enter(void);
void monocs_quiet_exit(mp_uint_t state);
#define mp_hal_quiet_timing_enter monocs_quiet_enter
#define mp_hal_quiet_timing_exit monocs_quiet_exit

// ピン（番号で持つ）
#define mp_hal_pin_obj_t int
#define MP_HAL_PIN_FMT "GPIO%d"
#define mp_hal_pin_name(p) (p)
#define mp_hal_get_pin_obj(o) monocs_pin_of(o)
#define mp_hal_pin_read(p) gpio_read(p)
#define mp_hal_pin_write(p, v) ((void)gpio_write(p, v))
#define mp_hal_pin_input(p) ((void)gpio_mode(p, GPIO_IN))
#define mp_hal_pin_output(p) ((void)gpio_mode(p, GPIO_OUT))
#define mp_hal_pin_open_drain(p) monocs_pin_open_drain(p)
// オープンドレインは、ハードウェアにないので、Low は出力、High は入力（外のプルアップに任せる）で作る
#define mp_hal_pin_od_low(p) ((void)gpio_mode(p, GPIO_OUT))
#define mp_hal_pin_od_high(p) ((void)gpio_mode(p, GPIO_IN))
#include <monocs_gpio.h>
int monocs_pin_of(void *obj);
void monocs_pin_open_drain(int pin);
extern const struct _mp_obj_fun_builtin_fixed_t monocs_machine_reset_obj;   // machine.reset（machine_pin.c）

#endif
