// Chapter 8: computing the Mandelbrot set on the GPU (run -fopenmp mandel.c)
// With #pragma omp target on the for, Monocs chooses the GPU or the CPU to run it.
// The result goes to a character picture and the image file mandel.pgm (opens in an image viewer on a PC)
#include <omp.h>
#include <stdio.h>

#define W 640
#define H 480
#define MAXIT 256

static int img[W * H];

static void mandel(int *out)
{
    const float x0 = -2.2f, y0 = -1.2f, dx = 3.2f / W, dy = 2.4f / H;
#pragma omp target teams distribute parallel for collapse(2) map(from : out[0 : W * H])
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float cx = x0 + (float)x * dx, cy = y0 + (float)y * dy;
            float zx = 0.0f, zy = 0.0f;
            int n = 0;
            while (n < MAXIT && zx * zx + zy * zy < 4.0f) {     // repeat z = z * z + c until it gets further than 2 away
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
    double t0 = omp_get_wtime();
    mandel(img);
    double t1 = omp_get_wtime();

    for (int y = 0; y < H; y += 24) {          // character picture (one character per 24 × 8 pixels)
        for (int x = 0; x < W; x += 8) {
            int n = img[y * W + x];
            putchar(n >= MAXIT ? '#' : n > 20 ? '+' : n > 8 ? '.' : ' ');
        }
        putchar('\n');
    }
    printf("%dx%d: %.1f ms\n", W, H, (t1 - t0) * 1e3);

    FILE *f = fopen("mandel.pgm", "wb");       // grayscale image (PGM); points that never escaped are black
    if (f) {
        fprintf(f, "P5\n%d %d\n255\n", W, H);
        for (int i = 0; i < W * H; i++)
            fputc(img[i] >= MAXIT ? 0 : 255 - (img[i] * 8 > 255 ? 255 : img[i] * 8), f);
        fclose(f);
        printf("wrote mandel.pgm\n");
    }
    return 0;
}
