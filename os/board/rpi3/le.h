// バイト列と 16・32 ビットの値（リトルエンディアン）。番地はそろっていなくてよい。SD・SDIO のデータと Wi-Fi の枠
#pragma once

#include <stdint.h>

#define LE_INLINE static inline __attribute__((always_inline))

LE_INLINE uint32_t le16_get(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

LE_INLINE uint32_t le32_get(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

LE_INLINE void le16_put(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

LE_INLINE void le32_put(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
