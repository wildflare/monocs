// 中間表現: 比較と分岐・csel・tbz、ずらした入力をまとめる印

#include "../ir_int.h"

// x & 2^k（定数）なら k、ほかは -1
int ir_tbz_bit(IrInst *c) {
  // 1 ビットの取り出し（ir_fold_bfx の (x << l) >> 63）も、0 かどうかだけを見るなら x のビット 63 - l（2026-12-18）
  if ((c->op == IR_SHR || c->op == IR_SAR) && c->bshift && c->b->imm == 63)
    return 63 - (c->bshift & 63);
  if (c->op != IR_AND || c->fp || !c->b || c->b->op != IR_CONST || c->a->op == IR_CONST)
    return -1;
  uint64_t m = (uint64_t)c->b->imm;
  if (!m || (m & (m - 1)))
    return -1;
  int k = 0;
  while (!(m >> k & 1))
    k++;
  return k;
}

static bool ir_user_w(IrInst *in) {
  return in->wform || ir_nsw_w(in);
}

static bool ir_foldable_shift(IrInst *user, IrInst *s) {
  bool logic = user->op == IR_AND || user->op == IR_OR || user->op == IR_XOR;
  if ((s->op != IR_SHL && s->op != IR_SHR && s->op != IR_SAR && !(s->op == IR_ROR && logic)) || s->fp || s->bshift || s->uses != 1 ||
      s->bb != user->bb ||
      !s->b || s->b->op != IR_CONST || s->b->imm < 0 || s->b->imm >= 64 || s->a->op == IR_CONST || s->a->fp)
    return false;
  bool w = ir_user_w(user);
  if (s->op == IR_ROR)
    return s->wform == w;
  if (!w)
    return ir_shift_x_form(s);
  if (s->b->imm >= 32)
    return false;
  return s->op == IR_SHL || !ir_shift_x_form(s);
}

// (x << a) >> b（定数。x の形）を ubfx・sbfx・ubfiz・sbfiz の 1 命令に（2026-12-18。ビットフィールドの読み出し
// ir_bf_extend の形）。SHR・SAR の a を x にして、bshift に a の量を置く（上の 2 ビットは 1 = lsl）
// (x >> k) & (2^n - 1) を ubfx に（2026-12-27）。使うビットがどれも、ずらす前の x の 32 ビット（x の形なら 64 ビット）の
// 中にあるときだけ（w の形の計算・印の付いた入力の上位のビットは決まっていない）
static bool ir_fold_and_shift(IrInst *in) {
  IrInst *s = in->a;
  uint64_t m = (uint64_t)in->b->imm;
  if ((s->op != IR_SHR && s->op != IR_SAR) || s->fp || s->uses != 1 || s->bshift || s->bb != in->bb || !s->b ||
      s->b->op != IR_CONST || s->b->imm <= 0 || s->b->imm > 62 || s->a->op == IR_CONST || s->a->fp || !m || (m & (m + 1)))
    return false;
  int k = (int)s->b->imm, n = 0;
  while (n < 64 && m >> n & 1)
    n++;
  if (n + k > (ir_shift_x_form(s) && !s->a->low32 ? 63 : 32))
    return false;
  in->op = IR_SHR;
  in->a = s->a;
  in->b->uses--;
  in->b = ir_const_before(in, 64 - n);
  in->b->uses = 1;
  in->bshift = (uint8_t)(1 << 6 | (64 - k - n));
  in->wform = in->nsw = in->low32 = in->w32 = false;
  s->b->uses--;
  s->uses = 0;
  ir_remove(s);
  return true;
}

// (int64_t)x << k（x は 32 ビット以下）を sbfiz・ubfiz に（2026-12-27）
static bool ir_fold_ext_shl(IrInst *in) {
  IrInst *s = in->a;
  if (s->op != IR_EXT || s->size > 4 || s->low32 || s->uses != 1 || s->bb != in->bb || s->a->op == IR_CONST || s->a->fp ||
      in->nsw || in->low32 || !ir_shift_x_form(in) || in->b->imm <= 0 || in->b->imm >= 64 - 8 * s->size)
    return false;
  int k = (int)in->b->imm;
  in->op = s->sign ? IR_SAR : IR_SHR;
  in->a = s->a;
  in->b->uses--;
  in->b = ir_const_before(in, 64 - 8 * s->size - k);
  in->b->uses = 1;
  in->bshift = (uint8_t)(1 << 6 | (64 - 8 * s->size));
  in->w32 = false;
  s->uses = 0;
  ir_remove(s);
  return true;
}

