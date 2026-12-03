// GPU（VideoCore IV の QPU）で計算する（2026-12-03。試しの段階: 実機で動かせるかを確かめる）。
//
// 出典:
//   - VideoCore IV 3D Architecture Reference Guide（Broadcom、VideoCoreIV-AG100-R、2013-09-16）
//     Section 3（QPU の命令の形式・レジスタの番地）、Section 7（VPM と VCD・VDW の設定）、Section 10（V3D のレジスタ）
//   - QPU の電源を入れるメールボックスのタグ 0x30012 は、raspberrypi/userland の hello_fft の mailbox.c（qpu_enable）。
//     ファームウェアの wiki（Mailbox property interface）には載っていない
//   - レジスタから直接動かす手順（割り込みを止める → キャッシュを消す → SRQCS を戻す → SRQUA・SRQPC）は、同じ hello_fft の
//     gpu_fft_base.c（gpu_fft_base_exec_direct）
//
// メモリは ARM の RAM をそのまま使い、バスアドレスはキャッシュを通らない別名（物理アドレス | 0xC0000000。mailbox.c と同じ）。
// ARM のキャッシュは、渡す前に書き戻し、受け取る前に捨てる。
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <errno.h>
#include <limits.h>
#include <stdatomic.h>

#include "qpu.h"
#include "svc.h"
#include "../drivers/mailbox.h"
#include "../drivers/timer.h"

#define V3D_BASE      0x3FC00000UL      // 周辺機器 0x3F000000 + 0xC00000（hello_fft の 0xC00000 の位置）
#define V3D_IDENT0    0x000
#define V3D_IDENT1    0x004
#define V3D_IDENT2    0x008
#define V3D_L2CACTL   0x020             // ビット 2: L2 を消す
#define V3D_SLCACTL   0x024             // 各スライスのキャッシュを消す
#define V3D_SRQPC     0x430             // プログラムの番地（書くと要求が入る）
#define V3D_SRQUA     0x434             // ユニフォームの番地
#define V3D_SRQUL     0x438             // ユニフォームの長さ（0 なし、1023 より大きいと無制限）
#define V3D_SRQCS     0x43C             // 23:16 終わった数、15:8 要求の数、7 誤り
#define V3D_VPMBASE   0x504             // ユーザーのプログラムに取っておく VPM（256 バイト単位）
#define V3D_DBCFG     0xE00
#define V3D_DBQITE    0xE2C
#define V3D_DBQITC    0xE30

#define TAG_ENABLE_QPU 0x00030012
#define BUS_UNCACHED   0xC0000000U

static inline uint32_t v3d_read(uint32_t off) { return *(volatile uint32_t *)(V3D_BASE + off); }
static inline void v3d_write(uint32_t off, uint32_t v) { *(volatile uint32_t *)(V3D_BASE + off) = v; }

static uint32_t bus_addr(const void *p) { return (uint32_t)(uintptr_t)p | BUS_UNCACHED; }

