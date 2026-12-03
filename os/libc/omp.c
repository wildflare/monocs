// OpenMP のランタイム（コンパイラの側は cc/omp.inc。アプリ用のヘッダーは os/api/include/omp.h）。
// pthread の関数だけで作る（Monocs では os/libc/pthread.c。MONOCS_OMP_LINUX を定義すれば Linux でも動く。
// tools/test/openmp.sh が Linux で GCC の -fopenmp と比べるのに使う）。
//
// チーム: __monocs_omp_parallel が、max_threads - 1 本のスレッドを作る（作れた分だけ。Monocs は空いたコアの数まで）。
// 作ったスレッドは、チームの大きさが決まるまで待ってから、切り出した関数を動かす。main（呼んだスレッド）は
// 番号 0。入れ子の parallel は、1 人のチームで動かす。
// 繰り返しの分け方: static（チャンクなし: 連続した塊を 1 つずつ。チャンク c: c ずつ順に）、dynamic（チームで
// 共有する数え上げから c ずつ取る。guided も同じ）。for の終わりには、nowait でなければバリア。
#define _GNU_SOURCE
#ifdef MONOCS_OMP_LINUX
#include <pthread.h>
#else
#include "../api/include/pthread.h"
#endif
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "../api/include/omp.h"
#include "omp_os.h"

#ifndef _SC_NPROCESSORS_ONLN
#define _SC_NPROCESSORS_ONLN 1001   // os/libc/syscalls.c と同じ（picolibc にない）
#endif

#define OMP_MAX_THREADS 16
#define DYN_SLOTS 8

typedef struct {
    void (*fn)(void **);
    void **ctx;
    int n;                          // チームの人数
    atomic_int go;                  // 人数が決まった
    pthread_barrier_t bar;
    atomic_int single;              // 最後に取られた single の番号
    pthread_mutex_t dyn_lock;
    struct {
        atomic_llong next;
        long long seq;
    } dyn[DYN_SLOTS];
} Team;

static _Thread_local Team *cur_team;
static _Thread_local int cur_tid;
static _Thread_local int single_count;  // このスレッドが通った single の数
static _Thread_local long long loop_seq;
static _Thread_local int level;         // parallel の入れ子の深さ
static pthread_mutex_t critical_lock = PTHREAD_MUTEX_INITIALIZER;
static int max_threads;                 // omp_set_num_threads（0 なら決めていない）

typedef struct {
    Team *team;
    int tid;
    pthread_t th;
} Worker;

static void enter(Team *t, int tid)
{
    cur_team = t;
    cur_tid = tid;
    single_count = 0;
    loop_seq = 0;
    level++;
}

static void *worker_main(void *arg)
{
    Worker *w = arg;
    while (!atomic_load_explicit(&w->team->go, memory_order_acquire))
        sched_yield();
    enter(w->team, w->tid);
    w->team->fn(w->team->ctx);
    return NULL;
}

int omp_get_max_threads(void)
{
    if (max_threads > 0)
        return max_threads;
    const char *e = getenv("OMP_NUM_THREADS");
    int n = e ? atoi(e) : 0;
    if (n <= 0)
        n = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (n <= 0)
        n = 1;
    return n > OMP_MAX_THREADS ? OMP_MAX_THREADS : n;
}

void omp_set_num_threads(int n)
{
    max_threads = n > OMP_MAX_THREADS ? OMP_MAX_THREADS : n;
}

