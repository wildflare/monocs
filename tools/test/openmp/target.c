// #pragma omp target のループを GPU（QPU）で動かした結果を、同じ式の CPU のループと比べる（2026-12-04）。
//   ./target        どちらで動いてもよい（Linux・QEMU は CPU）
//   ./target gpu    OMP_TARGET_OFFLOAD=MANDATORY（GPU で動かせなければ止まる。実機用）
//   ./target bench  速さを比べる（GPU と、OMP_TARGET_OFFLOAD=DISABLED の CPU）
// 標準出力は「case 名前 ok」の並び（Linux と同じになる）。QPU の float の演算は正しく丸めない（1 回で約 1 ulp ずれる。
// 実機で測った）ので、float の結果は「途中の値の大きさ（ref）と結果の大きいほう」の約 4 ulp まで許し、違いの数は標準エラーへ。
#include <math.h>
#include <omp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define N 100003

static float a[N], b[N], y[N], z[N], ey[N], ez[N], ref[N];
static int k[N], c[N], ec[N];
static unsigned u[N], eu[N];

static int ulps(float x, float e)
{
    if (x == e)
        return 0;
    int32_t ix, ie;
    memcpy(&ix, &x, 4);
    memcpy(&ie, &e, 4);
    if ((ix < 0) != (ie < 0))
        return 1 << 30;
    long long d = (long long)ix - ie;
    return d < 0 ? (int)-d : (int)d;
}

static void check_f(const char *name, const float *got, const float *want, const float *ref, int lo, int hi)
{
    int bad = -1, inexact = 0, maxu = 0;
    for (int i = lo; i < hi; i++) {
        int d = ulps(got[i], want[i]);
        if (d)
            inexact++;
        if (d > maxu)
            maxu = d;
        float r = ref ? ref[i] : 0.0f, m = fabsf(want[i]) > r ? fabsf(want[i]) : r;
        if (fabsf(got[i] - want[i]) > m * 4.8e-7f && bad < 0)
            bad = i;
    }
    if (bad >= 0)
        printf("case %s NG at %d: %.9g, want %.9g\n", name, bad, (double)got[bad], (double)want[bad]);
    else
        printf("case %s ok\n", name);
    if (inexact)
        fprintf(stderr, "  %s: %d values differ from the CPU (up to %d ulp of the result)\n", name, inexact, maxu);
}

static void check_i(const char *name, const int *got, const int *want, int lo, int hi)
{
    for (int i = lo; i < hi; i++)
        if (got[i] != want[i]) {
            printf("case %s NG at %d: %d, want %d\n", name, i, got[i], want[i]);
            return;
        }
    printf("case %s ok\n", name);
}

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static void bench(void)
{
    enum { M = 1 << 20 };
    float *x = malloc(M * sizeof(float)), *r = malloc(M * sizeof(float));
    for (int i = 0; i < M; i++)
        x[i] = (float)i / M;
    for (int mode = 0; mode < 2; mode++) {
        setenv("OMP_TARGET_OFFLOAD", mode ? "DISABLED" : "DEFAULT", 1);
        for (int rep = 0; rep < 2; rep++) {
            double t0 = now();
#pragma omp target teams distribute parallel for
            for (int i = 0; i < M; i++)
                r[i] = x[i] * 2.0f + 1.0f;
            double t1 = now();
#pragma omp target teams distribute parallel for
            for (int i = 0; i < M; i++) {
                float t = x[i];
                float p = ((((((t * 0.1f + 0.2f) * t + 0.3f) * t + 0.4f) * t + 0.5f) * t + 0.6f) * t + 0.7f) * t;
                float q = ((((((p * 0.7f - 0.6f) * p + 0.5f) * p - 0.4f) * p + 0.3f) * p - 0.2f) * p + 0.1f) * p;
                r[i] = p * q + t;
            }
            double t2 = now();
            printf("%s: x*2+1 %.2f ms, polynomial (28 ops) %.2f ms (2^20 floats)\n", mode ? "CPU (3 cores)" : "GPU",
                   (t1 - t0) * 1e3, (t2 - t1) * 1e3);
        }
    }
    // 小さなループの手間（どこから GPU が得か）
    setenv("OMP_TARGET_OFFLOAD", "MANDATORY", 1);
    for (int n = 256; n <= M; n *= 4) {
        double best[2] = {1e9, 1e9};
        for (int mode = 0; mode < 2; mode++) {
            setenv("OMP_TARGET_OFFLOAD", mode ? "DISABLED" : "MANDATORY", 1);
            for (int rep = 0; rep < 3; rep++) {
                double t0 = now();
#pragma omp target teams distribute parallel for
                for (int i = 0; i < n; i++) {
                    float t = x[i];
                    r[i] = ((t * 0.1f + 0.2f) * t + 0.3f) * t + 0.4f;
                }
                double t = now() - t0;
                if (t < best[mode])
                    best[mode] = t;
            }
        }
        printf("n=%7d: GPU %.3f ms, CPU %.3f ms\n", n, best[0] * 1e3, best[1] * 1e3);
    }
    free(x);
    free(r);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "bench")) {
        bench();
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "gpu"))
        setenv("OMP_TARGET_OFFLOAD", "MANDATORY", 1);
    for (int i = 0; i < N; i++) {
        a[i] = (float)i * 0.37f - 1000.0f;
        b[i] = (float)(i % 101) * 1.5f;
        k[i] = i * 7919 - 40000000;
        u[i] = (unsigned)i * 2654435761u;
    }
    float s = 1.25f;
    int off = 12345;

    // 1. float の積和、外の変数
