// 2027-01-01 に足したもの: <threads.h>・quick_exit・C23 の数学関数・pthread_cancel・shutdown で待ちが起きる・
// 組とセッション・__VERSION__ が Linux（glibc 2.41）と同じか。glibc にまだないものは、同じ値になる式で比べる
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fenv.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <threads.h>
#include <time.h>
#include <unistd.h>

static void ms(int n) { thrd_sleep(&(struct timespec){n / 1000, n % 1000 * 1000000L}, NULL); }

// ---- threads.h ----
static mtx_t m;
static cnd_t cv;
static tss_t key;
static once_flag once = ONCE_FLAG_INIT;
static int counter, ready, onces;
static atomic_int dtors;
static thread_local int tl = 5;

static void dtor(void *p) { dtors += *(int *)p; }
static void once_fn(void) { onces++; }

static int work(void *arg)
{
    static int one = 1;
    call_once(&once, once_fn);
    tss_set(key, &one);
    mtx_lock(&m);
    while (!ready)
        cnd_wait(&cv, &m);
    mtx_unlock(&m);
    for (int i = 0; i < 1000; i++) {
        mtx_lock(&m);
        counter++;
        mtx_unlock(&m);
    }
    tl += (int)(long)arg;
    if (arg == (void *)2)
        thrd_exit(-tl);
    return tl;
}

static void test_threads(void)
{
    thrd_t t[6];
    int r, sum = 0;
    printf("init %d %d %d\n", mtx_init(&m, mtx_plain | mtx_timed), cnd_init(&cv), tss_create(&key, dtor));
    for (long i = 0; i < 6; i++)
        if (thrd_create(&t[i], work, (void *)i) != thrd_success)
            puts("create failed");
    mtx_lock(&m);
    ready = 1;
    cnd_broadcast(&cv);
    mtx_unlock(&m);
    for (int i = 0; i < 6; i++) {
        printf("join %d", thrd_join(t[i], &r));
        printf(" %d\n", r);
        sum += r;
    }
    printf("sum %d counter %d once %d dtors %d tl %d\n", sum, counter, onces, (int)dtors, tl);
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    ts.tv_nsec += 20000000;
    if (ts.tv_nsec >= 1000000000) ts.tv_nsec -= 1000000000, ts.tv_sec++;
    mtx_lock(&m);
    printf("timedwait %d trylock busy %d\n", cnd_timedwait(&cv, &m, &ts) == thrd_timedout, mtx_trylock(&m) == thrd_busy);
    printf("timedlock %d\n", mtx_timedlock(&m, &ts) == thrd_timedout);
    mtx_unlock(&m);
    mtx_t rec;
    printf("recursive %d", mtx_init(&rec, mtx_recursive));
    printf(" %d %d", mtx_lock(&rec), mtx_lock(&rec));
    printf(" %d %d\n", mtx_unlock(&rec), mtx_unlock(&rec));
    printf("equal %d sleep %d\n", !!thrd_equal(thrd_current(), thrd_current()), thrd_sleep(&(struct timespec){0, 1000}, NULL));
    mtx_destroy(&rec); mtx_destroy(&m); cnd_destroy(&cv); tss_delete(key);
}

// ---- 取り消し ----
static pthread_mutex_t pm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pc = PTHREAD_COND_INITIALIZER;
static sem_t sem;
static int pfd[2], ufd, lfd, tcpfd[2], epfd;
static atomic_int step, spun;
static pthread_t other;
static void note(void *s) { printf("  cleanup %s\n", (const char *)s); }
static void unlock(void *p) { printf("  cleanup holds mutex: unlock %d\n", pthread_mutex_unlock(p)); }

