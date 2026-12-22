// スレッドの優先度（sched_setscheduler・pthread_setschedparam など。覚えるだけ）

#define _GNU_SOURCE
#include <errno.h>
#include <unistd.h>
#include "pthread_int.h"

int pthr_main_policy, pthr_main_prio;              // main のスレッドの sched_setscheduler など

// ---- 優先度（2026-12-03。Linux の cyclictest などと同じ書き方がそのまま通るように） ----
// Monocs にはスケジューラがない: スレッドはコアを 1 つまるごと持ち、ほかのスレッドに割り込まれない。そのため
// 優先度は受け付けて覚えるだけ（いつも、いちばん高い優先度で動いているのと同じ）。値の範囲と誤りは Linux と同じ
// （SCHED_FIFO・SCHED_RR は 1〜99、SCHED_OTHER は 0）

int sched_get_priority_max(int policy)
{
    if (policy == SCHED_FIFO || policy == SCHED_RR)
        return 99;
    if (policy == SCHED_OTHER)
        return 0;
    errno = EINVAL;
    return -1;
}

int sched_get_priority_min(int policy)
{
    if (policy == SCHED_FIFO || policy == SCHED_RR)
        return 1;
    if (policy == SCHED_OTHER)
        return 0;
    errno = EINVAL;
    return -1;
}

static int sched_check(int policy, const struct sched_param *param)
{
    if (!param)
        return EINVAL;
    int lo = sched_get_priority_min(policy), hi = sched_get_priority_max(policy);
    if (lo < 0 || param->sched_priority < lo || param->sched_priority > hi)
        return EINVAL;
    return 0;
}

// 呼んだスレッドの覚え（main なら pthr_main_policy・pthr_main_prio）
static void self_sched(int **policy, int **prio)
{
    Thr *t = self_thr();
    *policy = t ? &t->policy : &pthr_main_policy;
    *prio = t ? &t->prio : &pthr_main_prio;
}

int pthread_setschedparam(pthread_t id, int policy, const struct sched_param *param)
{
    int e = sched_check(policy, param);
    if (e)
        return e;
    if (id == MAIN_ID) {
        pthr_main_policy = policy;
        pthr_main_prio = param->sched_priority;
        return 0;
    }
    pthr_table_take();
    Thr *t = pthr_find(id);
    if (t) {
        t->policy = policy;
        t->prio = param->sched_priority;
    }
    pthr_table_give();
    return t ? 0 : ESRCH;
}

int pthread_getschedparam(pthread_t id, int *policy, struct sched_param *param)
{
    if (id == MAIN_ID) {
        *policy = pthr_main_policy;
        param->sched_priority = pthr_main_prio;
        return 0;
    }
    pthr_table_take();
    Thr *t = pthr_find(id);
    if (t) {
        *policy = t->policy;
        param->sched_priority = t->prio;
    }
    pthr_table_give();
    return t ? 0 : ESRCH;
}

// pid は 0（呼んだスレッド。Linux と同じ）か、このアプリの getpid
static bool pid_is_self(pid_t pid)
{
    return pid == 0 || pid == getpid();
}

int sched_setscheduler(pid_t pid, int policy, const struct sched_param *param)
{
    int e = pid_is_self(pid) ? sched_check(policy, param) : ESRCH;
    if (e) {
        errno = e;
        return -1;
    }
    int *pp, *pr;
    self_sched(&pp, &pr);
    *pp = policy;
    *pr = param->sched_priority;
    return 0;
}

int sched_getscheduler(pid_t pid)
{
    if (!pid_is_self(pid)) {
        errno = ESRCH;
        return -1;
    }
    int *pp, *pr;
    self_sched(&pp, &pr);
    return *pp;
}

int sched_setparam(pid_t pid, const struct sched_param *param)
{
    int *pp, *pr;
    self_sched(&pp, &pr);
    int e = pid_is_self(pid) ? sched_check(*pp, param) : ESRCH;
    if (e) {
        errno = e;
        return -1;
    }
    *pr = param->sched_priority;
    return 0;
}

int sched_getparam(pid_t pid, struct sched_param *param)
{
    if (!pid_is_self(pid) || !param) {
        errno = pid_is_self(pid) ? EINVAL : ESRCH;
        return -1;
    }
    int *pp, *pr;
    self_sched(&pp, &pr);
    param->sched_priority = *pr;
    return 0;
}
