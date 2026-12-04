// コアより多いスレッド（2026-12-04。os/kernel/sched.c）。Linux（gcc -pthread）と Monocs で同じ出力になること
// （tools/test/pthread.sh）。Monocs では 2 本を超えた分が、コア 1・2 の上で交代で動く
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define N 12

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

// 1. 計算し続けるスレッド（時間で交代しないと終わらないものもある）
static void *compute(void *arg)
{
    long k = (long)arg;
    unsigned long h = (unsigned long)k;
    for (long i = 0; i < 3000000; i++)
        h = h * 6364136223846793005UL + 1442695040888963407UL;
    return (void *)(h >> 40);
}

// 2. 回って待つ（アトミックな変数。待つ相手が同じコアにいても固まらない）
static atomic_int turn;
static void *spinner(void *arg)
{
    int me = (int)(long)arg;
    for (int round = 0; round < 5; round++) {     // 回って待つ相手は、時間で交代するまで来ない（10ms ずつ）
        while (atomic_load(&turn) % N != me)
            ;
        atomic_fetch_add(&turn, 1);
    }
    return nullptr;
}

// 3. mutex
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static long counter;
static void *adder(void *arg)
{
    for (long i = 0; i < (long)arg; i++) {
        pthread_mutex_lock(&mu);
        counter++;
        pthread_mutex_unlock(&mu);
    }
    return nullptr;
}

// 4. 眠る（同時に眠るので、全体は 1 本分の時間）
static void *sleeper(void *arg)
{
    usleep((useconds_t)(long)arg);
    return nullptr;
}

// 5. errno はスレッドごと（交代しても混ざらない）
static void *errno_keeper(void *arg)
{
    int mine = (int)(long)arg + 100;
    int bad = 0;
    for (int i = 0; i < 2000; i++) {
        errno = mine;
        sched_yield();
        if (i % 100 == 0)
            usleep(100);
        if (errno != mine)
            bad++;
    }
    return (void *)(long)bad;
}

// 6. 深い再帰（足したスレッドのスタック）
static long deep(int n, volatile char *p)
{
    volatile char buf[512];
    buf[0] = (char)n;
    if (!n)
        return p[0];
    return deep(n - 1, buf) + 1;
}
static void *recurse(void *arg)
{
    (void)arg;
    char c = 0;
    return (void *)deep(4000, &c);      // 約 2MB
}

// 7. 生産者と消費者
#define QN 4
static int q[QN], qh, qt, qc;
static pthread_mutex_t qm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t qne = PTHREAD_COND_INITIALIZER, qnf = PTHREAD_COND_INITIALIZER;
static void *producer(void *arg)
{
    for (int i = 1; i <= 500; i++) {
        pthread_mutex_lock(&qm);
        while (qc == QN)
            pthread_cond_wait(&qnf, &qm);
        q[qt] = i + (int)(long)arg * 1000;
        qt = (qt + 1) % QN;
        qc++;
        pthread_cond_signal(&qne);
        pthread_mutex_unlock(&qm);
    }
    return nullptr;
}
static void *consumer(void *arg)
{
    (void)arg;
    long sum = 0;
    for (int i = 0; i < 500; i++) {
        pthread_mutex_lock(&qm);
        while (qc == 0)
            pthread_cond_wait(&qne, &qm);
        sum += q[qh];
        qh = (qh + 1) % QN;
        qc--;
        pthread_cond_signal(&qnf);
        pthread_mutex_unlock(&qm);
    }
    return (void *)sum;
}

static pthread_barrier_t bar;
static atomic_int before, after_bad;
static void *barrier_user(void *arg)
{
    (void)arg;
    for (int r = 0; r < 20; r++) {
        atomic_fetch_add(&before, 1);
        pthread_barrier_wait(&bar);
        if (atomic_load(&before) < (r + 1) * N)
            atomic_fetch_add(&after_bad, 1);
        pthread_barrier_wait(&bar);
    }
    return nullptr;
}

static void *spin_forever(void *arg)
{
    (void)arg;
    for (;;)
        __asm__ volatile("" ::: "memory");
    return nullptr;
}

