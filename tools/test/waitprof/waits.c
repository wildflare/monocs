// perf wait の試験（run.sh）: どこで何秒待つかがわかっているプログラム
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define FN __attribute__((noinline))

static void ms(int n) { nanosleep(&(struct timespec){n / 1000, n % 1000 * 1000000L}, NULL); }

FN static void long_naps(void)          // 60ms × 5 = 300ms
{
    for (int i = 0; i < 5; i++) {
        ms(60);
        write(2, "", 0);
    }
}

FN static void short_naps(void)         // 2ms × 100 = 200ms
{
    for (int i = 0; i < 100; i++) {
        usleep(2000);
        for (volatile int k = 0; k < 20000; k++)
            ;
    }
}

static int fds[2];
static void *writer(void *arg)
{
    (void)arg;
    for (int i = 0; i < 20; i++) {
        ms(13);
        write(fds[1], "x", 1);
    }
    return NULL;
}

FN static void wait_pipe(void)          // 別のスレッドが 13ms ごとに書く × 20 = 260ms
{
    char c;
    for (int i = 0; i < 20; i++)
        read(fds[0], &c, 1);
}

static void *sleeper(void *arg) { ms(150); return arg; }
FN static void wait_join(void)          // 150ms
{
    pthread_t t;
    pthread_create(&t, NULL, sleeper, NULL);
    pthread_join(t, NULL);
}

static void *churn(void *arg)
{
    for (int i = 0; i < 40000; i++)
        free(malloc(100 + i % 50));
    return arg;
}

FN static void fight_for_malloc(void)
{
    pthread_t t[2];
    for (int i = 0; i < 2; i++)
        pthread_create(&t[i], NULL, churn, NULL);
    churn(NULL);
    for (int i = 0; i < 2; i++)
        pthread_join(t[i], NULL);
}

FN static void write_file(void)
{
    static char buf[1 << 20];
    int fd = open("/tmp/waits.dat", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    for (int i = 0; i < 4; i++)
        write(fd, buf, sizeof buf);
    fsync(fd);
    close(fd);
    unlink("/tmp/waits.dat");
}

int main(void)
{
    long_naps();
    short_naps();
    pipe(fds);
    pthread_t t;
    pthread_create(&t, NULL, writer, NULL);
    wait_pipe();
    pthread_join(t, NULL);
    wait_join();
    fight_for_malloc();
    write_file();
    puts("waits: done");
    return 0;
}
