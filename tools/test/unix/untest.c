// 名前を付ける AF_UNIX の SOCK_STREAM（socket・bind・listen・accept・connect）が Linux と同じこと（tools/test/unix/run.sh）
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define PATH "/tmp/untest.sock"

static int fails;
#define CHECK(c, ...) do { if (c) printf("ok   "); else { printf("NG   "); fails++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static socklen_t addr_of(struct sockaddr_un *u, const char *path, size_t len)
{
    memset(u, 0, sizeof *u);
    u->sun_family = AF_UNIX;
    memcpy(u->sun_path, path, len);
    return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len);
}

static int listener(const char *path, size_t len, int backlog)
{
    struct sockaddr_un u;
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0 || bind(s, (struct sockaddr *)&u, addr_of(&u, path, len)) < 0 || listen(s, backlog) < 0)
        return -1;
    return s;
}

static int connect_to(const char *path, size_t len, int flags)
{
    struct sockaddr_un u;
    int c = socket(AF_UNIX, SOCK_STREAM | flags, 0);
    if (c < 0)
        return -1;
    if (connect(c, (struct sockaddr *)&u, addr_of(&u, path, len)) < 0) {
        int e = errno;
        close(c);
        errno = e;
        return -1;
    }
    return c;
}

#define BIG (300 * 1024)
static void *big_server(void *arg)
{
    int s = *(int *)arg, a = accept(s, NULL, NULL);
    static char buf[BIG];
    size_t got = 0;
    for (ssize_t n; got < BIG && (n = read(a, buf + got, BIG - got)) > 0;)
        got += (size_t)n;
    unsigned sum = 0;
    for (size_t i = 0; i < got; i++)
        sum = sum * 31 + (unsigned char)buf[i];
    char reply[32];
    int n = snprintf(reply, sizeof reply, "%zu %08x", got, sum);
    write(a, reply, (size_t)n);
    close(a);
    return NULL;
}

