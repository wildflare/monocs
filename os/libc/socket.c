// ソケット（BSD ソケットの API。IPv4・IPv6 の TCP・UDP。2026-11-14、IPv6 は 2026-12-22）。Linux のネットワークのプログラムを、ソースのまま
// 動かすため。中身は Monocs の TCP・UDP の API（os/net/tcp_api.c・udp_api.c）の上にかぶせたもの。
//   - ソケットは fd（ファイルと同じ番号の並び。os/fs/vfs.h の VFS_MAX_FILES）。read・write・close・fcntl・ioctl・select・poll でも使える
//   - bind(INADDR_ANY) は、すべての口（USB と Wi-Fi）から受ける（Linux と同じ。ユーザーと合意）
//   - 待つ操作（accept・connect・recv・send など）は、待たずに試す → 次の割り込みまで眠る、を繰り返す。
//     O_NONBLOCK・MSG_DONTWAIT なら待たずに EAGAIN（connect は EINPROGRESS）。SO_RCVTIMEO・SO_SNDTIMEO で時間切れ
//     （EAGAIN）。待つ間に SA_RESTART のないシグナルの関数が呼ばれたら EINTR（Linux と同じ。signal() の関数は
//     SA_RESTART なので、続けて待つ）
//   - つながっていない TCP に送ると EPIPE と SIGPIPE（MSG_NOSIGNAL がなければ。Linux と同じ）
//   - UDP は、bind か最初の送り・受けで口を開く（bind しなければ空いている番号）。connect すると送り先を覚える
//   - アプリが閉じ忘れたソケットは、アプリの終わりに閉じる（socket_close_owner。サービスのものはサービスを止めたとき）
//   - ping のソケット（SOCK_DGRAM の IPPROTO_ICMP。Linux と同じ。2026-11-27）: 中身は os/net/icmp_api.c。bind の
//     sin_port が ICMP の識別子。送るのは ICMP の頭と中身（識別子とチェックサムはこちらで入れる）
//   - sendmsg・recvmsg（2026-11-27）: iov を集める・配る。制御の情報は IP_RECVTTL の IP_TTL と IPV6_RECVHOPLIMIT の IPV6_HOPLIMIT だけ
//   - socketpair(AF_UNIX, SOCK_STREAM)（2026-12-13）: 中身は os/libc/pipe.c の 2 つの向きの pipe
//   - 名前を付ける AF_UNIX の SOCK_STREAM（2026-12-18）: bind・listen・accept・connect も os/libc/pipe.c
//   - AF_INET6（2026-12-22）: 中では IPv4・IPv6 のどちらも net_addr（os/net/net_addr.h）で持つ。::ffff:a.b.c.d は IPv4 の
//     アドレスにして渡し、返すときに戻す。:: で待つと IPv4 からも受ける（IPV6_V6ONLY でなければ。Linux と同じ）。
//     Linux と違い、LAN の外から IPv6 で新しくつなぎに来たものは届かない（os/net/net_ip6.c の net_ip6_filter）
// ないもの: AF_UNIX の SOCK_DGRAM・SOCK_SEQPACKET、SOCK_RAW、マルチキャスト。ループバック（127.0.0.1）は 2026-12-11 から（os/net/net.c）

#define _DEFAULT_SOURCE
#include <errno.h>
#include <fcntl.h>
#include "socket_os.h"
#include "../kernel/sched.h"
#include "../kernel/lock.h"
#include "../fs/vfs.h"
#include "signal_os.h"
#include "timer.h"
#include "../kernel/svc.h"
#include "../net/tcp_api.h"
#include "../net/udp_api.h"
#include "epoll_os.h"
#include "pipe_os.h"
#include "../kernel/spin.h"
#include "socket_int.h"

static Sock socks[SOCKET_MAX];
static int8_t sock_at[VFS_MAX_FILES];   // fd → socks の番号 + 1（0 = ソケットでない）
static atomic_flag table_lock = ATOMIC_FLAG_INIT;
static struct klock listen_lock = KLOCK_INIT;  // listen の SO_REUSEPORT の探しと作る（下）