static void *waiter(void *arg)
{
    char b[8];
    pthread_cleanup_push(note, "1");
    pthread_cleanup_push(note, "2");
    step = 1;
    switch ((int)(long)arg) {
    case 0: sleep(100); break;
    case 1: pthread_mutex_lock(&pm); pthread_cleanup_push(unlock, &pm); pthread_cond_wait(&pc, &pm); pthread_cleanup_pop(1); break;
    case 2: sem_wait(&sem); break;
    case 3: if (read(pfd[0], b, 1)) {} break;
    case 4: recv(ufd, b, 1, 0); break;
    case 5: accept(lfd, NULL, NULL); break;
    case 6: poll(&(struct pollfd){ufd, POLLIN, 0}, 1, -1); break;
    case 7: { struct epoll_event e; epoll_wait(epfd, &e, 1, -1); break; }
    case 8: pthread_join(other, NULL); break;
    case 9: recv(tcpfd[0], b, 1, 0); break;
    case 10: for (;;) pthread_testcancel(); break;
    case 11: pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL); for (;;) spun++; break;
    case 12: pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL); ms(100); puts("  not cancelled while disabled");
             pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL); ms(0); pthread_testcancel(); break;
    }
    puts("  NOT CANCELLED");
    pthread_cleanup_pop(0);
    pthread_cleanup_pop(0);
    return NULL;
}
static void *idle(void *a) { while (!spun) ms(1); return a; }

static void tcp_pair(int s[2])
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t n = sizeof a;
    lfd = socket(AF_INET, SOCK_STREAM, 0);
    bind(lfd, (struct sockaddr *)&a, n); listen(lfd, 4); getsockname(lfd, (struct sockaddr *)&a, &n);
    s[0] = socket(AF_INET, SOCK_STREAM, 0);
    if (connect(s[0], (struct sockaddr *)&a, n) != 0) perror("connect");
    s[1] = accept(lfd, NULL, NULL);
}

static void test_cancel(void)
{
    static const char *name[] = {"sleep", "cond_wait", "sem_wait", "read pipe", "recv udp", "accept", "poll", "epoll_wait", "join",
                                 "recv tcp", "testcancel", "async", "disabled"};
    sem_init(&sem, 0, 0);
    if (pipe(pfd)) {}
    ufd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    bind(ufd, (struct sockaddr *)&a, sizeof a);
    epfd = epoll_create1(0);
    pthread_create(&other, NULL, idle, NULL);
    for (long i = 0; i < 13; i++) {
        pthread_t t;
        void *r = NULL;
        printf("cancel %s\n", name[i]);
        fflush(stdout);
        step = 0;
        pthread_create(&t, NULL, waiter, (void *)i);
        while (!step) ms(1);
        ms(20);
        int c = pthread_cancel(t), j = pthread_join(t, &r);
        printf("  %d %d cancelled %d\n", c, j, r == PTHREAD_CANCELED);
    }
    spun = 1;
    printf("other join %d\n", pthread_join(other, NULL));
    // 7 本を一度に（コアより多い。同じコアで交代する）
    pthread_t t[7];
    int all = 0;
    for (int i = 0; i < 7; i++) pthread_create(&t[i], NULL, i % 2 ? idle : (void *(*)(void *))(void *)waiter, (void *)(i % 2 ? 0L : 10L));
    fflush(stdout);
    for (int i = 0; i < 7; i++) { void *r; if (i % 2 == 0) pthread_cancel(t[i]); pthread_join(t[i], &r); all += r == PTHREAD_CANCELED; }
    printf("many %d\n", all);
}

