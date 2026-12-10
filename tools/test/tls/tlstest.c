// アプリの _Thread_local 変数の試験（2026-12-11）。Linux（gcc・glibc）と Monocs で同じ出力になること
// （tools/test/tls/run.sh）。tlsother.c と一緒に作る。子のプログラム tlschild を system() で動かす
#define _GNU_SOURCE
#include <pthread.h>
#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int global = 7;
_Thread_local int ti = 42;                  // 初期値あり（.tdata）
_Thread_local int tz;                       // 初期値なし（.tbss）
static _Thread_local char tname[16] = "main";
thread_local long long tll = 1LL << 40;      // C23 の thread_local
__thread double td = 2.5;                    // GCC の __thread
_Thread_local int *tp = &global;             // 初期値に番地（ひな形の中の再配置）
_Thread_local struct { short a; long b; char c[3]; } ts = {1, 2, "xy"};
_Thread_local alignas(32) int taligned[4] = {1, 2, 3, 4};
_Thread_local char tbig[65536];             // 大きなもの（64KB）

extern _Thread_local int tother;            // 別のファイル（tlsother.c）の変数
int other_get(void);
void other_add(int n);
int *other_addr(void);

static int counter(void)
{
    static _Thread_local int n = 100;       // 関数の中の static
    return n++;
}

static unsigned sum_big(void)
{
    unsigned s = 0;
    for (size_t i = 0; i < sizeof tbig; i++)
        s += (unsigned char)tbig[i];
    return s;
}

#define NT 8
static int results[NT][8];
static uintptr_t addrs[NT];

static void *worker(void *arg)
{
    int id = (int)(intptr_t)arg;
    int *r = results[id];
    r[0] = ti;                              // 初期値（main が変えたものは見えない）
    r[1] = tz;
    r[2] = strcmp(tname, "main") == 0;
    r[3] = *tp;
    r[4] = tother;
    r[5] = ((uintptr_t)taligned % 32) == 0;
    r[6] = (int)sum_big();
    // 自分のものだけ変える
    ti = 1000 + id;
    tz = id;
    snprintf(tname, sizeof tname, "t%d", id);
    other_add(id * 10);
    memset(tbig, id, sizeof tbig);
    for (int i = 0; i < 1000; i++)
        counter();
    r[7] = ti == 1000 + id && tz == id && tname[1] == '0' + id && other_get() == 5 + id * 10 &&
           sum_big() == (unsigned)id * sizeof tbig && counter() == 1100 && *other_addr() == tother;
    addrs[id] = (uintptr_t)&ti;
    return nullptr;
}

int main(int argc, char **argv)
{
    (void)argc;
    printf("init ti %d tz %d tname %s tll %lld td %.1f *tp %d ts %d %ld %s aligned %d %d big %u\n", ti, tz, tname, tll, td,
           *tp, ts.a, ts.b, ts.c, ((uintptr_t)taligned % 32) == 0, taligned[3], sum_big());
    printf("other %d same %d\n", tother, other_addr() == &tother);
    printf("counter %d %d %d\n", counter(), counter(), counter());
    ti = 5;
    tz = 6;
    strcpy(tname, "changed");
    tll = 9;
    td = 0.5;
    tp = &tz;
    other_add(1);
    memset(tbig, 1, sizeof tbig);

    pthread_t th[NT];
    for (int i = 0; i < NT; i++)
        pthread_create(&th[i], nullptr, worker, (void *)(intptr_t)i);
    for (int i = 0; i < NT; i++)
        pthread_join(th[i], nullptr);
    for (int i = 0; i < NT; i++)
        printf("thread %d: ti %d tz %d main-name %d *tp %d other %d aligned %d big %d own %d\n", i, results[i][0],
               results[i][1], results[i][2], results[i][3], results[i][4], results[i][5], results[i][6], results[i][7]);
    printf("thread's address differs from main's %d\n", addrs[0] != (uintptr_t)&ti);
    printf("main after threads: ti %d tz %d tname %s tll %lld td %.1f *tp %d other %d big %u counter %d\n", ti, tz, tname,
           tll, td, *tp, tother, sum_big(), counter());

    // 子のプログラム（別の _Thread_local を持つ）を動かしても、自分のものは変わらない
    char cmd[600];
    const char *slash = strrchr(argv[0], '/');
    snprintf(cmd, sizeof cmd, "%.*stlschild", slash ? (int)(slash - argv[0] + 1) : 0, argv[0]);
    fflush(stdout);
    int st = system(cmd);
    printf("child status %d\n", st >> 8);
    printf("main after child: ti %d tz %d tname %s other %d big %u\n", ti, tz, tname, tother, sum_big());
    return 0;
}
