// epoll・timerfd（os/libc/epoll.c）のうち、カーネルのほかの場所（VFS・select・アプリの終わり・ソケット）から使うもの
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

struct stat;
bool epoll_is_fd(int fd);               // epoll か timerfd の fd
ssize_t epoll_fd_read(int fd, void *buf, size_t len);   // timerfd は満了の数（8 バイト）、epoll は EINVAL
int epoll_fd_close(int fd);
bool epoll_fd_ready(int fd, bool *readable);            // 待たずに調べる（fd が epoll・timerfd でなければ false）
int epoll_get_flags(int fd);
int epoll_set_flags(int fd, int flags);
void epoll_fstat(int fd, struct stat *st);
void epoll_close_owner(int owner);
void epoll_forget(int fd);              // fd が閉じた: すべての epoll から外す（vfs_fd_put_socket）
void epoll_note_io(int fd);             // fd を読み書きした（EPOLLET の知らせ直しの目印）
