// わざと止まる・落ちるサービス（tools/test/svcguard.sh）。svc start bad.c poll|start|stop|crash|lock|wait
// wait: 毎回ファイルを書いて閉じる（VFS のロックを取る）。シェルの hold.c がロックを 7 秒持つ間、待つだけで止めない
#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *mode = "";
static int polls;

static void spin(void)
{
    volatile unsigned long n = 0;
    for (;;)
        n++;
}

int service_start(int argc, char **argv)
{
    mode = argc > 1 ? argv[1] : "";
    if (!strcmp(mode, "start"))
        spin();
    return 0;
}

int service_poll(void)
{
    if (++polls < 100)
        return 0;
    if (!strcmp(mode, "poll"))
        spin();
    if (!strcmp(mode, "crash"))
        *(volatile int *)16 = 1;
    if (!strcmp(mode, "wait")) {
        FILE *f = fopen("/tmp/svcwait.txt", "w");
        if (f) {
            fprintf(f, "%d\n", polls);
            fclose(f);
        }
        return 0;
    }
    if (!strcmp(mode, "lock")) {
        // ファイルの FILE のロック（OS のロック）を 7 秒持ったまま回る。ロックの中の時間は数えないので、
        // 外してから 5 秒たったところ（spin）で止められる（コンソールの stdout はロックを持たないので使えない）
        FILE *f = fopen("/tmp/svcguard.txt", "w");
        flockfile(f);
        struct timespec a, b;
        clock_gettime(CLOCK_MONOTONIC, &a);
        do
            clock_gettime(CLOCK_MONOTONIC, &b);
        while (b.tv_sec - a.tv_sec < 7);
        funlockfile(f);
        fclose(f);
        spin();
    }
    return 0;
}

void service_stop(void)
{
    if (!strcmp(mode, "stop"))
        spin();
}