static void lock_table(void)
{
    sched_nopreempt_begin();    // 持っている間は交代しない（os/kernel/sched.c）
    spin_lock(&table_lock);
}

static void unlock_table(void)
{
    spin_unlock(&table_lock);
    sched_nopreempt_end();
}

// fd は dup した番号でもよい（中身の枠に引く。os/fs/vfs.h の vfs_fd_slot）
bool socket_is_fd(int fd)
{
    fd = vfs_fd_slot(fd);
    return fd >= 0 && fd < VFS_MAX_FILES && sock_at[fd] && socks[sock_at[fd] - 1].used;
}

static Sock *sock_of(int fd)
{
    fd = vfs_fd_slot(fd) & (VFS_MAX_FILES - 1);     // socket_is_fd で確かめた後（範囲の中）
    return &socks[sock_at[fd] - 1];
}

// fd のソケット。違えば errno を EBADF（fd が開いていない）か ENOTSOCK（ソケットでない）にして NULL
Sock *sock_get(int fd)
{
    if (socket_is_fd(fd))
        return sock_of(fd);
    int t = vfs_fd_slot(fd);
    // socketpair の口（os/libc/pipe.c）はつなぎ先・待ち受けを持たない
    errno = pipe_is_sock(fd) ? EOPNOTSUPP : (t >= 0 && t < 3) || vfs_fd_open(t) ? ENOTSOCK : EBADF;
    return nullptr;
}

int sock_fail(int e)
{
    errno = e;
    return -1;
}

// ---- 待つ ----

// 待つ形の操作の時間切れ（ミリ秒。0 = 待たない、負 = いつまでも）
int sock_wait_ms(const Sock *s, int flags, bool sending)
{
    if (s->nonblock || (flags & MSG_DONTWAIT))
        return 0;
    return sending ? s->sndtimeo : s->rcvtimeo;
}

Wait sock_wait_begin(int timeout_ms)
{
    return (Wait){timer_now_us(), timeout_ms, signal_delivered_norestart()};
}

// まだ待つなら 0（次の割り込みまで眠ってから戻る）。時間切れなら EAGAIN、シグナルなら EINTR
int sock_wait_more(Wait *w)
{
    if (w->timeout_ms == 0)
        return EAGAIN;
    if (w->timeout_ms > 0 && timer_now_us() - w->start >= (uint64_t)w->timeout_ms * 1000)
        return EAGAIN;
    cpu_wait();     // 次の割り込み（受信・タイマー）まで眠る（コア 1〜3 は約 0.85ms か sev まで）。シグナルの関数もここで呼ばれる（signal_point）
    if (signal_delivered_norestart() != w->sigs)
        return EINTR;
    return 0;
}

// ---- ソケットを作る・閉じる ----

static int alloc_sock(int family, int type)
{
    int fd = vfs_fd_take_socket();
    if (fd < 0)
        return -1;
    lock_table();
    for (int i = 0; i < SOCKET_MAX; i++)
        if (!socks[i].used) {
            socks[i] = (Sock){.used = true, .owner = svc_owner(), .family = family, .type = type, .h = -1, .rcvtimeo = -1,
                              .sndtimeo = -1, .fd = fd};
            sock_at[fd] = (int8_t)(i + 1);
            unlock_table();
            return fd;
        }
    unlock_table();
    vfs_fd_put_socket(fd);
    return -1;
}

