// epoll・timerfd の試験（2026-12-04）。Linux（gcc）と Monocs で同じ出力になること（tools/test/epoll/run.sh）
//   eptest          pipe・timerfd・epoll の入れ子・EPOLLET・EPOLLONESHOT・誤り・スレッドから
//   eptest net PORT SO_REUSEPORT の待ち受け 2 つ（ネットワークのある実機）
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <netinet/in.h>
#include <time.h>
#include <unistd.h>

// errno の名前（strerror の文は C ライブラリで違う）
static const char *en(int e)
{
    switch (e) {
    case EBADF: return "EBADF";
    case EPERM: return "EPERM";
    case EINVAL: return "EINVAL";
    case EEXIST: return "EEXIST";
    case ENOENT: return "ENOENT";
    case ELOOP: return "ELOOP";
    case EAGAIN: return "EAGAIN";
    case EINTR: return "EINTR";
    case 0: return "0";
    default: return "other";
    }
}

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static const char *ev_str(uint32_t e)
{
    static char b[128];
    b[0] = '\0';
    if (e & EPOLLIN) strcat(b, "IN ");
    if (e & EPOLLOUT) strcat(b, "OUT ");
    if (e & EPOLLERR) strcat(b, "ERR ");
    if (e & EPOLLHUP) strcat(b, "HUP ");
    if (e & EPOLLRDHUP) strcat(b, "RDHUP ");
    if (!b[0]) strcat(b, "- ");
    b[strlen(b) - 1] = '\0';
    return b;
}

// 1 回待って、返ったもの（data.u32 と events）を並べる
static void show(const char *what, int ep, int timeout)
{
    struct epoll_event ev[8];
    int n = epoll_wait(ep, ev, 8, timeout);
    printf("%s: %d", what, n);
    if (n < 0)
        printf(" errno %s", en(errno));
    // 順番は決まっていないので、data で並べる
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (ev[j].data.u32 < ev[i].data.u32) {
                struct epoll_event t = ev[i];
                ev[i] = ev[j];
                ev[j] = t;
            }
    for (int i = 0; i < n; i++)
        printf(" [%u %s]", ev[i].data.u32, ev_str(ev[i].events));
    printf("\n");
}

static void add(int ep, int fd, uint32_t events, uint32_t tag)
{
    struct epoll_event e = {.events = events, .data.u32 = tag};
    if (epoll_ctl(ep, EPOLL_CTL_ADD, fd, &e) != 0)
        printf("add %u: %s\n", tag, en(errno));
}