static bool ir_fold_bfx(IrInst *in) {
  if (!in->fp && in->b && in->b->op == IR_CONST && !in->bshift) {
    if (in->op == IR_AND)
      return ir_fold_and_shift(in);
    if (in->op == IR_SHL)
      return ir_fold_ext_shl(in);
  }
  if ((in->op != IR_SHR && in->op != IR_SAR) || in->fp || !in->b || in->b->op != IR_CONST ||
      in->b->imm < 0 || in->b->imm >= 64 || !ir_shift_x_form(in))
    return false;
  IrInst *s = in->a;
  if (s->op != IR_SHL || s->fp || s->uses != 1 || s->bb != in->bb || !s->b || s->b->op != IR_CONST ||
      s->b->imm <= 0 || s->b->imm >= 64 || s->a->op == IR_CONST || s->a->fp || !ir_shift_x_form(s))
    return false;
  in->a = s->a;
  if (!ir_shift_x_form(in)) {     // 入力の low32 の印で形が変わる（まとめない）
    in->a = s;
    return false;
  }
  in->bshift = (uint8_t)(1 << 6 | s->b->imm);
  s->uses = 0;
  ir_remove(s);
  return true;
}

// c + a*b・c - a*b を madd・msub に（2026-12-22）。掛け算はほかで使わず、同じブロックにあるものだけ（ループの外に出した
// ものを戻さない）。定数の掛け算でずらす命令と足し算になるもの・足す数が即値になるものは、そのまま
static bool ir_fold_madd(IrInst *in) {
  if (in->op != IR_ADD && in->op != IR_SUB)
    return false;
  for (int side = 1; side >= 0; side--) {
    IrInst *m = side ? in->b : in->a, *c = side ? in->a : in->b;
    if (!side && in->op == IR_SUB)
      return false;
    if (m->op != IR_MUL || m->fp || m->uses != 1 || m->bb != in->bb || ir_imm_operand(m, m->b) || m == c)
      continue;
    bool w = ir_user_w(in);
    if (!w && ir_user_w(m))
      continue;     // 積を 32 ビットに切り詰めてから足す
    in->op = in->op == IR_ADD ? IR_MADD : IR_MSUB;
    in->size = w ? 4 : 8;
    in->wide = w ? 0 : m->wide;
    in->a = m->a;
    in->b = m->b;
    in->c = c;
    m->uses = 0;
    ir_remove(m);
    return true;
  }
  return false;
}

// x - y * 10・x * 10 + y のように、定数の掛け算がずらす命令と足し算の 2 つになり、結果を 32 ビットの足し算・引き算が 1 回だけ
// 使うなら、定数をレジスタに置いて madd・msub の 1 つにする（2026-12-23。実機で n % 10 が 2 サイクル速い）。
// 定数をループの外に出せるよう、ir_licm の前に印を付ける。movz 1 つで作れる定数だけ
void ir_mark_muladd(void) {
  bool counted = false;
  for (int b = 0; b < ir_nblocks; b++) {
    if (!ir_blocks[b]->reachable)
      continue;
    for (IrInst *m = ir_blocks[b]->first; m; m = m->next) {
      int k = 0, sh = 0;
      if (m->op != IR_MUL || m->fp || !(m->nsw || m->wform) || m->b->op != IR_CONST || m->b->imm > 65535 ||
          !ir_mul_shape(m->b->imm, &k, &sh, NULL) || sh == 0)   // 奇数なら 1 つで済む
        continue;
      if (!counted)
        ir_count_uses();
      counted = true;
      if (m->uses != 1)
        continue;
      for (IrInst *in = m->next; in; in = in->next)
        if (in->a == m || in->b == m) {
          m->mreg = ((in->op == IR_ADD && in->a != in->b) || (in->op == IR_SUB && in->b == m)) && (in->nsw || in->wform) &&
                    (in->a == m ? in->b : in->a)->op != IR_CONST;
          break;
        }
    }
  }
}

// 読み出しをまとめた（ir_load_elim）後で同じ値とわかった回転（w[i] >> 7 | w[i] << 25 など。2026-12-22）
static void ir_fold_ror(IrInst *in) {
  IrInst *s[2] = {in->a, in->b};
  if (s[0] == s[1] || !ir_match_ror(in))
    return;
  in->a->uses++;
  in->b->uses++;
  for (int i = 0; i < 2; i++)
    if (--s[i]->uses == 0) {
      s[i]->a->uses--;
      s[i]->b->uses--;
      ir_remove(s[i]);
    }
}

