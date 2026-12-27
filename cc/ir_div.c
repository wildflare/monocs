// 中間表現: 定数での割り算・余りを、掛け算とずらしに

#include "ir_int.h"

// 定数 c での割り算・余りを、逆数の掛け算とずらしにする（2026-12-22。Granlund と Montgomery の方法。GCC も同じ）。
// Cortex-A53 の割り算は w で約 11、x で約 19 サイクル、掛け算は 3〜5 サイクル。
//
// n / c = floor(n * M / 2^s)、M = floor(2^s / c) + 1 とすると、M * c = 2^s + e（0 < e <= c）。
//   0 <= n < 2^N なら、n * e < 2^s（e * 2^N <= 2^s なら足りる）のとき正しい。
//   負の n（|n| <= 2^N）は、floor の後で 1 を足すと 0 の方への切り捨てになる（同じ条件で）。
// 中間表現の値は 64 ビットに拡張してあるので、32 ビットまでの n は 64 ビットの掛け算 1 回で足りる

TLS bool ir_has_div;      // この関数に割り算・余りがある
TLS int ir_div_extra;     // 置き換えで増えた命令の数（インライン展開の大きさの判断から引く）

TLS static IrInst *ir_div_pos;   // この命令の前に足す

static IrInst *ir_d2(IrOp op, IrInst *a, IrInst *b) {
  IrInst *in = ir_new(op);
  in->a = a;
  in->b = b;
  ir_insert_before(ir_div_pos, in);
  ir_div_extra++;
  return in;
}

static IrInst *ir_dk(IrOp op, IrInst *a, uint64_t k) {
  if (k == 0 && op != IR_AND)   // 足す・ずらす量が 0
    return a;
  return ir_d2(op, a, ir_const_before(ir_div_pos, (int64_t)k));
}

static IrInst *ir_dmulh(IrInst *a, uint64_t m, bool sign) {
  IrInst *in = ir_dk(IR_MULH, a, m);
  in->sign = sign;
  return in;
}

// 割り切れるとわかっている割り算 n / c（ポインタの差。2026-12-28。GCC と同じ）: 2 のべき乗の分は算術シフト、残りの奇数は、
// 2^64 を法とする逆数の掛け算（商と余りの補正が要らない）
IrInst *ir_div_exact(IrInst *n, uint64_t c) {
  int k = ir_ctz(c);
  if (k)
    n = ir_bin(IR_SAR, n, ir_const(k));
  c >>= k;
  if (c == 1)
    return n;
  uint64_t inv = c;             // 下の 3 ビットは正しい。1 回ごとに正しいビットが倍になる（Newton 法）
  for (int i = 0; i < 5; i++)
    inv *= 2 - c * inv;
  return ir_bin(IR_MUL, n, ir_const((int64_t)inv));
}

static int ir_ceil_log2(uint64_t c) {
  int l = 0;
  while (l < 64 && (1ULL << l) < c)
    l++;
  return l;
}

// n < 2^N（N は 32 まで。sgn なら |n| <= 2^N、N は 31）に使える、いちばん小さい s と M。64 ビットの積に入らなければ
// false（N が 32 で、33 ビットの M が要る 7 など）
static bool ir_div_magic(uint64_t c, int N, uint64_t *M, int *s) {
  for (int k = 0; k < 64; k++) {
    uint64_t p = 1ULL << k, m = p / c + 1, e = m * c - p;
    if (e > (UINT64_MAX >> N) || (e << N) > p)
      continue;
    *M = m;
    *s = k;
    return m <= 1ULL << (64 - N);
  }
  return false;
}