// socketpair（2026-12-13）: AF_UNIX の SOCK_STREAM だけ。同じプログラムの中の 2 つの向きの pipe（os/libc/pipe.c）で、
// read・write・send・recv・sendmsg・recvmsg（SCM_RIGHTS で fd を渡す）・shutdown・poll・close が使える。
// 名前を付ける AF_UNIX のソケットは socket・bind・listen・accept・connect（2026-12-18。pipe.c の pipe_unix_*）
int socketpair(int domain, int type, int protocol, int sv[2])
{
    if (domain != AF_UNIX)
        return sock_fail(EOPNOTSUPP);
    int base = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (base != SOCK_STREAM)
        return sock_fail(base == SOCK_DGRAM || base == SOCK_SEQPACKET ? EOPNOTSUPP : EPROTONOSUPPORT);
    if (protocol != 0)
        return sock_fail(EPROTONOSUPPORT);
    if (!sv)
        return sock_fail(EFAULT);
    return pipe_socketpair(sv, (type & SOCK_NONBLOCK) != 0);
}

int socket(int domain, int type, int protocol)
{
    int base = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (domain == AF_UNIX) {
        if (base != SOCK_STREAM)
            return sock_fail(base == SOCK_DGRAM || base == SOCK_SEQPACKET ? EOPNOTSUPP : ESOCKTNOSUPPORT);
        if (protocol != 0)
            return sock_fail(EPROTONOSUPPORT);
        return pipe_unix_socket((type & SOCK_NONBLOCK) != 0);
    }
    if (domain != AF_INET && domain != AF_INET6)
        return sock_fail(EAFNOSUPPORT);
    if (base != SOCK_STREAM && base != SOCK_DGRAM)
        return sock_fail(base == SOCK_RAW ? EPERM : EPROTONOSUPPORT);
    bool icmp = base == SOCK_DGRAM && protocol == (domain == AF_INET6 ? IPPROTO_ICMPV6 : IPPROTO_ICMP);
    if (protocol && !icmp && protocol != (base == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP))
        return sock_fail(EPROTONOSUPPORT);
    int fd = alloc_sock(domain, base);
    if (fd < 0)
        return sock_fail(EMFILE);
    sock_of(fd)->nonblock = type & SOCK_NONBLOCK;
    sock_of(fd)->icmp = icmp;
    return fd;
}

int socket_close(int fd)
{
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    bool shared = false;    // SO_REUSEPORT で分け合っている待ち受けは、最後のソケットが閉じるときに閉じる
    if (s->state == S_LISTEN && s->h >= 0) {
        lock_table();
        for (int i = 0; i < SOCKET_MAX; i++)
            if (socks[i].used && &socks[i] != s && socks[i].type == SOCK_STREAM && socks[i].state == S_LISTEN &&
                socks[i].h == s->h)
                shared = true;
        unlock_table();
    }
    if (s->h >= 0 && !shared) {
        if (s->type == SOCK_STREAM)
            tcp_api_close(s->h);
        else if (s->icmp)
            icmp_api_close(s->h);
        else
            udp_api_close(s->h);
    }
    lock_table();
    s->used = false;
    sock_at[fd] = 0;
    unlock_table();
    vfs_fd_put_socket(fd);
    return 0;
}

void socket_close_owner(int owner)
{
    for (int i = 0; i < SOCKET_MAX; i++)
        if (socks[i].used && socks[i].owner == owner)
            socket_close(socks[i].fd);
}

// どこでも（0.0.0.0・::）
static net_addr any_addr(const Sock *s)
{
    return (net_addr){.family = s->family == AF_INET6 ? 6 : 4};
}

// UDP の口を開く（bind したアドレスか、どこでも・空いている番号）
bool sock_udp_open(Sock *s)
{
    if (s->h >= 0)
        return true;
    if (s->icmp) {      // ping のソケット: bind の番号が ICMP の識別子（なければ空いている番号）
        s->h = icmp_api_open(s->family == AF_INET6);
        if (s->h >= 0 && icmp_api_bind(s->h, s->bound ? s->bind_port : 0) != 0) {
            icmp_api_close(s->h);
            s->h = -1;
        }
        return s->h >= 0;
    }
    net_addr any = any_addr(s);
    s->h = udp_api_open_na(s->bind_ip.family ? &s->bind_ip : &any, s->v6only, s->bound ? s->bind_port : 0);
    return s->h >= 0;
}

