// SSH の暗号 chacha20-poly1305@openssh.com（2026-12-27。ユーザーと合意）。OpenSSH がいちばんに選ぶ方式で、aes128-ctr と
// hmac-sha2-256 の組より、Cortex-A53（暗号の命令がない）では 5 倍ほど軽い。
//   ChaCha20: D. J. Bernstein「ChaCha, a variant of Salsa20」の元の形（64 ビットのカウンタと 64 ビットの nonce）。計算は RFC 8439 の 2.1〜2.3
//     64 バイトより長いものは、4 ブロックずつベクトル命令で（chacha4_neon.h。A53 で 1 バイト 13.1 → 5.6 サイクル。2026-12-28）
//   Poly1305: RFC 8439 の 2.5。数は 26 ビット × 5 つ
//   組み合わせ方: OpenSSH の PROTOCOL.chacha20poly1305。nonce はパケットの通し番号（64 ビット、上位から）。長さは別の鍵で、
//   中身はカウンタ 1 から。カウンタ 0 の頭の 32 バイトが、そのパケットだけの Poly1305 の鍵。タグは暗号化した後のものに付ける
// 秘密の値で分岐したり、秘密の値を番地に使ったりしない（計算の時間から漏れないように）。
// 確かめ: tools/ssh/chachapoly_test.py（RFC 8439 の例、OpenSSL との比べ）と、本物の ssh（tools/ssh/test.sh）
#include "chachapoly.h"
#include <string.h>

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

// ---- ChaCha20 ----

#ifdef __aarch64__
#include "chacha4_neon.h"
#define CHACHA4
#endif

#define ROL(x, n) ((x) << (n) | (x) >> (32 - (n)))
#define QUARTER(a, b, c, d) \
    a += b; d = ROL(d ^ a, 16); c += d; b = ROL(b ^ c, 12); a += b; d = ROL(d ^ a, 8); c += d; b = ROL(b ^ c, 7);

static void chacha_block(const uint32_t s[16], uint32_t out[16])
{
    uint32_t a0 = s[0], a1 = s[1], a2 = s[2], a3 = s[3], b0 = s[4], b1 = s[5], b2 = s[6], b3 = s[7];
    uint32_t c0 = s[8], c1 = s[9], c2 = s[10], c3 = s[11], d0 = s[12], d1 = s[13], d2 = s[14], d3 = s[15];
    for (int i = 0; i < 10; i++) {
        QUARTER(a0, b0, c0, d0)
        QUARTER(a1, b1, c1, d1)
        QUARTER(a2, b2, c2, d2)
        QUARTER(a3, b3, c3, d3)
        QUARTER(a0, b1, c2, d3)
        QUARTER(a1, b2, c3, d0)
        QUARTER(a2, b3, c0, d1)
        QUARTER(a3, b0, c1, d2)
    }
    out[0] = a0 + s[0], out[1] = a1 + s[1], out[2] = a2 + s[2], out[3] = a3 + s[3];
    out[4] = b0 + s[4], out[5] = b1 + s[5], out[6] = b2 + s[6], out[7] = b3 + s[7];
    out[8] = c0 + s[8], out[9] = c1 + s[9], out[10] = c2 + s[10], out[11] = c3 + s[11];
    out[12] = d0 + s[12], out[13] = d1 + s[13], out[14] = d2 + s[14], out[15] = d3 + s[15];
}

static uint32_t swap32(uint32_t v)
{
    return v >> 24 | (v >> 8 & 0xff00) | (v << 8 & 0xff0000) | v << 24;
}

void chacha20_xor(const uint32_t key[8], uint32_t seq, uint64_t counter, uint8_t *p, int len)
{
    uint32_t s[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574}, k[16];       // "expand 32-byte k"
    memcpy(s + 4, key, 32);
    s[14] = 0;                      // nonce は、通し番号を 64 ビットの上位からのバイトの並びにしたもの
    s[15] = swap32(seq);
#ifdef CHACHA4
    // 1 ブロックより長ければ 4 ブロックずつ。半端は、256 バイトの入れ物に写して
    uint32_t in[16][4];
    for (int i = 0; len > 64 && i < 16; i++)
        for (int k4 = 0; k4 < 4; k4++)
            in[i][k4] = s[i];
    for (; len > 64; p += 256, len -= 256, counter += 4) {
        for (int k4 = 0; k4 < 4; k4++) {
            in[12][k4] = (uint32_t)(counter + (uint64_t)k4);
            in[13][k4] = (uint32_t)((counter + (uint64_t)k4) >> 32);
        }
        if (len >= 256) {
            chacha4_xor(in, p);
            continue;
        }
        uint8_t part[256] = {0};
        memcpy(part, p, (size_t)len);
        chacha4_xor(in, part);
        memcpy(p, part, (size_t)len);
        return;
    }
#endif
    for (; len > 0; p += 64, len -= 64, counter++) {
        s[12] = (uint32_t)counter;
        s[13] = (uint32_t)(counter >> 32);
        chacha_block(s, k);
        if (len >= 64) {
            for (int i = 0; i < 16; i++)
                put_le32(p + i * 4, le32(p + i * 4) ^ k[i]);
        } else {
            for (int i = 0; i < len; i++)
                p[i] ^= (uint8_t)(k[i / 4] >> (i % 4 * 8));
        }
    }
    memset(k, 0, sizeof k);
}

// ---- Poly1305 ----

#define M26 0x3ffffff

