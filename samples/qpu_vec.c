// GPU（QPU）で float の配列を計算する例: out[i] = in[i] * 2 + 1（run -lqpu /usr/share/samples/qpu_vec.c）。
// 12 個の QPU が 16 個ずつ（1 つの QPU の 16 の SIMD の要素）を、DMA で VPM に読み、計算して書き出す。
// Zero 2 W のための関数（monocs_qpu.h）で、ほかのハードウェアでは動かない。
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <monocs_qpu.h>

static const char *src =
    "mov ra0, unif                  # in（この QPU の最初の 16 個）\n"
    "mov ra1, unif                  # out\n"
    "mov ra2, unif                  # 16 個の塊の数\n"
    "mov rb3, unif                  # 次の塊までのバイト数（QPU の数 × 64）\n"
    "mov r1, qpu_num                # VPM の行（QPU ごとに別）\n"
    "ldi r2, 0x81011000             # DMA の読み込み: 32 ビット、16 個、1 行、横\n"
    "shl r3, r1, 4\n"
    "or ra4, r2, r3\n"
    "ldi r2, 0x101a00               # VPM から 1 行読む: 横、32 ビット\n"
    "or ra5, r2, r1\n"
    "ldi r2, 0x1a00                 # VPM に書く: 横、32 ビット\n"
    "or ra6, r2, r1\n"
    "ldi r2, 0x80904000             # DMA の書き出し: 1 行、16 個、横\n"
    "shl r3, r1, 7\n"
    "or ra7, r2, r3\n"
    "loop:\n"
    "mov vr_setup, ra4\n"
    "mov vr_addr, ra0               # 読み込みを始める\n"
    "mov -, vr_wait                 # 終わるまで待つ\n"
    "mov vr_setup, ra5\n"
    "mov vw_setup, ra6\n"
    "nop\n"
    "nop\n"
    "fmul r0, vpm, 2.0\n"
    "fadd vpm, r0, 1.0\n"
    "mov vw_setup, ra7\n"
    "mov vw_addr, ra1               # 書き出しを始める\n"
    "mov -, vw_wait\n"
    "add ra0, ra0, rb3\n"
    "add ra1, ra1, rb3\n"
    "sub.setf ra2, ra2, 1\n"
    "brr.anynz -, loop\n"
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

int main(int argc, char **argv)
{
    int nqpu = qpu_open();
    if (nqpu < 0) {
        printf("%s\n", qpu_error());
        return 1;
    }
    if (argc > 1)
        nqpu = atoi(argv[1]);
    QpuProgram *prog = qpu_assemble(src);
    if (!prog) {
        printf("%s\n", qpu_error());
        return 1;
    }
    int blocks = 4096;                      // 1 つの QPU が受け持つ 16 個の塊
    int n = nqpu * blocks * 16;
    float *in = qpu_alloc(n * sizeof(float));
    float *out = qpu_alloc(n * sizeof(float));
    for (int i = 0; i < n; i++)
        in[i] = (float)i;
    uint32_t unif[16 * 4];
    for (int q = 0; q < nqpu; q++) {
        unif[q * 4 + 0] = qpu_bus(in + q * 16);
        unif[q * 4 + 1] = qpu_bus(out + q * 16);
        unif[q * 4 + 2] = blocks;
        unif[q * 4 + 3] = nqpu * 64;
    }
    double t0 = now();
    if (qpu_execute(prog, nqpu, unif, 4, 5000) < 0) {
        printf("%s\n", qpu_error());
        return 1;
    }
    double t1 = now();
    int bad = 0;
    for (int i = 0; i < n; i++)
        bad += out[i] != in[i] * 2 + 1;
    double t2 = now();
    for (int i = 0; i < n; i++)
        out[i] = in[i] * 2 + 1;
    double t3 = now();
    printf("%d floats on %d QPUs: %.2f ms (ARM, 1 core: %.2f ms), %s\n", n, nqpu, (t1 - t0) * 1e3, (t3 - t2) * 1e3,
           bad ? "WRONG" : "all ok");
    printf("out[0..3] = %g %g %g %g\n", out[0], out[1], out[2], out[3]);
    qpu_close();
    return bad != 0;
}