int bind(int fd, const struct sockaddr *addr, socklen_t len)
{
    if (pipe_is_sock(fd))
        return pipe_unix_bind(fd, addr, len);
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    net_addr ip;
    int port;
    int e = sock_get_addr(s, addr, len, &ip, &port);
    if (e)
        return sock_fail(e == ENETUNREACH ? EINVAL : e);
    if (s->bound || s->h >= 0)
        return sock_fail(EINVAL);
    s->bound = true;
    // ::ffff:0.0.0.0 は、どこでも（IPv4 だけ）
    net_addr any = any_addr(s);
    s->bind_ip = sock_addr_eq(&ip, &any) ? (net_addr){0} : ip;
    s->bind_port = port;
    if (s->type == SOCK_DGRAM && !sock_udp_open(s)) {
        s->bound = false;
        return sock_fail(EADDRINUSE);
    }
    return 0;
}

int listen(int fd, int backlog)
{
    if (pipe_is_sock(fd))
        return pipe_unix_listen(fd, backlog);
    (void)backlog;      // いつも 4（os/net/tcp_api.c の BACKLOG）
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    if (s->type != SOCK_STREAM)
        return sock_fail(EOPNOTSUPP);
    if (s->state == S_LISTEN)
        return 0;
    if (s->state != S_NEW)
        return sock_fail(EINVAL);
    // SO_REUSEPORT: 同じアドレス・ポートを SO_REUSEPORT で待ち受けているソケット（同じ持ち主）があれば、その待ち受けを
    // 分け合う（届いた接続は、先に accept したソケットが受け取る。Linux はカーネルが振り分ける。2026-12-04）
    // 探してから待ち受けを作るまでを 1 つのロックの中で（スレッドが同時に listen すると、どちらも「ない」と見て
    // 2 つ目が EADDRINUSE になった。sv3.c）
    klock_acquire(&listen_lock);
    if (s->reuseport && s->bound && s->bind_port) {
        lock_table();
        for (int i = 0; i < SOCKET_MAX && s->h < 0; i++) {
            Sock *o = &socks[i];
            if (o->used && o != s && o->type == SOCK_STREAM && o->state == S_LISTEN && o->reuseport &&
                o->owner == s->owner && o->bind_port == s->bind_port && o->family == s->family &&
                o->v6only == s->v6only && sock_addr_eq(&o->bind_ip, &s->bind_ip))
                s->h = o->h;
        }
        unlock_table();
        if (s->h >= 0) {
            s->state = S_LISTEN;
            klock_release(&listen_lock);
            return 0;
        }
    }
    net_addr any = any_addr(s);
    s->h = tcp_api_listen_na(s->bind_ip.family ? &s->bind_ip : &any, s->v6only, s->bound ? s->bind_port : 0);
    if (s->h >= 0)
        s->state = S_LISTEN;
    klock_release(&listen_lock);
    if (s->h < 0)
        return sock_fail(EADDRINUSE);
    return 0;
}

int accept4(int fd, struct sockaddr *restrict addr, socklen_t *restrict len, int flags)
{
    if (pipe_is_sock(fd))
        return pipe_unix_accept(fd, addr, len, flags);
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    if (s->state != S_LISTEN)
        return sock_fail(EINVAL);
    epoll_note_io(fd);
    Wait w = sock_wait_begin(sock_wait_ms(s, 0, false));
    for (;;) {
        int h = tcp_api_accept(s->h, 0);
        if (h >= 0) {
            int nfd = alloc_sock(s->family, SOCK_STREAM);
            if (nfd < 0) {
                tcp_api_close(h);
                return sock_fail(EMFILE);
            }
            Sock *n = sock_of(nfd);
            n->h = h;
            n->state = S_CONNECTED;
            n->nonblock = flags & SOCK_NONBLOCK;
            net_addr ip = {0};
            int port = 0;
            tcp_api_peer_na(h, &ip, &port);
            sock_put_addr(s->family, addr, len, &ip, port);
            return nfd;
        }
        int e = sock_wait_more(&w);
        if (e)
            return sock_fail(e);
    }
}

