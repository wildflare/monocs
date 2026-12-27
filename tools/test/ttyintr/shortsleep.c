// 短い眠り（10ms 以下）や、待たない poll だけを繰り返すプログラムにも、シグナルの関数が呼ばれること（run.sh。
// 2026-12-27。DOOM がゲームの間に、窓の大きさの変化に気づかなかった）。Linux でも同じ出力
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t fired;
static void on_alarm(int s) { (void)s; fired = 1; }

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static void nap(void) { nanosleep(&(struct timespec){0, 2000000}, NULL); }
static void nap_usleep(void) { usleep(500); }
static void nap_poll(void) { struct pollfd p = {0, POLLIN, 0}; poll(&p, 0, 0); }

static void try(const char *name, void (*wait)(void))
{
    fired = 0;
    alarm(1);
    double t = now();
    while (!fired && now() - t < 3)
        wait();
    t = now() - t;
    alarm(0);
    printf("%s: %s\n", name, !fired ? "NOT called" : t > 0.9 && t < 1.2 ? "called after 1 s" : "called late");
}

int main(void)
{
    signal(SIGALRM, on_alarm);
    try("nanosleep 2 ms", nap);
    try("usleep 0.5 ms", nap_usleep);
    try("poll 0", nap_poll);
    return 0;
}
