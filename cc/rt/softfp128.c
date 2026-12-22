// long double（IEEE 754 binary128）のソフトウェア演算。libgcc の同名の関数の代わり
//
// slimcc-a64 は long double の演算・比較・変換をこれらの関数の呼び出しにする（gen_arith.c など）。
// 結果、丸めモード（FPCR.RMode）、例外フラグ（FPSR の IOC・DZC・OFC・UFC・IXC）は libgcc と同じにする。
// 確認: cc/rt/test_softfp.c（Pi 5 上で libgcc と結果・フラグをビット単位で比べる）
//
// 128 ビットの値は 64 ビット 2 つ（hi、lo）で表す（slimcc は __int128 を _BitInt(128) として扱い遅いため）。
// 出典: IEEE 754-2008（binary128 の形式、丸め、例外）、ARM DDI 0487（FPCR、FPSR のビットの位置）

// 比較・変換は softfp128_conv.c

#include "softfp128_int.h"

//
// 四則演算
//

//
// 速い道: 両方が正規化数のとき。128 ビットの値を 2 つの 64 ビットの局所変数（hi、lo）で持つ
// （slimcc は構造体をいつもメモリに置くが、アドレスを取らないスカラーの局所変数はレジスタに置ける）。
// 手順は add_sub・mul_slow と同じで、結果も同じ
//

#define IS_NORMAL(hi) ((((hi) >> 48) & EXP_MAX) - 1 < EXP_MAX - 1)

static F128 add_fast(uint64_t ahi, uint64_t alo, uint64_t bhi, uint64_t blo) {
  int as = ahi >> 63, bs = bhi >> 63;
  int32_t ae = (ahi >> 48) & EXP_MAX, be = (bhi >> 48) & EXP_MAX;
  uint64_t ah = (ahi & FRAC_HI_MASK) | HIDDEN_HI, al = alo;
  uint64_t bh = (bhi & FRAC_HI_MASK) | HIDDEN_HI, bl = blo;

  // |a| >= |b| にする
  if (ae < be || (ae == be && (ah < bh || (ah == bh && al < bl)))) {
    int ts = as;
    as = bs;
    bs = ts;
    int32_t te = ae;
    ae = be;
    be = te;
    uint64_t t = ah;
    ah = bh;
    bh = t;
    t = al;
    al = bl;
    bl = t;
  }

  // 仮数部を 3 ビット左にずらして余裕を取り、b を指数の差だけ右へ（はみ出しは sticky）
  int d = ae - be;
  ah = (ah << 3) | (al >> 61);
  al <<= 3;
  bh = (bh << 3) | (bl >> 61);
  bl <<= 3;
  bool sticky = false;
  if (d >= 120) {
    sticky = (bh | bl) != 0;
    bh = bl = 0;
  } else if (d >= 64) {
    sticky = bl != 0 || (bh & ((1ULL << (d - 64)) - 1)) != 0;
    bl = bh >> (d - 64);
    bh = 0;
  } else if (d > 0) {
    sticky = (bl & ((1ULL << d) - 1)) != 0;
    bl = (bl >> d) | (bh << (64 - d));
    bh >>= d;
  }
  if (sticky)
    bl |= 1;

  uint64_t sh, sl;
  int32_t exp = ae;
  if (as == bs) {
    sl = al + bl;
    sh = ah + bh + (sl < al);
  } else {
    sl = al - bl;
    sh = ah - bh - (al < bl);
    if (!(sh | sl))
      return make_zero(round_mode() == RM_DOWN);
  }

  // 先頭を（3 ビット左の）ビット 115 にそろえる
  int lead = 127 - (sh ? clz64(sh) : 64 + clz64(sl));
  if (lead > 115) {
    int k = lead - 115;
    bool lost = (sl & ((1ULL << k) - 1)) != 0;
    sl = (sl >> k) | (sh << (64 - k));
    sh >>= k;
    if (lost)
      sl |= 1;
    exp += k;
  } else if (lead < 115) {
    int k = 115 - lead;
    if (k >= 64) {
      sh = sl << (k - 64);
      sl = 0;
    } else {
      sh = (sh << k) | (sl >> (64 - k));
      sl <<= k;
    }
    exp -= k;
  }

  // 下位 3 ビットを extra（上位ほど重い）にする
  uint64_t extra = (sl & 7) << 61;
  sl = (sl >> 3) | (sh << 61);
  sh >>= 3;
  int ex = 0;
  F128 r = round_pack_s(as, exp, sh, sl, extra, &ex);
  raise_flags(ex);
  return r;
}

