// sys/timerfd.h: Linux（glibc）と同じ形と値（2026-12-04）。中身は os/libc/epoll.c。
// CLOCK_MONOTONIC・CLOCK_REALTIME（と BOOTTIME は MONOTONIC と同じ）。TFD_TIMER_CANCEL_ON_SET は受け付けるだけ
#pragma once

#include <stdint.h>
#include <time.h>

#define TFD_CLOEXEC     02000000
#define TFD_NONBLOCK    04000
#define TFD_TIMER_ABSTIME           (1 << 0)
#define TFD_TIMER_CANCEL_ON_SET     (1 << 1)

int timerfd_create(clockid_t clockid, int flags);
int timerfd_settime(int fd, int flags, const struct itimerspec *new_value, struct itimerspec *old_value);
int timerfd_gettime(int fd, struct itimerspec *curr_value);
