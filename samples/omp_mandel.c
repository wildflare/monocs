// マンデルブロ集合を OpenMP の target で計算する例（run -fopenmp /usr/share/samples/omp_mandel.c）。
// 同じ C のループを、Monocs が GPU（QPU 12 個）で動かし、OMP_TARGET_OFFLOAD=DISABLED で CPU（3 コア）でも動かして比べる。
// アセンブリは書かない。ほかのハードウェア・Linux の GCC（gcc -fopenmp）でも、そのまま CPU で動く。
#include <omp.h>
#include <stdio.h>
#include <stdlib.h>

#define W 640
#define H 480
#define MAXIT 256

static int img[W * H], ref[W * H];

static void mandel(int *out, float x0, float y0, float dx, float dy)
{
#pragma omp target teams distribute parallel for collapse(2) map(from : out[0 : W * H])
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float cx = x0 + (float)x * dx, cy = y0 + (float)y * dy;
            float zx = 0.0f, zy = 0.0f;
            int n = 0;
            while (n < MAXIT && zx * zx + zy * zy < 4.0f) {
                float t = zx * zx - zy * zy + cx;
                zy = 2.0f * zx * zy + cy;
                zx = t;
                n++;
            }
            out[y * W + x] = n;
        }
}

int main(void)
{
    const float x0 = -2.2f, y0 = -1.2f, dx = 3.2f / W, dy = 2.4f / H;
    double t0 = omp_get_wtime();
    mandel(img, x0, y0, dx, dy);            // Monocs が GPU か CPU かを選ぶ（この大きさなら GPU）
    double t1 = omp_get_wtime();
    setenv("OMP_TARGET_OFFLOAD", "DISABLED", 1);
    mandel(ref, x0, y0, dx, dy);            // いつも CPU
    double t2 = omp_get_wtime();
    int differ = 0;
    for (int i = 0; i < W * H; i++)
        differ += img[i] != ref[i];
    for (int y = 0; y < H; y += 24) {
        for (int x = 0; x < W; x += 8) {
            int n = img[y * W + x];
            putchar(n >= MAXIT ? '#' : n > 20 ? '+' : n > 8 ? '.' : ' ');
        }
        putchar('\n');
    }
    printf("%dx%d, up to %d iterations: target %.1f ms, CPU %.1f ms (%.1fx); %d of %d pixels differ\n", W, H, MAXIT,
           (t1 - t0) * 1e3, (t2 - t1) * 1e3, (t2 - t1) / (t1 - t0), differ, W * H);
    // 違うのは、GPU の float の丸めが CPU と少し違うため（境界の画素の繰り返しの数）
    return 0;
}