// 32 ビットを回したもの（ror w）どうしのビットごとの演算は、w の形にする（上位は 0。ずらした入力にまとめるため）
static void ir_logic_w(IrInst *in) {
  if ((in->op == IR_AND || in->op == IR_OR || in->op == IR_XOR) && !in->wform &&
      ((in->a->op == IR_ROR && in->a->wform) || (in->b->op == IR_ROR && in->b->wform)) &&
      ir_fits(in->a, 32, false) && ir_fits(in->b, 32, false))
    in->wform = true;
}

// 選ぶ値の片方が、x + 1・~x・-x なら、選ぶ命令の中で計算する（csinc・csinv・csneg。2026-12-23）: cond ? y : x + 1 など。
// if (c) n++; は cinc、x < 0 ? -x : x は cneg の 1 命令になる。計算するほうは c の側に置く（条件は ir_emit_select が逆にする）
static void ir_fold_select(IrInst *in) {
  if (in->b->op == IR_CONST && in->c->op == IR_CONST)
    return;       // cset・csetm・定数の csel
  for (int side = 0; side < 2; side++) {
    IrInst *v = side ? in->b : in->c, *o = side ? in->c : in->b;
    if (v->uses != 1 || v->fp || v->bshift || v == o)
      continue;
    int k = v->op == IR_ADD && v->b->op == IR_CONST && v->b->imm == 1 ? 1 : v->op == IR_NOT ? 2 : v->op == IR_NEG ? 3 : 0;
    // w の形（符号なしの 32 ビット）で計算するなら、もう一方の値も 32 ビットに収まっていること
    if (!k || (v->wform && !ir_fits(o, 32, false)))
      continue;
    // int の足し算の入力の上位 32 ビットが決まっていない（low32）なら、結果もそれでよいときだけ
    if (!v->wform && v->a->low32 && !in->low32)
      continue;
    in->bshift = (uint8_t)(k | side << 2);
    in->wform = v->wform;
    in->b = o;
    in->c = v->a;
    v->uses = 0;
    if (v->b)
      v->b->uses--;
    ir_remove(v);
    return;
  }
}

// a & ~b・a | ~b・a ^ ~b を bic・orn・eon に（2026-12-23）
static void ir_fold_not(IrInst *in) {
  if (in->op != IR_AND && in->op != IR_OR && in->op != IR_XOR)
    return;
  for (int side = 1; side >= 0; side--) {
    IrInst *n = side ? in->b : in->a, *o = side ? in->a : in->b;
    if (n->op != IR_NOT || n->uses != 1 || n == o || n->fp || o->op == IR_CONST)
      continue;
    // 反転が 32 ビット（上位は 0）なら、w の形で計算する。もう一方も 32 ビットに収まっていること
    if (n->wform && !in->wform && !ir_fits(o, 32, false))
      continue;
    if (!n->wform && in->wform && n->a->low32)
      continue;
    in->wform |= n->wform;
    in->a = o;
    in->b = n->a;
    in->bnot = true;
    n->uses = 0;
    ir_remove(n);
    return;
  }
}

// (a & b) ^ (a & c) → a & (b ^ c)（| も。2026-12-23）。AND をほかで使わないとき
static void ir_fold_distrib(IrInst *in) {
  IrInst *l = in->a, *r = in->b;
  if ((in->op != IR_XOR && in->op != IR_OR) || in->fp || l == r || l->op != IR_AND || r->op != IR_AND || l->uses != 1 ||
      r->uses != 1 || l->bshift || r->bshift || l->bnot || r->bnot || l->wform != r->wform || l->wform != in->wform ||
      l->b->op == IR_CONST || r->b->op == IR_CONST)
    return;
  for (int i = 0; i < 4; i++) {
    IrInst *x = i & 1 ? l->b : l->a, *b = i & 1 ? l->a : l->b;
    IrInst *y = i & 2 ? r->b : r->a, *c = i & 2 ? r->a : r->b;
    if (x != y)
      continue;
    IrInst *t = ir_new(in->op);
    t->a = b;
    t->b = c;
    t->wform = in->wform;
    t->uses = 1;
    ir_insert_before(in, t);
    in->op = IR_AND;
    in->a = x;
    in->b = t;
    x->uses--;
    ir_remove(l);
    ir_remove(r);
    return;
  }
}

