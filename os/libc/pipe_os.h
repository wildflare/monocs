// 同じプログラムの中の pipe（os/libc/pipe.c）のうち、カーネルのほかの場所（VFS・select・ioctl・アプリの終わり）から使うもの
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

struct stat;
bool pipe_is_fd(int fd);
ssize_t pipe_read(int fd, void *buf, size_t len);
ssize_t pipe_write(int fd, const void *buf, size_t len);
int pipe_close(int fd);
bool pipe_ready(int fd, bool *readable, bool *writable, bool *hangup);   // 待たずに調べる（fd が pipe でなければ false）
int pipe_get_flags(int fd);         // fcntl の F_GETFL（O_RDONLY・O_WRONLY と O_NONBLOCK）
int pipe_set_flags(int fd, int flags);
uint32_t pipe_events(int fd);       // 書いた・閉じた回数（epoll の EPOLLET）
size_t pipe_available(int fd);      // FIONREAD
void pipe_fstat(int fd, struct stat *st);
void pipe_close_owner(int owner);   // owner（svc_owner）が開いたままの pipe を閉じる

// socketpair(AF_UNIX, SOCK_STREAM) の口（2026-12-13。os/libc/socket.c から）
struct msghdr;
bool pipe_is_sock(int fd);
int pipe_socketpair(int sv[2], bool nonblock);
ssize_t pipe_sock_send(int fd, const void *buf, size_t len, int flags);
ssize_t pipe_sock_recv(int fd, void *buf, size_t len, int flags);
ssize_t pipe_sock_sendmsg(int fd, const struct msghdr *msg, int flags);   // SCM_RIGHTS で fd を渡す
ssize_t pipe_sock_recvmsg(int fd, struct msghdr *msg, int flags);
int pipe_sock_shutdown(int fd, int how);

// 名前を付ける AF_UNIX の SOCK_STREAM（2026-12-18。os/libc/socket.c から）
struct sockaddr;
int pipe_unix_socket(bool nonblock);
int pipe_unix_bind(int fd, const struct sockaddr *addr, unsigned alen);
int pipe_unix_listen(int fd, int backlog);
int pipe_unix_accept(int fd, struct sockaddr *addr, unsigned *alen, int flags);
int pipe_unix_connect(int fd, const struct sockaddr *addr, unsigned alen);
int pipe_unix_name(int fd, struct sockaddr *addr, unsigned *alen, bool peer);   // getsockname・getpeername
bool pipe_unix_listening(int fd);   // SO_ACCEPTCONN