void __monocs_omp_parallel(void (*fn)(void **), void **ctx, int nthreads, int cond)
{
    Team *t = calloc(1, sizeof *t);
    if (!t) {
        fn(ctx);
        return;
    }
    t->fn = fn;
    t->ctx = ctx;
    pthread_mutex_init(&t->dyn_lock, NULL);
    int want = nthreads > 0 ? nthreads : omp_get_max_threads();
    if (want > OMP_MAX_THREADS)
        want = OMP_MAX_THREADS;
    if (!cond || level > 0)
        want = 1;           // if(0)・入れ子は 1 人で
    Worker w[OMP_MAX_THREADS];
    int made = 0;
    for (int i = 1; i < want; i++) {
        w[made].team = t;
        w[made].tid = made + 1;
        if (pthread_create(&w[made].th, NULL, worker_main, &w[made]) != 0)
            break;          // 空いたコアがない: 作れた分だけのチーム
        made++;
    }
    t->n = made + 1;
    pthread_barrier_init(&t->bar, NULL, (unsigned)t->n);
    atomic_store_explicit(&t->go, 1, memory_order_release);

    Team *saved = cur_team;
    int saved_tid = cur_tid, saved_single = single_count;
    long long saved_seq = loop_seq;
    enter(t, 0);
    fn(ctx);
    level--;
    for (int i = 0; i < made; i++)
        pthread_join(w[i].th, NULL);
    cur_team = saved;
    cur_tid = saved_tid;
    single_count = saved_single;
    loop_seq = saved_seq;
    pthread_barrier_destroy(&t->bar);
    pthread_mutex_destroy(&t->dyn_lock);
    free(t);
}

// 繰り返しの回数（op: 0 <、1 <=、2 >、3 >=、4 !=）
long long __monocs_omp_trip(long long lb, long long ub, long long st, int op)
{
    if (st == 0)
        return 0;
    if (op == 4)
        op = st > 0 ? 0 : 2;
    switch (op) {
    case 0: return st > 0 && ub > lb ? (ub - lb + st - 1) / st : 0;
    case 1: return st > 0 && ub >= lb ? (ub - lb) / st + 1 : 0;
    case 2: return st < 0 && lb > ub ? (lb - ub - st - 1) / -st : 0;
    case 3: return st < 0 && lb >= ub ? (lb - ub) / -st + 1 : 0;
    }
    return 0;
}

static int team_n(void)
{
    return cur_team ? cur_team->n : 1;
}

// it: [0] 分け方（0 static、1 dynamic）、[1] チャンク、[2] 回数、[3] 次（static: 塊の番号、dynamic: 枠）、
// [4] 済んだか（static でチャンクなし）、[5] 使わない
void __monocs_omp_loop_init(long long *it, int kind, long long chunk, long long n)
{
    it[0] = kind;
    it[1] = chunk;
    it[2] = n;
    it[4] = 0;
    if (kind == 0) {
        it[3] = cur_tid;
        return;
    }
    if (it[1] <= 0)
        it[1] = 1;
    long long seq = ++loop_seq;
    int slot = (int)(seq % DYN_SLOTS);
    it[3] = slot;
    if (!cur_team)
        return;
    pthread_mutex_lock(&cur_team->dyn_lock);
    if (cur_team->dyn[slot].seq != seq) {   // この繰り返しに最初に来た
        cur_team->dyn[slot].seq = seq;
        atomic_store(&cur_team->dyn[slot].next, 0);
    }
    pthread_mutex_unlock(&cur_team->dyn_lock);
}

int __monocs_omp_loop_next(long long *it, long long *from, long long *to)
{
    long long n = it[2], chunk = it[1];
    int nt = team_n();
    if (it[0] == 0 && chunk <= 0) {
        if (it[4])
            return 0;
        it[4] = 1;
        long long q = n / nt, r = n % nt, tid = cur_tid;
        *from = tid * q + (tid < r ? tid : r);
        *to = *from + q + (tid < r ? 1 : 0);
        return *from < *to;
    }
    if (it[0] == 0) {
        long long start = it[3] * chunk;
        if (start >= n)
            return 0;
        *from = start;
        *to = start + chunk < n ? start + chunk : n;
        it[3] += nt;
        return 1;
    }
    long long start;
    if (cur_team) {
        start = atomic_fetch_add(&cur_team->dyn[it[3]].next, chunk);
    } else {
        start = it[4];
        it[4] += chunk;
    }
    if (start >= n)
        return 0;
    *from = start;
    *to = start + chunk < n ? start + chunk : n;
    return 1;
}

