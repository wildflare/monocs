#include <pthread.h>
#include <stdio.h>
long total[2];
void *work(void *arg) {
    long id = (long)arg, s = 0;
    for (long i = 0; i < 100000; i++)
        s += i % 7;
    total[id] = s;
    return 0;
}
int main(void) {
    pthread_t t;
    pthread_create(&t, 0, work, (void *)1);
    work((void *)0);
    pthread_join(t, 0);
    printf("%ld %ld\n", total[0], total[1]);
    return 0;
}
