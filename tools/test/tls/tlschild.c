// tlstest.c が system() で動かす子のプログラム: 自分の _Thread_local と、スレッドの中のもの
#include <pthread.h>
#include <stdio.h>

_Thread_local int cv = 77;
_Thread_local char cbuf[1000] = "child";

static void *th(void *a)
{
    (void)a;
    cv += 1;
    return (void *)(long)cv;
}

int main(void)
{
    cv += 3;
    pthread_t t;
    void *r;
    pthread_create(&t, nullptr, th, nullptr);
    pthread_join(t, &r);
    printf("child cv %d thread %ld buf %s\n", cv, (long)r, cbuf);
    return 3;
}
