// いろいろなものを開いたまま終わる・止められるアプリ: killed exit|crash|spin。片付けるのは OS
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <unistd.h>

static void *sleeper(void *p)
{
    for (;;)
        sleep(1);
    return p;
}

int main(int argc, char **argv)
{
    char name[32], *big = malloc(300000);
    memset(big, 1, 300000);
    for (int i = 0; i < 20; i++) {
        snprintf(name, sizeof name, "LEAK_%d", i);
        setenv(name, "a value that lives in the kernel heap", 1);
    }
    int p[2], sv[2];
    FILE *f = fopen("/etc/services.txt", "r"), *t = tmpfile(), *po = popen("cat > /dev/null", "w");
    DIR *d = opendir("/usr/bin");
    char *m;
    size_t mn;
    FILE *ms = open_memstream(&m, &mn);
    fprintf(ms, "hello");
    fputs("x", t);
    fputs("y", po);
    if (!f || !d || pipe(p) || write(p[1], big, 1000) != 1000 || socketpair(AF_UNIX, SOCK_STREAM, 0, sv) ||
        write(sv[0], big, 1000) != 1000)
        return 9;
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    strcpy(a.sun_path + 1, "leak");
    int l = socket(AF_UNIX, SOCK_STREAM, 0), c = socket(AF_UNIX, SOCK_STREAM, 0);
    if (bind(l, (void *)&a, sizeof a) || listen(l, 5) || connect(c, (void *)&a, sizeof a))
        return 8;
    int ep = epoll_create1(0), tf = timerfd_create(CLOCK_MONOTONIC, 0);
    for (int i = 0; i < 2; i++)
        epoll_ctl(ep, EPOLL_CTL_ADD, i ? tf : p[0], &(struct epoll_event){.events = EPOLLIN});
    dup(p[0]);
    mmap(0, 100000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    pthread_t th[4];
    for (int i = 0; i < 4; i++)
        pthread_create(&th[i], 0, sleeper, 0);
    if (argc > 1 && !strcmp(argv[1], "crash"))
        *(volatile int *)8 = 1;
    while (argc > 1 && !strcmp(argv[1], "spin"))
        ;
    return 0;
}
