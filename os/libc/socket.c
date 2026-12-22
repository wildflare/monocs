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
//     Linux と違い、LAN の外から IPv6 で新しくつなぎに来たものは届かない（os/net/net.c の net_ip6_filter）
// ないもの: AF_UNIX の SOCK_DGRAM・SOCK_SEQPACKET、SOCK_RAW、マルチキャスト。ループバック（127.0.0.1）は 2026-12-11 から（os/net/net.c）

#define _DEFAULT_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include "../api/include/sys/socket.h"
#include "../api/include/netinet/in.h"
#include "../api/include/netinet/tcp.h"
#include "socket_os.h"
#include "../kernel/sched.h"
#include "../kernel/lock.h"
#include "../fs/vfs.h"
#include "signal_os.h"
#include "timer.h"
#include "../kernel/svc.h"
#include "../net/tcp_api.h"
#include "../net/udp_api.h"
#include "../net/icmp_api.h"
#include "../api/include/sys/uio.h"
#include "epoll_os.h"
#include "pipe_os.h"
#include "cpu.h"
#include <stdlib.h>

enum { S_NEW, S_LISTEN, S_CONNECTING, S_CONNECTED, S_FAILED };

typedef struct {
    bool used;
    int owner;              // 開いたもの（svc_owner。0 = アプリ、負 = 入れ子のアプリ、1〜 = サービス）
    int family;             // AF_INET・AF_INET6
    bool v6only;            // IPV6_V6ONLY
    int type;               // SOCK_STREAM・SOCK_DGRAM
    bool icmp;              // ping のソケット（SOCK_DGRAM の IPPROTO_ICMP）
    bool recvttl;           // IP_RECVTTL・IPV6_RECVHOPLIMIT（recvmsg で TTL を知らせる）
    int ttl;                // IP_TTL・IPV6_UNICAST_HOPS（ping のソケットで送るとき。0 = 既定）
    int h;                  // TCP・UDP の API のハンドル（まだなければ -1）
    int state;              // TCP（S_*）
    bool nonblock;
    int rcvtimeo, sndtimeo; // ミリ秒（負 = いつまでも）
    bool bound;
    net_addr bind_ip;       // family 0 = どこでも（INADDR_ANY・in6addr_any）
    int bind_port;
    bool has_peer;          // UDP の connect
    net_addr peer_ip;
    int peer_port;
    int so_error;           // SO_ERROR で返すもの（つながらなかったとき）
    bool shut_rd;
    int reuseaddr, keepalive, broadcast;    // 受け取って返すだけのオプション
    int reuseport;          // SO_REUSEPORT: 同じアドレス・ポートの待ち受けを、ほかのソケットと分け合う
    int fd;
} Sock;

static Sock socks[SOCKET_MAX];
static int8_t sock_at[VFS_MAX_FILES];   // fd → socks の番号 + 1（0 = ソケットでない）
static atomic_flag table_lock = ATOMIC_FLAG_INIT;

static struct klock listen_lock = KLOCK_INIT;  // listen の SO_REUSEPORT の探しと作る（下）

static void lock_table(void)
{
    sched_nopreempt_begin();    // 持っている間は交代しない（os/kernel/sched.c）
    while (atomic_flag_test_and_set_explicit(&table_lock, memory_order_acquire))
        cpu_relax();
}

