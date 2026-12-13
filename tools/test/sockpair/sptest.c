// socketpair(AF_UNIX, SOCK_STREAM) と SCM_RIGHTS の試験（2026-12-13）。Linux と Monocs で同じ出力になること
// （tools/test/sockpair/run.sh）。fd の番号そのものは出さない（Linux と Monocs で違う）
#define _DEFAULT_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define CHECK(c) printf("%-40s %s\n", #c, (c) ? "ok" : "NG")

static int send_fds(int s, const char *data, size_t len, const int *fds, int n)
{
    struct iovec iov = {(void *)data, len};
    char ctl[CMSG_SPACE(sizeof(int) * 4)];
    struct msghdr m = {0};
    m.msg_iov = &iov;
    m.msg_iovlen = 1;
    if (n) {
        memset(ctl, 0, sizeof ctl);
        m.msg_control = ctl;
        m.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)n);
        struct cmsghdr *c = CMSG_FIRSTHDR(&m);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)n);
        memcpy(CMSG_DATA(c), fds, sizeof(int) * (size_t)n);
    }
    return (int)sendmsg(s, &m, MSG_NOSIGNAL);
}

// 受け取る: 戻り値はバイト数、fds・nfds に届いた fd、flags に msg_flags
static int recv_fds(int s, char *buf, size_t len, int *fds, int *nfds, int *flags, size_t ctlspace)
{
    struct iovec iov = {buf, len};
    char ctl[CMSG_SPACE(sizeof(int) * 4)];
    struct msghdr m = {0};
    m.msg_iov = &iov;
    m.msg_iovlen = 1;
    m.msg_control = ctlspace ? ctl : NULL;
    m.msg_controllen = ctlspace;
    int n = (int)recvmsg(s, &m, 0);
    *nfds = 0;
    *flags = m.msg_flags;
    if (n < 0)
        return n;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c))
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
            int k = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
            memcpy(fds + *nfds, CMSG_DATA(c), sizeof(int) * (size_t)k);
            *nfds += k;
        }
    return n;
}

static int open_count(void)
{
    int n = 0;
    for (int fd = 0; fd < 256; fd++)
        if (fcntl(fd, F_GETFD) != -1)
            n++;
    return n;
}

static void *writer(void *arg)
{
    int s = *(int *)arg;
    unsigned char buf[3000];
    unsigned v = 1;
    for (int i = 0; i < 400; i++) {
        for (size_t k = 0; k < sizeof buf; k++) {
            v = v * 1103515245u + 12345u;
            buf[k] = (unsigned char)(v >> 16);
        }
        size_t off = 0;
        while (off < sizeof buf) {
            ssize_t w = write(s, buf + off, sizeof buf - off);
            if (w <= 0)
                return NULL;
            off += (size_t)w;
        }
    }
    close(s);
    return NULL;
}