static int wfd;
static void *writer(void *a)
{
    (void)a;
    usleep(50000);
    write(wfd, "t", 1);
    return NULL;
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "net")) {
        int port = atoi(argv[2]), l[2];
        for (int i = 0; i < 2; i++) {
            l[i] = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
            int on = 1;
            setsockopt(l[i], SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
            printf("reuseport %d ", setsockopt(l[i], SOL_SOCKET, SO_REUSEPORT, &on, sizeof on));
            struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons(port)};
            printf("bind %d listen %d\n", bind(l[i], (struct sockaddr *)&sa, sizeof sa), listen(l[i], 16));
        }
        int s3 = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons(port)};
        int b3 = bind(s3, (struct sockaddr *)&sa, sizeof sa);
        int l3 = b3 == 0 ? listen(s3, 4) : -1;
        printf("without reuseport: %s\n", b3 && l3 ? "refused" : b3 ? "refused" : l3 ? "refused" : "accepted");
        int ep = epoll_create1(0);
        add(ep, l[0], EPOLLIN, 0);
        add(ep, l[1], EPOLLIN, 1);
        printf("ready\n");
        fflush(stdout);
        // 3 つの接続を受け、それぞれに 1 行返して閉じる
        int done = 0;
        while (done < 3) {
            struct epoll_event e[4];
            int n = epoll_wait(ep, e, 4, 20000);
            if (n <= 0)
                break;
            for (int i = 0; i < n; i++) {
                int c = accept4(l[e[i].data.u32], NULL, NULL, SOCK_NONBLOCK);
                if (c < 0)
                    continue;
                int ce = epoll_create1(0);
                add(ce, c, EPOLLIN | EPOLLRDHUP | EPOLLET, 9);
                struct epoll_event x;
                char buf[256];
                int got = 0;
                while (epoll_wait(ce, &x, 1, 5000) == 1) {
                    ssize_t r;
                    while ((r = read(c, buf + got, sizeof buf - 1 - got)) > 0)
                        got += r;
                    if (got && memchr(buf, '\n', got))
                        break;
                    if (r == 0)
                        break;
                }
                buf[got] = '\0';
                char out[300];
                snprintf(out, sizeof out, "got %s", buf);
                write(c, out, strlen(out));
                close(c);
                close(ce);
                done++;
            }
        }
        printf("served %d\n", done);
        return 0;
    }

    // ---- pipe と epoll ----
    int p[2], q[2];
    pipe(p);
    pipe(q);
    int ep = epoll_create1(EPOLL_CLOEXEC);
    struct stat st;
    fstat(ep, &st);
    printf("epoll fd ok %d, fstat type bits %o\n", ep >= 3, st.st_mode & S_IFMT);
    add(ep, p[0], EPOLLIN, 1);
    add(ep, q[1], EPOLLOUT, 2);
    show("pipe empty, q writable", ep, 0);
    write(p[1], "abc", 3);
    show("after write", ep, 0);
    show("level again", ep, 0);
    char b[8];
    read(p[0], b, sizeof b);
    show("after read", ep, 0);
    struct epoll_event e = {.events = EPOLLIN, .data.u32 = 1};
    printf("add again: %d %s\n", epoll_ctl(ep, EPOLL_CTL_ADD, p[0], &e), en(errno));
    printf("mod missing: %d %s\n", epoll_ctl(ep, EPOLL_CTL_MOD, q[0], &e), en(errno));
    printf("del missing: %d %s\n", epoll_ctl(ep, EPOLL_CTL_DEL, q[0], NULL), en(errno));
    printf("add self: %d %s\n", epoll_ctl(ep, EPOLL_CTL_ADD, ep, &e), en(errno));
    printf("bad epfd: %d %s\n", epoll_ctl(p[0], EPOLL_CTL_ADD, q[0], &e), en(errno));
    printf("closed fd: %d %s\n", epoll_ctl(ep, EPOLL_CTL_ADD, 200, &e), en(errno));
    int f = open("/tmp/eptest.txt", O_CREAT | O_RDWR | O_TRUNC, 0644);
    printf("regular file: %d %s\n", epoll_ctl(ep, EPOLL_CTL_ADD, f, &e), en(errno));
    close(f);
    unlink("/tmp/eptest.txt");
    printf("maxevents 0: %d %s\n", epoll_wait(ep, &e, 0, 0), en(errno));
    printf("create 0: %d %s\n", epoll_create(0), en(errno));
    printf("read epoll: %zd %s\n", read(ep, b, 8), en(errno));

    // 書く口を閉じると HUP（中身があれば IN も）
    write(p[1], "x", 1);
    close(p[1]);
    show("writer closed with data", ep, 0);
    read(p[0], b, 8);
    show("writer closed, empty", ep, 0);
    // 閉じた fd は外れる
    close(p[0]);
    show("reader closed (removed)", ep, 0);

    // ---- EPOLLET ----
    int r[2];
    pipe2(r, O_NONBLOCK);
    int et = epoll_create1(0);
    add(et, r[0], EPOLLIN | EPOLLET, 5);
    show("et empty", et, 0);
    write(r[1], "1", 1);
    show("et first", et, 0);
    show("et no new", et, 0);
    write(r[1], "2", 1);
    show("et more data (Linux reports)", et, 0);
    while (read(r[0], b, 8) > 0)
        ;
    show("et drained", et, 0);
    write(r[1], "3", 1);
    show("et after drain", et, 0);
    // ONESHOT
    struct epoll_event o = {.events = EPOLLIN | EPOLLONESHOT, .data.u32 = 6};
    epoll_ctl(et, EPOLL_CTL_MOD, r[0], &o);
    show("oneshot 1", et, 0);
    show("oneshot 2 (off)", et, 0);
    epoll_ctl(et, EPOLL_CTL_MOD, r[0], &o);
    show("oneshot rearmed", et, 0);
    epoll_ctl(et, EPOLL_CTL_DEL, r[0], NULL);
    show("deleted", et, 0);

    // ---- 入れ子 ----
    int outer = epoll_create1(0);
    add(outer, et, EPOLLIN, 7);
    add(et, r[0], EPOLLIN, 5);
    show("nested", outer, 0);
    printf("loop: %d %s\n", epoll_ctl(et, EPOLL_CTL_ADD, outer, &(struct epoll_event){.events = EPOLLIN}),
           en(errno));

    // ---- 待つ: 時間切れ・ほかのスレッドが書く ----
    int s[2];
    pipe(s);
    int w = epoll_create1(0);
    add(w, s[0], EPOLLIN, 8);
    long long t0 = now_ms();
    show("timeout 120ms", w, 120);
    long long el = now_ms() - t0;
    printf("waited 100-300 ms: %d\n", el >= 115 && el < 300);
    wfd = s[1];
    pthread_t th;
    pthread_create(&th, NULL, writer, NULL);
    t0 = now_ms();
    show("thread wrote", w, 5000);
    el = now_ms() - t0;
    printf("woke in 40-300 ms: %d\n", el >= 40 && el < 300);
    pthread_join(th, NULL);

    // ---- timerfd ----
    int tf = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK);
    uint64_t exp = 0;
    printf("timer read idle: %zd %s\n", read(tf, &exp, 8), en(errno));
    struct itimerspec its = {.it_value = {0, 30000000}, .it_interval = {0, 20000000}};
    printf("settime %d\n", timerfd_settime(tf, 0, &its, NULL));
    struct itimerspec cur;
    timerfd_gettime(tf, &cur);
    printf("gettime interval %ld ms, value 0-30 ms %d\n", cur.it_interval.tv_nsec / 1000000,
           cur.it_value.tv_sec == 0 && cur.it_value.tv_nsec > 0 && cur.it_value.tv_nsec <= 30000000);
    int te = epoll_create1(0);
    add(te, tf, EPOLLIN, 10);
    t0 = now_ms();
    show("timer fired", te, 1000);
    el = now_ms() - t0;
    printf("first in 25-150 ms: %d\n", el >= 25 && el < 150);
    usleep(70000);
    read(tf, &exp, 8);
    printf("expirations after 70 ms: 3-5 %d\n", exp >= 3 && exp <= 5);
    printf("short read: %zd %s\n", read(tf, b, 4), en(errno));
    struct itimerspec off = {0};
    timerfd_settime(tf, 0, &off, &cur);
    printf("disarmed, old interval %ld ms\n", cur.it_interval.tv_nsec / 1000000);
    show("disarmed", te, 50);
    // 絶対時刻
    int ta = timerfd_create(CLOCK_REALTIME, 0);
    struct timespec rt;
    clock_gettime(CLOCK_REALTIME, &rt);
    rt.tv_nsec += 40000000;
    if (rt.tv_nsec >= 1000000000) { rt.tv_sec++; rt.tv_nsec -= 1000000000; }
    struct itimerspec ab = {.it_value = rt};
    timerfd_settime(ta, TFD_TIMER_ABSTIME, &ab, NULL);
    t0 = now_ms();
    read(ta, &exp, 8);      // 待つ
    el = now_ms() - t0;
    printf("abs realtime: %llu in 30-150 ms %d\n", (unsigned long long)exp, el >= 30 && el < 150);
    printf("bad clock: %d %s\n", timerfd_create(12345, 0), en(errno));
    printf("bad value: %d %s\n", timerfd_settime(tf, 0, &(struct itimerspec){.it_value = {0, 1000000000}}, NULL),
           en(errno));
    printf("flags %d\n", (fcntl(tf, F_GETFL) & O_NONBLOCK) != 0);
    return 0;
}
