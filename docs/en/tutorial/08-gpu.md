# 8. Computing on the GPU

[日本語](../../tutorial/08-gpu.md) | English

Besides the CPU, the Zero 2 W has a GPU (VideoCore IV). Inside the GPU there are 12 small processing units (QPUs), each of which computes 16 numbers at once. In this chapter you add one line to a C for loop and hand the calculation to the GPU.

Parts: none.

## 8.1 The Mandelbrot set

`mandel.c` computes a 640×480 image of the Mandelbrot set. For each pixel, starting from the point c, it repeats "z = z × z + c" and counts how many times it takes to get further than 2 away (at most 256). Pixels can be computed independently, so the work is easy to split across many processing units.

```c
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
```

As in chapter 7, run it with `-fopenmp`.

```
/root/tut> run -fopenmp mandel.c
                                                   .
                                                   ....
                                                ++.+#+++
                                               ..+#####..
                                        .+++.+#############...+.+.
                                      ...#####################+..
                       ...   ..     ..+#########################+++
                        ..#######+...############################+.
                    +...+###########+############################.
      ########################################################..
...
640x480: 23.6 ms
wrote mandel.pgm
```

Running the same program without the GPU (`OMP_TARGET_OFFLOAD=DISABLED`), and without `-fopenmp`, gives this.

| How it ran | Time |
|---|---|
| GPU (12 QPUs) | 23.6 ms |
| CPU, 3 cores (`OMP_TARGET_OFFLOAD=DISABLED run -fopenmp mandel.c`) | 338 ms |
| CPU, 1 core (`run mandel.c`) | 499 ms |

The GPU was 14 times faster than 3 CPU cores.

`mandel.pgm` is a grayscale image file. Open it from your PC through sshfs (chapter 0) and you will see the familiar shape.

## 8.2 #pragma omp target

- `#pragma omp target` is a marker meaning "this calculation may run on a computing device outside the CPU". It is part of the OpenMP standard and is written the same way with GCC and clang.
- `teams distribute parallel for` means splitting the iterations and running them at the same time. `collapse(2)` splits the double for over y and x as one.
- `map(from : out[0 : W * H])` means "the device writes W × H elements of out from index 0; bring them back when it is done". Arrays that are only read use `map(to : …)`.

Monocs decides whether to use the GPU. It runs on the CPU (3 cores) if there are few iterations (fewer than 8192; with collapse, the count includes the inner loop), if there are many reads and writes compared to calculations, or if something is written in a way the GPU cannot run. The environment variable `MONOCS_OMP_REPORT=1` shows where it ran.

```
/root/tut> MONOCS_OMP_REPORT=1 run -fopenmp mandel.c
omp target mandel.c:16: GPU 480 of 480 iterations on 12 QPUs (23.611 ms)
...
```

To decide never to use the GPU, set `OMP_TARGET_OFFLOAD=DISABLED`.

## 8.3 What the GPU can run

The GPU can run a loop when it uses only the following:

- `int`, `unsigned` and `float` arithmetic (`+ - * / %`, comparisons, bit operations), `sqrtf`, `fabsf`, `fminf`, `fmaxf`
- `if`, `?:`, `for`, `while`, `break`, `continue`
- Reading and writing arrays, reading variables outside the loop, `reduction` (sums and so on)

With `double`, function calls (other than the above), `printf` and the like, it runs on the CPU (it is not an error).

Be careful: the GPU's `float` rounds very slightly differently from the CPU (the last digit can be off by one per operation). In the Mandelbrot set, about 0.3% of the pixels near the boundary get a different count from the CPU. Run calculations that need exactly the same values on the CPU.

## 8.4 Try it

- Set `MAXIT` to 1024 and compare the GPU and CPU times.
- Change the center and width to zoom in on part of the boundary (`x0`, `y0`, `dx`, `dy`; for example x0 = -0.75, y0 = 0.1, width 0.05).
- Make a color image instead of grayscale, coloring by the count (PPM instead of PGM: `P6`, 3 bytes per pixel).

## Summary

- A for with `#pragma omp target …` runs on the GPU or the CPU, as Monocs chooses (`-fopenmp`).
- The GPU suits calculations that do the same thing independently at many points: `float` and `int` arithmetic, with if and loops.
- `MONOCS_OMP_REPORT=1` shows where it ran.

Next is [9. A program with a screen](09-curses.md).