// p + i * 24 の掛け算（i * 3 をずらしたもの）は、ずらすほうを足し算の入力でする: i * 3 と add p, t, lsl #3（2026-12-29。3 命令が 2 つに。
// 大きさ 12・24・40・48 などの構造体の配列の番地）。64 ビットの計算だけ
static bool ir_fold_add_mul(IrInst *in) {
  if (in->op != IR_ADD || in->nsw || in->wform)
    return false;
  for (int side = 1; side >= 0; side--) {
    IrInst *m = side ? in->b : in->a, *o = side ? in->a : in->b;
    int k = 0, sh = 0;
    if (m->op != IR_MUL || m->fp || m->nsw || m->wform || m->uses != 1 || m->bb != in->bb || m == o || o->op == IR_CONST ||
        m->b->op != IR_CONST || !ir_imm_operand(m, m->b) || !ir_mul_shape(m->b->imm, &k, &sh, NULL) || sh == 0)
      continue;
    int64_t odd = m->b->imm >> sh;
    m->b->uses--;
    m->b = ir_const_before(m, odd);
    m->b->uses = 1;
    in->a = o;
    in->b = m;
    in->bshift = (uint8_t)(1 << 6 | sh);
    return true;
  }
  return false;
}

void ir_fold_shifted(void) {
  ir_count_uses();
  for (int bi = 0; bi < ir_nblocks; bi++)
    if (ir_blocks[bi]->reachable)
      for (IrInst *in = ir_blocks[bi]->first; in; in = in->next)
        ir_fold_distrib(in);
  for (int bi = 0; bi < ir_nblocks; bi++)
    for (IrInst *in = ir_blocks[bi]->first; in; in = in->next) {
      if (in->op == IR_SELECT && !in->fp && !in->bshift) {
        ir_fold_select(in);
        continue;
      }
      if (in->op == IR_CMP && in->cond == CC_EQ && !in->c && !in->a->fp && in->b->op == IR_CONST && in->b->imm == 0 &&
          !(in->next && (in->next->a == in || in->next->c == in)) && ir_fits(in->a, 1, false)) {
        in->op = IR_XOR;        // !x（x は 0 か 1）を値として使う: cmp・cset でなく eor 1 つ（2026-12-23）
        in->b->uses--;
        in->b = ir_const_before(in, 1);
        in->b->uses = 1;
        in->w32 = in->low32 = false;
        continue;
      }
      if (in->fp || in->bshift || !in->b)
        continue;
      if (ir_fold_bfx(in))
        continue;
      ir_fold_ror(in);
      if (in->b->op != IR_CONST && (ir_fold_madd(in) || ir_fold_add_mul(in)))
        continue;
      ir_logic_w(in);
      bool comm = in->op == IR_ADD || in->op == IR_AND || in->op == IR_OR || in->op == IR_XOR;
      if (!comm && in->op != IR_SUB)
        continue;
      if (in->b->op == IR_CONST || in->a == in->b)
        continue;
      if (!ir_foldable_shift(in, in->b)) {
        if (!comm || !ir_foldable_shift(in, in->a)) {
          ir_fold_not(in);
          continue;
        }
        IrInst *t = in->a;
        in->a = in->b;
        in->b = t;
      }
      IrInst *s = in->b;
      bool w = ir_user_w(in);
      in->b = s->a;
      if (ir_user_w(in) != w) {     // 入力の low32 の印で、使う命令の形が変わる（まとめない）
        in->b = s;
        continue;
      }
      in->bshift = (uint8_t)((s->op == IR_SHL ? 1 : s->op == IR_SHR ? 2 : s->op == IR_SAR ? 3 : 0) << 6 | s->b->imm);
      s->uses = 0;
      ir_remove(s);
    }
}

// x の計算を、フラグも作る adds・subs にして pos の直前に置けるか（x と pos の間で x を使わない）
static bool ir_subs_ok(IrInst *x, IrInst *pos) {
  if ((x->op != IR_ADD && x->op != IR_SUB) || x->fp || x->bb != pos->bb || x->a->fp || x->b->fp ||
      (x->a->op == IR_CONST && x->b->op == IR_CONST) || (x->b->op == IR_CONST && !x->b->imm))
    return false;
  int n = 0;
  for (IrInst *in = x->next; in != pos; in = in->next) {
    if (!in || ++n > 40 || in->op == IR_CALL || in->a == x || in->b == x || in->c == x)
      return false;
    for (int i = 0; i < in->nargs; i++)
      if (in->args[i] == x)
        return false;
  }
  return true;
}