int accept(int fd, struct sockaddr *restrict addr, socklen_t *restrict len)
{
    return accept4(fd, addr, len, 0);
}

// つないでいる途中の TCP の様子を進める（つながった・つながらなかった）
void sock_update_connecting(Sock *s)
{
    if (s->state != S_CONNECTING)
        return;
    int st = tcp_api_connect_state(s->h);
    if (st == 1) {
        s->state = S_CONNECTED;
    } else if (st < 0) {
        s->so_error = tcp_api_refused(s->h) ? ECONNREFUSED : ETIMEDOUT;
        tcp_api_close(s->h);
        s->h = -1;
        s->state = S_FAILED;
    }
}

int connect(int fd, const struct sockaddr *addr, socklen_t len)
{
    if (pipe_is_sock(fd))
        return pipe_unix_connect(fd, addr, len);
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    if (s->type == SOCK_DGRAM) {
        if (addr && addr->sa_family == AF_UNSPEC) {     // 送り先を忘れる
            s->has_peer = false;
            return 0;
        }
        net_addr ip;
        int port;
        int e = sock_get_peer(s, addr, len, &ip, &port);
        if (e)
            return sock_fail(e);
        s->peer_ip = ip;
        s->peer_port = port;
        s->has_peer = true;
        return sock_udp_open(s) ? 0 : sock_fail(EADDRINUSE);
    }
    switch (s->state) {
    case S_CONNECTED:
        return sock_fail(EISCONN);
    case S_LISTEN:
        return sock_fail(EINVAL);
    case S_CONNECTING:
        sock_update_connecting(s);
        if (s->state == S_CONNECTING)
            return sock_fail(EALREADY);
        if (s->state == S_CONNECTED)
            return sock_fail(EISCONN);
        return sock_fail(s->so_error);
    default:
        break;
    }
    net_addr ip;
    int port;
    int bad = sock_get_peer(s, addr, len, &ip, &port);
    if (bad)
        return sock_fail(bad);
    s->h = tcp_api_connect_start_na(&ip, port);
    if (s->h < 0)
        return sock_fail(ENETUNREACH);
    s->state = S_CONNECTING;
    s->so_error = 0;
    // 待たない形は、いつも「つないでいる途中」（Linux と同じ。ループバックはこの時点でつながっているか断られているが、
    // 結果は poll・SO_ERROR で知らせる）
    if (s->nonblock)
        return sock_fail(EINPROGRESS);
    Wait w = sock_wait_begin(sock_wait_ms(s, 0, true));
    for (;;) {
        sock_update_connecting(s);
        if (s->state == S_CONNECTED)
            return 0;
        if (s->state == S_FAILED) {
            int e = s->so_error;
            s->so_error = 0;
            return sock_fail(e);
        }
        int e = sock_wait_more(&w);
        if (e == EAGAIN)
            return sock_fail(w.timeout_ms == 0 ? EINPROGRESS : ETIMEDOUT);  // 待たない形: つないでいる途中
        if (e)
            return sock_fail(e);
    }
}

int shutdown(int fd, int how)
{
    if (pipe_is_sock(fd))
        return pipe_sock_shutdown(fd, how);
    Sock *s = sock_get(fd);
    if (!s)
        return -1;
    if (how < SHUT_RD || how > SHUT_RDWR)
        return sock_fail(EINVAL);
    if (s->type == SOCK_STREAM && s->state != S_CONNECTED)
        return sock_fail(ENOTCONN);
    if (how != SHUT_WR)
        s->shut_rd = true;
    if (how != SHUT_RD && s->type == SOCK_STREAM && tcp_api_shutdown_write(s->h) != 0)
        return sock_fail(ENOTCONN);
    return 0;
}

// ---- select・poll・fcntl・ioctl から ----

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