static void cache_clean(const void *p, size_t n)
{
    for (uintptr_t a = (uintptr_t)p & ~63UL; a < (uintptr_t)p + n; a += 64)
        __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

bool qpu_enable(bool on)
{
    alignas(64) volatile uint32_t buf[8];
    buf[0] = 7 * sizeof(uint32_t);
    buf[1] = 0;
    buf[2] = TAG_ENABLE_QPU;
    buf[3] = 4;
    buf[4] = 0;
    buf[5] = on;
    buf[6] = 0;
    // 答えは 0 が成功（実機。hello_fft は答えをそのまま返す）。QEMU は 1 を返し、V3D もない
    return mailbox_call(buf) && (buf[4] & 0x80000000U) && buf[5] == 0;
}

// ---- 命令の組み立て（Section 3 の Figure 3・4 と Table 1。64 ビットの命令を下位・上位の 32 ビットで） ----
enum { A_R0, A_R1, A_R2, A_R3, A_R4, A_R5, A_RA, A_RB };       // ALU の入力（Table 3）
enum {
    W_ACC0 = 32, W_ACC1, W_ACC2, W_ACC3, W_NOP = 39, W_HOST_INT = 38,
    W_VPM = 48, W_VPM_SETUP = 49, W_VPM_ADDR = 50,             // B 側（ws = 1 のとき add が書く）: WR_SETUP・ST_ADDR
    R_UNIF = 32, R_ELEM = 38, R_NOP = 39, R_VPM_WAIT = 50,     // A 側の読み: 38 は ELEMENT_NUMBER、B 側の 50 は ST_WAIT
};
enum { SIG_END = 3, SIG_NONE = 1, SIG_LDI = 14 };
enum { OP_OR = 21, OP_ADD = 12, OP_SHL = 17 };

typedef struct { uint32_t lo, hi; } QpuInsn;

static QpuInsn alu(int sig, int ws, int waddr_add, int waddr_mul, int op_add, int raddr_a, int raddr_b, int add_a, int add_b)
{
    // 上位: sig 63:60、unpack 59:57、pm 56、pack 55:52、cond_add 51:49、cond_mul 48:46、sf 45、ws 44、waddr_add 43:38、waddr_mul 37:32
    // 下位: op_mul 31:29、op_add 28:24、raddr_a 23:18、raddr_b 17:12、add_a 11:9、add_b 8:6、mul_a 5:3、mul_b 2:0
    int cond_add = op_add ? 1 : 0;
    QpuInsn i;
    i.hi = (uint32_t)sig << 28 | (uint32_t)cond_add << 17 | (uint32_t)ws << 12 | (uint32_t)waddr_add << 6 | (uint32_t)waddr_mul;
    i.lo = (uint32_t)op_add << 24 | (uint32_t)raddr_a << 18 | (uint32_t)raddr_b << 12 | (uint32_t)add_a << 9 | (uint32_t)add_b << 6;
    return i;
}

static QpuInsn ldi(int ws, int waddr_add, uint32_t imm)
{
    // Load Immediate（Figure 5）: sig 14、上位の 59:57 = 0（32 ビット）、cond_add は Always、mul は書かない
    QpuInsn i;
    i.hi = (uint32_t)SIG_LDI << 28 | 1u << 17 | (uint32_t)ws << 12 | (uint32_t)waddr_add << 6 | W_NOP;
    i.lo = imm;
    return i;
}

static QpuInsn nop(int sig) { return alu(sig, 0, W_NOP, W_NOP, 0, R_NOP, R_NOP, 0, 0); }

// 試しのプログラム: ユニフォームは [書き出す先のバスアドレス, 番号 q]。16 個の値 0x5A000000 + q * 16 + 要素の番号を、
// VPM の行 q に書き、DMA（VDW）で書き出す
static int build_test_program(QpuInsn *p)
{
    int n = 0;
    p[n++] = alu(SIG_NONE, 0, W_ACC0, W_NOP, OP_OR, R_UNIF, R_NOP, A_RA, A_RA);   // r0 = 書き出す先
    p[n++] = alu(SIG_NONE, 0, W_ACC1, W_NOP, OP_OR, R_UNIF, R_NOP, A_RA, A_RA);   // r1 = q
    p[n++] = alu(SIG_NONE, 0, W_ACC2, W_NOP, OP_OR, R_ELEM, R_NOP, A_RA, A_RA);   // r2 = 要素の番号 0..15
    // VPM の書き込みの設定（Table 32）: 横、32 ビット、ストライド 1、行 = q
    p[n++] = ldi(0, W_ACC3, 1u << 12 | 1u << 11 | 2u << 8);
    p[n++] = alu(SIG_NONE, 1, W_VPM_SETUP, W_NOP, OP_ADD, R_NOP, R_NOP, A_R3, A_R1);
    p[n++] = ldi(0, W_ACC3, 4);
    p[n++] = alu(SIG_NONE, 0, W_ACC3, W_NOP, OP_SHL, R_NOP, R_NOP, A_R1, A_R3);   // r3 = q << 4
    p[n++] = alu(SIG_NONE, 0, W_ACC2, W_NOP, OP_ADD, R_NOP, R_NOP, A_R2, A_R3);   // r2 += r3
    p[n++] = ldi(0, W_ACC3, 0x5A000000);
    p[n++] = alu(SIG_NONE, 0, W_VPM, W_NOP, OP_OR, R_NOP, R_NOP, A_R2, A_R3);     // VPM に書く
    // DMA の書き出しの設定（Table 34）: ID 2、行 1、長さ 16、横、VPM の位置 {Y = q, X = 0}
    p[n++] = ldi(0, W_ACC2, 7);
    p[n++] = alu(SIG_NONE, 0, W_ACC2, W_NOP, OP_SHL, R_NOP, R_NOP, A_R1, A_R2);   // r2 = q << 7
    p[n++] = ldi(0, W_ACC3, 2u << 30 | 1u << 23 | 16u << 16 | 1u << 14);
    p[n++] = alu(SIG_NONE, 1, W_VPM_SETUP, W_NOP, OP_OR, R_NOP, R_NOP, A_R3, A_R2);
    p[n++] = alu(SIG_NONE, 1, W_VPM_ADDR, W_NOP, OP_OR, R_NOP, R_NOP, A_R0, A_R0); // 書き出しを始める
    p[n++] = alu(SIG_NONE, 0, W_ACC3, W_NOP, OP_OR, R_NOP, R_VPM_WAIT, A_RB, A_RB); // 終わるまで待つ（ST_WAIT を読む）
    p[n++] = nop(SIG_END);
    p[n++] = nop(SIG_NONE);
    p[n++] = nop(SIG_NONE);
    return n;
}

// QPU を nqpu 個動かして、終わるまで待つ（最大 timeout_ms）。code・unifs[q] はバスアドレス。
// 要求の FIFO は 16 個まで（Table 65）。待つ間は眠らずに調べる（終わりの割り込みは使っていない）
static bool qpu_run_direct(uint32_t code, const uint32_t *unifs, int nqpu, int timeout_ms)
{
    v3d_write(V3D_DBCFG, 0);            // 割り込みを使わない
    v3d_write(V3D_DBQITE, 0);
    v3d_write(V3D_DBQITC, 0xFFFFFFFFU);
    v3d_write(V3D_L2CACTL, 1u << 2);    // L2 を消す
    v3d_write(V3D_SLCACTL, 0xFFFFFFFFU);
    v3d_write(V3D_SRQCS, 1u << 7 | 1u << 8 | 1u << 16);
    for (int q = 0; q < nqpu; q++) {
        v3d_write(V3D_SRQUL, 1024);
        v3d_write(V3D_SRQUA, unifs[q]);
        v3d_write(V3D_SRQPC, code);
    }
    uint64_t end = timer_now_us() + (uint64_t)timeout_ms * 1000;
    while (((v3d_read(V3D_SRQCS) >> 16) & 0xFF) != (uint32_t)nqpu)
        if (timer_now_us() > end)
            return false;
    return true;
}

// ---- アプリ・サービスから（OS の関数 monocs_qpu_*。Zero 2 W のための関数で、約束の外。2026-12-03） ----
// 使えるのは同時に 1 つの持ち主（svc_owner）。持ち主が終わったら電源を切る（動いたままの QPU も止まる）
#define NO_HOLDER INT_MIN
static _Atomic int holder = NO_HOLDER;

int qpu_open(void)
{
    int me = svc_owner();
    int none = NO_HOLDER;
    if (!atomic_compare_exchange_strong(&holder, &none, me) && none != me) {
        errno = EBUSY;
        return -1;
    }
    if (!qpu_enable(true) || (v3d_read(V3D_IDENT0) & 0xFFFFFF) != 0x443356) {
        qpu_enable(false);
        atomic_store(&holder, NO_HOLDER);
        errno = ENODEV;
        return -1;
    }
    uint32_t id1 = v3d_read(V3D_IDENT1);
    return (int)((id1 >> 8 & 0xF) * (id1 >> 4 & 0xF));    // QUPS × NSLC（Table 80）
}

static void release(void)
{
    v3d_write(V3D_SRQCS, 1u << 0 | 1u << 7);    // 待っている要求を消す
    qpu_enable(false);
    atomic_store(&holder, NO_HOLDER);
}

void qpu_close(void)
{
    if (atomic_load(&holder) == svc_owner())
        release();
}

void qpu_close_owner(int owner)
{
    if (atomic_load(&holder) == owner)
        release();
}

int qpu_execute(uint32_t code, const uint32_t *unifs, int nqpu, int timeout_ms)
{
    if (atomic_load(&holder) != svc_owner()) {
        errno = EPERM;      // qpu_open していない
        return -1;
    }
    if (nqpu < 1 || nqpu > 16 || !unifs) {
        errno = EINVAL;
        return -1;
    }
    if (timeout_ms <= 0)
        timeout_ms = 10000;
    if (!qpu_run_direct(code, unifs, nqpu, timeout_ms)) {
        errno = ETIMEDOUT;
        return -1;
    }
    return 0;
}

int qpu_selftest(int nqpu)
{
    if (nqpu < 1 || nqpu > 12)
        nqpu = 1;
    printf("qpu: enable %s\n", qpu_enable(true) ? "ok" : "FAILED");
    uint32_t id0 = v3d_read(V3D_IDENT0), id1 = v3d_read(V3D_IDENT1), id2 = v3d_read(V3D_IDENT2);
    printf("qpu: IDENT0 %#010x (\"%c%c%c\" version %u), IDENT1 %#010x, IDENT2 %#010x\n", id0, (char)(id0 & 0xFF),
           (char)(id0 >> 8 & 0xFF), (char)(id0 >> 16 & 0xFF), id0 >> 24, id1, id2);
    if ((id0 & 0xFFFFFF) != 0x443356) {
        printf("qpu: V3D is not visible\n");
        qpu_enable(false);
        return 1;
    }
    printf("qpu: VPMBASE %u\n", v3d_read(V3D_VPMBASE));
    v3d_write(V3D_VPMBASE, 16);         // 4KB（16 × 256）をユーザーのプログラムに。行 0..63 の 64 バイト

    // コード・ユニフォーム・結果を 1 つの塊に
    uint8_t *mem = aligned_alloc(4096, 4096);
    if (!mem)
        return 1;
    memset(mem, 0, 4096);
    QpuInsn *code = (QpuInsn *)mem;
    int ncode = build_test_program(code);
    uint32_t *unif = (uint32_t *)(mem + 1024);
    uint32_t *out = (uint32_t *)(mem + 2048);
    uint32_t unif_bus[12];
    for (int q = 0; q < nqpu; q++) {
        unif[q * 2] = bus_addr(out + q * 16);
        unif[q * 2 + 1] = (uint32_t)q;
        unif_bus[q] = bus_addr(unif + q * 2);
    }
    for (int i = 0; i < nqpu * 16; i++)
        out[i] = 0xDEADBEEF;
    cache_clean(mem, 4096);
    uint64_t t0 = timer_now_us();
    bool done = qpu_run_direct(bus_addr(code), unif_bus, nqpu, 1000);
    uint64_t us = timer_now_us() - t0;
    cache_clean(mem, 4096);             // 捨てる（GPU が書いた中身を読む）
    printf("qpu: %d program(s) of %d instructions: %s in %llu us, SRQCS %#010x\n", nqpu, ncode,
           done ? "done" : "TIMED OUT", (unsigned long long)us, v3d_read(V3D_SRQCS));
    int bad = 0;
    for (int q = 0; q < nqpu; q++)
        for (int e = 0; e < 16; e++)
            bad += out[q * 16 + e] != 0x5A000000U + (uint32_t)(q * 16 + e);
    for (int q = 0; q < nqpu && q < 2; q++)
        printf("qpu: out[%d] %08x %08x %08x ... %08x\n", q, out[q * 16], out[q * 16 + 1], out[q * 16 + 2], out[q * 16 + 15]);
    printf(bad ? "qpu: %d wrong values\n" : "qpu: all values ok\n", bad);
    free(mem);
    qpu_enable(false);
    return done && !bad ? 0 : 1;
}
