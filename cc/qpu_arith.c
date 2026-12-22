// OpenMP の target を GPU に: float の割り算・平方根、int の掛け算・割り算、変換

#include "qpu_int.h"

static void qg_uge_flags(QGen *g, int x, int y);

// 2 の何乗か（でなければ -1）
static int qg_log2(int64_t v) {
  if (v <= 0 || (v & (v - 1)))
    return -1;
  int k = 0;
  while (v > 1)
    v >>= 1, k++;
  return k;
}

// SFU（特別な関数の装置）: reg に書くと、2 命令後に r4 に結果（1/x・1/√x。近い値）。x は返さない
static int qg_sfu(QGen *g, const char *reg, int x) {
  if (x < 0)
    return -1;
  char line[64];
  snprintf(line, sizeof line, "mov %s, %s", reg, qg_name(x));
  qg_line(g, line, -1, &x, 1);
  qg_raw(g, "nop");
  qg_raw(g, "nop");
  int t = qg_temp(g);
  if (t < 0)
    return -1;
  snprintf(line, sizeof line, "mov %s, r4", qg_name(t));
  qg_line(g, line, t, NULL, 0);
  g->nops += 4;
  return t;
}

// 1/b: SFU の近い値を Newton 法で 1 回直す（r = r * (2 - b * r)）。0 で割ると NaN（C は inf）
static int qg_recip(QGen *g, int b) {
  if (b < 0)
    return -1;
  int r = qg_sfu(g, "sfu_recip", b);
  if (r < 0)
    return -1;
  int e = qg_temp(g);
  if (e < 0)
    return -1;
  qg_op(g, "fmul", e, b, r);
  qg_op(g, "fsub", e, qg_const(g, 0x40000000u), e);    // 2.0
  qg_op(g, "fmul", r, r, e);
  qg_consume(g, e);
  return r;
}

// √x = x * (1/√x)。1/√x は SFU の近い値を Newton 法で 1 回直す（y = y * (1.5 - x/2 * y * y)）。x が 0 なら 0
int qg_sqrt(QGen *g, int x) {
  if (x < 0)
    return -1;
  int keep = qg_temp(g);
  if (keep < 0)
    return -1;
  qg_op(g, "mov", keep, x, -1);
  qg_consume(g, x);
  int y = qg_sfu(g, "sfu_recipsqrt", keep);
  int t = qg_temp(g);
  if (y < 0 || t < 0)
    return -1;
  qg_op(g, "fmul", t, y, y);
  qg_op(g, "fmul", t, t, keep);
  qg_op(g, "fmul", t, t, qg_const(g, 0x3f000000u));     // 0.5
  qg_op(g, "fsub", t, qg_const(g, 0x3fc00000u), t);     // 1.5
  qg_op(g, "fmul", y, y, t);
  // s = x * y を、残りで 1 回直す: s += (y / 2) * (x - s * s)
  int sres = qg_temp(g);
  if (sres < 0)
    return -1;
  qg_op(g, "fmul", sres, y, keep);
  qg_op(g, "fmul", t, sres, sres);
  qg_op(g, "fsub", t, keep, t);
  qg_op(g, "fmul", y, y, qg_const(g, 0x3f000000u));     // 0.5
  qg_op(g, "fmul", t, t, y);
  qg_op(g, "fadd", sres, sres, t);
  // 負の数は NaN、±0 はそのまま（C と同じ）
  qg_op2(g, "mov", "", true, -1, keep, -1);              // N: 符号のビット
  qg_op2(g, "mov", ".ifn", false, sres, qg_const(g, 0x7fc00000u), -1);
  qg_op2(g, "and", "", true, -1, keep, qg_const(g, 0x7fffffffu));   // Z: ±0
  qg_op2(g, "mov", ".ifz", false, sres, keep, -1);
  qg_consume(g, t);
  qg_consume(g, y);
  qg_consume(g, keep);
  return sres;
}