#pragma omp target teams distribute parallel for map(to : a, b) map(from : y)
    for (int i = 0; i < N; i++)
        y[i] = a[i] * s + b[i];
    for (int i = 0; i < N; i++) {
        ey[i] = a[i] * s + b[i];
        ref[i] = fabsf(a[i] * s) + fabsf(b[i]);
    }
    check_f("fma", y, ey, ref, 0, N);

    // 2. 16 の倍数でない始まりと数、定数
    memset(y, 0, sizeof y);
#pragma omp target teams distribute parallel for
    for (int i = 5; i < N - 2; i++)
        y[i] = a[i] * 3.0f - 1.0f;
    for (int i = 0; i < N; i++)
        ey[i] = i >= 5 && i < N - 2 ? a[i] * 3.0f - 1.0f : 0.0f;
    check_f("offset", y, ey, NULL, 0, N);

    // 3. int の演算（シフト、xor、i そのもの、2 のべき乗の掛け算）と unsigned
#pragma omp target teams distribute parallel for
    for (int i = 0; i < N; i++) {
        c[i] = ((k[i] << 3) ^ (k[i] >> 2)) + i * 4 - off;
        u[i] = (u[i] >> 5) | (u[i] << 27);
    }
    for (int i = 0; i < N; i++) {
        ec[i] = ((k[i] << 3) ^ (k[i] >> 2)) + i * 4 - off;
        eu[i] = (((unsigned)i * 2654435761u) >> 5) | (((unsigned)i * 2654435761u) << 27);
    }
    check_i("int", c, ec, 0, N);
    check_i("unsigned", (int *)u, (int *)eu, 0, N);

    // 4. 変換（float → int は 0 の向きに切り捨て）、i を float に
#pragma omp target teams distribute parallel for
    for (int i = 0; i < N; i++) {
        c[i] = (int)(a[i] * 0.5f);
        y[i] = (float)k[i] + (float)i * 0.25f;
    }
    for (int i = 0; i < N; i++) {
        ec[i] = (int)(a[i] * 0.5f);
        ey[i] = (float)k[i] + (float)i * 0.25f;
        ref[i] = fabsf((float)k[i]) + (float)i * 0.25f;
    }
    check_i("ftoi", c, ec, 0, N);
    check_f("itof", y, ey, ref, 0, N);

    // 5. 同じ配列を読んで書く、単項の -、本体の変数、2 つの配列に書く
    memcpy(y, a, sizeof y);
#pragma omp target teams distribute parallel for
    for (int i = 0; i < N; i++) {
        float t = y[i] + 1.0f;
        y[i] = -(t * t);
        z[i] = t;
    }
    for (int i = 0; i < N; i++) {
        float t = a[i] + 1.0f;
        ey[i] = -(t * t);
        ez[i] = t;
    }
    check_f("inplace", y, ey, NULL, 0, N);
    check_f("two-outputs", z, ez, NULL, 0, N);

    // 6. malloc の配列、double の定数を float の式に（double で計算して float に丸めても同じ）、複合代入
    float *p = malloc(N * sizeof(float)), *q = malloc(N * sizeof(float));
    for (int i = 0; i < N; i++)
        p[i] = a[i], q[i] = 1.0f;
#pragma omp target teams distribute parallel for
    for (int i = 0; i < N; i++) {
        q[i] += (float)(p[i] * 0.5);
        q[i] *= 2.0f;
    }
    for (int i = 0; i < N; i++) {
        float t = 1.0f;
        t += (float)(p[i] * 0.5);
        t *= 2.0f;
        ey[i] = t;
        ref[i] = 2.0f * (fabsf(p[i] * 0.5f) + 1.0f);
    }
    check_f("malloc", q, ey, ref, 0, N);
    free(p);
    free(q);

    // 7. GPU に出せないループ（割り算）は CPU で動く（MANDATORY でなければ）
    if (!(argc > 1 && !strcmp(argv[1], "gpu"))) {
#pragma omp target teams distribute parallel for
        for (int i = 0; i < N; i++)
            y[i] = a[i] / 4.0f;
        for (int i = 0; i < N; i++)
            ey[i] = a[i] / 4.0f;
        check_f("cpu-only", y, ey, NULL, 0, N);
    }
    printf("done\n");
    return 0;
}