static void unlock_table(void)
{
    atomic_flag_clear_explicit(&table_lock, memory_order_release);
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
static Sock *get(int fd)
{
    if (socket_is_fd(fd))
        return sock_of(fd);
    int t = vfs_fd_slot(fd);
    // socketpair の口（os/libc/pipe.c）はつなぎ先・待ち受けを持たない
    errno = pipe_is_sock(fd) ? EOPNOTSUPP : (t >= 0 && t < 3) || vfs_fd_open(t) ? ENOTSOCK : EBADF;
    return nullptr;
}

static int fail(int e)
{
    errno = e;
    return -1;
}

// ---- 待つ ----

// 待つ形の操作の時間切れ（ミリ秒。0 = 待たない、負 = いつまでも）
static int wait_ms(const Sock *s, int flags, bool sending)
{
    if (s->nonblock || (flags & MSG_DONTWAIT))
        return 0;
    return sending ? s->sndtimeo : s->rcvtimeo;
}

typedef struct {
    uint64_t start;
    int timeout_ms;
    uint32_t sigs;
} Wait;

static Wait wait_begin(int timeout_ms)
{
    return (Wait){timer_now_us(), timeout_ms, signal_delivered_norestart()};
}

// まだ待つなら 0（次の割り込みまで眠ってから戻る）。時間切れなら EAGAIN、シグナルなら EINTR
static int wait_more(Wait *w)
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

// ---- アドレス ----

// addr（sockaddr_in・sockaddr_in6）を a と port に。0 か errno（どれを返すかは Linux と同じ）
static int get_addr(const Sock *s, const struct sockaddr *addr, socklen_t len, net_addr *a, int *port)
{
    memset(a, 0, sizeof *a);
    if (!addr || len < sizeof(sa_family_t))
        return EINVAL;
    if (addr->sa_family == AF_INET && (s->family == AF_INET || s->type == SOCK_DGRAM)) {    // UDP の AF_INET6 は IPv4 の形も
        if (len < sizeof(struct sockaddr_in))
            return EINVAL;
        const struct sockaddr_in *in = (const struct sockaddr_in *)addr;
        a->family = 4;
        memcpy(a->b, &in->sin_addr, 4);
        *port = ntohs(in->sin_port);
        return s->v6only || (s->family == AF_INET6 && s->icmp) ? ENETUNREACH : 0;
    }
    if (s->family == AF_INET)
        return addr->sa_family == AF_INET ? EINVAL : EAFNOSUPPORT;
    if (len < 24)       // sin6_scope_id のない古い形まで受ける（Linux の SIN6_LEN_RFC2133）
        return EINVAL;
    if (addr->sa_family != AF_INET6)
        return EAFNOSUPPORT;
    struct sockaddr_in6 in6 = {0};
    memcpy(&in6, addr, len < sizeof in6 ? len : sizeof in6);
    *port = ntohs(in6.sin6_port);
    if (IN6_IS_ADDR_V4MAPPED(&in6.sin6_addr)) {
        a->family = 4;
        memcpy(a->b, &in6.sin6_addr.s6_addr[12], 4);
        return s->v6only || s->icmp ? ENETUNREACH : 0;
    }
    a->family = 6;
    memcpy(a->b, &in6.sin6_addr, 16);
    if (IN6_IS_ADDR_LINKLOCAL(&in6.sin6_addr) || IN6_IS_ADDR_MC_LINKLOCAL(&in6.sin6_addr)) {
        a->scope = in6.sin6_scope_id;
        if (!a->scope)
            return EINVAL;      // どの口かわからない
    }
    return 0;
}

// つなぐ・送る相手。:: は自分（::1。Linux と同じ）
static int get_peer(const Sock *s, const struct sockaddr *addr, socklen_t len, net_addr *a, int *port)
{
    int e = get_addr(s, addr, len, a, port);
    if (!e && a->family == 6 && IN6_IS_ADDR_UNSPECIFIED(a->b))
        a->b[15] = 1;
    return e;
}

static bool addr_eq(const net_addr *a, const net_addr *b)
{
    return a->family == b->family && a->scope == b->scope && !memcmp(a->b, b->b, sizeof a->b);
}

// a（family 0 は 0.0.0.0・::）と port を addr に、ソケットの形で（*len は書ける大きさ。切り詰めて、本当の大きさを返す。
// POSIX と同じ）
static void put_addr(int family, struct sockaddr *addr, socklen_t *len, const net_addr *a, int port)
{
    if (!addr || !len)
        return;
    union {
        struct sockaddr_in in;
        struct sockaddr_in6 in6;
    } u = {0};
    socklen_t size;
    if (family == AF_INET6) {
        u.in6.sin6_family = AF_INET6;
        u.in6.sin6_port = htons((uint16_t)port);
        if (a->family == 4) {       // ::ffff:a.b.c.d
            u.in6.sin6_addr.s6_addr[10] = u.in6.sin6_addr.s6_addr[11] = 0xff;
            memcpy(&u.in6.sin6_addr.s6_addr[12], a->b, 4);
        } else {
            memcpy(&u.in6.sin6_addr, a->b, 16);
            u.in6.sin6_scope_id = a->scope;
        }
        size = sizeof u.in6;
    } else {
        u.in.sin_family = AF_INET;
        u.in.sin_port = htons((uint16_t)port);
        memcpy(&u.in.sin_addr, a->b, 4);
        size = sizeof u.in;
    }
    memcpy(addr, &u, *len < size ? *len : size);
    *len = size;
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
        return fail(EOPNOTSUPP);
    int base = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (base != SOCK_STREAM)
        return fail(base == SOCK_DGRAM || base == SOCK_SEQPACKET ? EOPNOTSUPP : EPROTONOSUPPORT);
    if (protocol != 0)
        return fail(EPROTONOSUPPORT);
    if (!sv)
        return fail(EFAULT);
    return pipe_socketpair(sv, (type & SOCK_NONBLOCK) != 0);
}

int socket(int domain, int type, int protocol)
{
    int base = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (domain == AF_UNIX) {
        if (base != SOCK_STREAM)
            return fail(base == SOCK_DGRAM || base == SOCK_SEQPACKET ? EOPNOTSUPP : ESOCKTNOSUPPORT);
        if (protocol != 0)
            return fail(EPROTONOSUPPORT);
        return pipe_unix_socket((type & SOCK_NONBLOCK) != 0);
    }
    if (domain != AF_INET && domain != AF_INET6)
        return fail(EAFNOSUPPORT);
    if (base != SOCK_STREAM && base != SOCK_DGRAM)
        return fail(base == SOCK_RAW ? EPERM : EPROTONOSUPPORT);
    bool icmp = base == SOCK_DGRAM && protocol == (domain == AF_INET6 ? IPPROTO_ICMPV6 : IPPROTO_ICMP);
    if (protocol && !icmp && protocol != (base == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP))
        return fail(EPROTONOSUPPORT);
    int fd = alloc_sock(domain, base);
    if (fd < 0)
        return fail(EMFILE);
    sock_of(fd)->nonblock = type & SOCK_NONBLOCK;
    sock_of(fd)->icmp = icmp;
    return fd;
}

int socket_close(int fd)
{
    Sock *s = get(fd);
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
static bool udp_open(Sock *s)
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
    Sock *s = get(fd);
    if (!s)
        return -1;
    net_addr ip;
    int port;
    int e = get_addr(s, addr, len, &ip, &port);
    if (e)
        return fail(e == ENETUNREACH ? EINVAL : e);
    if (s->bound || s->h >= 0)
        return fail(EINVAL);
    s->bound = true;
    // ::ffff:0.0.0.0 は、どこでも（IPv4 だけ）
    net_addr any = any_addr(s);
    s->bind_ip = addr_eq(&ip, &any) ? (net_addr){0} : ip;
    s->bind_port = port;
    if (s->type == SOCK_DGRAM && !udp_open(s)) {
        s->bound = false;
        return fail(EADDRINUSE);
    }
    return 0;
}

int listen(int fd, int backlog)
{
    if (pipe_is_sock(fd))
        return pipe_unix_listen(fd, backlog);
    (void)backlog;      // いつも 4（os/net/tcp_api.c の BACKLOG）
    Sock *s = get(fd);
    if (!s)
        return -1;
    if (s->type != SOCK_STREAM)
        return fail(EOPNOTSUPP);
    if (s->state == S_LISTEN)
        return 0;
    if (s->state != S_NEW)
        return fail(EINVAL);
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
                o->v6only == s->v6only && addr_eq(&o->bind_ip, &s->bind_ip))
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
        return fail(EADDRINUSE);
    return 0;
}

