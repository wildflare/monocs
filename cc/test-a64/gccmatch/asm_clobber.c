// インラインアセンブリの壊すレジスタ（clobber）にオペランドを置かない（2026-12-13。mbedTLS の bn_mul.h の
// MULADDC_X1_CORE の形。slimcc の中間表現の道は入力 b を clobber の x4 に置き、本文の ldr x4 で上書きされていた）
#include <stdio.h>
#include <stdint.h>

static uint64_t mla(uint64_t *d, const uint64_t *s, size_t n, uint64_t b)
{
    uint64_t c = 0;
    for (size_t i = 0; i < n; i++) {
        __asm__ volatile(
            "ldr x4, [%x2], #8  \n\t"
            "ldr x5, [%x1]      \n\t"
            "mul x6, x4, %4     \n\t"
            "umulh x7, x4, %4   \n\t"
            "adds x5, x5, x6    \n\t"
            "adc x7, x7, xzr    \n\t"
            "adds x5, x5, %0    \n\t"
            "adc %0, x7, xzr    \n\t"
            "str x5, [%x1], #8  \n\t"
            : "+r"(c), "+r"(d), "+r"(s), "+m"(*(uint64_t (*)[16])d)
            : "r"(b), "m"(*(const uint64_t (*)[16])s)
            : "x4", "x5", "x6", "x7", "cc");
    }
    return c;
}

// 出力・入力を合わせて 5 個、clobber が x0〜x3（オペランドは x4 から）
static long sum5(long a, long b, long c, long d)
{
    long r;
    __asm__("mov x0, #100\n\tmov x1, #1\n\tmov x2, #2\n\tmov x3, #3\n\t"
            "add %0, %1, %2\n\tadd %0, %0, %3\n\tadd %0, %0, %4\n\tadd %0, %0, x0"
            : "=&r"(r) : "r"(a), "r"(b), "r"(c), "r"(d) : "x0", "x1", "x2", "x3");
    return r;
}

int main(void)
{
    uint64_t d[4] = {1, 2, 3, 4}, s[4] = {0xffffffffffffffffull, 5, 0x123456789abcdefull, 7};
    uint64_t c = mla(d, s, 4, 0xfedcba9876543210ull);
    printf("%016llx %016llx %016llx %016llx carry %016llx\n", (unsigned long long)d[0], (unsigned long long)d[1],
           (unsigned long long)d[2], (unsigned long long)d[3], (unsigned long long)c);
    printf("%ld\n", sum5(10, 20, 30, 40));
    return 0;
}