// float の定数が 2 のべき乗なら、その逆数のビット（掛け算で同じ答え）。でなければ 0
static uint32_t qg_pow2_recip(Node *n) {
  FPVal fv;
  if (!qg_is_f32(n->ty) || !is_const_fp(n, &fv))
    return 0;
  uint32_t b = fv.chunk32[0], e = b >> 23 & 0xff;
  if ((b & 0x7fffff) || e < 2 || e > 252)
    return 0;
  return (b & 0x80000000u) | (254 - e) << 23;
}

static int qg_shamt(QGen *g, int k) {
  return qg_const(g, (uint32_t)(k <= 15 ? k : k - 32));
}

// 32 ビットの掛け算（積の下 32 ビット。符号のあるなしで同じ）。mul24 は下 24 ビットどうしの積の下 32 ビット
// （実機で確かめた）なので、16 ビットずつに分ける: a * b = alo * blo + ((ahi * blo + alo * bhi) << 16)。
// bc は b が定数ならその値（0x10000 より小さければ bhi を省く）、でなければ -1。a は返し、b は返さない
static int qg_mul32(QGen *g, int a, int b, int64_t bc) {
  if (a < 0 || b < 0)
    return -1;
  int m = qg_const(g, 0xffffu), s16 = qg_shamt(g, 16);
  int alo = qg_temp(g), ahi = qg_temp(g);
  if (alo < 0 || ahi < 0 || m < 0)
    return -1;
  qg_op(g, "and", alo, a, m);
  qg_op(g, "shr", ahi, a, s16);
  qg_consume(g, a);
  if (bc >= 0 && bc < 0x10000) {
    qg_op(g, "mul24", ahi, ahi, b);
    qg_op(g, "shl", ahi, ahi, s16);
    qg_op(g, "mul24", alo, alo, b);
  } else {
    int blo = qg_temp(g), bhi = qg_temp(g);
    if (blo < 0 || bhi < 0)
      return -1;
    qg_op(g, "and", blo, b, m);
    qg_op(g, "shr", bhi, b, s16);
    qg_op(g, "mul24", ahi, ahi, blo);
    qg_op(g, "mul24", bhi, alo, bhi);
    qg_op(g, "add", ahi, ahi, bhi);
    qg_op(g, "shl", ahi, ahi, s16);
    qg_op(g, "mul24", alo, alo, blo);
    qg_consume(g, blo);
    qg_consume(g, bhi);
  }
  qg_op(g, "add", alo, alo, ahi);
  qg_consume(g, ahi);
  return alo;
}

// 符号なしの 32 ビットを float に（近い値。itof は符号ありなので、半分にして 2 倍し、下の 1 ビットを足す）。x は返さない
static int qg_u2f(QGen *g, int x) {
  int f = qg_temp(g), l = qg_temp(g);
  if (x < 0 || f < 0 || l < 0)
    return -1;
  qg_op(g, "shr", f, x, QG_IMM + 1);
  qg_op(g, "itof", f, f, -1);
  qg_op(g, "fadd", f, f, f);
  qg_op(g, "and", l, x, QG_IMM + 1);
  qg_op(g, "itof", l, l, -1);
  qg_op(g, "fadd", f, f, l);
  qg_consume(g, l);
  return f;
}

