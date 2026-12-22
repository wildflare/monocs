// 3 コアで、FILE の読み書き（FILE の鍵 → VFS の鍵）と、open・unlink（VFS の鍵 → malloc の鍵）を同時に続ける。
// FILE の鍵が malloc の鍵と共用になっていると、コアどうしが待ち合って止まる
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static void *work(void *arg)
{
    int id = (int)(long)arg;
    char p[40], buf[600];
    long bad = 0;
    for (int i = 0; i < 1500; i++) {
        snprintf(p, sizeof p, "/tmp/mix%d_%d", id, i % 5);
        FILE *f = fopen(p, "w");
        if (!f) { bad++; continue; }
        for (int k = 0; k < 30; k++)
            fprintf(f, "%d %d %d\n", id, i, k);
        fclose(f);
        f = fopen(p, "r");
        void *m = malloc(100 + i % 3000);
        if (!f || fread(buf, 1, sizeof buf, f) < 100 || atoi(buf) != id)
            bad++;
        if (f)
            fclose(f);
        free(m);
        unlink(p);
    }
    return (void *)bad;
}
int main(void)
{
    pthread_t t[2];
    for (long i = 0; i < 2; i++)
        if (pthread_create(&t[i], NULL, work, (void *)(i + 1)))
            return 1;
    long bad = (long)work((void *)0);
    for (int i = 0; i < 2; i++) {
        void *r;
        pthread_join(t[i], &r);
        bad += (long)r;
    }
    printf("mix bad %ld\n", bad);
    return 0;
}