// ---- shutdown ----
static void *receiver(void *arg)
{
    char b[16] = "";
    int fd = (int)(long)arg;
    step = 1;
    errno = 0;
    ssize_t n = fd == lfd ? accept(fd, NULL, NULL) : recv(fd, b, sizeof b, 0);
    printf("  woke: %zd %d\n", n, n < 0 && errno == EINVAL);
    return NULL;
}
static void wake(const char *what, int fd)
{
    pthread_t t;
    step = 0;
    printf("shutdown %s\n", what);
    pthread_create(&t, NULL, receiver, (void *)(long)fd);
    while (!step) ms(1);
    ms(30);
    int r = shutdown(fd, SHUT_RD);
    pthread_join(t, NULL);
    printf("  shutdown %d\n", r);
}
static void test_shutdown(void)
{
    char b[16] = "";
    wake("tcp", tcpfd[0]);
    if (write(tcpfd[1], "late", 4) != 4) puts("write");
    ms(50);
    ssize_t n = recv(tcpfd[0], b, sizeof b, MSG_DONTWAIT);      // 届いた分は読める
    printf("  after: %zd %s, then %zd\n", n, b, recv(tcpfd[0], b, sizeof b, 0));
    int u = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t l = sizeof a;
    bind(u, (struct sockaddr *)&a, l); getsockname(u, (struct sockaddr *)&a, &l); connect(u, (struct sockaddr *)&a, l);
    wake("udp", u);
    int sp[2];
    socketpair(AF_UNIX, SOCK_STREAM, 0, sp);
    wake("unix", sp[0]);
    wake("listener", lfd);
    errno = 0;
    int r = shutdown(lfd, SHUT_RD);
    printf("again %d %d\n", r, errno == ENOTCONN);
}

// ---- 数学 ----
#ifndef __MONOCS__      // glibc 2.41 にないもの
static double rsqrt(double x) { return 1 / sqrt(x); }
static double pown(double x, long long n) { return pow(x, n); }
static double rootn(double x, long long n) { return x < 0 ? -pow(-x, 1.0 / n) : pow(x, 1.0 / n); }
static double compoundn(double x, long long n) { return exp(n * log1p(x)); }
static double powr(double x, double y) { return pow(x, y); }
#endif
static void test_math(void)
{
    static const double x[] = {-2.5, -1, -0.25, 0, 0.3, 0.5, 1, 1.5, 7};
#define R(fn) printf(#fn); for (size_t i = 0; i < sizeof x / sizeof *x; i++) printf(" %.12g/%.5g/%.25Lg", fabs(fn(x[i])), fabs((double)fn##f((float)x[i])), fabsl(fn##l(x[i]))); puts("")
    R(sinpi); R(cospi); R(tanpi); R(atanpi); R(asinpi); R(acospi); R(exp2m1); R(exp10m1); R(log2p1); R(log10p1); R(logp1);
#undef R
    for (size_t i = 0; i < sizeof x / sizeof *x; i++)
        printf("%g: %g %.17g %.17g %ld %g %g %g %g\n", x[i], roundeven(x[i]), nextup(x[i]), nextdown(x[i]), llogb(x[i]), fmaximum(x[i], 0.4),
               fminimum_mag(x[i], -0.4), fmaximum_num(NAN, x[i]), (double)fromfp(x[i], FP_INT_TONEAREST, 8) + 0.0);
    printf("%.12g %.12g %.12g %.12g %.12g\n", rsqrt(7), pown(-1.1, 7), rootn(-32, 5), compoundn(0.01, 365), powr(2, 0.5));
    double a = -0.0, b = 0.0, p;
    setpayload(&p, 42);
    printf("%d %d %d %g %a %a\n", totalorder(&a, &b), totalorder(&b, &a), totalordermag(&a, &b), getpayload(&p), fadd(1, 0x1p-24 + 0x1p-50), fdiv(1, 3));
    printf("%d %d\n", iszero(0.0), issubnormal(1e-310));
}

static void q1(void) { puts("quick 1"); fflush(stdout); }
static void q2(void) { puts("quick 2"); fflush(stdout); }
static void no(void) { puts("atexit must not run"); fflush(stdout); }

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "quick")) {
        atexit(no); at_quick_exit(q1); at_quick_exit(q2);
        quick_exit(7);
    }
    if (argc > 1) {     // main のスレッドも取り消せる
        pthread_cancel(pthread_self());
        puts("still here"); fflush(stdout);
        sleep(5);
        puts("NOT CANCELLED");
    }
    printf("version %d\n", sizeof __VERSION__ > 4);
    printf("group %d %d %d\n", getpgrp() == getpgid(0), getpgid(getpid()) == getpgid(0), getsid(0) > 0);
    test_threads();
    tcp_pair(tcpfd);
    test_cancel();
    test_shutdown();
    test_math();
    return 0;
}