// 64 × 64 → 128（hi、lo に入れる）
#define MUL64(hi, lo, a, b) do {                                              \
  uint64_t m_a = (a), m_b = (b);                                              \
  uint64_t m_a0 = (uint32_t)m_a, m_a1 = m_a >> 32;                            \
  uint64_t m_b0 = (uint32_t)m_b, m_b1 = m_b >> 32;                            \
  uint64_t m_p00 = m_a0 * m_b0, m_p01 = m_a0 * m_b1;                          \
  uint64_t m_p10 = m_a1 * m_b0, m_p11 = m_a1 * m_b1;                          \
  uint64_t m_mid = (m_p00 >> 32) + (uint32_t)m_p01 + (uint32_t)m_p10;         \
  (hi) = m_p11 + (m_p01 >> 32) + (m_p10 >> 32) + (m_mid >> 32);               \
  (lo) = (m_mid << 32) | (uint32_t)m_p00;                                     \
} while (0)

static F128 mul_fast(uint64_t ahi, uint64_t alo, uint64_t bhi, uint64_t blo) {
  int sign = (ahi ^ bhi) >> 63;
  int32_t exp = (int32_t)((ahi >> 48) & EXP_MAX) + (int32_t)((bhi >> 48) & EXP_MAX) - BIAS;
  uint64_t ah = (ahi & FRAC_HI_MASK) | HIDDEN_HI, bh = (bhi & FRAC_HI_MASK) | HIDDEN_HI;

  // 113 ビット × 113 ビット → 226 ビット（w3:w2:w1:w0。先頭はビット 224 か 225）
  uint64_t llh, lll, lhh, lhl, hlh, hll, hhh, hhl;
  MUL64(llh, lll, alo, blo);
  MUL64(lhh, lhl, alo, bh);
  MUL64(hlh, hll, ah, blo);
  MUL64(hhh, hhl, ah, bh);
  uint64_t w0 = lll;
  uint64_t m = llh + lhl;
  uint64_t mc = m < llh;
  m += hll;
  mc += m < hll;
  uint64_t w1 = m;
  uint64_t t = hhl + lhh;
  uint64_t tc = t < hhl;
  t += hlh;
  tc += t < hlh;
  t += mc;
  tc += t < mc;
  uint64_t w2 = t, w3 = hhh + tc;

  // 右に 64 + b ビット（b は 48 か 49）ずらす。sig は下位 128 ビット、extra はその下の 64 ビット
  int b = 48;
  if (w3 >> (225 - 192) & 1) {
    b = 49;
    exp++;
  }
  uint64_t sl = (w1 >> b) | (w2 << (64 - b));
  uint64_t sh = (w2 >> b) | (w3 << (64 - b));
  uint64_t extra = (w0 >> b) | (w1 << (64 - b));
  if (w0 & ((1ULL << b) - 1))
    extra |= 1;
  int ex = 0;
  F128 r = round_pack_s(sign, exp, sh, sl, extra, &ex);
  raise_flags(ex);
  return r;
}