int accept4(int fd, struct sockaddr *restrict addr, socklen_t *restrict len, int flags)
{
    if (pipe_is_sock(fd))
        return pipe_unix_accept(fd, addr, len, flags);
    Sock *s = get(fd);
    if (!s)
        return -1;
    if (s->state != S_LISTEN)
        return fail(EINVAL);
    epoll_note_io(fd);
    Wait w = wait_begin(wait_ms(s, 0, false));
    for (;;) {
        int h = tcp_api_accept(s->h, 0);
        if (h >= 0) {
            int nfd = alloc_sock(s->family, SOCK_STREAM);
            if (nfd < 0) {
                tcp_api_close(h);
                return fail(EMFILE);
            }
            Sock *n = sock_of(nfd);
            n->h = h;
            n->state = S_CONNECTED;
            n->nonblock = flags & SOCK_NONBLOCK;
            net_addr ip = {0};
            int port = 0;
            tcp_api_peer_na(h, &ip, &port);
            put_addr(s->family, addr, len, &ip, port);
            return nfd;
        }
        int e = wait_more(&w);
        if (e)
            return fail(e);
    }
}

int accept(int fd, struct sockaddr *restrict addr, socklen_t *restrict len)
{
    return accept4(fd, addr, len, 0);
}

// つないでいる途中の TCP の様子を進める（つながった・つながらなかった）
static void update_connecting(Sock *s)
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
    Sock *s = get(fd);
    if (!s)
        return -1;
    if (s->type == SOCK_DGRAM) {
        if (addr && addr->sa_family == AF_UNSPEC) {     // 送り先を忘れる
            s->has_peer = false;
            return 0;
        }
        net_addr ip;
        int port;
        int e = get_peer(s, addr, len, &ip, &port);
        if (e)
            return fail(e);
        s->peer_ip = ip;
        s->peer_port = port;
        s->has_peer = true;
        return udp_open(s) ? 0 : fail(EADDRINUSE);
    }
    switch (s->state) {
    case S_CONNECTED:
        return fail(EISCONN);
    case S_LISTEN:
        return fail(EINVAL);
    case S_CONNECTING:
        update_connecting(s);
        if (s->state == S_CONNECTING)
            return fail(EALREADY);
        if (s->state == S_CONNECTED)
            return fail(EISCONN);
        return fail(s->so_error);
    default:
        break;
    }
    net_addr ip;
    int port;
    int bad = get_peer(s, addr, len, &ip, &port);
    if (bad)
        return fail(bad);
    s->h = tcp_api_connect_start_na(&ip, port);
    if (s->h < 0)
        return fail(ENETUNREACH);
    s->state = S_CONNECTING;
    s->so_error = 0;
    // 待たない形は、いつも「つないでいる途中」（Linux と同じ。ループバックはこの時点でつながっているか断られているが、
    // 結果は poll・SO_ERROR で知らせる）
    if (s->nonblock)
        return fail(EINPROGRESS);
    Wait w = wait_begin(wait_ms(s, 0, true));
    for (;;) {
        update_connecting(s);
        if (s->state == S_CONNECTED)
            return 0;
        if (s->state == S_FAILED) {
            int e = s->so_error;
            s->so_error = 0;
            return fail(e);
        }
        int e = wait_more(&w);
        if (e == EAGAIN)
            return fail(w.timeout_ms == 0 ? EINPROGRESS : ETIMEDOUT);  // 待たない形: つないでいる途中
        if (e)
            return fail(e);
    }
}