// 0 <= n < 2^N（N は 32 まで）の n / c
static IrInst *ir_udiv32(IrInst *n, uint64_t c, int N) {
  if (c >> N)
    return ir_const_before(ir_div_pos, 0);
  uint64_t m;
  int s, k = 0;
  if (ir_div_magic(c, N, &m, &s))
    return ir_dk(IR_SHR, ir_dk(IR_MUL, n, m), s);
  while (!(c >> k & 1))
    k++;
  if (k && ir_div_magic(c >> k, N - k, &m, &s))
    return ir_dk(IR_SHR, ir_dk(IR_MUL, ir_dk(IR_SHR, n, k), m), s);
  return ir_dmulh(n, UINT64_MAX / c + 1, false);    // 2^64 / c + 1（e <= c < 2^32 なので正しい）
}

// 2^(64 + s) / c を順に求める: M = q + 1、e = c - r（c は 2 のべき乗でない）
typedef struct {
  uint64_t c, q, r;
  int s;
} IrDivWide;

static IrDivWide ir_wide(uint64_t c) {
  return (IrDivWide){c, UINT64_MAX / c, UINT64_MAX % c + 1, 0};
}

static void ir_wide_next(IrDivWide *w) {
  bool up = w->r >= w->c - w->r;
  w->q = w->q * 2 + up;
  w->r = up ? w->r - (w->c - w->r) : w->r * 2;
  w->s++;
}

// 64 ビットの符号なしの n / c
static IrInst *ir_udiv64(IrInst *n, uint64_t c) {
  if (c >> 63)      // 商は 0 か 1
    return NULL;
  int k = 0;
  for (;; ) {
    int l = ir_ceil_log2(c);
    IrDivWide w = ir_wide(c);
    for (; w.s < l; ir_wide_next(&w))
      if (w.c - w.r <= 1ULL << (w.s + k))
        return ir_dk(IR_SHR, ir_dmulh(ir_dk(IR_SHR, n, k), w.q + 1, false), w.s);
    if (c & 1) {
      // 65 ビットの M = 2^64 + m: q = ((n - t) / 2 + t) >> (l - 1)、t = n * m の上位
      IrInst *t = ir_dmulh(n, w.q + 1, false);
      return ir_dk(IR_SHR, ir_d2(IR_ADD, ir_dk(IR_SHR, ir_d2(IR_SUB, n, t), 1), t), l - 1);
    }
    while (!(c & 1))   // 偶数なら先にずらす（n が短くなるので、次は必ず見つかる）
      c >>= 1, k++;
  }
}

// 符号つきの n / c（c >= 2）。w なら 32 ビット
static IrInst *ir_sdiv(IrInst *n, uint64_t c, bool w) {
  int bits = w ? 32 : 64;
  IrInst *q, *neg;
  if (!(c & (c - 1))) {
    // 2^k: 負なら 2^k - 1 を足してからずらす（n は符号拡張してあるので、上の k ビットがどれも符号）
    int k = ir_ceil_log2(c);
    IrInst *sg = w || k == 1 ? n : ir_dk(IR_SAR, n, 63);
    IrInst *t = ir_dk(IR_SHR, sg, 64 - k);
    return ir_dk(IR_SAR, ir_d2(IR_ADD, n, t), k);
  }
  if (w) {
    uint64_t m;
    int s;
    if (!ir_div_magic(c, 31, &m, &s))
      return NULL;
    q = ir_dk(IR_SAR, ir_dk(IR_MUL, n, m), s);
  } else {
    IrDivWide d = ir_wide(c);
    while (d.c - d.r > 2ULL << d.s)
      ir_wide_next(&d);
    q = ir_dmulh(n, d.q + 1, true);
    if ((d.q + 1) >> 63)      // M は符号つきでは M - 2^64 なので、n を足す
      q = ir_d2(IR_ADD, q, n);
    q = ir_dk(IR_SAR, q, d.s);
  }
  neg = ir_dk(IR_SAR, n, bits - 1);
  q = ir_d2(IR_SUB, q, neg);
  q->nsw = w;
  return q;
}