static F128 add_sub(F128 fa, F128 fb, bool negate_b) {
  int ex = 0;
  Unpacked a = unpack(fa), b = unpack(fb);
  if (negate_b)
    b.sign ^= 1;
  F128 r;

  if (a.cls == C_NAN || b.cls == C_NAN) {
    r = propagate_nan(fa, fb, &ex);
    raise_flags(ex);
    return r;
  }
  if (a.cls == C_INF || b.cls == C_INF) {
    if (a.cls == C_INF && b.cls == C_INF && a.sign != b.sign) {
      raise_flags(EX_INVALID);
      return make_nan_default();
    }
    return make_inf(a.cls == C_INF ? a.sign : b.sign);
  }
  if (a.cls == C_ZERO && b.cls == C_ZERO) {
    if (a.sign == b.sign)
      return make_zero(a.sign);
    return make_zero(round_mode() == RM_DOWN);
  }
  if (a.cls == C_ZERO) {
    r = fb;
    if (negate_b)
      r.w.hi ^= 1ULL << 63;
    return r;
  }
  if (b.cls == C_ZERO)
    return fa;

  // |a| >= |b| にする
  if (a.exp < b.exp || (a.exp == b.exp && u_cmp(a.sig, b.sig) < 0)) {
    Unpacked t = a;
    a = b;
    b = t;
  }

  // 仮数部を 3 ビット左にずらして余裕を取り、b を指数の差だけ右へ（はみ出しは sticky）
  int d = a.exp - b.exp;
  U128 sa = u_shl(a.sig, 3);
  U128 sb = u_shl(b.sig, 3);
  bool sticky = false;
  if (d >= 120) {
    sticky = !u_is_zero(sb);
    sb = u128(0, 0);
  } else if (d > 0) {
    U128 lost = u_sub(sb, u_shl(u_shr(sb, d), d));
    sticky = !u_is_zero(lost);
    sb = u_shr(sb, d);
  }
  if (sticky)
    sb.lo |= 1;

  U128 s;
  int32_t exp = a.exp;
  if (a.sign == b.sign) {
    s = u_add(sa, sb);
  } else {
    s = u_sub(sa, sb);
    if (u_is_zero(s))
      return make_zero(round_mode() == RM_DOWN);
  }

  // 先頭を（3 ビット左の）ビット 115 にそろえる。指数は 0 以下になってもよい（round_pack が
  // 非正規化数にする）
  int lead = 127 - u_clz(s);
  if (lead > 115) {
    int sh = lead - 115;
    bool lost = s.lo & ((1ULL << sh) - 1);
    s = u_shr(s, sh);
    if (lost)
      s.lo |= 1;
    exp += sh;
  } else if (lead < 115) {
    s = u_shl(s, 115 - lead);
    exp -= 115 - lead;
  }

  // 下位 3 ビットを extra（上位ほど重い）にする
  uint64_t extra = (s.lo & 7) << 61;
  r = round_pack(a.sign, exp, u_shr(s, 3), extra, &ex);
  raise_flags(ex);
  return r;
}

long double RT(__addtf3)(long double a, long double b) {
  F128 fa = {.f = a}, fb = {.f = b};
  if (IS_NORMAL(fa.w.hi) && IS_NORMAL(fb.w.hi))
    return add_fast(fa.w.hi, fa.w.lo, fb.w.hi, fb.w.lo).f;
  return add_sub(fa, fb, false).f;
}

long double RT(__subtf3)(long double a, long double b) {
  F128 fa = {.f = a}, fb = {.f = b};
  if (IS_NORMAL(fa.w.hi) && IS_NORMAL(fb.w.hi))
    return add_fast(fa.w.hi, fa.w.lo, fb.w.hi ^ (1ULL << 63), fb.w.lo).f;
  return add_sub(fa, fb, true).f;
}

// 256 ビットの値（w[3] が最上位）を右に sh（0〜127）ずらし、sig と extra（次の 64 ビット。
// それより下が 0 でなければ extra の最下位ビットを立てる）にする
static void shr256(const uint64_t w[4], int sh, U128 *sig, uint64_t *extra) {
  uint64_t t[5] = {0, w[0], w[1], w[2], w[3]}; // t[0] は余り（下にはみ出したもの）
  // 64 ビット単位でずらす
  int words = sh / 64, bits = sh % 64;
  uint64_t sticky = 0;
  for (int k = 0; k < words; k++) {
    sticky |= t[0];
    for (int j = 0; j < 4; j++)
      t[j] = t[j + 1];
    t[4] = 0;
  }
  if (bits) {
    sticky |= t[0] << (64 - bits);
    for (int j = 0; j < 4; j++)
      t[j] = (t[j] >> bits) | (t[j + 1] << (64 - bits));
    t[4] >>= bits;
  }
  // t[1..4] がずらした後の値（t[0] はその下の 64 ビット）。sig は下位 128 ビット、extra はその下
  *sig = u128(t[2], t[1]);
  *extra = t[0] | (sticky != 0);
}

