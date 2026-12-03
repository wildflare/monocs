// GPU（QPU）でマンデルブロ集合を計算する例（run -lqpu /usr/share/samples/qpu_mandel.c [QPU の数]）。
// 640 × 480 の画素を、12 個の QPU がそれぞれ 16 画素（SIMD の 16 の要素）ずつ計算し、ARM の 1 コアと比べる。
// 計算が多くメモリの読み書きが少ないので、GPU の速さが出る。Zero 2 W のための関数（monocs_qpu.h）で、ほかのハードウェアでは動かない。
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <monocs_qpu.h>

#define W 640
#define H 480
#define MAXIT 256

static const char *src =
    "mov ra0, unif                  # この QPU の最初の行の書き出す先\n"
    "mov ra1, unif                  # 行の数\n"
    "mov rb1, unif                  # 次の行までのバイト数（QPU の数 × 幅 × 4）\n"
    "mov ra2, unif                  # 1 行の 16 画素の塊の数\n"
    "mov rb2, unif                  # x の左端\n"
    "mov ra3, unif                  # 1 画素の x の幅\n"
    "mov rb3, unif                  # この行の y\n"
    "mov ra4, unif                  # 次の行までの y（QPU の数 × 1 画素の y の幅）\n"
    "mov rb4, unif                  # 繰り返しの上限\n"
    "mov r1, qpu_num                # VPM の行（QPU ごとに別）\n"
    "ldi r2, 0x1a00                 # VPM に書く: 横、32 ビット\n"
    "or ra5, r2, r1\n"
    "ldi r2, 0x80904000             # DMA の書き出し: 1 行、16 個、横\n"
    "shl r3, r1, 7\n"
    "or ra6, r2, r3\n"
    "mov r0, elem_num\n"
    "itof r0, r0\n"
    "fmul rb5, r0, ra3              # 要素の番号 × x の幅\n"
    "mov r0, rb2\n"
    "fadd rb8, r0, rb5              # 行の始めの x（要素ごと）\n"
    "ldi r2, 16.0\n"
    "fmul rb6, r2, ra3              # 16 画素分の x\n"
    "row:\n"
    "mov ra7, ra0\n"
    "mov ra13, ra2\n"
    "mov ra8, rb8                   # cx\n"
    "chunk:\n"
    "mov ra9, 0 ; mov rb9, 0        # zx = zy = 0\n"
    "mov ra11, 0                    # 数\n"
    "mov ra12, rb4\n"
    "iter:\n"
    "fmul r0, ra9, ra9              # zx * zx\n"
    "fmul r1, rb9, rb9              # zy * zy\n"
    "fadd r2, r0, r1\n"
    "fsub.setf -, r2, 4.0           # N: まだ中（|z|^2 < 4）\n"
    "brr.allnn -, done              # どの要素も外に出た\n"
    "fmul r3, ra9, rb9\n"
    "fadd r3, r3, r3                # 2 * zx * zy\n"
    "fsub r0, r0, r1                # zx^2 - zy^2\n"
    "fadd.ifn rb9, r3, rb3          # zy = 2 zx zy + cy（中の要素だけ）\n"
    "fadd.ifn ra9, r0, ra8          # zx = zx^2 - zy^2 + cx\n"
    "add.ifn ra11, ra11, 1\n"
    "sub.setf ra12, ra12, 1\n"
    "brr.anynz -, iter\n"
    "nop\n"
    "nop\n"
    "nop\n"
    "done:\n"
    "mov vw_setup, ra5\n"
    "mov vpm, ra11\n"
    "mov vw_setup, ra6\n"
    "mov vw_addr, ra7\n"
    "mov -, vw_wait\n"
    "ldi r0, 64\n"
    "add ra7, ra7, r0\n"
    "fadd ra8, ra8, rb6             # 次の 16 画素\n"
    "sub.setf ra13, ra13, 1\n"
    "brr.anynz -, chunk\n"
    "nop\n"
    "nop\n"
    "nop\n"
    "add ra0, ra0, rb1              # 次の行\n"
    "fadd rb3, rb3, ra4\n"
    "sub.setf ra1, ra1, 1\n"
    "brr.anynz -, row\n"
    "nop\n"
    "nop\n"
    "nop\n"
    "nop ; thrend\n"
    "nop\n"
    "nop\n";

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static const float X0 = -2.2f, Y0 = -1.2f, DX = 3.2f / W, DY = 2.4f / H;

int main(int argc, char **argv)
{
    int nqpu = qpu_open();
    if (nqpu < 0) {
        printf("%s\n", qpu_error());
        return 1;
    }
    if (argc > 1)
        nqpu = atoi(argv[1]);
    if (nqpu < 1 || nqpu > 12 || H % nqpu) {
        printf("the number of QPUs must divide %d (1, 2, 3, 4, 6, 8, 12)\n", H);
        return 1;
    }
    QpuProgram *prog = qpu_assemble(src);
    if (!prog) {
        printf("%s\n", qpu_error());
        return 1;
    }
    int *gpu = qpu_alloc(W * H * sizeof(int));
    int *cpu = malloc(W * H * sizeof(int));
    uint32_t unif[12 * 9];
    for (int q = 0; q < nqpu; q++) {
        uint32_t *u = unif + q * 9;
        u[0] = qpu_bus(gpu + q * W);
        u[1] = H / nqpu;
        u[2] = nqpu * W * 4;
        u[3] = W / 16;
        u[4] = qpu_float(X0);
        u[5] = qpu_float(DX);
        u[6] = qpu_float(Y0 + q * DY);
        u[7] = qpu_float(nqpu * DY);
        u[8] = MAXIT;
    }
    double t0 = now();
    if (qpu_execute(prog, nqpu, unif, 9, 10000) < 0) {
        printf("%s\n", qpu_error());
        return 1;
    }
    double t1 = now();
    // 同じ計算を ARM で（同じ順・同じ float で）
    for (int y = 0; y < H; y++) {
        float cy = Y0 + y * DY;
        for (int x = 0; x < W; x++) {
            float cx = X0 + x * DX, zx = 0, zy = 0;
            int n = 0;
            for (int i = 0; i < MAXIT && zx * zx + zy * zy < 4.0f; i++) {
                float t = zx * zx - zy * zy + cx;
                zy = 2 * zx * zy + cy;
                zx = t;
                n++;
            }
            cpu[y * W + x] = n;
        }
    }
    double t2 = now();
    int differ = 0;
    for (int i = 0; i < W * H; i++)
        differ += gpu[i] != cpu[i];
    for (int y = 0; y < H; y += 24) {
        for (int x = 0; x < W; x += 8) {
            int n = gpu[y * W + x];
            putchar(n >= MAXIT ? '#' : n > 20 ? '+' : n > 8 ? '.' : ' ');
        }
        putchar('\n');
    }
    printf("%dx%d, up to %d iterations: %d QPUs %.1f ms, ARM 1 core %.1f ms (%.1fx); %d of %d pixels differ from ARM\n",
           W, H, MAXIT, nqpu, (t1 - t0) * 1e3, (t2 - t1) * 1e3, (t2 - t1) / (t1 - t0), differ, W * H);
    qpu_close();
    return 0;
}