typedef struct {
    uint32_t r[5], h[5];
} Poly;

// 16 バイトずつ n 個。hibit は 2^128 の桁（終わりの半端では、足した 1 が中にあるので 0）
static void poly_blocks(Poly *c, const uint8_t *m, int n, uint32_t hibit)
{
    uint32_t r0 = c->r[0], r1 = c->r[1], r2 = c->r[2], r3 = c->r[3], r4 = c->r[4];
    uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = c->h[0], h1 = c->h[1], h2 = c->h[2], h3 = c->h[3], h4 = c->h[4];
    for (; n > 0; n--, m += 16) {
        h0 += le32(m) & M26;
        h1 += le32(m + 3) >> 2 & M26;
        h2 += le32(m + 6) >> 4 & M26;
        h3 += le32(m + 9) >> 6;
        h4 += le32(m + 12) >> 8 | hibit;
        uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
        uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
        uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
        uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
        uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;
        d1 += d0 >> 26, h0 = (uint32_t)d0 & M26;
        d2 += d1 >> 26, h1 = (uint32_t)d1 & M26;
        d3 += d2 >> 26, h2 = (uint32_t)d2 & M26;
        d4 += d3 >> 26, h3 = (uint32_t)d3 & M26;
        uint64_t t = h0 + (d4 >> 26) * 5;
        h4 = (uint32_t)d4 & M26;
        h0 = (uint32_t)t & M26;
        h1 += (uint32_t)(t >> 26);
    }
    c->h[0] = h0, c->h[1] = h1, c->h[2] = h2, c->h[3] = h3, c->h[4] = h4;
}

void poly1305(uint8_t tag[16], const uint8_t key[32], const uint8_t *p, int len)
{
    Poly c = {{le32(key) & 0x3ffffff, le32(key + 3) >> 2 & 0x3ffff03, le32(key + 6) >> 4 & 0x3ffc0ff,
               le32(key + 9) >> 6 & 0x3f03fff, le32(key + 12) >> 8 & 0x00fffff}, {0}};
    poly_blocks(&c, p, len / 16, 1u << 24);
    if (len % 16) {
        uint8_t last[16] = {0};
        memcpy(last, p + len / 16 * 16, (size_t)(len % 16));
        last[len % 16] = 1;
        poly_blocks(&c, last, 1, 0);
    }
    // 桁を整え、2^130 - 5 以上なら引く（分岐せずに選ぶ）
    uint32_t h[5], g[5], carry = 0;
    memcpy(h, c.h, sizeof h);
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < 5; i++) {
            h[i] += carry;
            carry = h[i] >> 26;
            h[i] &= M26;
        }
        carry *= 5;
    }
    h[0] += carry;
    carry = 5;
    for (int i = 0; i < 5; i++) {
        g[i] = h[i] + carry;
        carry = g[i] >> 26;
        g[i] &= M26;
    }
    uint32_t mask = 0u - carry;             // 桁が上がった（h >= 2^130 - 5）なら全部 1
    for (int i = 0; i < 5; i++)
        h[i] = (h[i] & ~mask) | (g[i] & mask);
    // 2^128 で割った余りに、鍵の後ろの 16 バイトを足す
    uint32_t w[4] = {h[0] | h[1] << 26, h[1] >> 6 | h[2] << 20, h[2] >> 12 | h[3] << 14, h[3] >> 18 | h[4] << 8};
    uint64_t sum = 0;
    for (int i = 0; i < 4; i++) {
        sum += (uint64_t)w[i] + le32(key + 16 + i * 4);
        put_le32(tag + i * 4, (uint32_t)sum);
        sum >>= 32;
    }
}

// ---- 組み合わせ（PROTOCOL.chacha20poly1305）----

void chapoly_init(ChaPoly *c, const uint8_t key[CHAPOLY_KEY])
{
    for (int i = 0; i < 8; i++) {
        c->body[i] = le32(key + i * 4);
        c->head[i] = le32(key + 32 + i * 4);
    }
}

uint32_t chapoly_length(const ChaPoly *c, uint32_t seq, const uint8_t p[4])
{
    uint8_t n[4] = {p[0], p[1], p[2], p[3]};
    chacha20_xor(c->head, seq, 0, n, 4);
    return (uint32_t)n[0] << 24 | n[1] << 16 | n[2] << 8 | n[3];
}

static void make_tag(const ChaPoly *c, uint32_t seq, const uint8_t *p, int len, uint8_t tag[CHAPOLY_TAG])
{
    uint8_t key[32] = {0};
    chacha20_xor(c->body, seq, 0, key, 32);
    poly1305(tag, key, p, len);
    memset(key, 0, sizeof key);
}

void chapoly_seal(const ChaPoly *c, uint32_t seq, uint8_t *p, int len)
{
    chacha20_xor(c->head, seq, 0, p, 4);
    chacha20_xor(c->body, seq, 1, p + 4, len - 4);
    make_tag(c, seq, p, len, p + len);
}

bool chapoly_open(const ChaPoly *c, uint32_t seq, uint8_t *p, int len)
{
    uint8_t tag[CHAPOLY_TAG];
    make_tag(c, seq, p, len, tag);
    unsigned diff = 0;
    for (int i = 0; i < CHAPOLY_TAG; i++)       // どこが違うかで時間が変わらないように、全部を比べる
        diff |= tag[i] ^ p[len + i];
    if (diff)
        return false;
    chacha20_xor(c->body, seq, 1, p + 4, len - 4);
    return true;
}
