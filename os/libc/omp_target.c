// OpenMP のランタイムの続き: #pragma omp target のループ（2026-12-04。並列のループなどは omp.c）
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
#define _GNU_SOURCE
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../api/include/omp.h"
#include "omp_os.h"
#include <stdio.h>
#include <strings.h>
#ifndef MONOCS_OMP_LINUX
#include <errno.h>
#include "qpu.h"
#include "cpu.h"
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
        cpu_cache_flush((const void *)a);
    cpu_sync();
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

// コンパイラが詰めて渡す info・shape・red・args を読んだもの
typedef struct {
    int ncode;              // 命令の数
    int narr, nsc, nred;    // 配列・外の変数・reduction の数
    int ngat, nsct;         // ばらばらの番地から読む・へ書く配列の数
    unsigned written;       // 書く配列（ビット j）
    unsigned tmu;           // TMU で読む配列（ビット j）
    unsigned red;           // reduction の演算（4 ビットずつ）
    void **arr;             // 配列の先頭…
    void **sc;              // 外の変数…
    void **redv;            // reduction の変数…
    void **scat;            // ばらばらの番地の配列ごとに 3 つ: 先頭・範囲の始め・大きさ（読むもの、書くものの順）
    long long base;         // 配列の添字の始め（collapse(2) は y * W + x）
    size_t bytes;           // GPU が受け持つ、配列の大きさ
} Target;

typedef struct {
    uintptr_t start, end;
} Range;

static Range array_range(const Target *t, int j)
{
    uintptr_t s = (uintptr_t)t->arr[j] + (uintptr_t)(t->base * 4);
    return (Range){s, s + t->bytes};
}

static Range scattered_range(const Target *t, int k)
{
    uintptr_t s = (uintptr_t)t->scat[3 * k + 1];
    return (Range){s, s + (size_t)(uintptr_t)t->scat[3 * k + 2]};
}

static void flush_range(Range r)
{
    cache_flush((const void *)r.start, r.end - r.start);
}

// 書く範囲 w が、TMU で読む配列（読むだけのもの・ばらばらの番地から読むもの）と重なるなら、その理由
static const char *overlaps_reads(const Target *t, Range w)
{
    for (int j = 0; j < t->narr; j++) {
        Range r = array_range(t, j);
        if ((t->tmu >> j & 1) && r.start < w.end && w.start < r.end)
            return "an array the loop reads overlaps an array it writes";
    }
    for (int k = 0; k < t->ngat; k++) {
        Range r = scattered_range(t, k);
        if (r.start < w.end && w.start < r.end)
            return "an array the loop reads at scattered indexes overlaps an array it writes";
    }
    return NULL;
}

// GPU で動かせない配列があれば、その理由。TMU のキャッシュは同じ実行の中の書き出しを見ないので、読む配列と書く配列が
// 重なれば CPU で
static const char *check_arrays(const Target *t)
{
    for (int j = 0; j < t->narr; j++)
        if ((uintptr_t)t->arr[j] & 3)
            return "an array is not aligned to 4 bytes";
    for (int k = 0; k < t->ngat + t->nsct; k++)
        if ((uintptr_t)t->scat[3 * k] & 3)
            return "an array is not aligned to 4 bytes";
    const char *why = NULL;
    for (int j = 0; j < t->narr && !why; j++)
        if (t->written >> j & 1)
            why = overlaps_reads(t, array_range(t, j));
    for (int k = t->ngat; k < t->ngat + t->nsct && !why; k++)
        why = overlaps_reads(t, scattered_range(t, k));
    return why;
}

// QPU q に渡すユニフォーム（cc/omp_qpu.inc が読む順）
static void fill_uniforms(uint32_t *u, const Target *t, int q, int nqpu, long long blocks, long long lb, long long inner,
                          uint32_t (*part)[TARGET_MAX_QPUS][16], const uint32_t *dummy)
{
    long long first = 16LL * q;
    *u++ = (uint32_t)((blocks - q + nqpu - 1) / nqpu);
    *u++ = (uint32_t)nqpu * 64;
    *u++ = (uint32_t)(inner ? first : lb + first);
    *u++ = (uint32_t)nqpu * 16;
    *u++ = (uint32_t)inner;
    *u++ = (uint32_t)(inner ? lb : 0);
    for (int j = 0; j < t->narr; j++)
        *u++ = bus_addr((char *)t->arr[j] + (t->base + first) * 4);
    for (int k = 0; k < t->nsc; k++)
        memcpy(u++, t->sc[k], 4);
    for (int r = 0; r < t->nred; r++)
        *u++ = bus_addr(part[r][q]);
    for (int k = 0; k < t->ngat + t->nsct; k++)
        *u++ = bus_addr(t->scat[3 * k]);
    if (t->nsct)
        *u++ = bus_addr(dummy);
}

// GPU で動かす。動かせなければ理由を返す（*done は 0 のまま）。done は外側の繰り返しの数
static const char *target_gpu(const uint32_t *code, unsigned info, unsigned shape, unsigned red, long long lb,
                              long long ub, long long inner, void **args, long long *done, int *nqpu_out)
{
    Target t = {.ncode = (int)(info & 0xffff), .narr = (int)(info >> 16 & 0xf), .nred = (int)(info >> 20 & 0xf),
                .nsc = (int)(info >> 24 & 0xff), .ngat = (int)(shape >> 26 & 0xf), .nsct = (int)(shape >> 30 & 3),
                .written = shape & 0xff, .tmu = red >> 16 & 0xff, .red = red, .arr = args};
    t.sc = t.arr + t.narr;
    t.redv = t.sc + t.nsc;
    t.scat = t.redv + t.nred;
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
    if (6 + t.narr + t.nsc + t.nred + t.ngat + t.nsct + (t.nsct > 0) > TARGET_MAX_UNIF)
        return "too many arrays and variables";
    t.base = lb * w;
    t.bytes = (size_t)blocks * 64;
    const char *why = check_arrays(&t);
    if (why)
        return why;
    if (atomic_flag_test_and_set(&target_busy))
        return "the GPU is busy (another target)";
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
    for (int q = 0; q < nqpu; q++) {
        fill_uniforms(unif[q], &t, q, nqpu, blocks, lb, inner, part, dummy);
        ua[q] = bus_addr(unif[q]);
    }
    // ARM のキャッシュ: 渡す前にすべて書き出し、終わったら GPU が書いたものを読み直す
    for (int j = 0; j < t.narr; j++)
        flush_range(array_range(&t, j));
    for (int k = 0; k < t.ngat + t.nsct; k++)
        flush_range(scattered_range(&t, k));
    cache_flush(dummy, sizeof dummy);
    cache_flush(code, (size_t)t.ncode * 8);
    cache_flush(unif, sizeof unif);
    cache_flush(part, sizeof part);
    int r = qpu_execute(bus_addr(code), ua, nqpu, 60000);
    for (int j = 0; j < t.narr; j++)
        if (t.written >> j & 1)
            flush_range(array_range(&t, j));
    for (int k = t.ngat; k < t.ngat + t.nsct; k++)
        flush_range(scattered_range(&t, k));
    cache_flush(part, sizeof part);
    atomic_flag_clear(&target_busy);
    if (r < 0) {
        // 途中まで書いたかもしれないので、CPU でやり直すと答えが変わりうる（a[i] = a[i] * 2 など）。止める
        fprintf(stderr, "omp target: the GPU did not finish in 60 s\n");
        exit(1);
    }
    for (int k = 0; k < t.nred; k++)
        fold_reduction(t.redv[k], t.red >> (4 * k) & 0xf, &part[k][0][0], nqpu * 16);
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