// ---- 送る・受け取る ----

static ssize_t tcp_send(Sock *s, const void *buf, size_t len, int flags)
{
    epoll_note_io(s->fd);
    update_connecting(s);
    if (s->state == S_CONNECTING)
        return fail(EAGAIN);
    if (s->state != S_CONNECTED) {
        if (!(flags & MSG_NOSIGNAL))
            raise(SIGPIPE);
        return fail(EPIPE);     // つないでいない TCP でも EPIPE（Linux と同じ）
    }
    if (len > 0x7fffffff)
        len = 0x7fffffff;
    const char *p = buf;
    size_t sent = 0;
    Wait w = wait_begin(wait_ms(s, flags, true));
    while (sent < len) {
        int n = tcp_api_send(s->h, p + sent, (int)(len - sent), 0);
        if (n < 0) {
            if (sent)
                break;
            if (!(flags & MSG_NOSIGNAL))
                raise(SIGPIPE);
            return fail(EPIPE);
        }
        sent += (size_t)n;
        if (sent == len)
            break;
        int e = wait_more(&w);
        if (e) {
            if (sent)
                break;
            return fail(e);
        }
    }
    return (ssize_t)sent;
}

static ssize_t tcp_recv(Sock *s, void *buf, size_t len, int flags)
{
    epoll_note_io(s->fd);
    update_connecting(s);
    if (s->state != S_CONNECTED)
        return fail(s->state == S_CONNECTING ? EAGAIN : ENOTCONN);
    if (s->shut_rd || len == 0)
        return 0;
    if (len > 0x7fffffff)
        len = 0x7fffffff;
    char *p = buf;
    size_t got = 0;
    Wait w = wait_begin(wait_ms(s, flags, false));
    for (;;) {
        int n = (flags & MSG_PEEK) ? tcp_api_recv_peek(s->h, p + got, (int)(len - got), 0)
                                   : tcp_api_recv(s->h, p + got, (int)(len - got), 0);
        if (n > 0) {
            got += (size_t)n;
            if (!(flags & MSG_WAITALL) || (flags & MSG_PEEK) || got == len)
                return (ssize_t)got;
            continue;
        }
        if (n == 0)
            return (ssize_t)got;    // 相手が閉じた
        if (n == -2)
            return got ? (ssize_t)got : fail(ECONNRESET);
        int e = wait_more(&w);
        if (e)
            return got ? (ssize_t)got : fail(e);
    }
}

