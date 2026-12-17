// ループバック（127.0.0.1）の試験（2026-12-11）。Linux（gcc・glibc）と Monocs で同じ出力になること
// （tools/test/loopback/run.sh）。同じプログラムの中のスレッド（pthread）どうしで TCP・UDP をやりとりする
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define PORT 47123
#define BIG (1024 * 1024)

static unsigned char *bigbuf;

static const char *ename(int e)
{
    return e == ECONNREFUSED ? "ECONNREFUSED" : e == EAGAIN ? "EAGAIN" : e == EINPROGRESS ? "EINPROGRESS" : "other";
}

static struct sockaddr_in addr_of(const char *ip, int port)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((unsigned short)port)};
    inet_pton(AF_INET, ip, &a.sin_addr);
    return a;
}

static void show_name(const char *what, int fd, bool peer)
{
    struct sockaddr_in a;
    socklen_t l = sizeof a;
    (peer ? getpeername : getsockname)(fd, (struct sockaddr *)&a, &l);
    char ip[16];
    inet_ntop(AF_INET, &a.sin_addr, ip, sizeof ip);
    printf("%s %s%s\n", what, ip, ntohs(a.sin_port) == PORT ? ":PORT" : "");
}

static uint32_t sum(const unsigned char *p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}

static int listener(const char *ip)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    int on = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in a = addr_of(ip, PORT);
    if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 4)) {
        printf("listen failed %s\n", strerror(errno));
        exit(1);
    }
    return s;
}

// クライアント: 1MB を送り、送り返されたものを受け取る
static void *client(void *arg)
{
    (void)arg;
    int c = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = addr_of("127.0.0.1", PORT);
    if (connect(c, (struct sockaddr *)&a, sizeof a)) {
        printf("connect failed %s\n", strerror(errno));
        return nullptr;
    }
    size_t off = 0;
    while (off < BIG) {
        ssize_t n = send(c, bigbuf + off, BIG - off > 7000 ? 7000 : BIG - off, 0);
        if (n <= 0)
            break;
        off += (size_t)n;
    }
    shutdown(c, SHUT_WR);
    unsigned char *back = malloc(BIG);
    size_t got = 0;
    ssize_t n;
    while ((n = recv(c, back + got, BIG - got, 0)) > 0)
        got += (size_t)n;
    printf("client echoed %zu same %d\n", got, got == BIG && sum(back, got) == sum(bigbuf, BIG));
    free(back);
    close(c);
    return nullptr;
}

