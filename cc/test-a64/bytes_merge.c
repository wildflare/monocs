// 1 バイトずつの読み書きが 1 回にまとまること（run.sh の 8C が、関数ごとの命令の数を見る）
#include <stdint.h>
uint32_t f1(const unsigned char *p) { return (uint32_t)p[4] << 24 | (uint32_t)p[5] << 16 | (uint32_t)p[6] << 8 | p[7]; }
uint32_t f2(const unsigned char *p, int i) { p += i * 4; return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
void f3(unsigned char *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
int f4(const unsigned char *p) { return p[0] | p[1] << 8; }
uint64_t f5(const unsigned char *p) { uint64_t v = 0; v = (uint64_t)p[0] << 56 | (uint64_t)p[1] << 48 | (uint64_t)p[2] << 40 | (uint64_t)p[3] << 32 | (uint64_t)p[4] << 24 | (uint64_t)p[5] << 16 | (uint64_t)p[6] << 8 | p[7]; return v; }
uint32_t f6(uint32_t x) { return x >> 24 | (x >> 8 & 0xff00) | (x << 8 & 0xff0000) | x << 24; }
void f7(unsigned char *p) { p[0] = 0x12; p[1] = 0; p[2] = 0; p[3] = 0; }
void f8(unsigned char *p, uint64_t v) { p[0] = v >> 56; p[1] = v >> 48; p[2] = v >> 40; p[3] = v >> 32; p[4] = v >> 24; p[5] = v >> 16; p[6] = v >> 8; p[7] = v; }