void __monocs_omp_barrier(void)
{
    if (cur_team && cur_team->n > 1)
        pthread_barrier_wait(&cur_team->bar);
}

void __monocs_omp_loop_end(long long *it, int nowait)
{
    (void)it;
    if (!nowait)
        __monocs_omp_barrier();
}

int __monocs_omp_single(void)
{
    if (!cur_team)
        return 1;
    int s = ++single_count, expected = s - 1;
    return atomic_compare_exchange_strong(&cur_team->single, &expected, s);
}

void __monocs_omp_lock(void)
{
    pthread_mutex_lock(&critical_lock);
}

void __monocs_omp_unlock(void)
{
    pthread_mutex_unlock(&critical_lock);
}

void __monocs_omp_flush(void)
{
    atomic_thread_fence(memory_order_seq_cst);
}

int omp_get_thread_num(void)
{
    return cur_team ? cur_tid : 0;
}

int omp_get_num_threads(void)
{
    return team_n();
}

int omp_get_num_procs(void)
{
    return (int)sysconf(_SC_NPROCESSORS_ONLN);
}

int omp_in_parallel(void)
{
    return team_n() > 1;
}

int omp_get_level(void)
{
    return level;
}

int omp_get_dynamic(void)
{
    return 0;
}

void omp_set_dynamic(int)
{
}

int omp_get_nested(void)
{
    return 0;
}

void omp_set_nested(int)
{
}

