// <stdbit.h>: 型ごとの関数と、型で選ぶマクロが Linux（glibc）と同じ値・同じ型か
#include <stdbit.h>
#include <stdio.h>

#define TY(x) _Generic((x), unsigned char: "uc", unsigned short: "us", unsigned int: "ui", unsigned long: "ul", \
    unsigned long long: "ull", bool: "b", default: "?")
#define F(f, s, x) do { \
    unsigned long long v = f(x), w = f##_##s(x); \
    sum = (sum ^ v) * 1099511628211ULL; \
    if (v != w) printf(#f "_" #s " %llx: %llx %llx\n", (unsigned long long)(x), v, w); \
    if (show) printf("%llx:%s ", v, TY(f(x))); } while (0)
#define ALL(s, x) do { \
    F(stdc_leading_zeros, s, x); F(stdc_leading_ones, s, x); \
    F(stdc_trailing_zeros, s, x); F(stdc_trailing_ones, s, x); \
    F(stdc_first_leading_zero, s, x); F(stdc_first_leading_one, s, x); \
    F(stdc_first_trailing_zero, s, x); F(stdc_first_trailing_one, s, x); \
    F(stdc_count_zeros, s, x); F(stdc_count_ones, s, x); \
    F(stdc_has_single_bit, s, x); F(stdc_bit_width, s, x); \
    F(stdc_bit_floor, s, x); F(stdc_bit_ceil, s, x); \
} while (0)

static unsigned long long sum = 14695981039346656037ULL;

static void one(unsigned long long r, bool show)
{
    unsigned char c = r;
    unsigned short h = r;
    unsigned int i = r;
    unsigned long l = r;
    ALL(uc, c); ALL(us, h); ALL(ui, i); ALL(ul, l); ALL(ull, r);
    if (show)
        printf("\n");
}

int main(void)
{
    static const unsigned long long edge[] = {0, 1, 2, 3, 0x80, 0x81, 0xff, 0x8000, 0x8001, 0xffff, 0x80000000, 0x80000001,
        0xffffffff, 0x8000000000000000, 0x8000000000000001, 0xffffffffffffffff, 0x5a00};
    for (int i = 0; i < (int)(sizeof edge / sizeof *edge); i++)
        one(edge[i], true);
    for (int i = 0; i < 65536; i++)
        one(i, false);
    unsigned long long x = 88172645463325252ULL;
    for (int i = 0; i < 200000; i++) {
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        one(x >> (x % 61), false);
    }
    unsigned int u = 7;
    int n = stdc_count_ones(u++);                   // 引数は 1 回だけ計算する
    printf("%llx %d %u %d %d\n", sum, n, u, __STDC_ENDIAN_NATIVE__ == __STDC_ENDIAN_LITTLE__,
           __STDC_VERSION_STDBIT_H__ >= 202311L);
}
