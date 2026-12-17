// Ed25519 の署名の確かめ（2026-12-18。RFC 8032 の 5.1。ssh の公開鍵 ssh-ed25519 のため。BearSSL に Ed25519 がない）。
// 確かめだけなので、秘密の値は扱わない（時間を一定にする工夫はしない）。
//   - 体 GF(p)、p = 2^255 - 19 の数は、16 ビットずつ 16 個（int64_t。足し引きの途中は負や 16 ビットを超えてよい）。
//     2^256 ≡ 38 (mod p) で上を折り返す。128 ビットの整数は使わない
//   - 点は拡張した座標 (X, Y, Z, T)（x = X/Z、y = Y/Z、xy = T/Z）。足し算は RFC 8032 の 5.1.4 の式（倍にするのも同じ式）
//   - 定数 d・√-1・基点 B は、書き写さずに最初に計算する（d = -121665/121666、√-1 = 2^((p-1)/4)、B は y = 4/5 で x が偶数）
//   - 確かめ: [S]B と R + [k]A の符号の形が同じか（RFC 8032 の 5.1.7 が「十分」とする形。k = SHA-512(R || A || M) mod L）
// 試験: tools/ssh/ed25519_test.py（Python の cryptography で作った鍵・署名と、壊したもの）
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <inc/bearssl.h>  // sshd.c と同じ形（/usr/lib/bearssl）
#include "ed25519.h"

typedef int64_t gf[16];

static void fe_copy(gf o, const gf a)
{
    memcpy(o, a, sizeof(gf));
}

static void fe_set(gf o, int64_t v)
{
    memset(o, 0, sizeof(gf));
    o[0] = v;
}

// 各桁を 0〜0xffff に（いちばん上のあふれは 38 倍して下へ）
static void fe_carry(gf o)
{
    for (int i = 0; i < 16; i++) {
        int64_t c = o[i] >> 16;     // 負の数も、算術シフトで下へ丸める
        o[i] -= c * 65536;
        if (i < 15)
            o[i + 1] += c;
        else
            o[0] += 38 * c;
    }
}

static void fe_add(gf o, const gf a, const gf b)
{
    for (int i = 0; i < 16; i++)
        o[i] = a[i] + b[i];
}

static void fe_sub(gf o, const gf a, const gf b)
{
    for (int i = 0; i < 16; i++)
        o[i] = a[i] - b[i];
}

static void fe_mul(gf o, const gf a, const gf b)
{
    int64_t t[31] = {0};
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 16; j++)
            t[i + j] += a[i] * b[j];
    for (int i = 0; i < 15; i++)
        t[i] += 38 * t[i + 16];
    gf r;
    for (int i = 0; i < 16; i++)
        r[i] = t[i];
    fe_carry(r);
    fe_carry(r);
    fe_copy(o, r);
}

// a の e 乗（e は 32 バイトの小さい方から）
static void fe_pow(gf o, const gf a, const uint8_t e[32])
{
    gf r, b;
    fe_set(r, 1);
    fe_copy(b, a);
    for (int bit = 255; bit >= 0; bit--) {
        fe_mul(r, r, r);
        if ((e[bit / 8] >> (bit % 8)) & 1)
            fe_mul(r, r, b);
    }
    fe_copy(o, r);
}

