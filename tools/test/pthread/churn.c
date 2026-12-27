// コアより多いスレッドを、作っては終わらせることを繰り返す（os/kernel/sched.c）。前の組の最後のスレッドが終わりかけて
// いる間に、次の組がそのスタックを使い回すと、戻り先が壊れて 0 番地などへ飛ぶ（2026-12-27 に直した）。次の組は、壊れた
// スタックに戻るまで長くいるように眠る。混んでいる QEMU では、直す前は 40 周を 7 回流して 2 回落ちた
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define N 12

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static long counter;

static void *adder(void *arg)
{
    for (long i = 0; i < (long)arg; i++) {
        pthread_mutex_lock(&mu);
        counter++;
        pthread_mutex_unlock(&mu);
    }
    return NULL;
}

static void *sleeper(void *arg)
{
    usleep((useconds_t)(long)arg);
    return NULL;
}

static void run(void *(*fn)(void *), long arg)
{
    pthread_t t[N];
    for (int i = 0; i < N; i++)
        if (pthread_create(&t[i], NULL, fn, (void *)arg)) {
            printf("cannot create\n");
            exit(1);
        }
    for (int i = 0; i < N; i++)
        pthread_join(t[i], NULL);
}

int main(int argc, char **argv)
{
    int rounds = argc > 1 ? atoi(argv[1]) : 20;
    for (int r = 0; r < rounds; r++) {
        run(adder, 20000);
        run(sleeper, r % 2 ? 100000 : 20000);
    }
    printf("churn %d rounds, %ld\n", rounds, counter);
    return 0;
}
