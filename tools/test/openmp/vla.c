// 可変長配列を並列の中で使う（前は slimcc が落ちた。2026-12-23）。GCC と同じ出力か
#include <omp.h>
#include <stdio.h>

static int one(int n)                       // 1 次元、sizeof も
{
    int a[n], size = 0;
#pragma omp parallel for
    for (int i = 0; i < n; i++)
        a[i] = i * i;
#pragma omp parallel
#pragma omp single
    size = (int)(sizeof(a) / sizeof(a[0]));
    int s = 0;
#pragma omp parallel for reduction(+ : s)
    for (int i = 0; i < size; i++)
        s += a[i];
    return s;
}

static double two(int h, int w)             // 2 次元、内側の配列だけを渡す
{
    double m[h][w], v[w];
#pragma omp parallel for collapse(2)
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            m[y][x] = y * 10 + x;
#pragma omp parallel for
    for (int x = 0; x < w; x++) {
        double *col = &v[x], (*p)[w] = m;
        *col = 0;
        for (int y = 0; y < h; y++)
            *col += p[y][x] + (double)(sizeof(m[y]) / sizeof(double));
    }
    double s = 0;
    for (int x = 0; x < w; x++)
        s = s * 3 + v[x];
    return s;
}

static long three(int a, int b, int c, long t[a][b][c])    // 引数の 3 次元
{
#pragma omp parallel for
    for (int i = 0; i < a; i++)
        for (int j = 0; j < b; j++)
            for (int k = 0; k < c; k++)
                t[i][j][k] = i * 100 + j * 10 + k;
    long s = 0;
#pragma omp parallel for reduction(+ : s)
    for (int i = 0; i < a; i++)
        s += t[i][b - 1][c - 1] + (long)sizeof(t[0]);
    return s;
}

static int nested(int n)                    // 並列の中の並列、並列の中で作る配列
{
    int g[n][n + 1], total = 0;
#pragma omp parallel num_threads(2)
    {
#pragma omp for
        for (int i = 0; i < n; i++) {
            int row[n + i];
#pragma omp parallel for num_threads(2)
            for (int j = 0; j < n + 1; j++)
                g[i][j] = i * j + (int)(sizeof(g[0]) / sizeof(int));
            for (int j = 0; j < n + i; j++)
                row[j] = j;
#pragma omp critical
            total += row[n + i - 1] + (int)(sizeof(row) / sizeof(int));
        }
    }
    for (int i = 0; i < n; i++)
        for (int j = 0; j <= n; j++)
            total += g[i][j] * (i + 1);
    return total;
}

static float target(int n)                  // target（Monocs では GPU になりうる）
{
    float a[n], b[n];
    for (int i = 0; i < n; i++)
        a[i] = i % 100;
#pragma omp target teams distribute parallel for map(to : a[0 : n]) map(from : b[0 : n])
    for (int i = 0; i < n; i++)
        b[i] = a[i] * 2.0f + 1.0f;
    float s = 0;
    for (int i = 0; i < n; i++)
        s += b[i];
    return s;
}

int main(void)
{
    static long t[4][3][5];
    printf("%d %d\n", one(1), one(1000));
    printf("%g %g\n", two(3, 4), two(20, 7));
    printf("%ld\n", three(4, 3, 5, t));
    printf("%d %d\n", nested(2), nested(9));
    printf("%g\n", target(20000));
    return 0;
}