// int の値の下限: 値は min(lo, 調べている途中の phi（self のとき）) 以上。あふれない足し算と、増えるだけのループの変数を
// たどる（(x + dx + W) % W の dx が -1 から 1 まで など）。いちばん外の phi まで戻ったとき、輪を回って来る値が自分以上
// なら、下限は輪の外から来る値で決まる（帰納法）ので、self を外せる
typedef struct {
  int64_t lo;
  bool self;
} IrLo;

#define IR_LO_NONE ((IrLo){INT32_MIN, false})
TLS static IrInst *ir_lo_phis[8];

static IrLo ir_lo_add(IrLo a, IrLo b) {
  if ((a.self && (b.self || b.lo < 0)) || (b.self && a.lo < 0))
    return IR_LO_NONE;      // 途中の phi より小さくなりうる
  return (IrLo){MAX(a.lo + b.lo, INT32_MIN), a.self || b.self};
}

static IrLo ir_lo(IrInst *v, int depth, int nphi) {
  v = ir_resolve(v);
  if (v->op == IR_CONST)
    return v->imm < INT32_MIN || v->imm > INT32_MAX ? IR_LO_NONE : (IrLo){v->imm, false};
  if (v->op == IR_PHI && !v->fp) {
    for (int i = 0; i < nphi; i++)
      if (ir_lo_phis[i] == v)
        return (IrLo){INT32_MAX, true};
    if (nphi == 8 || depth > 12)
      return IR_LO_NONE;
    ir_lo_phis[nphi] = v;
    IrLo r = {INT32_MAX, false};
    for (int i = 0; i < v->nargs && r.lo > INT32_MIN; i++) {
      IrLo x = ir_lo(v->args[i], depth + 1, nphi + 1);
      r = (IrLo){MIN(r.lo, x.lo), r.self || x.self};
    }
    if (nphi == 0)
      r.self = false;
    return r;
  }
  if ((v->op == IR_ADD || v->op == IR_SUB) && v->nsw && depth <= 12) {
    if (v->op == IR_ADD)
      return ir_lo_add(ir_lo(v->a, depth + 1, nphi), ir_lo(v->b, depth + 1, nphi));
    IrInst *k = ir_resolve(v->b);
    if (k->op == IR_CONST && k->imm > INT32_MIN && k->imm <= INT32_MAX)
      return ir_lo_add(ir_lo(v->a, depth + 1, nphi), (IrLo){-k->imm, false});
    return IR_LO_NONE;
  }
  return ir_fits(v, 31, false) ? (IrLo){0, false} : IR_LO_NONE;
}

// int の値が負にならないか
bool ir_nonneg(IrInst *v) { return ir_lo(v, 0, 0).lo >= 0; }

// 割り算・余り in を置き換える値（置き換えないなら NULL）
static IrInst *ir_div_expand(IrInst *in) {
  bool sign = in->op == IR_SDIV || in->op == IR_SREM, rem = in->op == IR_SREM || in->op == IR_UREM;
  IrInst *n = in->a;
  uint64_t c = (uint64_t)in->b->imm;
  bool neg = sign && in->b->imm < 0;
  if (neg)
    c = 0 - c;
  if (c == 0 || (sign && c >> 63) || n->op == IR_CONST)
    return NULL;
  if (c == 1 && rem)
    return ir_const_before(in, 0);
  int N = 0;      // 0 <= n < 2^N とわかる N（わからなければ 0）
  static const int widths[] = {8, 16, 31, 32};
  for (int i = 0; i < 4 && !N; i++)
    if (ir_fits(n, widths[i], false))
      N = widths[i];
  bool w = sign && (in->nsw || ir_fits(n, 32, true));
  if (!N && sign && w && in->nsw && ir_lo(n, 0, 0).lo >= 0)
    N = 31;
  bool pow2 = !(c & (c - 1));
  if (pow2 && rem && (N || !sign))
    return ir_dk(IR_AND, n, c - 1);
  IrInst *q;
  if (c == 1)
    q = n;
  else if (pow2 && (N || !sign))
    q = ir_dk(IR_SHR, n, ir_ceil_log2(c));
  else if (N)
    q = ir_udiv32(n, c, N);
  else if (sign)
    q = ir_sdiv(n, c, w);
  else
    q = ir_udiv64(n, c);
  if (!q)
    return NULL;
  if (rem) {
    // n - q * c（2^k は q の下位を 0 にしたものなので、ずらす）。c の符号は余りに効かない
    IrInst *p = pow2 ? ir_dk(IR_SHL, q, ir_ceil_log2(c)) : ir_dk(IR_MUL, q, c);
    IrInst *r = ir_d2(IR_SUB, n, p);
    if (w && !pow2)
      p->nsw = true;
    r->nsw = w;
    if (!sign && N)
      p->wform = r->wform = true;
    return r;
  }
  if (neg) {
    q = ir_d2(IR_NEG, q, NULL);
    q->nsw = w;
  }
  return q;
}