// 計算した値と 0 を比べて分岐する・ある値と定数を比べて、その定数を引いた値も使う（while (n--) など）なら、比べる命令を
// なくして subs・adds のフラグで分岐する（2026-12-27）
void ir_fold_subs(void) {
  for (int i = 0; i < ir_norder; i++) {
    IrInst *br = ir_order[i]->last;
    if (!br || br->op != IR_CBR || br->a->fp)
      continue;
    IrInst *c = br->a, *x = NULL;
    if (c->op == IR_CMP && !c->c && !c->flags && c->next == br && c->uses == 1 && !c->a->fp) {
      x = c->a;
      // x の計算があふれない（nsw）ので、フラグの V は 0 で、符号つきの比べがそのまま使える
      if (c->b->op != IR_CONST || c->b->imm || !(x->op == IR_ADD || x->op == IR_SUB) || !ir_nsw_w(x) ||
          c->cond > CC_GE || !ir_subs_ok(x, c))
        continue;
      c->b->uses--;
    } else if (c->op != IR_CMP && c->op != IR_FCMP && c->uses > 1) {
      // 分岐が v != 0 で、同じブロックに x = v - 1 がある: 引いて借りがなければ（v が 1 以上なら）v は 0 でなかった
      int n = 0;
      for (x = br->prev; x && ++n < 40; x = x->prev)
        if (x->op == IR_ADD && !x->fp && x->a == c && x->b->op == IR_CONST && x->b->imm == -1)
          break;
      if (!x || n >= 40 || ir_shift_x_form(x) == br->w32 || !ir_subs_ok(x, br))
        continue;
      c->uses--;
      c = ir_new(IR_CMP);
      c->cond = CC_HS;
      ir_vals[c->id] = c;
      c->uses = 1;
      ir_insert_before(br, c);
      br->a = c;
      c->a = x;
      x->uses++;
    } else {
      continue;
    }
    c->b = NULL;
    c->flags = x->flags = true;
    if (x->next != c) {
      ir_remove(x);
      ir_insert_before(c, x);
    }
  }
}

// 比較のすぐ後の条件分岐で、その比較の値がほかで使われなければ、まとめて b.cond にする
void ir_mark_fused(void) {
  for (int i = 0; i < ir_norder; i++) {
    IrInst *br = ir_order[i]->last;
    if (!br || br->op != IR_CBR)
      continue;
    IrInst *c = br->a;
    if ((c->op == IR_CMP || c->op == IR_FCMP) && c->bb == br->bb && c->next == br && c->uses == 1)
      ir_fused[c->id] = true;
    // 1 ビットを見る分岐（tbz・tbnz。2026-11-27）: _Bool を返す呼び出しの結果、x & 2^k
    if (c->op == IR_CALL && c->rbool && c->next == br && c->uses == 1)
      ir_fused[c->id] = true;
    if (ir_tbz_bit(c) >= 0 && c->next == br && c->uses == 1) {
      ir_fused[c->id] = true;
      if (c->op == IR_AND)
        c->b->uses--;     // 定数を作らない（ずらす量の定数は、もう即値として数えてある）
    }
  }
  // cset にする IR_SELECT の定数は作らない
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      if (in->op == IR_SELECT && ir_select_cset(in)) {
        in->b->uses--;
        in->c->uses--;
      }
  // ccmp の前の比較（ir_ccmp_chain）は、フラグだけを作る
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      if (in->op == IR_CMP && in->c) {
        if (in->c->op != IR_CMP || in->c->next != in)
          internal_error();
        ir_fused[in->c->id] = true;
      }
  // csel（IR_SELECT）のすぐ前の比較も同じ（2026-11-26）。続いた csel がどれも同じ比較を使い、ほかで使わないときも
  // （csel はフラグを変えない。2026-12-22。前は csel ごとに比べ直していた）
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *c = ir_order[i]->first; c; c = c->next) {
      if ((c->op != IR_CMP && c->op != IR_FCMP) || ir_fused[c->id])
        continue;
      int n = 0;
      for (IrInst *s = c->next; s && s->op == IR_SELECT && s->a == c && s->b != c && s->c != c; s = s->next)
        n++;
      if (n > 0 && n == c->uses)
        ir_fused[c->id] = true;
    }
}