int main(void)
{
    bigbuf = malloc(BIG);
    for (int i = 0; i < BIG; i++)
        bigbuf[i] = (unsigned char)(i * 7 + (i >> 9));

    // 1. TCP: 127.0.0.1 で待ち受け、スレッドのクライアントの 1MB を送り返す
    int ls = listener("127.0.0.1");
    show_name("listen on", ls, false);
    pthread_t th;
    pthread_create(&th, nullptr, client, nullptr);
    int s = accept(ls, nullptr, nullptr);
    show_name("accepted local", s, false);
    struct sockaddr_in pa;
    socklen_t pl = sizeof pa;
    getpeername(s, (struct sockaddr *)&pa, &pl);
    printf("peer is 127.0.0.1 %d\n", pa.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
    // 全部受け取ってから送り返す（クライアントは送り終わってから読むので、受け取りながら送り返すと、
    // ソケットのバッファの大きさ（Linux の折り返しは数 MB、Monocs は 128KB）によっては両側が詰まる）
    unsigned char *in = malloc(BIG);
    ssize_t n;
    size_t total = 0;
    while (total < BIG && (n = recv(s, in + total, BIG - total, 0)) > 0)
        total += (size_t)n;
    for (size_t k = 0; k < total;) {
        ssize_t w = send(s, in + k, total - k, 0);
        if (w <= 0)
            break;
        k += (size_t)w;
    }
    free(in);
    printf("server got %zu\n", total);
    close(s);
    pthread_join(th, nullptr);
    close(ls);

    // 2. 待ち受けていないポート: ECONNREFUSED
    int c = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = addr_of("127.0.0.1", PORT + 1);
    int r = connect(c, (struct sockaddr *)&a, sizeof a);
    printf("refused %d %s\n", r, ename(errno));
    close(c);

    // 3. INADDR_ANY で待ち受け、待たない connect と poll、localhost の名前で
    ls = listener("0.0.0.0");
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *ai;
    int g = getaddrinfo("localhost", "47123", &hints, &ai);
    printf("getaddrinfo localhost %d\n", g);
    c = socket(AF_INET, SOCK_STREAM, 0);
    fcntl(c, F_SETFL, O_NONBLOCK);
    r = connect(c, ai->ai_addr, ai->ai_addrlen);
    printf("nonblock connect %d %s\n", r, r < 0 ? ename(errno) : "");
    freeaddrinfo(ai);
    struct pollfd p = {.fd = c, .events = POLLOUT};
    printf("poll %d out %d\n", poll(&p, 1, 2000), (p.revents & POLLOUT) != 0);
    int err = -1;
    socklen_t el = sizeof err;
    getsockopt(c, SOL_SOCKET, SO_ERROR, &err, &el);
    printf("so_error %d\n", err);
    s = accept(ls, nullptr, nullptr);
    send(c, "ping", 4, 0);
    char msg[16] = {0};
    struct pollfd q = {.fd = s, .events = POLLIN};
    poll(&q, 1, 2000);
    n = recv(s, msg, sizeof msg - 1, 0);
    printf("recv %zd %s\n", n, msg);
    n = recv(s, msg, sizeof msg - 1, MSG_DONTWAIT);
    printf("recv empty %zd %s\n", n, ename(errno));
    close(c);
    poll(&q, 1, 2000);
    printf("peer closed %zd\n", recv(s, msg, sizeof msg, 0));
    close(s);
    close(ls);

    // 4. UDP: 自分に送って受け取る
    int u = socket(AF_INET, SOCK_DGRAM, 0);
    a = addr_of("127.0.0.1", PORT);
    bind(u, (struct sockaddr *)&a, sizeof a);
    int u2 = socket(AF_INET, SOCK_DGRAM, 0);
    sendto(u2, "hello udp", 9, 0, (struct sockaddr *)&a, sizeof a);
    struct sockaddr_in from;
    socklen_t fl = sizeof from;
    q = (struct pollfd){.fd = u, .events = POLLIN};
    poll(&q, 1, 2000);
    n = recvfrom(u, msg, sizeof msg - 1, 0, (struct sockaddr *)&from, &fl);
    msg[n > 0 ? n : 0] = '\0';
    printf("udp %zd [%s] from 127.0.0.1 %d\n", n, msg, from.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
    sendto(u, "reply", 5, 0, (struct sockaddr *)&from, fl);
    q.fd = u2;
    poll(&q, 1, 2000);
    n = recv(u2, msg, sizeof msg - 1, 0);
    msg[n > 0 ? n : 0] = '\0';
    printf("udp reply %zd [%s]\n", n, msg);
    close(u);
    close(u2);

    // 5. dup したソケット
    ls = listener("127.0.0.1");
    c = socket(AF_INET, SOCK_STREAM, 0);
    a = addr_of("127.0.0.1", PORT);
    connect(c, (struct sockaddr *)&a, sizeof a);
    s = accept(ls, nullptr, nullptr);
    int d = dup(c);
    close(c);
    send(d, "via dup", 7, 0);
    memset(msg, 0, sizeof msg);
    n = recv(s, msg, sizeof msg - 1, 0);
    printf("dup socket %zd %s\n", n, msg);
    close(d);
    printf("closed after dup %zd\n", recv(s, msg, sizeof msg, 0));
    close(s);
    close(ls);
    // 127.0.0.1 以外の 127.0.0.0/8（2026-12-18。Linux と同じく、どのアドレスあても lo が受け取る）
    {
        int ls = listener("127.0.0.2");     // 127.0.0.2 に bind
        int c = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in a = addr_of("127.0.0.2", PORT);
        int r = connect(c, (struct sockaddr *)&a, sizeof a);
        int s2 = accept(ls, NULL, NULL);
        printf("127.0.0.2 connect %d accept %s\n", r, s2 >= 0 ? "ok" : "failed");
        show_name("127.0.0.2 server local", s2, false);
        show_name("127.0.0.2 client peer", c, true);
        write(c, "hi2", 3);
        char b[8] = {0};
        read(s2, b, sizeof b - 1);
        printf("127.0.0.2 got %s\n", b);
        close(c);
        close(s2);
        close(ls);
        // INADDR_ANY で待ち、127.1.2.3 につなぐ
        ls = listener("0.0.0.0");
        c = socket(AF_INET, SOCK_STREAM, 0);
        a = addr_of("127.1.2.3", PORT);
        r = connect(c, (struct sockaddr *)&a, sizeof a);
        s2 = accept(ls, NULL, NULL);
        printf("127.1.2.3 connect %d accept %s\n", r, s2 >= 0 ? "ok" : "failed");
        show_name("127.1.2.3 server local", s2, false);
        close(c);
        close(s2);
        close(ls);
        // 127.0.0.2 で待つものに 127.0.0.1 からはつながらない
        ls = listener("127.0.0.2");
        c = socket(AF_INET, SOCK_STREAM, 0);
        a = addr_of("127.0.0.1", PORT);
        r = connect(c, (struct sockaddr *)&a, sizeof a);
        printf("127.0.0.1 to a 127.0.0.2 listener: %d %s\n", r, r ? ename(errno) : "");
        close(c);
        close(ls);
        // UDP
        int u1 = socket(AF_INET, SOCK_DGRAM, 0), u2 = socket(AF_INET, SOCK_DGRAM, 0);
        a = addr_of("127.0.0.9", PORT);
        bind(u1, (struct sockaddr *)&a, sizeof a);
        sendto(u2, "udp9", 4, 0, (struct sockaddr *)&a, sizeof a);
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        memset(b, 0, sizeof b);
        ssize_t n = recvfrom(u1, b, sizeof b - 1, 0, (struct sockaddr *)&from, &fl);
        char ip[16];
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        printf("127.0.0.9 udp %zd %s from %s\n", n, b, ip);
        close(u1);
        close(u2);
    }
    printf("done\n");
    return 0;
}