// (y / c1) / c2 を y / (c1 * c2) に、(y / c1) % c2 を y / c1 - y / (c1 * c2) * c2 に（2026-12-23）。命令の数は変わらず、前の
// 割り算の答えを待たずに始められる（2 桁ずつ取り出すループなど。ir_unroll_div）
static void ir_div_chain(void) {
  for (int b = 0; b < ir_nblocks; b++)
    for (IrInst *in = ir_blocks[b]->reachable ? ir_blocks[b]->first : NULL; in; in = in->next) {
      if (in->op != IR_SDIV && in->op != IR_UDIV && in->op != IR_SREM && in->op != IR_UREM)
        continue;
      bool sign = in->op == IR_SDIV || in->op == IR_SREM, rem = in->op == IR_SREM || in->op == IR_UREM;
      IrInst *x = in->a = ir_resolve(in->a), *k = in->b = ir_resolve(in->b);
      if (x->op != (sign ? IR_SDIV : IR_UDIV) || (!rem && (x->nsw != in->nsw || x->wform != in->wform)))
        continue;
      IrInst *y = ir_resolve(x->a), *k1 = ir_resolve(x->b);
      if (k->op != IR_CONST || k1->op != IR_CONST || k->imm < 2 || k1->imm < 2 || k->imm > INT32_MAX ||
          k1->imm > INT32_MAX || k->imm * k1->imm > INT32_MAX || !(k->imm & (k->imm - 1)) || !(k1->imm & (k1->imm - 1)))
        continue;
      // 新しい割り算は、前の割り算 x と並べて始める（別のブロックなら、使わないことがあっても先に。待つ間にできる）
      ir_div_pos = x;
      IrInst *q = ir_d2(x->op, y, ir_const_before(x, k->imm * k1->imm));
      q->nsw = x->nsw;
      q->wform = x->wform;
      q->size = x->size;
      q->sign = x->sign;
      ir_div_extra--;
      ir_repl_pending = true;
      if (!rem) {
        in->repl = q;
        continue;
      }
      ir_div_pos = in;
      IrInst *p = ir_d2(IR_MUL, q, k), *r = ir_d2(IR_SUB, x, p);
      p->nsw = r->nsw = in->nsw;
      p->wform = r->wform = !sign && ir_fits(x, 32, false);
      in->repl = r;
    }
}

void ir_div_const(void) {
  if (!ir_has_div)
    return;
  ir_div_chain();
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable)
      continue;
    for (IrInst *in = bb->first; in; in = in->next) {
      if (in->op != IR_SDIV && in->op != IR_UDIV && in->op != IR_SREM && in->op != IR_UREM)
        continue;
      if (in->repl)       // ir_div_chain がまとめた
        continue;
      in->a = ir_resolve(in->a);
      in->b = ir_resolve(in->b);
      if (in->b->op != IR_CONST)
        continue;
      ir_div_pos = in;
      IrInst *r = ir_div_expand(in);
      if (r) {
        in->repl = r;
        ir_repl_pending = true;
        ir_div_extra--;       // 元の割り算の分
      }
    }
  }
  if (ir_repl_pending)
    ir_fixup();
}
