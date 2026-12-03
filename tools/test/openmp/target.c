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
static int sd[N], qs[N], rs[N], eqs[N], ers[N];
static unsigned ud[N], qu[N], ru[N], equ[N], eru[N];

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
        // 割る数: 大きさがいろいろ（1 ビット〜32 ビット）、符号もいろいろ。0 と INT_MIN / -1 は避ける
        unsigned h = (unsigned)i * 2246822519u + 3266489917u, sh = (unsigned)i * 7u % 32u;
        ud[i] = (h >> sh) | 1u;
        int d = (int)(h >> sh) | 1;
        if (i % 3 == 0)
            d = -d;
        if (d == -1)
            d = 3;
        sd[i] = d;
    }
    k[5] = INT32_MIN;
    k[6] = INT32_MAX;
    u[7] = 0xffffffffu;
    ud[8] = 0x80000000u;
    ud[9] = 0xffffff7fu;
    sd[10] = INT32_MIN;
    sd[11] = INT32_MIN;
    k[11] = INT32_MIN;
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
    for (int i = 0; i < N; i++)
        eu[i] = u[i];
#pragma omp target teams distribute parallel for
    for (int i = 0; i < N; i++) {
        c[i] = ((k[i] << 3) ^ (k[i] >> 2)) + i * 4 - off;
        u[i] = (u[i] >> 5) | (u[i] << 27);
    }
    for (int i = 0; i < N; i++) {
        ec[i] = ((k[i] << 3) ^ (k[i] >> 2)) + i * 4 - off;
        eu[i] = (eu[i] >> 5) | (eu[i] << 27);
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

    // 8. if・else・?:・比較・&&・||・!（段階 4）
#pragma omp target teams distribute parallel for
    for (int i = 0; i < N; i++) {
        int v = k[i];
        if (a[i] < 0.0f && !(v & 1))
            c[i] = v >> 3;
        else if (a[i] >= 100.0f || u[i] < 1000000000u)
            c[i] = -v;
        else
            c[i] = i == 77 ? 5 : (a[i] > b[i]) + (k[i] <= off) * 2;
        y[i] = a[i] != b[i] ? a[i] - b[i] : 1.0f;
    }
    for (int i = 0; i < N; i++) {
        int v = k[i];
        if (a[i] < 0.0f && !(v & 1))
            ec[i] = v >> 3;
        else if (a[i] >= 100.0f || u[i] < 1000000000u)
            ec[i] = -v;
        else
            ec[i] = i == 77 ? 5 : (a[i] > b[i]) + (k[i] <= off) * 2;
        ey[i] = a[i] != b[i] ? a[i] - b[i] : 1.0f;
    }
    check_i("if", c, ec, 0, N);
    check_f("cond", y, ey, NULL, 0, N);

    // 9. 要素ごとに回数の違うループ、break・continue、while・do
#pragma omp target teams distribute parallel for
    for (int i = 0; i < N; i++) {
        int n = 0, s2 = 0;
        for (int j = 0; j < (i & 63); j++) {
            if (j == 50)
                break;
            if (j & 1)
                continue;
            n += j;
        }
        int x = i;
        while (x > 1 && s2 < 100) {
            x = (x & 1) ? x * 2 + x + 1 : x >> 1;   // 3x + 1（* 2 + x）
            s2++;
        }
        int d = 0;
        do
            d++;
        while (d < (i & 3));
        c[i] = n * 1024 + s2 * 4 + d;
    }
    for (int i = 0; i < N; i++) {
        int n = 0, s2 = 0;
        for (int j = 0; j < (i & 63); j++) {
            if (j == 50)
                break;
            if (j & 1)
                continue;
            n += j;
        }
        int x = i;
        while (x > 1 && s2 < 100) {
            x = (x & 1) ? x * 2 + x + 1 : x >> 1;
            s2++;
        }
        int d = 0;
        do
            d++;
        while (d < (i & 3));
        ec[i] = n * 1024 + s2 * 4 + d;
    }
    check_i("loops", c, ec, 0, N);

    // 10. reduction（+ の int、max・min、& ^、float の +）と private
    {
        int isum = 7, imax = -5, imin = 1 << 30, iand = -1, ixor = 0, t;
        float fsum = 0.5f;
#pragma omp target teams distribute parallel for reduction(+ : isum, fsum) reduction(max : imax) \
    reduction(min : imin) reduction(& : iand) private(t)
        for (int i = 0; i < N; i++) {
            t = k[i] >> 8;
            isum += t & 1023;
            imax = t > imax ? t : imax;
            if (t < imin)
                imin = t;
            fsum += (float)(i & 255) * 0.25f;
        }
#pragma omp target teams distribute parallel for reduction(^ : ixor) reduction(& : iand)
        for (int i = 0; i < N; i++) {
            ixor ^= k[i];
            iand &= k[i] | 0x10000;
        }
        int esum = 7, emax = -5, emin = 1 << 30, eand = -1, exor = 0;
        double efsum = 0.5;
        for (int i = 0; i < N; i++) {
            int tt = k[i] >> 8;
            esum += tt & 1023;
            emax = tt > emax ? tt : emax;
            emin = tt < emin ? tt : emin;
            efsum += (float)(i & 255) * 0.25f;
            exor ^= k[i];
            eand &= k[i] | 0x10000;
        }
        int ok = isum == esum && imax == emax && imin == emin && iand == eand && ixor == exor &&
                 fabs(fsum - efsum) < efsum * 1e-5;
        if (ok)
            printf("case reduction ok\n");
        else
            printf("case reduction NG: %d %d %d %d %d %.1f, want %d %d %d %d %d %.1f\n", isum, imax, imin, iand, ixor,
                   (double)fsum, esum, emax, emin, eand, exor, efsum);
    }

    // 11. collapse(2) の y * W + x（マンデルブロ集合の形）、添字に外の変数を足す
    {
        enum { W = 100, H = 1000 };   // W は 16 の倍数でない
        int base = 3;
        static int img[W * H + 3], eimg[W * H + 3];
#pragma omp target teams distribute parallel for collapse(2)
        for (int yy = 0; yy < H; yy++)
            for (int xx = 0; xx < W; xx++) {
                float cx = -2.0f + (float)xx * 0.03f, cy = -1.5f + (float)yy * 0.003f;
                float zx = 0.0f, zy = 0.0f;
                int n = 0;
                while (n < 64 && zx * zx + zy * zy < 4.0f) {
                    float t = zx * zx - zy * zy + cx;
                    zy = 2.0f * zx * zy + cy;
                    zx = t;
                    n++;
                }
                img[yy * W + xx + base] = (n << 20) | (yy << 7) | xx;
            }
        int differ = 0, bad = -1;
        for (int yy = 0; yy < H; yy++)
            for (int xx = 0; xx < W; xx++) {
                float cx = -2.0f + (float)xx * 0.03f, cy = -1.5f + (float)yy * 0.003f;
                float zx = 0.0f, zy = 0.0f;
                int n = 0;
                while (n < 64 && zx * zx + zy * zy < 4.0f) {
                    float t = zx * zx - zy * zy + cx;
                    zy = 2.0f * zx * zy + cy;
                    zx = t;
                    n++;
                }
                eimg[yy * W + xx + base] = (n << 20) | (yy << 7) | xx;
            }
        for (int i = base; i < W * H + base; i++) {
            if ((img[i] & 0xfffff) != (eimg[i] & 0xfffff) && bad < 0)
                bad = i;
            differ += img[i] != eimg[i];
        }
        // 繰り返しの数は、float の丸めの違いで境界の少しの画素だけ変わりうる
        if (bad < 0 && differ < W * H / 50)
            printf("case collapse ok\n");
        else
            printf("case collapse NG at %d (%d differ)\n", bad, differ);
        if (differ)
            fprintf(stderr, "  collapse: %d of %d pixels differ from the CPU\n", differ, W * H);
    }

    // 12. float の割り算・sqrtf・fabsf・fminf・fmaxf（段階 5。GPU は SFU の近い値を 1 回直す）
#pragma omp target teams distribute parallel for
    for (int i = 0; i < N; i++) {
        float d = b[i] + 0.75f;
        y[i] = a[i] / d + sqrtf(fabsf(a[i])) - a[i] / 8.0f;
        z[i] = fminf(a[i], b[i]) * fmaxf(b[i], 3.0f) + sqrtf((float)(i & 7));
    }
    for (int i = 0; i < N; i++) {
        float d = b[i] + 0.75f;
        ey[i] = a[i] / d + sqrtf(fabsf(a[i])) - a[i] / 8.0f;
        ez[i] = fminf(a[i], b[i]) * fmaxf(b[i], 3.0f) + sqrtf((float)(i & 7));
        ref[i] = fabsf(a[i] / d) + sqrtf(fabsf(a[i])) + fabsf(a[i] / 8.0f);
    }
    check_f("div-sqrt", y, ey, ref, 0, N);
    for (int i = 0; i < N; i++)
        ref[i] = fabsf(fminf(a[i], b[i]) * fmaxf(b[i], 3.0f)) + 3.0f;
    check_f("min-max", z, ez, ref, 0, N);

    // 13. ばらばらの番地からの読み出し（段階 3。TMU）: 外の配列、map を付けたポインタ、if の中、逆の順
    {
        float *p = malloc(N * sizeof(float));
        for (int i = 0; i < N; i++)
            p[i] = (float)(i % 1000) * 0.5f;
#pragma omp target teams distribute parallel for map(to : p[0 : N])
        for (int i = 0; i < N; i++) {
            int j = (k[i] >> 4) & 65535;
            float v = a[j] * 2.0f + b[(i * 8) & 32767];
            if (k[i] & 1)
                v += p[N - 1 - i];
            y[i] = v;
            c[i] = k[j & 1023] ^ i;
        }
        for (int i = 0; i < N; i++) {
            int j = (k[i] >> 4) & 65535;
            float v = a[j] * 2.0f + b[(i * 8) & 32767];
            ref[i] = fabsf(v);
            if (k[i] & 1)
                v += p[N - 1 - i];
            ey[i] = v;
            ref[i] += fabsf(p[N - 1 - i]);
            ec[i] = k[j & 1023] ^ i;
        }
        check_f("gather", y, ey, ref, 0, N);
        check_i("gather-int", c, ec, 0, N);
        free(p);
    }

    // 14. int・unsigned の掛け算・割り算・余り（割る数が変数と定数）
#pragma omp target teams distribute parallel for
    for (int i = 0; i < N; i++) {
        qs[i] = k[i] / sd[i];
        rs[i] = k[i] % sd[i] + k[i] * sd[i];
        c[i] = k[i] / 7 + k[i] % -5 + k[i] / 8 + k[i] % 8 + k[i] / -8 + k[i] * 1000003 + k[i] / INT32_MIN;
    }
#pragma omp target teams distribute parallel for
    for (int i = 0; i < N; i++) {
        qu[i] = u[i] / ud[i] + u[i] / 0x90000000u;
        ru[i] = u[i] % ud[i] ^ u[i] * ud[i];
    }
    for (int i = 0; i < N; i++) {
        eqs[i] = k[i] / sd[i];
        ers[i] = k[i] % sd[i] + k[i] * sd[i];
        equ[i] = u[i] / ud[i] + u[i] / 0x90000000u;
        eru[i] = u[i] % ud[i] ^ u[i] * ud[i];
        ec[i] = k[i] / 7 + k[i] % -5 + k[i] / 8 + k[i] % 8 + k[i] / -8 + k[i] * 1000003 + k[i] / INT32_MIN;
    }
    check_i("int-div", qs, eqs, 0, N);
    check_i("int-rem-mul", rs, ers, 0, N);
    check_i("unsigned-div", (int *)qu, (int *)equ, 0, N);
    check_i("unsigned-rem-mul", (int *)ru, (int *)eru, 0, N);
    check_i("int-div-const", c, ec, 0, N);

    // 16. unsigned と float の変換（2^31 以上も。C と同じく近いほうへ丸め、0 の方向へ切り捨て）
#pragma omp target teams distribute parallel for
    for (int i = 0; i < N; i++) {
        y[i] = (float)u[i];
        z[i] = (float)k[i];
        qu[i] = (unsigned)(float)ud[i];
        ru[i] = (unsigned)(fabsf(a[i]) * 4.0f) + (unsigned)(float)((u[i] | 0x80000000u) & 0xffffff7fu);
    }
    for (int i = 0; i < N; i++) {
        ey[i] = (float)u[i];
        ez[i] = (float)k[i];
        equ[i] = (unsigned)(float)ud[i];
        eru[i] = (unsigned)(fabsf(a[i]) * 4.0f) + (unsigned)(float)((u[i] | 0x80000000u) & 0xffffff7fu);
    }
    check_i("unsigned-to-float", (int *)y, (int *)ey, 0, N);
    check_i("int-to-float", (int *)z, (int *)ez, 0, N);
    check_i("float-to-unsigned", (int *)qu, (int *)equ, 0, N);
    check_i("float-to-unsigned2", (int *)ru, (int *)eru, 0, N);

    // 15. ばらばらの番地への書き込み（P[添字] = v）: 外の配列（置き換え。N は素数なので i * 7919 % N は並べ替え）、
    // map を付けたポインタ、if の中（書かない要素は前の値のまま）
    {
        float *q = calloc(N, sizeof(float)), *eq = calloc(N, sizeof(float));
#pragma omp target teams distribute parallel for map(tofrom : q[0 : N])
        for (int i = 0; i < N; i++) {
            int j = i * 7919 % N;
            c[j] = k[i] ^ i;
            if (k[i] & 2)
                q[(N - 1 - i + 17) % N] = a[i] * 0.5f;
        }
        for (int i = 0; i < N; i++) {
            int j = i * 7919 % N;
            ec[j] = k[i] ^ i;
            if (k[i] & 2)
                eq[(N - 1 - i + 17) % N] = a[i] * 0.5f;
        }
        check_i("scatter", c, ec, 0, N);
        // 16 個ずつ続いた番地（1 回の DMA で書く）と、逆の順の塊が混ざったもの
        int *idx = malloc(N * sizeof(int));
        for (int i = 0; i < N; i++)
            idx[i] = i / 16 % 3 == 0 && i < N - 32 ? i ^ 15 : i;
#pragma omp target teams distribute parallel for map(to : idx[0 : N])
        for (int i = 0; i < N; i++)
            c[idx[i]] = k[i] * 3 + 1;
        for (int i = 0; i < N; i++)
            ec[idx[i]] = k[i] * 3 + 1;
        check_i("scatter-run", c, ec, 0, N);
        free(idx);
        check_f("scatter-if", q, eq, NULL, 0, N);
        free(q);
        free(eq);
    }

    // 7. GPU に出せないループ（関数の呼び出し）は CPU で動く（MANDATORY でなければ）
    if (!(argc > 1 && !strcmp(argv[1], "gpu"))) {
#pragma omp target teams distribute parallel for
        for (int i = 0; i < N; i++)
            c[i] = abs(k[i]);
        for (int i = 0; i < N; i++)
            ec[i] = abs(k[i]);
        check_i("cpu-only", c, ec, 0, N);
    }
    printf("done\n");
    return 0;
}