// int・unsigned → float（C と同じく近いほうへ、ちょうど中間なら偶数へ丸める）。QPU の itof は 0 の方向へ切り捨てる
// （実機で確かめた）ので、整数のうちに 24 ビットに丸めてから itof する。大きさ m の上位の 24 ビットより下（mask）を、
// mask / 2 と残す最下位のビットを足してから落とす。2^31 以上は半分にして itof し 2 倍する（2 倍はいつも正確）
int qg_i2f(QGen *g, int x, bool uns) {
  int m = qg_temp(g), sh = qg_temp(g), mk = qg_temp(g), t = qg_temp(g), sg = -1;
  if (x < 0 || m < 0 || sh < 0 || mk < 0 || t < 0)
    return -1;
  if (uns) {
    qg_op(g, "mov", m, x, -1);
  } else {
    sg = qg_temp(g);
    if (sg < 0)
      return -1;
    qg_op(g, "asr", t, x, qg_shamt(g, 31));   // 負なら -1
    qg_op(g, "xor", m, x, t);
    qg_op(g, "sub", m, m, t);             // |x|（INT_MIN は 0x80000000 のまま）
    qg_op(g, "and", sg, x, qg_const(g, 0x80000000u));
  }
  qg_op(g, "clz", sh, m, -1);
  qg_op(g, "sub", sh, QG_IMM + 8, sh);
  qg_op(g, "max", sh, sh, QG_IMM + 0);   // 落とすビットの数（0..8）
  qg_op(g, "shl", mk, QG_IMM + 1, sh);
  qg_op(g, "sub", mk, mk, QG_IMM + 1);   // 落とすビット
  qg_op(g, "shr", t, m, sh);
  qg_op(g, "and", t, t, QG_IMM + 1);
  qg_op(g, "and", t, t, mk);             // 残す最下位のビット（落とすものがなければ 0）
  qg_op(g, "shr", sh, mk, QG_IMM + 1);
  qg_op(g, "add", t, t, sh);
  qg_op(g, "add", t, m, t);
  qg_op(g, "not", mk, mk, -1);
  qg_op(g, "and", t, t, mk);             // 丸めた値（2^32 にあふれたら 0）
  qg_op(g, "itof", mk, t, -1);
  qg_op(g, "shr", sh, t, QG_IMM + 1);
  qg_op(g, "itof", sh, sh, -1);
  qg_op(g, "fadd", sh, sh, sh);
  qg_op2(g, "mov", "", true, -1, t, -1);  // N: 2^31 以上
  qg_op2(g, "mov", ".ifn", false, mk, sh, -1);
  g->flags_mask = -1;
  if (uns) {
    qg_uge_flags(g, m, qg_const(g, 0xffffff80u));   // ここから上は 2^32 に丸める
    qg_op2(g, "mov", ".ifz", false, mk, qg_const(g, 0x4f800000u), -1);
  } else {
    qg_op(g, "or", mk, mk, sg);
    qg_consume(g, sg);
  }
  qg_consume(g, x);
  qg_consume(g, m);
  qg_consume(g, sh);
  qg_consume(g, t);
  return mk;
}

// float → unsigned（0 の方向へ切り捨て）: 2^31 以上は 2^31 を引いて ftoi し、上のビットを立てる
int qg_f2u(QGen *g, int f) {
  int h = qg_temp(g), t = qg_temp(g), c = qg_const(g, 0x4f000000u);    // 2^31
  if (f < 0 || h < 0 || t < 0 || c < 0)
    return -1;
  qg_op(g, "fsub", h, f, c);
  qg_op(g, "ftoi", h, h, -1);
  qg_op(g, "xor", h, h, qg_const(g, 0x80000000u));
  qg_op(g, "ftoi", t, f, -1);
  qg_op2(g, "fsub", "", true, -1, f, c);      // N: 2^31 より小さい
  qg_op2(g, "mov", ".ifnn", false, t, h, -1);
  g->flags_mask = -1;
  qg_consume(g, f);
  qg_consume(g, h);
  return t;
}

// フラグを「x >= y（符号なし）の要素で Z」にする
static void qg_uge_flags(QGen *g, int x, int y) {
  int sx = qg_temp(g), sy = qg_temp(g), hb = qg_const(g, 0x80000000u);
  if (sx < 0 || sy < 0 || hb < 0)
    return;
  qg_op(g, "xor", sx, x, hb);
  qg_op(g, "xor", sy, y, hb);
  qg_op(g, "max", sy, sx, sy);
  qg_op2(g, "sub", "", true, -1, sy, sx);
  g->flags_mask = -1;
  qg_consume(g, sx);
  qg_consume(g, sy);
}