ssize_t sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t tolen)
{
    if (pipe_is_sock(fd))
        return to ? fail(EISCONN) : pipe_sock_send(fd, buf, len, flags);
    Sock *s = get(fd);
    if (!s)
        return -1;
    if (s->type == SOCK_STREAM)
        return tcp_send(s, buf, len, flags);    // つながった TCP では、宛先は使わない
    net_addr ip;
    int port;
    if (to) {
        int e = get_peer(s, to, tolen, &ip, &port);
        if (e)
            return fail(e);
    } else if (s->has_peer) {
        ip = s->peer_ip;
        port = s->peer_port;
    } else {
        return fail(EDESTADDRREQ);
    }
    if (len > 1472)
        return fail(EMSGSIZE);  // 1 つのデータグラム（os/net/udp_api.c の UDP_MAX）
    if (!udp_open(s))
        return fail(s->icmp ? ENETUNREACH : ENOBUFS);  // ping のソケットはネットワークがないとき（QEMU）
    if (s->icmp) {
        int n = icmp_api_sendto(s->h, &ip, buf, (int)len, s->ttl);
        return n == -2 ? fail(EINVAL) : n < 0 ? fail(ENETUNREACH) : n;
    }
    int n = udp_api_sendto_na(s->h, &ip, port, buf, (int)len);
    return n < 0 ? fail(ENETUNREACH) : n;
}

ssize_t send(int fd, const void *buf, size_t len, int flags)
{
    return sendto(fd, buf, len, flags, nullptr, 0);
}

static ssize_t dgram_recv(Sock *s, void *buf, size_t len, int flags, struct sockaddr *from, socklen_t *fromlen,
                          int *ttl);

ssize_t recvfrom(int fd, void *restrict buf, size_t len, int flags, struct sockaddr *restrict from,
                 socklen_t *restrict fromlen)
{
    if (pipe_is_sock(fd)) {
        if (fromlen)
            *fromlen = 0;
        return pipe_sock_recv(fd, buf, len, flags);
    }
    Sock *s = get(fd);
    if (!s)
        return -1;
    if (s->type == SOCK_STREAM) {
        ssize_t n = tcp_recv(s, buf, len, flags);
        if (n >= 0 && from) {
            net_addr ip = {0};
            int port = 0;
            tcp_api_peer_na(s->h, &ip, &port);
            put_addr(s->family, from, fromlen, &ip, port);
        }
        return n;
    }
    int ttl;
    return dgram_recv(s, buf, len, flags, from, fromlen, &ttl);
}

// UDP・ping のソケットから 1 つ受け取る（ttl は ping のソケットのときだけ。UDP は 64）
static ssize_t dgram_recv(Sock *s, void *buf, size_t len, int flags, struct sockaddr *from, socklen_t *fromlen,
                          int *ttl)
{
    epoll_note_io(s->fd);
    if (!udp_open(s))
        return fail(ENOBUFS);
    if (flags & MSG_PEEK)
        return fail(EOPNOTSUPP);
    Wait w = wait_begin(wait_ms(s, flags, false));
    for (;;) {
        net_addr ip;
        int port = 0;
        int ilen = len > 0x7fffffff ? 0x7fffffff : (int)len;
        *ttl = 64;
        int n = s->icmp ? icmp_api_recv(s->h, buf, ilen, &ip, ttl)
                        : udp_api_recvfrom_na(s->h, buf, ilen, &ip, &port, 0);
        if (n >= 0) {
            put_addr(s->family, from, fromlen, &ip, port);
            return n;
        }
        if (n == -2)
            return fail(EBADF);
        int e = wait_more(&w);
        if (e)
            return fail(e);
    }
}

ssize_t recv(int fd, void *buf, size_t len, int flags)
{
    return recvfrom(fd, buf, len, flags, nullptr, nullptr);
}

// sendmsg・recvmsg: iov を 1 つの入れ物に集めて送る・受けて配る。制御の情報は IP_RECVTTL の IP_TTL だけ
static size_t iov_total(const struct msghdr *m)
{
    size_t t = 0;
    for (size_t i = 0; i < m->msg_iovlen; i++)
        t += m->msg_iov[i].iov_len;
    return t;
}

