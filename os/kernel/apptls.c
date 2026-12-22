// アプリの TLS の変数（_Thread_local。2026-12-11）
//
// 各スレッドの TLS（TP からの領域。カーネルの TLS は os/arch/aarch64/tls.c）の、カーネルの分の後ろにアプリの変数を置く。
// TP からの位置はつなぐとき（cc/memlink.c の slimcc_link_tls_base）に決め、命令に埋め込む（local-exec。速さは
// errno と同じ）。system() の子のアプリは、親の分のさらに後ろに積む（写し直さない）。初期値は、アプリを始めるとき
// （コア 0、os/slimcc/run.c）、コア 1〜3 の仕事（pthread のスレッド・monocs_core_start。os/kernel/smp.c）と
// 交代するスレッド（os/kernel/sched.c）を始めるときに、そのスレッドの領域へ写す。サービスは、コア 3 の TLS の中に
// サービスごとの場所を取る（2026-12-18。os/kernel/svc.c の svc_tls_base・apptls_fill）

#include <string.h>
#include "apptls.h"
#include "tls.h"
#include "cpu.h"

_Thread_local const AppTls *apptls_cur;

int64_t apptls_next_base(void)
{
    const AppTls *c = apptls_cur;
    return c ? (int64_t)(c->off + c->size) : (int64_t)tls_block_size();
}

size_t apptls_limit(void)
{
    return tls_area_size();
}

static void fill(char *tp, const AppTls *d)
{
    memcpy(tp + d->off, d->init, d->init_size);
    memset(tp + d->off + d->init_size, 0, d->size - d->init_size);
}

void apptls_enter(const AppTls *d)
{
    apptls_cur = d;
    if (d)
        fill((char *)cpu_thread_pointer(), d);
}

void apptls_fill(const AppTls *d)
{
    fill((char *)cpu_thread_pointer(), d);
}

void apptls_setup_block(char *tp, const AppTls *d)
{
    size_t o = (size_t)((char *)&apptls_cur - (char *)cpu_thread_pointer());
    *(const AppTls **)(tp + o) = d;
    if (d)
        fill(tp, d);
}