// 符号なしの割り算 n / d と余り（*q・*rem に）。商を float の近い値（少しだけ小さめにする）で見積もり、残りで 2 回
// 直し、最後に 1 つ足す。dc は d が定数ならその値（0 は定数でない）。d が 2^31 以上なら商は 0 か 1。d が 0 なら値は決まらない（C でも未定義）
static bool qg_udiv(QGen *g, int n, int d, uint32_t dc, int *q, int *rem) {
  if (n < 0 || d < 0)
    return false;
  int rb;
  if (dc) {
    // 1/d を少し小さめに（1 - 2^-19 を掛け、float に丸めたものが大きければ 1 つ下へ）
    double r = 1.0 / dc * (1.0 - 1.0 / (1 << 19));
    float f = (float)r;
    uint32_t bits;
    memcpy(&bits, &f, 4);
    if ((double)f > r)
      bits--;        // 正の数の 1 つ下の float
    rb = qg_const(g, bits);
  } else {
    int fd = qg_u2f(g, d);
    rb = qg_recip(g, fd);
    qg_consume(g, fd);
    if (rb < 0)
      return false;
    qg_op(g, "fmul", rb, rb, qg_const(g, 0x3f7fffe0u));    // 1 - 2^-19（見積もりを大きくしない）
  }
  // q = n * rb。2^31 以上は ftoi があふれるので、半分にしてから 2 倍
  int fn = qg_u2f(g, n);
  int qq = qg_temp(g), h = qg_temp(g);
  if (fn < 0 || qq < 0 || h < 0)
    return false;
  qg_op(g, "fmul", fn, fn, rb);
  qg_op(g, "ftoi", qq, fn, -1);
  qg_op(g, "fmul", h, fn, QG_IMM + 47);       // 0.5
  qg_op(g, "ftoi", h, h, -1);
  qg_op(g, "shl", h, h, QG_IMM + 1);
  qg_op2(g, "fsub", "", true, -1, fn, qg_const(g, 0x4f000000u));    // N: q < 2^31
  qg_op2(g, "mov", ".ifnn", false, qq, h, -1);
  g->flags_mask = -1;
  qg_consume(g, fn);
  qg_consume(g, h);
  // 残り r = n - q * d（0 以上、d の 2 倍と少しより小さい）。r からもう 1 回見積もる
  int r = qg_temp(g), t = qg_temp(g);
  if (r < 0 || t < 0)
    return false;
  qg_op(g, "mov", t, qq, -1);
  int p = qg_mul32(g, t, d, dc ? dc : -1);
  qg_op(g, "sub", r, n, p);
  qg_consume(g, p);
  int fr = qg_u2f(g, r);
  int q1 = qg_temp(g);
  if (fr < 0 || q1 < 0)
    return false;
  qg_op(g, "fmul", fr, fr, rb);
  qg_op(g, "ftoi", q1, fr, -1);
  qg_consume(g, fr);
  qg_op(g, "add", qq, qq, q1);
  p = qg_mul32(g, q1, d, dc ? dc : -1);
  qg_op(g, "sub", r, r, p);
  qg_consume(g, p);
  // 最後: r >= d なら 1 つ足す
  qg_uge_flags(g, r, d);
  qg_op2(g, "add", ".ifz", false, qq, qq, QG_IMM + 1);
  qg_op2(g, "sub", ".ifz", false, r, r, d);
  if (!dc || dc >= 0x80000000u) {
    // d >= 2^31: 商は n >= d なら 1
    int one = qg_temp(g), nr = qg_temp(g);
    if (one < 0 || nr < 0)
      return false;
    qg_uge_flags(g, n, d);
    qg_op(g, "mov", one, QG_IMM + 0, -1);
    qg_op2(g, "mov", ".ifz", false, one, QG_IMM + 1, -1);
    qg_op(g, "mov", nr, n, -1);
    qg_op2(g, "sub", ".ifz", false, nr, n, d);
    qg_op2(g, "mov", "", true, -1, d, -1);      // N: d の上のビット
    qg_op2(g, "mov", ".ifn", false, qq, one, -1);
    qg_op2(g, "mov", ".ifn", false, r, nr, -1);
    g->flags_mask = -1;
    qg_consume(g, one);
    qg_consume(g, nr);
  }
  if (!dc)
    qg_consume(g, rb);
  *q = qq;
  *rem = r;
  return !g->why;
}