ssize_t sendmsg(int fd, const struct msghdr *msg, int flags)
{
    if (pipe_is_sock(fd))
        return pipe_sock_sendmsg(fd, msg, flags);
    Sock *s = get(fd);
    if (!s)
        return -1;
    if (!msg || (msg->msg_iovlen && !msg->msg_iov))
        return fail(EFAULT);
    size_t total = iov_total(msg);
    char *buf = malloc(total ? total : 1);
    if (!buf)
        return fail(ENOBUFS);
    size_t k = 0;
    for (size_t i = 0; i < msg->msg_iovlen; i++) {
        memcpy(buf + k, msg->msg_iov[i].iov_base, msg->msg_iov[i].iov_len);
        k += msg->msg_iov[i].iov_len;
    }
    ssize_t n = sendto(fd, buf, total, flags, msg->msg_name, msg->msg_namelen);
    free(buf);
    return n;
}

ssize_t recvmsg(int fd, struct msghdr *msg, int flags)
{
    if (pipe_is_sock(fd))
        return pipe_sock_recvmsg(fd, msg, flags);
    Sock *s = get(fd);
    if (!s)
        return -1;
    if (!msg || (msg->msg_iovlen && !msg->msg_iov))
        return fail(EFAULT);
    size_t total = iov_total(msg);
    // データグラムは切り詰めたかを知るため、1 つ分（1472 バイト）を受けられる入れ物で受ける
    size_t cap = s->type == SOCK_DGRAM && total < 1472 ? 1472 : total;
    char *buf = malloc(cap ? cap : 1);
    if (!buf)
        return fail(ENOBUFS);
    int ttl = 64;
    socklen_t namelen = msg->msg_namelen;
    ssize_t n = s->type == SOCK_DGRAM
                    ? dgram_recv(s, buf, cap, flags, msg->msg_name, msg->msg_name ? &namelen : nullptr, &ttl)
                    : recvfrom(fd, buf, total, flags, msg->msg_name, msg->msg_name ? &namelen : nullptr);
    if (n < 0) {
        int e = errno;
        free(buf);
        errno = e;
        return -1;
    }
    msg->msg_flags = 0;
    msg->msg_namelen = msg->msg_name ? namelen : 0;
    size_t give = (size_t)n < total ? (size_t)n : total, k = 0;
    for (size_t i = 0; i < msg->msg_iovlen && k < give; i++) {
        size_t c = msg->msg_iov[i].iov_len < give - k ? msg->msg_iov[i].iov_len : give - k;
        memcpy(msg->msg_iov[i].iov_base, buf + k, c);
        k += c;
    }
    free(buf);
    if ((size_t)n > total) {
        msg->msg_flags |= MSG_TRUNC;
        if (!(flags & MSG_TRUNC))
            n = (ssize_t)total;
    }
    size_t used = 0;
    if (s->recvttl && s->type == SOCK_DGRAM) {
        if (msg->msg_control && msg->msg_controllen >= CMSG_SPACE(sizeof(int))) {
            struct cmsghdr *c = msg->msg_control;
            c->cmsg_len = CMSG_LEN(sizeof(int));
            c->cmsg_level = s->family == AF_INET6 ? IPPROTO_IPV6 : SOL_IP;
            c->cmsg_type = s->family == AF_INET6 ? IPV6_HOPLIMIT : IP_TTL;
            memcpy(CMSG_DATA(c), &ttl, sizeof(int));
            used = CMSG_SPACE(sizeof(int));
        } else {
            msg->msg_flags |= MSG_CTRUNC;
        }
    }
    msg->msg_controllen = used;
    return n;
}

ssize_t socket_read(int fd, void *buf, size_t len)
{
    return recv(fd, buf, len, 0);
}

ssize_t socket_write(int fd, const void *buf, size_t len)
{
    return send(fd, buf, len, 0);
}

int shutdown(int fd, int how)
{
    if (pipe_is_sock(fd))
        return pipe_sock_shutdown(fd, how);
    Sock *s = get(fd);
    if (!s)
        return -1;
    if (how < SHUT_RD || how > SHUT_RDWR)
        return fail(EINVAL);
    if (s->type == SOCK_STREAM && s->state != S_CONNECTED)
        return fail(ENOTCONN);
    if (how != SHUT_WR)
        s->shut_rd = true;
    if (how != SHUT_RD && s->type == SOCK_STREAM && tcp_api_shutdown_write(s->h) != 0)
        return fail(ENOTCONN);
    return 0;
}

// ---- アドレスとオプション ----

// AF_UNIX の口のオプション: 読み書きの大きさ・種類・エラーだけ（ほかは受け付けて何もしない）
static int unix_opt(int fd, int name, void *restrict val, socklen_t *restrict len)
{
    if (!val || !len)
        return fail(EFAULT);
    int v;
    switch (name) {
    case SO_TYPE: v = SOCK_STREAM; break;
    case SO_ERROR: v = 0; break;
    case SO_RCVBUF: case SO_SNDBUF: v = 65536; break;
    case SO_ACCEPTCONN: v = pipe_unix_listening(fd); break;
    default: return fail(ENOPROTOOPT);
    }
    memcpy(val, &v, *len < sizeof v ? *len : sizeof v);
    *len = sizeof v;
    return 0;
}

