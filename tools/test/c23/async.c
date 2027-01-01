// PTHREAD_CANCEL_ASYNCHRONOUS のスレッドが malloc・printf の途中で取り消されても、ロックが残らないか（Monocs だけの約束。
// Linux では malloc の途中の取り消しは未定義なので、比べない）
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static void *busy(void *a)
{
    pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, NULL);
    FILE *f = fopen("/dev/null", "w");
    for (;;) {
        free(malloc(100));
        fprintf(f, "%d\n", 1);
    }
    return a;
}

int main(void)
{
    int n = 0;
    for (int i = 0; i < 60; i++) {
        pthread_t t[4];
        int k = 1 + i % 4;      // 4 本では、コアを分け合う
        for (int j = 0; j < k; j++)
            pthread_create(&t[j], NULL, busy, NULL);
        nanosleep(&(struct timespec){0, 1000000 + i * 37000}, NULL);
        for (int j = 0; j < k; j++) {
            void *r;
            pthread_cancel(t[j]);
            pthread_join(t[j], &r);
            n += r == PTHREAD_CANCELED;
        }
    }
    void *p = malloc(1000);
    printf("async %d %d\n", n, p != NULL);
}