int main(void)
{
    int sv[2];
    char buf[256];
    int base = open_count();

    // 作れないもの
    CHECK(socketpair(AF_INET, SOCK_STREAM, 0, sv) == -1 && errno == EOPNOTSUPP);
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, IPPROTO_TCP, sv) == -1 && errno == EPROTONOSUPPORT);

    // 両方の向き
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    CHECK(write(sv[0], "hello", 5) == 5);
    CHECK(read(sv[1], buf, sizeof buf) == 5 && memcmp(buf, "hello", 5) == 0);
    CHECK(send(sv[1], "world", 5, 0) == 5);
    CHECK(recv(sv[0], buf, sizeof buf, 0) == 5 && memcmp(buf, "world", 5) == 0);
    struct stat st;
    CHECK(fstat(sv[0], &st) == 0 && S_ISSOCK(st.st_mode));
    int v = 0;
    socklen_t vl = sizeof v;
    CHECK(getsockopt(sv[0], SOL_SOCKET, SO_TYPE, &v, &vl) == 0 && v == SOCK_STREAM);
    struct sockaddr_un sun;
    socklen_t sl = sizeof sun;
    CHECK(getsockname(sv[0], (struct sockaddr *)&sun, &sl) == 0 && sun.sun_family == AF_UNIX);
    CHECK((fcntl(sv[0], F_GETFL) & O_ACCMODE) == O_RDWR);

    // poll と待たない読み出し
    struct pollfd p = {sv[1], POLLIN, 0};
    CHECK(poll(&p, 1, 0) == 0);
    CHECK(recv(sv[1], buf, sizeof buf, MSG_DONTWAIT) == -1 && errno == EAGAIN);
    p.events = POLLOUT;
    CHECK(poll(&p, 1, 0) == 1 && (p.revents & POLLOUT));
    write(sv[0], "x", 1);
    p.events = POLLIN;
    CHECK(poll(&p, 1, 0) == 1 && p.revents == POLLIN);
    read(sv[1], buf, 1);

    // fd を渡す: 中身を読める、読む位置を分け合う
    int f = open("sp_file.txt", O_RDWR | O_CREAT | O_TRUNC, 0644);
    write(f, "0123456789", 10);
    lseek(f, 2, SEEK_SET);
    CHECK(send_fds(sv[0], "F", 1, &f, 1) == 1);
    int got[4], ng, fl;
    CHECK(recv_fds(sv[1], buf, sizeof buf, got, &ng, &fl, sizeof(char[CMSG_SPACE(sizeof(int) * 4)])) == 1 &&
          buf[0] == 'F' && ng == 1 && fl == 0);
    CHECK(got[0] != f);
    CHECK(read(got[0], buf, 3) == 3 && memcmp(buf, "234", 3) == 0);
    CHECK(lseek(f, 0, SEEK_CUR) == 5);
    close(got[0]);
    CHECK(lseek(f, 0, SEEK_CUR) == 5);     // 元の fd は開いたまま

    // fd のついたメッセージ: その前のデータと一緒に読み、そのメッセージの終わりで止まる
    write(sv[0], "AB", 2);
    send_fds(sv[0], "CD", 2, &f, 1);
    write(sv[0], "EF", 2);
    int n = recv_fds(sv[1], buf, sizeof buf, got, &ng, &fl, sizeof(char[CMSG_SPACE(sizeof(int) * 4)]));
    printf("with the fd: %d %.*s fds=%d\n", n, n, buf, ng);
    if (ng)
        close(got[0]);
    n = recv_fds(sv[1], buf, sizeof buf, got, &ng, &fl, sizeof(char[CMSG_SPACE(sizeof(int) * 4)]));
    printf("after the fd: %d %.*s fds=%d\n", n, n, buf, ng);
    // fd のついたメッセージが 2 つ: 1 回で 1 つずつ
    send_fds(sv[0], "G", 1, &f, 1);
    send_fds(sv[0], "H", 1, &f, 1);
    n = recv_fds(sv[1], buf, sizeof buf, got, &ng, &fl, sizeof(char[CMSG_SPACE(sizeof(int) * 4)]));
    printf("first of two: %d %.*s fds=%d\n", n, n, buf, ng);
    if (ng)
        close(got[0]);
    n = recv_fds(sv[1], buf, sizeof buf, got, &ng, &fl, sizeof(char[CMSG_SPACE(sizeof(int) * 4)]));
    printf("second of two: %d %.*s fds=%d\n", n, n, buf, ng);
    if (ng)
        close(got[0]);

    // 2 つまとめて
    int two[2] = {f, sv[0]};
    send_fds(sv[0], "2", 1, two, 2);
    n = recv_fds(sv[1], buf, sizeof buf, got, &ng, &fl, sizeof(char[CMSG_SPACE(sizeof(int) * 4)]));
    printf("two fds: %d fds=%d\n", n, ng);
    CHECK(ng == 2 && write(got[1], "via", 3) == 3 && read(sv[1], buf, 3) == 3 && memcmp(buf, "via", 3) == 0);
    for (int i = 0; i < ng; i++)
        close(got[i]);

    // 受け取る入れ物がない: データは届き、fd は閉じる（MSG_CTRUNC）
    int before = open_count();
    send_fds(sv[0], "T", 1, &f, 1);
    n = recv_fds(sv[1], buf, sizeof buf, got, &ng, &fl, 0);
    CHECK(n == 1 && ng == 0 && (fl & MSG_CTRUNC));
    CHECK(open_count() == before);
    // read で読んでも、fd は閉じる
    send_fds(sv[0], "R", 1, &f, 1);
    CHECK(read(sv[1], buf, 10) == 1 && buf[0] == 'R');
    CHECK(open_count() == before);
    // 受け取る前に閉じても、fd は閉じる
    int sv2[2];
    socketpair(AF_UNIX, SOCK_STREAM, 0, sv2);
    send_fds(sv2[0], "L", 1, &f, 1);
    close(sv2[0]);
    close(sv2[1]);
    CHECK(open_count() == before);

    // shutdown(SHUT_WR): 相手は終わりを読み、逆の向きは使える
    CHECK(shutdown(sv[0], SHUT_WR) == 0);
    CHECK(read(sv[1], buf, sizeof buf) == 0);
    CHECK(write(sv[1], "back", 4) == 4 && read(sv[0], buf, 4) == 4);
    CHECK(send(sv[0], "x", 1, MSG_NOSIGNAL) == -1 && errno == EPIPE);

    // 閉じる: 相手は終わりと POLLHUP、書くと EPIPE
    close(sv[0]);
    p = (struct pollfd){sv[1], POLLIN | POLLOUT, 0};
    CHECK(poll(&p, 1, 0) == 1 && (p.revents & POLLHUP) && (p.revents & POLLIN));
    CHECK(read(sv[1], buf, sizeof buf) == 0);
    CHECK(send(sv[1], "x", 1, MSG_NOSIGNAL) == -1 && errno == EPIPE);
    close(sv[1]);

    // スレッドから 1.2MB（待つ読み書き）
    CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv) == 0);
    CHECK(read(sv[0], buf, 1) == -1 && errno == EAGAIN);
    close(sv[0]);
    close(sv[1]);
    socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    pthread_t th;
    pthread_create(&th, NULL, writer, &sv[0]);
    unsigned long long sum = 0, total = 0;
    unsigned char big[4096];
    ssize_t r;
    while ((r = read(sv[1], big, sizeof big)) > 0) {
        for (ssize_t k = 0; k < r; k++)
            sum = sum * 31 + big[k];
        total += (unsigned long long)r;
    }
    pthread_join(th, NULL);
    printf("thread: %llu bytes, sum %llx\n", total, sum);
    close(sv[1]);

    close(f);
    unlink("sp_file.txt");
    CHECK(open_count() == base);
    printf("done\n");
    return 0;
}
