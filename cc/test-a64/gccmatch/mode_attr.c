// __attribute__((mode(...)))（2026-12-13。slimcc が読み捨てていて、mbedTLS の 128 ビットの整数 mode(TI) が 4 バイトになり、
// 多倍長の割り算が誤った）。typedef・前後に書く形・__mode__(__QI__)・大域変数・局所変数
#include <stdio.h>
typedef unsigned int u128 __attribute__((mode(TI)));
typedef int s64 __attribute__((mode(DI)));
typedef unsigned u8 __attribute__((mode(QI)));
typedef int s16 __attribute__((__mode__(__HI__)));
__attribute__((mode(DI))) int g1;
int g2 __attribute__((mode(HI)));
typedef int __attribute__((__mode__(__QI__))) q;
int main(void) {
    u128 x = (u128)0x123456789abcdefull << 40;
    printf("%zu %zu %zu %zu %llx\n", sizeof(u128), sizeof(s64), sizeof(u8), sizeof(s16), (unsigned long long)(x >> 64));
    unsigned int __attribute__((mode(TI))) y = 1;
    y <<= 100;
    signed v __attribute__((mode(TI))) = -5;
    u128 a = ((u128)0xfedcba9876543210ull << 64) | 0x0123456789abcdefull, b = 0x87654321ull;
    printf("%zu %zu %zu %d %d %llx %llx\n", sizeof g1, sizeof g2, sizeof(q), (int)(y >> 98), (int)(v / 2),
           (unsigned long long)(a / b), (unsigned long long)(a % b));
    return 0;
}
