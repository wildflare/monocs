// 空いているコアをなくして（スレッドが回り続ける）、コマンドを動かす
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

static atomic_bool stop;
static void *spin(void *a) { while (!stop) ; return a; }

int main(int argc, char **argv)
{
    pthread_t t[2];
    for (int i = 0; i < 2; i++)
        if (pthread_create(&t[i], 0, spin, 0))
            return 9;
    int r = system(argc > 1 ? argv[1] : "true");
    stop = 1;
    for (int i = 0; i < 2; i++)
        pthread_join(t[i], 0);
    return r >> 8;
}
