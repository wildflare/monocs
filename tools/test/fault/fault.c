// いろいろな落ち方（tools/test/fault/run.sh）。引数で選ぶ
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <monocs.h>

static const int table[4] = {1, 2, 3, 4};

static void job(void *arg)
{
    *(volatile int *)arg = 1;                       // job
}

static void *thread(void *arg)
{
    *(volatile int *)arg = 1;                       // thread
    return NULL;
}

static int deep(int n)
{
    volatile char big[1000];
    big[n % 1000] = (char)n;
    return deep(n + 1) + big[0];                    // stack
}

int main(int argc, char **argv)
{
    const char *m = argc > 1 ? argv[1] : "null";
    if (!strcmp(m, "null"))
        return *(volatile int *)16;                 // null
    if (!strcmp(m, "ro"))
        *(volatile int *)&table[1] = 5;             // ro
    if (!strcmp(m, "stack"))
        return deep(0);
    if (!strcmp(m, "thread")) {
        pthread_t t;
        pthread_create(&t, NULL, thread, NULL);
        pthread_join(t, NULL);
    }
    if (!strcmp(m, "job") || !strcmp(m, "job-null")) {
        monocs_core_start(1, job, NULL);
        printf("job %d\n", (int)monocs_core_wait(1));
        if (!strcmp(m, "job"))
            return 5;
        return *(volatile int *)16;                 // job-null
    }
    if (!strcmp(m, "svc")) {                        // 動いている間に、サービス（badsvc.c）が落ちる
        struct timespec t = {4, 0};
        nanosleep(&t, NULL);
        return *(volatile int *)16;                 // svc
    }
    return 9;
}
