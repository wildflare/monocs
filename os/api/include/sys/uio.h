// struct iovec・readv・writev（Linux（glibc 2.41、aarch64）と同じ形。picolibc にはない。2026-11-27、ping の recvmsg と
// 一緒に。本体は os/libc/socket.c）
#ifndef _SYS_UIO_H
#define _SYS_UIO_H 1

#include <stddef.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

struct iovec {
    void *iov_base;
    size_t iov_len;
};

#define UIO_MAXIOV  1024

ssize_t readv(int fd, const struct iovec *iov, int iovcnt);
ssize_t writev(int fd, const struct iovec *iov, int iovcnt);

#ifdef __cplusplus
}
#endif

#endif