int getsockname(int fd, struct sockaddr *restrict addr, socklen_t *restrict len)
{
    if (pipe_is_sock(fd))
        return pipe_unix_name(fd, addr, len, false);
    Sock *s = get(fd);
    if (!s)
        return -1;
    net_addr ip = {0};
    int port = 0;
    bool ok = s->h >= 0 && !s->icmp &&
              (s->type == SOCK_STREAM ? tcp_api_local(s->h, &ip, &port) : udp_api_local(s->h, &ip, &port)) == 0;
    if (s->icmp && s->h >= 0) {     // ping のソケット: ポートの代わりに ICMP の識別子（Linux と同じ）
        ok = true;
        ip = s->bind_ip;
        port = icmp_api_id(s->h);
    }
    if (!ok && s->bound) {
        ip = s->bind_ip;
        port = s->bind_port;
    }
    put_addr(s->family, addr, len, &ip, port);
    return 0;
}

int getpeername(int fd, struct sockaddr *restrict addr, socklen_t *restrict len)
{
    if (pipe_is_sock(fd))
        return pipe_unix_name(fd, addr, len, true);
    Sock *s = get(fd);
    if (!s)
        return -1;
    net_addr ip = {0};
    int port = 0;
    if (s->type == SOCK_DGRAM) {
        if (!s->has_peer)
            return fail(ENOTCONN);
        ip = s->peer_ip;
        port = s->peer_port;
    } else {
        update_connecting(s);
        if (s->state != S_CONNECTED || tcp_api_peer_na(s->h, &ip, &port) != 0)
            return fail(ENOTCONN);
    }
    put_addr(s->family, addr, len, &ip, port);
    return 0;
}

static int timeval_ms(const void *val, socklen_t len)
{
    if (len < sizeof(struct timeval))
        return -2;
    const struct timeval *tv = val;
    if (tv->tv_sec == 0 && tv->tv_usec == 0)
        return -1;      // 0 は「いつまでも」（Linux と同じ）
    long long ms = (long long)tv->tv_sec * 1000 + (tv->tv_usec + 999) / 1000;
    return ms > 0x7fffffff ? 0x7fffffff : (int)ms;
}

static int int_opt(const void *val, socklen_t len)
{
    return val && len >= sizeof(int) ? *(const int *)val : 0;
}

int setsockopt(int fd, int level, int name, const void *val, socklen_t len)
{
    if (pipe_is_sock(fd))
        return level == SOL_SOCKET ? 0 : fail(ENOPROTOOPT);
    Sock *s = get(fd);
    if (!s)
        return -1;
    if (level == SOL_SOCKET) {
        switch (name) {
        case SO_RCVTIMEO:
        case SO_SNDTIMEO: {
            int ms = timeval_ms(val, len);
            if (ms == -2)
                return fail(EINVAL);
            if (name == SO_RCVTIMEO)
                s->rcvtimeo = ms;
            else
                s->sndtimeo = ms;
            return 0;
        }
        case SO_REUSEADDR: s->reuseaddr = int_opt(val, len) != 0; return 0;    // いつも再利用できる
        case SO_KEEPALIVE: s->keepalive = int_opt(val, len) != 0; return 0;
        case SO_BROADCAST: s->broadcast = int_opt(val, len) != 0; return 0;
        case SO_REUSEPORT: s->reuseport = int_opt(val, len) != 0; return 0;
        case SO_LINGER: case SO_RCVBUF: case SO_SNDBUF: case SO_DEBUG:
        case SO_OOBINLINE: case SO_DONTROUTE: case SO_RCVLOWAT: case SO_SNDLOWAT:
            return 0;   // 受け取るだけ
        default:
            return fail(ENOPROTOOPT);
        }
    }
    if (level == IPPROTO_TCP && s->type == SOCK_STREAM) {
        switch (name) {
        case TCP_NODELAY: case TCP_MAXSEG: case TCP_CORK: case TCP_KEEPIDLE: case TCP_KEEPINTVL: case TCP_KEEPCNT:
            return 0;   // Monocs の TCP はいつも Nagle を使わない（TCP_NODELAY と同じ）
        default:
            return fail(ENOPROTOOPT);
        }
    }
    if (level == IPPROTO_IPV6 && s->family == AF_INET6) {
        int v = int_opt(val, len);
        if (len < sizeof(int))
            return fail(EINVAL);
        switch (name) {
        case IPV6_V6ONLY:
            if (s->bound || s->h >= 0)
                return fail(EINVAL);
            s->v6only = v != 0;
            return 0;
        case IPV6_UNICAST_HOPS:
            if (v < -1 || v > 255)
                return fail(EINVAL);
            s->ttl = v < 0 ? 0 : v;
            return 0;
        case IPV6_RECVHOPLIMIT: s->recvttl = v != 0; return 0;
        case IPV6_TCLASS: case IPV6_RECVERR: case IPV6_MTU_DISCOVER: return 0;      // 受け取るだけ
        default: return fail(ENOPROTOOPT);      // マルチキャストなど
        }
    }
    if (level == IPPROTO_IP && name == IP_TTL) {
        int v = int_opt(val, len);
        if (v < -1 || v == 0 || v > 255)
            return fail(EINVAL);
        s->ttl = v < 0 ? 0 : v;
        return 0;
    }
    if (level == IPPROTO_IP && name == IP_RECVTTL) {
        s->recvttl = int_opt(val, len) != 0;
        return 0;
    }
    if (level == IPPROTO_IP && name == IP_TOS)
        return 0;
    return fail(ENOPROTOOPT);   // マルチキャストなど
}