static long double mul_slow(long double fa_, long double fb_) {
  F128 fa = {.f = fa_}, fb = {.f = fb_};
  int ex = 0;
  Unpacked a = unpack(fa), b = unpack(fb);
  int sign = a.sign ^ b.sign;
  F128 r;
  if (a.cls == C_NAN || b.cls == C_NAN) {
    r = propagate_nan(fa, fb, &ex);
    raise_flags(ex);
    return r.f;
  }
  if (a.cls == C_INF || b.cls == C_INF) {
    if (a.cls == C_ZERO || b.cls == C_ZERO) {
      raise_flags(EX_INVALID);
      return make_nan_default().f;
    }
    return make_inf(sign).f;
  }
  if (a.cls == C_ZERO || b.cls == C_ZERO)
    return make_zero(sign).f;

  // 113 ビット × 113 ビット → 226 ビット（先頭はビット 224 か 225）
  U128 ll = mul64(a.sig.lo, b.sig.lo), lh = mul64(a.sig.lo, b.sig.hi);
  U128 hl = mul64(a.sig.hi, b.sig.lo), hh = mul64(a.sig.hi, b.sig.hi);
  uint64_t w[4] = {ll.lo, 0, 0, 0};
  U128 mid = u_add(u128(0, ll.hi), u128(0, lh.lo));
  mid = u_add(mid, u128(0, hl.lo));
  w[1] = mid.lo;
  U128 top = u_add(u128(hh.hi, hh.lo), u128(0, lh.hi));
  top = u_add(top, u128(0, hl.hi));
  top = u_add(top, u128(0, mid.hi));
  w[2] = top.lo;
  w[3] = top.hi;

  int32_t exp = a.exp + b.exp - BIAS;
  int sh = 112;
  if (w[3] >> (225 - 192) & 1) {
    sh = 113;
    exp++;
  }
  U128 sig;
  uint64_t extra;
  shr256(w, sh, &sig, &extra);
  r = round_pack(sign, exp, sig, extra, &ex);
  raise_flags(ex);
  return r.f;
}

long double RT(__multf3)(long double a, long double b) {
  F128 fa = {.f = a}, fb = {.f = b};
  if (IS_NORMAL(fa.w.hi) && IS_NORMAL(fb.w.hi))
    return mul_fast(fa.w.hi, fa.w.lo, fb.w.hi, fb.w.lo).f;
  return mul_slow(a, b);
}

// 多倍長の割り算 u ÷ v（数字は 32 ビット、下位から。m 桁 ÷ n 桁、v の最上位の数字は 0 でないこと）。
// 商（m - n + 1 桁）を q に入れ、余りが 0 でなければ true。u は壊す。
// 出典: Knuth, TAOCP vol. 2, 4.3.1 Algorithm D、Hacker's Delight 9-2 節（divmnu）
static bool div_knuth(uint32_t *u, int m, const uint32_t *v0, int n, uint32_t *q) {
  // 正規化: v の最上位の数字の最上位ビットが 1 になるようにずらす
  int sh = clz64(v0[n - 1]) - 32;
  uint32_t v[4], un[11];
  for (int i = n - 1; i > 0; i--)
    v[i] = (v0[i] << sh) | (sh ? (uint32_t)((uint64_t)v0[i - 1] >> (32 - sh)) : 0);
  v[0] = v0[0] << sh;
  un[m] = sh ? (uint32_t)((uint64_t)u[m - 1] >> (32 - sh)) : 0;
  for (int i = m - 1; i > 0; i--)
    un[i] = (u[i] << sh) | (sh ? (uint32_t)((uint64_t)u[i - 1] >> (32 - sh)) : 0);
  un[0] = u[0] << sh;

  for (int j = m - n; j >= 0; j--) {
    // 商の数字の見積もり（上位 2 桁 ÷ v の最上位の数字）。大きすぎれば 1〜2 回減らす
    uint64_t num = (uint64_t)un[j + n] << 32 | un[j + n - 1];
    uint64_t qhat = num / v[n - 1];
    uint64_t rhat = num - qhat * v[n - 1];
    while (qhat >= (1ULL << 32) || qhat * v[n - 2] > (rhat << 32 | un[j + n - 2])) {
      qhat--;
      rhat += v[n - 1];
      if (rhat >= (1ULL << 32))
        break;
    }
    // un[j..j+n] -= qhat × v
    int64_t t;
    uint64_t k = 0;
    for (int i = 0; i < n; i++) {
      uint64_t p = qhat * v[i];
      t = (int64_t)un[i + j] - (int64_t)k - (int64_t)(p & 0xFFFFFFFF);
      un[i + j] = (uint32_t)t;
      k = (p >> 32) - (uint64_t)(t >> 32);
    }
    t = (int64_t)un[j + n] - (int64_t)k;
    un[j + n] = (uint32_t)t;
    q[j] = (uint32_t)qhat;
    if (t < 0) {
      // 引きすぎたので 1 回足し戻す
      q[j]--;
      uint64_t c = 0;
      for (int i = 0; i < n; i++) {
        c += (uint64_t)un[i + j] + v[i];
        un[i + j] = (uint32_t)c;
        c >>= 32;
      }
      un[j + n] += (uint32_t)c;
    }
  }
  for (int i = 0; i < n; i++)
    if (un[i])
      return true;
  return false;
}

