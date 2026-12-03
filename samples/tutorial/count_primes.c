// 7 章: 素数を数える（1 コア、pthread、OpenMP）
//   run count_primes.c               1 コアで
//   run count_primes.c threads       pthread で、使えるコアに分けて
//   run -fopenmp count_primes.c omp  OpenMP で
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define N 3000000              // 2 から N までの素数を数える

static int is_prime(int n)
{
    if (n < 2)
        return 0;
    for (int d = 2; d * d <= n; d++)
        if (n % d == 0)
            return 0;
    return 1;
}

// 1 コア
static long count_simple(void)
{
    long count = 0;
    for (int n = 2; n <= N; n++)
        count += is_prime(n);
    return count;
}

// pthread: スレッドごとに数を飛び飛びに受け持つ（start, start + step, ...）
struct job {
    int start, step;
    long count;
};

static void *worker(void *arg)
{
    struct job *j = arg;
    for (int n = j->start; n <= N; n += j->step)
        j->count += is_prime(n);
    return NULL;
}

static long count_threads(int *used)
{
    int cores = (int)sysconf(_SC_NPROCESSORS_ONLN);   // このプログラムが使えるコアの数
    if (cores > 8)
        cores = 8;
    pthread_t t[8];
    struct job jobs[8];
    int made = 0;
    for (int i = 1; i < cores; i++) {                  // main のほかに cores - 1 本
        jobs[i] = (struct job){2 + i, cores, 0};
        if (pthread_create(&t[i], NULL, worker, &jobs[i]) != 0)
            break;
        made++;
    }
    int step = made + 1;                               // 作れた数で受け持ちを決め直す
    if (step != cores) {
        printf("only %d threads were made\n", made);  // （ふつうは起きない）
        return -1;
    }
    jobs[0] = (struct job){2, step, 0};
    worker(&jobs[0]);                                  // main も働く
    long count = jobs[0].count;
    for (int i = 1; i < step; i++) {
        pthread_join(t[i], NULL);
        count += jobs[i].count;
    }
    *used = step;
    return count;
}

// OpenMP: for に印を付けるだけ。分け方と足し合わせはコンパイラとライブラリがする
static long count_omp(void)
{
    long count = 0;
#pragma omp parallel for reduction(+ : count) schedule(dynamic, 10000)
    for (int n = 2; n <= N; n++)
        count += is_prime(n);
    return count;
}

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "simple";
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    long count;
    int used = 1;
    if (strcmp(mode, "threads") == 0)
        count = count_threads(&used);
    else if (strcmp(mode, "omp") == 0)
        count = count_omp();
    else
        count = count_simple();
    clock_gettime(CLOCK_MONOTONIC, &b);
    long ms = (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
    printf("%s: %ld primes up to %d, %ld ms", mode, count, N, ms);
    if (used > 1)
        printf(" (%d cores)", used);
    printf("\n");
    return 0;
}
