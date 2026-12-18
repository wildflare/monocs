// Chapter 7: counting primes (1 core, pthreads, OpenMP)
//   run count_primes.c               on 1 core
//   run count_primes.c threads       with pthreads, split across the available cores
//   run -fopenmp count_primes.c omp  with OpenMP
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define N 3000000              // count the primes from 2 to N

static int is_prime(int n)
{
    if (n < 2)
        return 0;
    for (int d = 2; d * d <= n; d++)
        if (n % d == 0)
            return 0;
    return 1;
}

// 1 core
static long count_simple(void)
{
    long count = 0;
    for (int n = 2; n <= N; n++)
        count += is_prime(n);
    return count;
}

// pthreads: each thread takes every step-th number (start, start + step, ...)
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
    int cores = (int)sysconf(_SC_NPROCESSORS_ONLN);   // the number of cores this program can use
    if (cores > 8)
        cores = 8;
    pthread_t t[8];
    struct job jobs[8];
    int made = 0;
    for (int i = 1; i < cores; i++) {                  // cores - 1 threads besides main
        jobs[i] = (struct job){2 + i, cores, 0};
        if (pthread_create(&t[i], NULL, worker, &jobs[i]) != 0)
            break;
        made++;
    }
    int step = made + 1;                               // redo the shares by the number actually created
    if (step != cores) {
        printf("only %d threads were made\n", made);  // (does not normally happen)
        return -1;
    }
    jobs[0] = (struct job){2, step, 0};
    worker(&jobs[0]);                                  // main works too
    long count = jobs[0].count;
    for (int i = 1; i < step; i++) {
        pthread_join(t[i], NULL);
        count += jobs[i].count;
    }
    *used = step;
    return count;
}

// OpenMP: just mark the for; the compiler and library do the splitting and the summing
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