// int・unsigned の / と %（C と同じく 0 の方向へ切り捨て、余りの符号は割られる数と同じ）
static int qg_idiv(QGen *g, NodeKind kind, Type *ty, Node *lhs, Node *rhs, int cur) {
  bool uns = ty->is_unsigned, is_div = kind == ND_DIV;
  int64_t c = 0;
  bool cst = is_const_expr(rhs, &c) && (uint32_t)c != 0;
  int a = qg_expr(g, lhs, cur);
  if (a < 0)
    return -1;
  uint32_t uc = (uint32_t)c;
  int k = cst ? qg_log2(uc) : -1;
  if (cst && k >= 0 && (uns || (int32_t)uc > 0)) {
    if (uns)
      return is_div ? qg_binop(g, "shr", a, qg_shamt(g, k)) : qg_binop(g, "and", a, qg_const(g, uc - 1));
    if (k == 0)
      return is_div ? a : (qg_consume(g, a), qg_const(g, 0));
    // 負の数は 2^k - 1 を足してからずらす（0 の方向へ）
    int t = qg_temp(g);
    if (t < 0)
      return -1;
    qg_op(g, "asr", t, a, qg_shamt(g, 31));
    qg_op(g, "shr", t, t, qg_shamt(g, 32 - k));
    qg_op(g, "add", t, a, t);
    if (is_div) {
      qg_consume(g, a);
      qg_op(g, "asr", t, t, qg_shamt(g, k));
      return t;
    }
    qg_op(g, "and", t, t, qg_const(g, (uint32_t)-(int32_t)uc));
    return qg_binop(g, "sub", a, t);
  }
  int q, r;
  if (uns) {
    int d = cst ? qg_const(g, uc) : qg_expr(g, rhs, cur);
    if (!qg_udiv(g, a, d, cst ? uc : 0, &q, &r))
      return -1;
    qg_consume(g, a);
    qg_consume(g, d);
    qg_consume(g, is_div ? r : q);
    return is_div ? q : r;
  }
  // 符号あり: 絶対値で割り、符号を付け直す
  int sa = qg_temp(g), na = qg_temp(g);
  if (sa < 0 || na < 0)
    return -1;
  qg_op(g, "asr", sa, a, qg_shamt(g, 31));
  qg_op(g, "xor", na, a, sa);
  qg_op(g, "sub", na, na, sa);
  qg_consume(g, a);
  int sb = -1, nb;
  uint32_t ub = 0;
  if (cst) {
    ub = (int32_t)uc < 0 ? (uint32_t)-(int64_t)(int32_t)uc : uc;
    nb = qg_const(g, ub);
  } else {
    int b = qg_expr(g, rhs, cur);
    sb = qg_temp(g);
    nb = qg_temp(g);
    if (b < 0 || sb < 0 || nb < 0)
      return -1;
    qg_op(g, "asr", sb, b, qg_shamt(g, 31));
    qg_op(g, "xor", nb, b, sb);
    qg_op(g, "sub", nb, nb, sb);
    qg_consume(g, b);
  }
  if (!qg_udiv(g, na, nb, ub, &q, &r))
    return -1;
  qg_consume(g, na);
  qg_consume(g, nb);
  if (is_div) {
    qg_consume(g, r);
    // 符号: sa ^ sb（b が定数なら、負のときだけ反転）
    int s = qg_temp(g);
    if (s < 0)
      return -1;
    if (sb >= 0)
      qg_op(g, "xor", s, sa, sb);
    else if (cst && (int32_t)uc < 0)
      qg_op(g, "not", s, sa, -1);
    else
      qg_op(g, "mov", s, sa, -1);
    qg_op(g, "xor", q, q, s);
    qg_op(g, "sub", q, q, s);
    qg_consume(g, s);
    qg_consume(g, sa);
    qg_consume(g, sb);
    return q;
  }
  qg_consume(g, q);
  qg_op(g, "xor", r, r, sa);
  qg_op(g, "sub", r, r, sa);
  qg_consume(g, sa);
  qg_consume(g, sb);
  return r;
}