long double RT(__divtf3)(long double fa_, long double fb_) {
  F128 fa = {.f = fa_}, fb = {.f = fb_};
  int ex = 0;
  Unpacked a = unpack(fa), b = unpack(fb);
  int sign = a.sign ^ b.sign;
  F128 r;
  if (a.cls == C_NAN || b.cls == C_NAN) {
    r = propagate_nan(fa, fb, &ex);
    raise_flags(ex);
    return r.f;
  }
  if (a.cls == C_INF) {
    if (b.cls == C_INF) {
      raise_flags(EX_INVALID);
      return make_nan_default().f;
    }
    return make_inf(sign).f;
  }
  if (b.cls == C_INF)
    return make_zero(sign).f;
  if (b.cls == C_ZERO) {
    if (a.cls == C_ZERO) {
      raise_flags(EX_INVALID);
      return make_nan_default().f;
    }
    raise_flags(EX_DIVZERO);
    return make_inf(sign).f;
  }
  if (a.cls == C_ZERO)
    return make_zero(sign).f;

  U128 q;
  // 商 Q = floor(rem0 × 2^176 / b.sig)（177 ビット）を求める。rem0 は [b.sig, 2 × b.sig) にそろえる。
  // Q の上位 113 ビットが仮数部、下位 64 ビットが extra、余りが 0 でなければ sticky
  int32_t exp = a.exp - b.exp + BIAS;
  U128 rem = a.sig;
  if (u_cmp(rem, b.sig) < 0) {
    rem = u_shl(rem, 1);
    exp--;
  }
  // 32 ビットずつの数字（下位から）にして、Knuth の Algorithm D で割る
  uint32_t u[10] = {0}, v[4], qd[7];
  u[5] = (uint32_t)rem.lo << 16;                            // rem0 << 176（176 = 5 × 32 + 16）
  u[6] = (uint32_t)(rem.lo >> 16);
  u[7] = (uint32_t)(rem.lo >> 48) | (uint32_t)(rem.hi << 16);
  u[8] = (uint32_t)(rem.hi >> 16);
  u[9] = (uint32_t)(rem.hi >> 48);
  v[0] = (uint32_t)b.sig.lo;
  v[1] = (uint32_t)(b.sig.lo >> 32);
  v[2] = (uint32_t)b.sig.hi;
  v[3] = (uint32_t)(b.sig.hi >> 32);
  bool nonzero_rem = div_knuth(u, 10, v, 4, qd);
  // Q は 177 ビットなので qd[6] は 0。qd[5]〜qd[2] が仮数部（Q >> 64）、qd[1]・qd[0] が extra
  q = u128((uint64_t)qd[5] << 32 | qd[4], (uint64_t)qd[3] << 32 | qd[2]);
  uint64_t extra = (uint64_t)qd[1] << 32 | qd[0];
  if (nonzero_rem)
    extra |= 1;
  r = round_pack(sign, exp, q, extra, &ex);
  raise_flags(ex);
  return r.f;
}