int main(void)
{
    unlink(PATH);
    struct sockaddr_un u;
    socklen_t ul;

    // 待ち受け・名前
    int s = listener(PATH, strlen(PATH), 5);
    CHECK(s >= 0, "listen %s", PATH);
    struct stat st;
    CHECK(stat(PATH, &st) == 0, "name exists in the file system");
    ul = sizeof u;
    CHECK(getsockname(s, (struct sockaddr *)&u, &ul) == 0 && ul == offsetof(struct sockaddr_un, sun_path) + strlen(PATH) + 1 &&
              !strcmp(u.sun_path, PATH), "getsockname %s (%u)", u.sun_path, (unsigned)ul);
    int on = -1;
    socklen_t ol = sizeof on;
    CHECK(getsockopt(s, SOL_SOCKET, SO_ACCEPTCONN, &on, &ol) == 0 && on == 1, "SO_ACCEPTCONN %d", on);
    int t = socket(AF_UNIX, SOCK_STREAM, 0);
    errno = 0;
    CHECK(bind(t, (struct sockaddr *)&u, addr_of(&u, PATH, strlen(PATH))) < 0 && errno == EADDRINUSE, "bind again: EADDRINUSE");
    errno = 0;
    CHECK(listen(t, 1) < 0 && errno == EINVAL, "listen without bind: EINVAL");
    char ch;
    errno = 0;
    CHECK(read(t, &ch, 1) < 0 && errno == EINVAL, "read before connect: EINVAL");
    errno = 0;
    CHECK(write(t, "x", 1) < 0 && errno == ENOTCONN, "write before connect: ENOTCONN");
    errno = 0;
    CHECK(send(t, "x", 1, MSG_NOSIGNAL) < 0 && errno == ENOTCONN, "send before connect: ENOTCONN");
    ul = sizeof u;
    CHECK(getpeername(t, (struct sockaddr *)&u, &ul) < 0 && errno == ENOTCONN, "getpeername before connect: ENOTCONN");
    close(t);

    // つなぐ（accept の前に終わる）・名前
    int c = connect_to(PATH, strlen(PATH), 0);
    CHECK(c >= 0, "connect");
    struct pollfd pf = {.fd = s, .events = POLLIN};
    CHECK(poll(&pf, 1, 1000) == 1 && (pf.revents & POLLIN), "poll: listener readable");
    ul = sizeof u;
    int a = accept(s, (struct sockaddr *)&u, &ul);
    CHECK(a >= 0 && ul == sizeof(sa_family_t) && u.sun_family == AF_UNIX, "accept (peer unnamed, len %u)", (unsigned)ul);
    ul = sizeof u;
    CHECK(getpeername(c, (struct sockaddr *)&u, &ul) == 0 && !strcmp(u.sun_path, PATH), "client getpeername %s", u.sun_path);
    ul = sizeof u;
    CHECK(getsockname(a, (struct sockaddr *)&u, &ul) == 0 && !strcmp(u.sun_path, PATH), "accepted getsockname %s", u.sun_path);
    ul = sizeof u;
    CHECK(getsockname(c, (struct sockaddr *)&u, &ul) == 0 && ul == sizeof(sa_family_t), "client getsockname unnamed");
    char buf[64] = {0};
    CHECK(write(c, "hello", 5) == 5 && read(a, buf, sizeof buf) == 5 && !memcmp(buf, "hello", 5), "client -> server");
    CHECK(send(a, "world!", 6, 0) == 6 && recv(c, buf, sizeof buf, 0) == 6 && !memcmp(buf, "world!", 6), "server -> client");
    close(c);
    CHECK(read(a, buf, sizeof buf) == 0, "client closed: EOF");
    close(a);

    // 待たない accept・connect
    fcntl(s, F_SETFL, O_NONBLOCK);
    errno = 0;
    CHECK(accept(s, NULL, NULL) < 0 && errno == EAGAIN, "nonblocking accept: EAGAIN");
    close(s);

    // backlog: listen(1) なら 2 つまでたまる（Linux と同じ）
    errno = 0;
    s = listener(PATH, strlen(PATH), 1);
    CHECK(s < 0 && errno == EADDRINUSE, "bind after close: EADDRINUSE (the name stays)");
    unlink(PATH);
    s = listener(PATH, strlen(PATH), 1);
    CHECK(s >= 0, "unlink and listen again");
    int q[3];
    for (int i = 0; i < 3; i++)
        q[i] = connect_to(PATH, strlen(PATH), SOCK_NONBLOCK);
    CHECK(q[0] >= 0 && q[1] >= 0 && q[2] < 0 && errno == EAGAIN, "backlog 1: 2 queued, third EAGAIN");
    int ep = epoll_create1(0);
    struct epoll_event ev = {.events = EPOLLIN, .data.fd = s}, got;
    epoll_ctl(ep, EPOLL_CTL_ADD, s, &ev);
    CHECK(epoll_wait(ep, &got, 1, 1000) == 1 && got.data.fd == s, "epoll: listener readable");
    close(ep);
    for (int i = 0; i < 2; i++) {
        int x = accept(s, NULL, NULL);
        close(x);
        close(q[i]);
    }

    // 大きなデータ（スレッドの間で）
    pthread_t th;
    pthread_create(&th, NULL, big_server, &s);
    c = connect_to(PATH, strlen(PATH), 0);
    static char big[BIG];
    for (size_t i = 0; i < BIG; i++)
        big[i] = (char)(i * 7 + i / 1000);
    size_t put = 0;
    for (ssize_t n; put < BIG && (n = write(c, big + put, BIG - put)) > 0;)
        put += (size_t)n;
    char reply[32] = {0};
    ssize_t rn = read(c, reply, sizeof reply - 1);
    pthread_join(th, NULL);
    printf("big: %s\n", rn > 0 ? reply : "(none)");
    close(c);

    // fd を渡す
    a = -1;
    c = connect_to(PATH, strlen(PATH), 0);
    a = accept(s, NULL, NULL);
    int pfd[2];
    pipe(pfd);
    char cm[CMSG_SPACE(sizeof(int))] = {0};
    struct iovec iov = {.iov_base = "F", .iov_len = 1};
    struct msghdr m = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = cm, .msg_controllen = sizeof cm};
    struct cmsghdr *h = CMSG_FIRSTHDR(&m);
    h->cmsg_level = SOL_SOCKET;
    h->cmsg_type = SCM_RIGHTS;
    h->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(h), &pfd[1], sizeof(int));
    sendmsg(c, &m, 0);
    char rcm[CMSG_SPACE(sizeof(int))], one;
    struct iovec riov = {.iov_base = &one, .iov_len = 1};
    struct msghdr rm = {.msg_iov = &riov, .msg_iovlen = 1, .msg_control = rcm, .msg_controllen = sizeof rcm};
    int passed = -1;
    if (recvmsg(a, &rm, 0) == 1 && CMSG_FIRSTHDR(&rm))
        memcpy(&passed, CMSG_DATA(CMSG_FIRSTHDR(&rm)), sizeof(int));
    CHECK(passed >= 0 && write(passed, "p", 1) == 1 && read(pfd[0], &one, 1) == 1 && one == 'p', "SCM_RIGHTS over a named socket");
    close(passed);
    close(pfd[0]);
    close(pfd[1]);
    close(a);
    close(c);
    close(s);

    // つながらない
    unlink(PATH);
    errno = 0;
    CHECK(connect_to(PATH, strlen(PATH), 0) < 0 && errno == ENOENT, "no such name: ENOENT");
    int f = open(PATH, O_WRONLY | O_CREAT, 0644);
    close(f);
    errno = 0;
    CHECK(connect_to(PATH, strlen(PATH), 0) < 0 && errno == ECONNREFUSED, "file but no listener: ECONNREFUSED");
    unlink(PATH);

    // 相対のパス
    chdir("/tmp");
    s = listener("rel.sock", 8, 5);
    c = connect_to("/tmp/rel.sock", 13, 0);
    a = accept(s, NULL, NULL);
    ul = sizeof u;
    CHECK(s >= 0 && c >= 0 && a >= 0 && getsockname(s, (struct sockaddr *)&u, &ul) == 0 && !strcmp(u.sun_path, "rel.sock"),
          "relative name %s", u.sun_path);
    close(a);
    close(c);
    close(s);
    unlink("/tmp/rel.sock");

    // 抽象の名前（頭が \0。ファイルを作らない）
    static const char abs_name[] = "\0monocs-untest";
    size_t alen = sizeof abs_name - 1;
    s = listener(abs_name, alen, 5);
    int s2 = socket(AF_UNIX, SOCK_STREAM, 0);
    errno = 0;
    CHECK(s >= 0 && bind(s2, (struct sockaddr *)&u, addr_of(&u, abs_name, alen)) < 0 && errno == EADDRINUSE,
          "abstract: EADDRINUSE");
    close(s2);
    c = connect_to(abs_name, alen, 0);
    a = accept(s, NULL, NULL);
    ul = sizeof u;
    CHECK(c >= 0 && a >= 0 && getpeername(c, (struct sockaddr *)&u, &ul) == 0 &&
              ul == offsetof(struct sockaddr_un, sun_path) + alen && !memcmp(u.sun_path, abs_name, alen),
          "abstract connect (%u)", (unsigned)ul);
    close(a);
    close(c);
    close(s);
    errno = 0;
    CHECK(connect_to(abs_name, alen, 0) < 0 && errno == ECONNREFUSED, "abstract closed: ECONNREFUSED");

    // 名前なしの bind（autobind）: \0 と 5 文字
    s = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un au = {.sun_family = AF_UNIX};
    ul = sizeof u;
    CHECK(bind(s, (struct sockaddr *)&au, sizeof(sa_family_t)) == 0 && getsockname(s, (struct sockaddr *)&u, &ul) == 0 &&
              ul == offsetof(struct sockaddr_un, sun_path) + 6 && u.sun_path[0] == 0, "autobind (%u)", (unsigned)ul);
    close(s);
    printf("%d failed\n", fails);
    return fails != 0;
}