static void *exit_later(void *arg)
{
    usleep(50000);
    if ((long)arg == 1)
        exit(7);
    *(volatile int *)nullptr = 1;   // 例外
    return nullptr;
}

int main(int argc, char **argv)
{
    pthread_t t[N];
    void *r;
    // oversub exit|crash|leave: 交代で動いているスレッドの exit・例外、回り続けるスレッドを残して main が終わる
    if (argc > 1) {
        for (int i = 0; i < 6; i++)
            pthread_create(&t[i], nullptr, spin_forever, nullptr);
        if (!strcmp(argv[1], "leave"))
            return 3;
        pthread_create(&t[6], nullptr, exit_later, (void *)(long)(strcmp(argv[1], "exit") ? 2 : 1));
        pthread_join(t[6], nullptr);
        return 0;
    }

    for (long i = 0; i < N; i++)
        if (pthread_create(&t[i], nullptr, compute, (void *)i))
            printf("create failed\n");
    unsigned long x = 0;
    for (int i = 0; i < N; i++) {
        pthread_join(t[i], &r);
        x = x * 31 + (unsigned long)r;
    }
    printf("compute %d threads: %lx\n", N, x);

    for (long i = 0; i < N; i++)
        pthread_create(&t[i], nullptr, spinner, (void *)i);
    for (int i = 0; i < N; i++)
        pthread_join(t[i], nullptr);
    printf("spin turns %d\n", atomic_load(&turn));

    for (int i = 0; i < N; i++)
        pthread_create(&t[i], nullptr, adder, (void *)20000L);
    for (int i = 0; i < N; i++)
        pthread_join(t[i], nullptr);
    printf("mutex counter %ld\n", counter);

    long long t0 = now_ms();
    for (int i = 0; i < N; i++)
        pthread_create(&t[i], nullptr, sleeper, (void *)200000L);
    for (int i = 0; i < N; i++)
        pthread_join(t[i], nullptr);
    long long el = now_ms() - t0;
    printf("%d sleepers of 200 ms together in 190-600 ms: %d\n", N, el >= 190 && el < 600);

    for (long i = 0; i < N; i++)
        pthread_create(&t[i], nullptr, errno_keeper, (void *)i);
    long bad = 0;
    for (int i = 0; i < N; i++) {
        pthread_join(t[i], &r);
        bad += (long)r;
    }
    printf("errno mixed %ld\n", bad);

    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 4u << 20);
    for (int i = 0; i < 4; i++)
        pthread_create(&t[i], &a, recurse, nullptr);
    long dsum = 0;
    for (int i = 0; i < 4; i++) {
        pthread_join(t[i], &r);
        dsum += (long)r;
    }
    printf("deep recursion %ld\n", dsum);

    pthread_t p[3], c[3];
    for (long i = 0; i < 3; i++) {
        pthread_create(&p[i], nullptr, producer, (void *)i);
        pthread_create(&c[i], nullptr, consumer, nullptr);
    }
    long total = 0;
    for (int i = 0; i < 3; i++) {
        pthread_join(p[i], nullptr);
        pthread_join(c[i], &r);
        total += (long)r;
    }
    printf("producer-consumer total %ld\n", total);

    pthread_barrier_init(&bar, nullptr, N);
    for (int i = 0; i < N; i++)
        pthread_create(&t[i], nullptr, barrier_user, nullptr);
    for (int i = 0; i < N; i++)
        pthread_join(t[i], nullptr);
    printf("barrier rounds bad %d\n", atomic_load(&after_bad));

    // 50 本を作っては終わらせる（スタックが返ること）を 4 回
    for (int round = 0; round < 4; round++) {
        pthread_t m[50];
        int made = 0;
        for (int i = 0; i < 50; i++)
            if (pthread_create(&m[i], nullptr, sleeper, (void *)1000L) == 0)
                made++;
        for (int i = 0; i < made; i++)
            pthread_join(m[i], nullptr);
        printf("round %d made %d\n", round, made);
    }
    return 0;
}