int getsockopt(int fd, int level, int name, void *restrict val, socklen_t *restrict len)
{
    if (pipe_is_sock(fd))
        return level == SOL_SOCKET ? unix_opt(fd, name, val, len) : fail(ENOPROTOOPT);
    Sock *s = get(fd);
    if (!s)
        return -1;
    if (!val || !len)
        return fail(EFAULT);
    int v;
    if (level == SOL_SOCKET && (name == SO_RCVTIMEO || name == SO_SNDTIMEO)) {
        int ms = name == SO_RCVTIMEO ? s->rcvtimeo : s->sndtimeo;
        struct timeval tv = {0};
        if (ms > 0)
            tv = (struct timeval){ms / 1000, (ms % 1000) * 1000};
        memcpy(val, &tv, *len < sizeof tv ? *len : sizeof tv);
        *len = sizeof tv;
        return 0;
    }
    if (level == SOL_SOCKET) {
        switch (name) {
        case SO_ERROR:
            update_connecting(s);
            v = s->so_error;
            s->so_error = 0;
            break;
        case SO_TYPE: v = s->type; break;
        case SO_ACCEPTCONN: v = s->state == S_LISTEN; break;
        case SO_REUSEADDR: v = s->reuseaddr; break;
        case SO_REUSEPORT: v = s->reuseport; break;
        case SO_KEEPALIVE: v = s->keepalive; break;
        case SO_BROADCAST: v = s->broadcast; break;
        case SO_RCVBUF: case SO_SNDBUF: v = 65536; break;
        default: return fail(ENOPROTOOPT);
        }
    } else if (level == IPPROTO_TCP && name == TCP_NODELAY) {
        v = 1;
    } else if (level == IPPROTO_IP && name == IP_TTL) {
        v = s->ttl ? s->ttl : 64;
    } else if (level == IPPROTO_IP && name == IP_RECVTTL) {
        v = s->recvttl;
    } else if (level == IPPROTO_IPV6 && s->family == AF_INET6 && name == IPV6_V6ONLY) {
        v = s->v6only;
    } else if (level == IPPROTO_IPV6 && s->family == AF_INET6 && name == IPV6_UNICAST_HOPS) {
        v = s->ttl ? s->ttl : 64;
    } else if (level == IPPROTO_IPV6 && s->family == AF_INET6 && name == IPV6_RECVHOPLIMIT) {
        v = s->recvttl;
    } else {
        return fail(ENOPROTOOPT);
    }
    memcpy(val, &v, *len < sizeof v ? *len : sizeof v);
    *len = sizeof v;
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
    update_connecting(s);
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
    Sock *s = get(fd);
    return s ? O_RDWR | (s->nonblock ? O_NONBLOCK : 0) : -1;
}

int socket_set_flags(int fd, int flags)
{
    Sock *s = get(fd);
    if (!s)
        return -1;
    s->nonblock = flags & O_NONBLOCK;
    return 0;
}

int socket_ioctl(int fd, unsigned long op, void *param)
{
    Sock *s = get(fd);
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
    return fail(ENOTTY);
}
