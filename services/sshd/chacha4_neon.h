// ChaCha20 を 4 ブロック（256 バイト）同時に: AArch64 のベクトル命令（NEON。2026-12-28）。chachapoly.c が読む。
// v0〜v15 に状態の 16 語を、1 本に 4 ブロック分ずつ並べる（ブロックごとに違うのはカウンタだけ）。v20 は 8 ビット回す tbl の並び。
// 左右の計算を 4 組ずつ重ねて出すのは、Cortex-A53 が結果を待って止まらないように。AArch64 でなければ chachapoly.c の C の版だけで動く

// slimcc の中のアセンブラにない命令は、番号で書く（d・n・m は v のレジスタの番号）
#define I_SRI(d, n, s)   ".inst 0x6f004400 + (64 - " #s ") * 65536 + " #n " * 32 + " #d "\n"   // sri vd.4s, vn.4s, #s
#define I_REV16(d, n)    ".inst 0x6e600800 + " #n " * 32 + " #d "\n"                           // rev32 vd.8h, vn.8h（16 ビット回す）
#define I_TBL(d, n, m)   ".inst 0x4e000000 + " #m " * 65536 + " #n " * 32 + " #d "\n"          // tbl vd.16b, {vn.16b}, vm.16b
#define I_ZIP(op, d, n, m) ".inst " op " + " #m " * 65536 + " #n " * 32 + " #d "\n"
#define ZIP1S "0x4e803800"      // zip1 vd.4s, vn.4s, vm.4s
#define ZIP2S "0x4e807800"
#define ZIP1D "0x4ec03800"      // zip1 vd.2d, vn.2d, vm.2d
#define ZIP2D "0x4ec07800"

#define I_ADD(a, b)      "add v" #a ".4s, v" #a ".4s, v" #b ".4s\n"
#define I_EOR(d, n, m)   "eor v" #d ".16b, v" #n ".16b, v" #m ".16b\n"
#define I_SHL(d, n, s)   "shl v" #d ".4s, v" #n ".4s, #" #s "\n"

// a += b; d ^= a を 4 組
#define ADDXOR(b0, b1, b2, b3, d0, d1, d2, d3) \
    I_ADD(0, b0) I_ADD(1, b1) I_ADD(2, b2) I_ADD(3, b3) I_EOR(d0, d0, 0) I_EOR(d1, d1, 1) I_EOR(d2, d2, 2) I_EOR(d3, d3, 3)
// c += d; b = (b ^ c) を s だけ左に回す（r = 32 - s）
#define ADDROL(b0, b1, b2, b3, c0, c1, c2, c3, d0, d1, d2, d3, s, r) \
    I_ADD(c0, d0) I_ADD(c1, d1) I_ADD(c2, d2) I_ADD(c3, d3) \
    I_EOR(16, b0, c0) I_EOR(17, b1, c1) I_EOR(18, b2, c2) I_EOR(19, b3, c3) \
    I_SHL(b0, 16, s) I_SHL(b1, 17, s) I_SHL(b2, 18, s) I_SHL(b3, 19, s) \
    I_SRI(b0, 16, r) I_SRI(b1, 17, r) I_SRI(b2, 18, r) I_SRI(b3, 19, r)
#define ROUND(b0, b1, b2, b3, c0, c1, c2, c3, d0, d1, d2, d3) \
    ADDXOR(b0, b1, b2, b3, d0, d1, d2, d3) I_REV16(d0, d0) I_REV16(d1, d1) I_REV16(d2, d2) I_REV16(d3, d3) \
    ADDROL(b0, b1, b2, b3, c0, c1, c2, c3, d0, d1, d2, d3, 12, 20) \
    ADDXOR(b0, b1, b2, b3, d0, d1, d2, d3) I_TBL(d0, d0, 20) I_TBL(d1, d1, 20) I_TBL(d2, d2, 20) I_TBL(d3, d3, 20) \
    ADDROL(b0, b1, b2, b3, c0, c1, c2, c3, d0, d1, d2, d3, 7, 25)

// 始めの値を足して、4 本 × 4 語を入れ替える（語ごとの並び → ブロックごとの並び）
#define FINISH(r0, r1, r2, r3) \
    "ldp q16, q17, [%[in]], #32\n" "ldp q18, q19, [%[in]], #32\n" \
    I_ADD(r0, 16) I_ADD(r1, 17) I_ADD(r2, 18) I_ADD(r3, 19) \
    I_ZIP(ZIP1S, 16, r0, r1) I_ZIP(ZIP2S, 17, r0, r1) I_ZIP(ZIP1S, 18, r2, r3) I_ZIP(ZIP2S, 19, r2, r3) \
    I_ZIP(ZIP1D, r0, 16, 18) I_ZIP(ZIP2D, r1, 16, 18) I_ZIP(ZIP1D, r2, 17, 19) I_ZIP(ZIP2D, r3, 17, 19)
// 1 ブロック（64 バイト）の xor
#define XOR64(a, b, c, d) \
    "ldp q16, q17, [%[p]]\n" "ldp q18, q19, [%[p], #32]\n" I_EOR(16, 16, a) I_EOR(17, 17, b) I_EOR(18, 18, c) I_EOR(19, 19, d) \
    "stp q16, q17, [%[p]], #32\n" "stp q18, q19, [%[p]], #32\n"

// in は始めの状態（語ごとに 4 ブロック分）。p の 256 バイトに xor する
static void chacha4_xor(const uint32_t in[16][4], uint8_t *p)
{
    static const uint8_t rol8[16] = {3, 0, 1, 2, 7, 4, 5, 6, 11, 8, 9, 10, 15, 12, 13, 14};
    int n = 10;
    __asm__ volatile(
        "ldr q20, [%[rol8]]\n"
        "ldp q0, q1, [%[in]]\n" "ldp q2, q3, [%[in], #32]\n" "ldp q4, q5, [%[in], #64]\n" "ldp q6, q7, [%[in], #96]\n"
        "ldp q8, q9, [%[in], #128]\n" "ldp q10, q11, [%[in], #160]\n" "ldp q12, q13, [%[in], #192]\n" "ldp q14, q15, [%[in], #224]\n"
        "1:\n"
        ROUND(4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15)
        ROUND(5, 6, 7, 4, 10, 11, 8, 9, 15, 12, 13, 14)
        "subs %w[n], %w[n], #1\n"
        "b.ne 1b\n"
        FINISH(0, 1, 2, 3) FINISH(4, 5, 6, 7) FINISH(8, 9, 10, 11) FINISH(12, 13, 14, 15)
        XOR64(0, 4, 8, 12) XOR64(1, 5, 9, 13) XOR64(2, 6, 10, 14) XOR64(3, 7, 11, 15)
        : [in] "+r"(in), [p] "+r"(p), [n] "+r"(n)
        : [rol8] "r"(rol8)
        : "cc", "memory", "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9", "v10", "v11", "v12", "v13", "v14", "v15",
          "v16", "v17", "v18", "v19", "v20");
}
