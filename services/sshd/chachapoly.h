// chacha20-poly1305@openssh.com（chachapoly.c）
#ifndef CHACHAPOLY_H
#define CHACHAPOLY_H
#include <stdbool.h>
#include <stdint.h>

#define CHAPOLY_KEY 64
#define CHAPOLY_TAG 16

typedef struct {
    uint32_t body[8], head[8];      // 中身の鍵（と Poly1305 の鍵の元）と、長さの鍵
} ChaPoly;

void chapoly_init(ChaPoly *c, const uint8_t key[CHAPOLY_KEY]);
uint32_t chapoly_length(const ChaPoly *c, uint32_t seq, const uint8_t p[4]);        // 暗号化された長さを読む（p は変えない）
void chapoly_seal(const ChaPoly *c, uint32_t seq, uint8_t *p, int len);             // p[0..3] が長さ。タグを p[len] から 16 バイト書く
bool chapoly_open(const ChaPoly *c, uint32_t seq, uint8_t *p, int len);             // タグが合えば p[4..] を復号して true。p[0..3] は暗号のまま

void chacha20_xor(const uint32_t key[8], uint32_t seq, uint64_t counter, uint8_t *p, int len);
void poly1305(uint8_t tag[16], const uint8_t key[32], const uint8_t *p, int len);
#endif
