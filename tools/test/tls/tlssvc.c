// サービスの _Thread_local 変数（2026-12-18。tools/test/tls/run.sh）。tlssvc2.c は TAG を変えて同じものを読む。
// 2 つを同時に動かし（交互に service_poll が呼ばれる）、どちらも自分の値だけが進む（コア 3 の TLS の中で場所が重ならない）ことと、止めて始め直すと
// 初期値に戻ることを確かめる。service_start の引数は結果を書くファイル
#include <stdio.h>
#include <string.h>

#ifndef TAG
#define TAG 1
#endif

_Thread_local int counter = 100 * TAG;
_Thread_local char name[16] = "svc";
_Thread_local long zero[8];
static thread_local double half = TAG / 2.0;
static char out[128];
static int polls;

int service_start(int argc, char **argv)
{
    if (argc < 2)
        return 1;
    snprintf(out, sizeof out, "%s", argv[1]);
    FILE *f = fopen(out, "a");
    if (!f)
        return 1;
    long z = 0;
    for (int i = 0; i < 8; i++)
        z |= zero[i];
    fprintf(f, "start %d %s %ld %g\n", counter, name, z, half);
    fclose(f);
    name[3] = (char)('0' + TAG);
    polls = 0;
    return 0;
}

int service_poll(void)
{
    counter++;
    zero[TAG] += TAG;
    half += 1;
    polls++;
    return 1;
}

// 止めるとき: 自分の値だけが進んでいれば（ほかのサービスに書き換えられていなければ）ok
void service_stop(void)
{
    bool ok = polls > 10 && counter == 100 * TAG + polls && zero[TAG] == (long)polls * TAG &&
              half == TAG / 2.0 + polls && name[3] == '0' + TAG;
    for (int i = 0; i < 8; i++)
        ok = ok && (i == TAG || zero[i] == 0);
    FILE *f = fopen(out, "a");
    if (f) {
        fprintf(f, "stop %d %s %s\n", TAG, ok ? "ok" : "bad", name);
        fclose(f);
    }
}