// p の倍数を引いて 0〜p-1 にし、32 バイトに（小さい方から）
static void fe_pack(uint8_t out[32], const gf a)
{
    gf t;
    fe_copy(t, a);
    fe_carry(t);
    fe_carry(t);
    fe_carry(t);
    // ここで 0 <= t < 2^256。p を 2 回まで引く（引けたら引いた方を使う）
    for (int round = 0; round < 2; round++) {
        gf m;
        int64_t borrow = 0;
        for (int i = 0; i < 16; i++) {
            int64_t pi = i == 0 ? 0xffed : i == 15 ? 0x7fff : 0xffff;
            m[i] = t[i] - pi - borrow;
            borrow = m[i] < 0;
            m[i] += borrow * 65536;
        }
        if (!borrow)
            fe_copy(t, m);
    }
    for (int i = 0; i < 16; i++) {
        out[2 * i] = (uint8_t)t[i];
        out[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

static void fe_unpack(gf o, const uint8_t in[32])
{
    for (int i = 0; i < 16; i++)
        o[i] = in[2 * i] | (int64_t)in[2 * i + 1] << 8;
    o[15] &= 0x7fff;
}

static bool fe_eq(const gf a, const gf b)
{
    uint8_t x[32], y[32];
    fe_pack(x, a);
    fe_pack(y, b);
    return !memcmp(x, y, 32);
}

static int fe_parity(const gf a)
{
    uint8_t x[32];
    fe_pack(x, a);
    return x[0] & 1;
}

// 2^255 - 19 から k を引いた数の指数（小さい方から 32 バイト）。上のバイトを hi にする
static void exp_of(uint8_t e[32], uint8_t lo, uint8_t hi)
{
    memset(e, 0xff, 32);
    e[0] = lo;
    e[31] = hi;
}

typedef struct {
    gf x, y, z, t;
} Point;

static gf D, D2, SQRTM1;
static Point B;
static bool ready;

// 足し算（RFC 8032 の 5.1.4。a = -1 のねじれ Edwards 曲線。同じ点どうしでもよい）
static void pt_add(Point *r, const Point *p, const Point *q)
{
    gf a, b, c, d, e, f, g, h, t1, t2;
    fe_sub(t1, p->y, p->x);
    fe_sub(t2, q->y, q->x);
    fe_mul(a, t1, t2);
    fe_add(t1, p->y, p->x);
    fe_add(t2, q->y, q->x);
    fe_mul(b, t1, t2);
    fe_mul(c, p->t, q->t);
    fe_mul(c, c, D2);
    fe_mul(d, p->z, q->z);
    fe_add(d, d, d);
    fe_sub(e, b, a);
    fe_sub(f, d, c);
    fe_add(g, d, c);
    fe_add(h, b, a);
    fe_mul(r->x, e, f);
    fe_mul(r->y, g, h);
    fe_mul(r->t, e, h);
    fe_mul(r->z, f, g);
}

// [s]P（s は 32 バイトの小さい方から）
static void pt_mul(Point *r, const Point *p, const uint8_t s[32])
{
    Point q = {{0}, {1}, {1}, {0}};     // 単位元 (0, 1)
    for (int bit = 255; bit >= 0; bit--) {
        pt_add(&q, &q, &q);
        if ((s[bit / 8] >> (bit % 8)) & 1)
            pt_add(&q, &q, p);
    }
    *r = q;
}

static void pt_encode(uint8_t out[32], const Point *p)
{
    gf zi, x, y;
    uint8_t e[32];
    exp_of(e, 0xeb, 0x7f);      // p - 2（逆数）
    fe_pow(zi, p->z, e);
    fe_mul(x, p->x, zi);
    fe_mul(y, p->y, zi);
    fe_pack(out, y);
    out[31] |= (uint8_t)(fe_parity(x) << 7);
}

// 32 バイトから点に（RFC 8032 の 5.1.3）。点でなければ false
static bool pt_decode(Point *r, const uint8_t in[32])
{
    gf y, u, v, v3, x, t, chk;
    uint8_t e[32];
    int sign = in[31] >> 7;
    fe_unpack(y, in);
    uint8_t canon[32];          // y は p より小さいこと
    fe_pack(canon, y);
    uint8_t ymasked[32];
    memcpy(ymasked, in, 32);
    ymasked[31] &= 0x7f;
    if (memcmp(canon, ymasked, 32))
        return false;
    gf one;
    fe_set(one, 1);
    fe_mul(u, y, y);
    fe_mul(v, u, D);
    fe_sub(u, u, one);          // u = y^2 - 1
    fe_add(v, v, one);          // v = d y^2 + 1
    // x = u v^3 (u v^7)^((p-5)/8)
    fe_mul(v3, v, v);
    fe_mul(v3, v3, v);
    fe_mul(t, v3, v3);
    fe_mul(t, t, v);
    fe_mul(t, t, u);
    exp_of(e, 0xfd, 0x0f);      // (p - 5) / 8 = 2^252 - 3
    fe_pow(t, t, e);
    fe_mul(x, t, v3);
    fe_mul(x, x, u);
    fe_mul(chk, x, x);
    fe_mul(chk, chk, v);        // v x^2
    if (!fe_eq(chk, u)) {
        gf nu;
        gf zero;
        fe_set(zero, 0);
        fe_sub(nu, zero, u);
        if (!fe_eq(chk, nu))
            return false;
        fe_mul(x, x, SQRTM1);
    }
    gf zero;
    fe_set(zero, 0);
    if (fe_eq(x, zero) && sign)
        return false;
    if (fe_parity(x) != sign)
        fe_sub(x, zero, x);
    fe_copy(r->x, x);
    fe_copy(r->y, y);
    fe_set(r->z, 1);
    fe_mul(r->t, x, y);
    return true;
}

static void init(void)
{
    if (ready)
        return;
    gf a, b;
    uint8_t e[32];
    exp_of(e, 0xeb, 0x7f);      // p - 2
    fe_set(a, 121666);
    fe_pow(b, a, e);            // 1 / 121666
    fe_set(a, -121665);
    fe_mul(D, a, b);
    fe_add(D2, D, D);
    exp_of(e, 0xfb, 0x1f);      // (p - 1) / 4 = 2^253 - 5
    fe_set(a, 2);
    fe_pow(SQRTM1, a, e);
    // 基点: y = 4/5、x は偶数
    exp_of(e, 0xeb, 0x7f);
    fe_set(a, 5);
    fe_pow(b, a, e);
    fe_set(a, 4);
    fe_mul(a, a, b);
    uint8_t enc[32];
    fe_pack(enc, a);
    pt_decode(&B, enc);
    ready = true;
}

// 群の位数 L = 2^252 + 27742317777372353535851937790883648493（小さい方から）
static const uint8_t L[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9,
                              0xde, 0x14, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10};

// a >= L か（32 バイトの小さい方から）
static bool ge_L(const uint8_t a[33])
{
    if (a[32])
        return true;
    for (int i = 31; i >= 0; i--)
        if (a[i] != L[i])
            return a[i] > L[i];
    return true;
}

static void sub_L(uint8_t a[33])
{
    int borrow = 0;
    for (int i = 0; i < 33; i++) {
        int v = a[i] - (i < 32 ? L[i] : 0) - borrow;
        borrow = v < 0;
        a[i] = (uint8_t)(v + 256 * borrow);
    }
}

// 64 バイト（小さい方から）を L で割った余り（1 ビットずつの割り算。速さは要らない）
static void mod_L(uint8_t out[32], const uint8_t in[64])
{
    uint8_t r[33] = {0};
    for (int bit = 511; bit >= 0; bit--) {
        int carry = (in[bit / 8] >> (bit % 8)) & 1;
        for (int i = 0; i < 33; i++) {
            int v = r[i] << 1 | carry;
            carry = v >> 8;
            r[i] = (uint8_t)v;
        }
        if (ge_L(r))
            sub_L(r);
    }
    memcpy(out, r, 32);
}

bool ed25519_verify(const uint8_t pub[32], const uint8_t sig[64], const uint8_t *msg, size_t len)
{
    init();
    uint8_t s33[33] = {0};
    memcpy(s33, sig + 32, 32);
    if (ge_L(s33))              // S < L（RFC 8032 の 5.1.7）
        return false;
    Point A, R, sB, kA;
    if (!pt_decode(&A, pub) || !pt_decode(&R, sig))
        return false;
    uint8_t h[64], k[32];
    br_sha512_context c;
    br_sha512_init(&c);
    br_sha512_update(&c, sig, 32);
    br_sha512_update(&c, pub, 32);
    br_sha512_update(&c, msg, len);
    br_sha512_out(&c, h);
    mod_L(k, h);
    pt_mul(&sB, &B, sig + 32);
    pt_mul(&kA, &A, k);
    pt_add(&kA, &kA, &R);
    uint8_t x[32], y[32];
    pt_encode(x, &sB);
    pt_encode(y, &kA);
    return !memcmp(x, y, 32);
}