int qg_arith(QGen *g, NodeKind kind, Type *ty, Node *lhs, Node *rhs, int cur) {
  if (qg_is_f32(ty)) {
    if (kind == ND_DIV) {
      int a = qg_expr(g, lhs, cur);
      uint32_t rc = qg_pow2_recip(rhs);
      if (rc)
        return qg_binop(g, "fmul", a, qg_const(g, rc));
      // q = a * (1/b) を、残りで 1 回直す: q += (1/b) * (a - b * q)
      int b = qg_expr(g, rhs, cur), bk = qg_temp(g);
      if (a < 0 || b < 0 || bk < 0)
        return -1;
      qg_op(g, "mov", bk, b, -1);
      qg_consume(g, b);
      int r = qg_recip(g, bk);
      int q = qg_temp(g), e = qg_temp(g);
      if (r < 0 || q < 0 || e < 0)
        return -1;
      qg_op(g, "fmul", q, a, r);
      qg_op(g, "fmul", e, bk, q);
      qg_op(g, "fsub", e, a, e);
      qg_op(g, "fmul", e, e, r);
      qg_op(g, "fadd", q, q, e);
      qg_consume(g, a);
      qg_consume(g, r);
      qg_consume(g, e);
      return q;
    }
    if (kind == ND_MUL) {
      // 2 * x は x + x（同じ答え。小さな即値の B の枠を使わず、add の側に置ける）
      FPVal fv;
      Node *two = NULL, *x = NULL;
      if (qg_is_f32(lhs->ty) && is_const_fp(lhs, &fv) && fv.chunk32[0] == 0x40000000u)
        two = lhs, x = rhs;
      else if (qg_is_f32(rhs->ty) && is_const_fp(rhs, &fv) && fv.chunk32[0] == 0x40000000u)
        two = rhs, x = lhs;
      if (two && qg_is_f32(x->ty)) {
        int a = qg_expr(g, x, cur);
        return qg_binop(g, "fadd", a, a);
      }
    }
    const char *op = kind == ND_ADD ? "fadd" : kind == ND_SUB ? "fsub" : kind == ND_MUL ? "fmul" : NULL;
    if (!op)
      return qg_fail(g, "this float operator (not yet on the GPU)"), -1;
    int a = qg_expr(g, lhs, cur);
    return qg_binop(g, op, a, qg_expr(g, rhs, cur));
  }
  if (ty->kind == TY_DOUBLE)
    return qg_fail(g, "double arithmetic (the GPU computes only float; write 2.0f, or cast to float)"), -1;
  if (!qg_is_i32(ty))
    return qg_fail(g, "the GPU computes only float, int and unsigned"), -1;
  const char *op = NULL;
  switch (kind) {
  case ND_ADD: op = "add"; break;
  case ND_SUB: op = "sub"; break;
  case ND_BITAND: op = "and"; break;
  case ND_BITOR: op = "or"; break;
  case ND_BITXOR: op = "xor"; break;
  case ND_SHL: op = "shl"; break;
  case ND_SHR: op = "shr"; break;
  case ND_SAR: op = "asr"; break;
  case ND_MUL: {
    // 2 のべき乗の定数はずらす。ほかは 16 ビットずつに分けて mul24 で（qg_mul32）
    int64_t c;
    Node *x = lhs, *y = rhs;
    bool cst = is_const_expr(rhs, &c) || (is_const_expr(lhs, &c) && (x = rhs, y = lhs));
    if (cst && qg_log2(c & 0xffffffff) >= 0)
      return qg_binop(g, "shl", qg_expr(g, x, cur), qg_shamt(g, qg_log2(c & 0xffffffff)));
    int a = qg_expr(g, x, cur), b = qg_expr(g, y, cur);
    int p = qg_mul32(g, a, b, cst ? (int64_t)(uint32_t)c : -1);
    qg_consume(g, b);
    return p;
  }
  case ND_DIV:
  case ND_REM:
    return qg_idiv(g, kind, ty, lhs, rhs, cur);
  default:
    return qg_fail(g, "this operator (not yet on the GPU)"), -1;
  }
  int a = qg_expr(g, lhs, cur);
  return qg_binop(g, op, a, qg_expr(g, rhs, cur));
}