double omp_get_wtime(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

double omp_get_wtick(void)
{
    return 1e-6;
}

// デバイス（target）。GPU（QPU）はデバイスとしては数えない（下の __monocs_omp_target が target のループの一部を GPU で計算する）。
// teams はチームが 1 つ（target の teams は文をそのまま 1 回動かす）
static int default_device;

int omp_get_num_devices(void)
{
    return 0;
}

int omp_get_initial_device(void)
{
    return omp_get_num_devices();
}

int omp_get_device_num(void)
{
    return omp_get_initial_device();
}

int omp_is_initial_device(void)
{
    return 1;
}

int omp_get_default_device(void)
{
    return default_device;
}

void omp_set_default_device(int device)
{
    default_device = device;
}

int omp_get_num_teams(void)
{
    return 1;
}

int omp_get_team_num(void)
{
    return 0;
}

void omp_init_lock(omp_lock_t *l)
{
    l->locked = 0;
}

void omp_destroy_lock(omp_lock_t *)
{
}

int omp_test_lock(omp_lock_t *l)
{
    int expected = 0;
    return atomic_compare_exchange_strong((atomic_int *)(void *)&l->locked, &expected, 1);
}

void omp_set_lock(omp_lock_t *l)
{
    while (!omp_test_lock(l))
        sched_yield();
}

void omp_unset_lock(omp_lock_t *l)
{
    atomic_store((atomic_int *)(void *)&l->locked, 0);
}

static int self_id(void)
{
    return (int)(pthread_self() & 0x7fffffff) + 1;
}

void omp_init_nest_lock(omp_nest_lock_t *l)
{
    l->locked = 0;
    l->owner = 0;
    l->count = 0;
}

void omp_destroy_nest_lock(omp_nest_lock_t *)
{
}

int omp_test_nest_lock(omp_nest_lock_t *l)
{
    int me = self_id();
    if (l->locked && l->owner == me)
        return ++l->count;
    int expected = 0;
    if (!atomic_compare_exchange_strong((atomic_int *)(void *)&l->locked, &expected, 1))
        return 0;
    l->owner = me;
    l->count = 1;
    return 1;
}

void omp_set_nest_lock(omp_nest_lock_t *l)
{
    while (!omp_test_nest_lock(l))
        sched_yield();
}

void omp_unset_nest_lock(omp_nest_lock_t *l)
{
    if (--l->count == 0) {
        l->owner = 0;
        atomic_store((atomic_int *)(void *)&l->locked, 0);
    }
}

// ---- #pragma omp target のループ（2026-12-04）----
// コンパイラ（cc/omp_qpu.inc）が GPU（QPU）の機械語にできたループは、ここで GPU と CPU のどちらで動かすかを決める。
// GPU で動かすのは先頭の 16 回分の塊の分で、済ませた外側の繰り返しの数を返す。残り（と GPU を使わないとき全部）は、
// 呼んだ側が parallel for と同じに CPU で動かす。
//   code: 機械語（NULL なら直せなかったループで、where に理由）。info: 命令の数 | 配列の数 << 16 | reduction の数 << 20
//     | 外の変数の数 << 24。shape: 書く配列（ビット 0〜7）| 16 回分の塊ごとの演算の数 << 8 | DMA の読み書きの数 << 18
//     | ばらばらの番地から読む配列の数 << 26 | ばらばらの番地へ書く配列の数 << 30
//   red: reduction ごとに 4 ビット（演算 0 + 1 * 2 min 3 max 4 & 5 | 6 ^、ビット 3 は float）| TMU で読む配列（読むだけ
//     のもの。ビット 16〜23）| ループの変数を 2^24 より小さいとみなして float にした（ビット 24）
//   inner: collapse(2) の内側の数 W（0 なら 1 重のループ）。繰り返しは (ub - lb) * W 回で、GPU は W の倍数の行を受け持つ
//   args: 配列の先頭の番地…、外の変数の番地…、reduction の変数の番地…、ばらばらの番地から読む配列・書く配列ごとに
//     先頭・ARM のキャッシュを書き出す範囲の始め・大きさ（バイト）。cond: if の節
//   環境変数: OMP_TARGET_OFFLOAD=DISABLED（いつも CPU）・MANDATORY（GPU で動かせなければ止まる。大きさを問わず GPU）、
//   MONOCS_OMP_REPORT=1（どちらで動いたかを標準エラーに）
#include <stdio.h>
#include <strings.h>
#ifndef MONOCS_OMP_LINUX
#include <errno.h>
#include "../kernel/qpu.h"
#endif

#define TARGET_MIN_ITERS 8192    // これより少ない繰り返しは CPU（GPU を動かす手間のほうが大きい。実機で 4096 回は CPU、16384 回は GPU が速い）
// GPU は読み書きの速さ（TMU の読み出し 約 1.8 GB/s、4 塊ずつの DMA の書き出し 約 0.66 GB/s）で決まり、CPU（3 コア）は
// 演算の数で決まる。実機（2026-12-04、2^20 個、読み 1・書き 1）: 演算 2 個 GPU 約 6・CPU 5.7 ms、7 個 6.1・11.6 ms、
// 28 個 6.2・42.3 ms。読み書き 1 回あたりの演算がこれより少なければ CPU（ばらばらの番地への書き込みは 1 回を 16 回と数える）
#define TARGET_OPS_PER_MEM 2
#define TARGET_MAX_QPUS 12
#define TARGET_MAX_UNIF 32

#ifndef MONOCS_OMP_LINUX
static atomic_flag target_busy = ATOMIC_FLAG_INIT;

static uint32_t bus_addr(const void *p)
{
    return (uint32_t)(uintptr_t)p | 0xC0000000U;    // キャッシュを通らない別名（lib/qpu/qpu.c と同じ）
}

static void cache_flush(const void *p, size_t len)
{
    uintptr_t a = (uintptr_t)p & ~(uintptr_t)63, end = (uintptr_t)p + len;
    for (; a < end; a += 64)
        __asm__ volatile("dc civac, %0" ::"r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static long long gcd_ll(long long a, long long b)
{
    while (b) {
        long long t = a % b;
        a = b;
        b = t;
    }
    return a;
}

// 16 の要素の途中の値を、変数 var（の今の値）にまとめる
static void fold_reduction(void *var, unsigned op, const uint32_t *part, int n)
{
    bool f = op >> 3 & 1;
    op &= 7;
    if (f) {
        float acc;
        memcpy(&acc, var, 4);
        for (int i = 0; i < n; i++) {
            float v;
            memcpy(&v, &part[i], 4);
            acc = op == 0 ? acc + v : op == 1 ? acc * v : op == 2 ? (v < acc ? v : acc) : (v > acc ? v : acc);
        }
        memcpy(var, &acc, 4);
    } else {
        int32_t acc;
        memcpy(&acc, var, 4);
        for (int i = 0; i < n; i++) {
            int32_t v = (int32_t)part[i];
            acc = op == 0   ? (int32_t)((uint32_t)acc + (uint32_t)v)
                  : op == 2 ? (v < acc ? v : acc)
                  : op == 3 ? (v > acc ? v : acc)
                  : op == 4 ? acc & v
                  : op == 5 ? acc | v
                            : acc ^ v;
        }
        memcpy(var, &acc, 4);
    }
}

// GPU で動かす。動かせなければ理由を返す（*done は 0 のまま）。done は外側の繰り返しの数
static const char *target_gpu(const uint32_t *code, unsigned info, unsigned shape, unsigned red, long long lb,
                              long long ub, long long inner, void **args, long long *done, int *nqpu_out)
{
    int ncode = (int)(info & 0xffff), narr = (int)(info >> 16 & 0xf), nred = (int)(info >> 20 & 0xf);
    int nsc = (int)(info >> 24 & 0xff), ngat = (int)(shape >> 26 & 0xf), nsct = (int)(shape >> 30 & 3);
    int gb = narr + nsc + nred, sb = gb + 3 * ngat;    // args の中の gather・scatter の始め
    long long w = inner ? inner : 1;
    if (lb < -2147483648LL || ub > 2147483647LL || w > 2147483647LL)
        return "the loop range does not fit in int";
    if (inner && (ub - lb) > (1LL << 40) / w)
        return "too many iterations";
    // GPU は 16 回分の塊で受け持つ。collapse(2) では、行の区切りに合わせる（lcm(16, W) の倍数）
    long long total = (ub - lb) * w, unit = 16 / gcd_ll(16, w) * w;
    long long elems = total / unit * unit, blocks = elems / 16;
    if (blocks <= 0)
        return "fewer than 16 iterations";
    if (blocks * 16 > 2147483647LL)
        return "too many iterations";
    int nunif = 6 + narr + nsc + nred + ngat + nsct + (nsct > 0);
    if (nunif > TARGET_MAX_UNIF)
        return "too many arrays and variables";
    for (int j = 0; j < narr; j++)
        if ((uintptr_t)args[j] & 3)
            return "an array is not aligned to 4 bytes";
    for (int k = 0; k < ngat + nsct; k++)
        if ((uintptr_t)args[gb + 3 * k] & 3)
            return "an array is not aligned to 4 bytes";
    // TMU で読む配列（読むだけのもの・ばらばらの番地から読むもの）が、書く配列と重なれば CPU で（TMU の
    // キャッシュは、同じ実行の中の書き出しを見ない）
    {
        long long base0 = inner ? lb * w : lb;
        size_t len = (size_t)blocks * 64;
        for (int wj = 0; wj < narr; wj++) {
            if (!(shape >> wj & 1))
                continue;
            uintptr_t ws = (uintptr_t)args[wj] + (uintptr_t)(base0 * 4), we = ws + len;
            for (int j = 0; j < narr; j++) {
                uintptr_t s = (uintptr_t)args[j] + (uintptr_t)(base0 * 4);
                if ((red >> (16 + j) & 1) && s < we && ws < s + len)
                    return "an array the loop reads overlaps an array it writes";
            }
            for (int k = 0; k < ngat; k++) {
                uintptr_t s = (uintptr_t)args[gb + 3 * k + 1];
                if (s < we && ws < s + (size_t)(uintptr_t)args[gb + 3 * k + 2])
                    return "an array the loop reads at scattered indexes overlaps an array it writes";
            }
        }
        // ばらばらの番地へ書く配列も
        for (int t = 0; t < nsct; t++) {
            uintptr_t ws = (uintptr_t)args[sb + 3 * t + 1], we = ws + (size_t)(uintptr_t)args[sb + 3 * t + 2];
            for (int j = 0; j < narr; j++) {
                uintptr_t s = (uintptr_t)args[j] + (uintptr_t)(base0 * 4);
                if ((red >> (16 + j) & 1) && s < we && ws < s + len)
                    return "an array the loop reads overlaps an array it writes";
            }
            for (int k = 0; k < ngat; k++) {
                uintptr_t s = (uintptr_t)args[gb + 3 * k + 1];
                if (s < we && ws < s + (size_t)(uintptr_t)args[gb + 3 * k + 2])
                    return "an array the loop reads at scattered indexes overlaps an array it writes";
            }
        }
    }
    if (atomic_flag_test_and_set(&target_busy))
        return "the GPU is busy (another target)";
    const char *why = NULL;
    if (qpu_open() < 0) {
        why = errno == EBUSY ? "the GPU is used by another program" : "no GPU";
        atomic_flag_clear(&target_busy);
        return why;
    }
    int nqpu = blocks < TARGET_MAX_QPUS ? (int)blocks : TARGET_MAX_QPUS;
    _Alignas(64) uint32_t unif[TARGET_MAX_QPUS][TARGET_MAX_UNIF];
    _Alignas(64) uint32_t part[4][TARGET_MAX_QPUS][16];     // reduction の途中の値（QPU ごとに 16 個）
    _Alignas(64) uint32_t dummy[16];       // ばらばらの番地への書き込みの、動いていない要素の書き先（捨てる）
    uint32_t ua[TARGET_MAX_QPUS];
    long long base = inner ? lb * w : lb;       // 配列の添字の始め（collapse(2) は y * W + x）
    for (int q = 0; q < nqpu; q++) {
        uint32_t *u = unif[q];
        long long first = 16LL * q;
        u[0] = (uint32_t)((blocks - q + nqpu - 1) / nqpu);
        u[1] = (uint32_t)nqpu * 64;
        u[2] = (uint32_t)(inner ? first : lb + first);
        u[3] = (uint32_t)nqpu * 16;
        u[4] = (uint32_t)(inner ? w : 0);
        u[5] = (uint32_t)(inner ? lb : 0);
        for (int j = 0; j < narr; j++)
            u[6 + j] = bus_addr((char *)args[j] + (base + first) * 4);
        for (int k = 0; k < nsc; k++)
            memcpy(&u[6 + narr + k], args[narr + k], 4);
        for (int r = 0; r < nred; r++)
            u[6 + narr + nsc + r] = bus_addr(part[r][q]);
        for (int k = 0; k < ngat + nsct; k++)
            u[6 + narr + nsc + nred + k] = bus_addr(args[gb + 3 * k]);
        if (nsct)
            u[6 + narr + nsc + nred + ngat + nsct] = bus_addr(dummy);
        ua[q] = bus_addr(u);
    }
    size_t bytes = (size_t)blocks * 64;
    for (int j = 0; j < narr; j++)
        cache_flush((char *)args[j] + base * 4, bytes);
    for (int k = 0; k < ngat + nsct; k++)
        cache_flush(args[gb + 3 * k + 1], (size_t)(uintptr_t)args[gb + 3 * k + 2]);
    cache_flush(dummy, sizeof dummy);
    cache_flush(code, (size_t)ncode * 8);
    cache_flush(unif, sizeof unif);
    cache_flush(part, sizeof part);
    int r = qpu_execute(bus_addr(code), ua, nqpu, 60000);
    for (int j = 0; j < narr; j++)
        if (shape >> j & 1)
            cache_flush((char *)args[j] + base * 4, bytes);
    for (int t = 0; t < nsct; t++)
        cache_flush(args[sb + 3 * t + 1], (size_t)(uintptr_t)args[sb + 3 * t + 2]);
    cache_flush(part, sizeof part);
    atomic_flag_clear(&target_busy);
    if (r < 0) {
        // 途中まで書いたかもしれないので、CPU でやり直すと答えが変わりうる（a[i] = a[i] * 2 など）。止める
        fprintf(stderr, "omp target: the GPU did not finish in 60 s\n");
        exit(1);
    }
    for (int k = 0; k < nred; k++)
        fold_reduction(args[narr + nsc + k], red >> (4 * k) & 0xf, &part[k][0][0], nqpu * 16);
    *done = elems / w;
    *nqpu_out = nqpu;
    return NULL;
}
#endif

long long __monocs_omp_target(const unsigned *code, unsigned info, unsigned shape, unsigned red, long long lb,
                              long long ub, long long inner, void **args, int cond, const char *where)
{
    const char *mode = getenv("OMP_TARGET_OFFLOAD");
    bool disabled = mode && !strcasecmp(mode, "DISABLED");
    bool mandatory = mode && !strcasecmp(mode, "MANDATORY");
    const char *report = getenv("MONOCS_OMP_REPORT");
    bool verbose = report && *report && strcmp(report, "0");
    long long done = 0;
    int nqpu = 0;
    const char *why = NULL;
    double t0 = omp_get_wtime();
    char at[256];       // where は「ファイル:行」、直せなかったループは「ファイル:行\t理由」
    snprintf(at, sizeof at, "%s", where);
    char *tab = strchr(at, '\t');
    if (tab)
        *tab = '\0';
    if (!code)
        why = tab ? tab + 1 : "the loop cannot run on the GPU";
    else if (disabled)
        why = "OMP_TARGET_OFFLOAD=DISABLED";
    else if (!cond)
        why = "the if clause is false";
    else if ((ub - lb) * (inner ? inner : 1) < 16 || inner < 0)
        why = "fewer than 16 iterations";
    else if ((red >> 24 & 1) && (lb < -(1L << 24) || ub > (1L << 24) || inner > (1L << 24)))
        why = "the loop variable is too large to become a float on the GPU";
    else if (!mandatory && (ub - lb) * (inner ? inner : 1) < TARGET_MIN_ITERS)
        why = "too few iterations for the GPU";
    else if (!mandatory && (shape >> 8 & 0x3ff) < TARGET_OPS_PER_MEM * (shape >> 18 & 0xff))
        why = "too little computation per memory access (the CPU is faster)";
    else {
#ifdef MONOCS_OMP_LINUX
        (void)info, (void)shape, (void)red, (void)args;
        why = "no GPU";
#else
        why = target_gpu(code, info, shape, red, lb, ub, inner, args, &done, &nqpu);
#endif
    }
    if (why && mandatory && !disabled) {
        fprintf(stderr, "omp target %s: OMP_TARGET_OFFLOAD=MANDATORY, but the loop cannot run on the GPU: %s\n", at,
                why);
        exit(1);
    }
    if (verbose) {
        if (why)
            fprintf(stderr, "omp target %s: CPU: %s\n", at, why);
        else
            fprintf(stderr, "omp target %s: GPU %lld of %lld iterations on %d QPUs (%.3f ms)\n", at, done, ub - lb,
                    nqpu, (omp_get_wtime() - t0) * 1e3);
    }
    return done;
}
