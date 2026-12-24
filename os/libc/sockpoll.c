// ソケット: select・poll・epoll・fcntl・ioctl への答え（待たない）

#include <errno.h>
#include <fcntl.h>
#include "socket_os.h"
#include "socket_int.h"
#include "../net/tcp_api.h"
#include "../net/udp_api.h"

bool socket_ready(int fd, bool *readable, bool *writable, bool *error, bool *hangup)
{
    if (!socket_is_fd(fd))
        return false;
    Sock *s = sock_of(fd);
    *readable = *writable = *error = *hangup = false;
    if (s->type == SOCK_DGRAM) {
        bool rd = false;
        if (s->h >= 0 && s->icmp)
            icmp_api_ready(s->h, &rd);
        else if (s->h >= 0)
            udp_api_ready(s->h, &rd);
        *readable = rd;
        *writable = true;
        return true;
    }
    sock_update_connecting(s);
    switch (s->state) {
    case S_NEW:
        *writable = true;   // Linux はつないでいない TCP も「書ける」と返し、書くと EPIPE
        *hangup = true;
        break;
    case S_FAILED:
        *readable = *writable = *error = *hangup = true;
        break;
    case S_CONNECTING:
        break;
    default: {
        bool rd = false, wr = false;
        if (tcp_api_ready(s->h, &rd, &wr) != 0) {
            *error = *hangup = true;
        } else {
            *readable = rd || s->shut_rd;
            *writable = wr && s->state == S_CONNECTED;
        }
        break;
    }
    }
    return true;
}

uint32_t socket_events(int fd)
{
    if (!socket_is_fd(fd))
        return 0;
    Sock *s = sock_of(fd);
    if (s->h < 0 || s->icmp)
        return 0;
    return s->type == SOCK_STREAM ? tcp_api_events(s->h) : udp_api_events(s->h);
}

bool socket_peer_closed(int fd)
{
    if (!socket_is_fd(fd))
        return false;
    Sock *s = sock_of(fd);
    return s->type == SOCK_STREAM && s->state == S_CONNECTED && (s->shut_rd || tcp_api_peer_closed(s->h));
}

int socket_get_flags(int fd)
{
    Sock *s = sock_get(fd);
    return s ? O_RDWR | (s->nonblock ? O_NONBLOCK : 0) : -1;
}

int socket_set_flags(int fd, int flags)
{
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    s->nonblock = flags & O_NONBLOCK;
    return 0;
}

int socket_ioctl(int fd, unsigned long op, void *param)
{
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    if (op == FIONBIO) {
        s->nonblock = param && *(int *)param;
        return 0;
    }
    if (op == FIONREAD) {
        int n = 0;
        if (s->type == SOCK_STREAM && s->state == S_CONNECTED)
            n = tcp_api_available(s->h);
        else if (s->type == SOCK_DGRAM && s->h >= 0) {
            bool rd = false;
            udp_api_ready(s->h, &rd);
            n = rd ? 1 : 0;     // 次のデータグラムの大きさは調べない（あるかだけ）
        }
        *(int *)param = n < 0 ? 0 : n;
        return 0;
    }
    if (op >= 0x8910 && op < 0x8940)
        return ifreq_ioctl(op, param);
    return sock_fail(ENOTTY);
}
