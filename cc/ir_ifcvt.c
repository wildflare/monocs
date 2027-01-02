// 中間表現: if 変換（csel）と、分岐の連なりを ccmp に

#include "ir_int.h"

//
// if 変換（2026-11-26）: 値を選ぶだけの小さな分岐を csel（IR_SELECT）にする。Cortex-A53 は分岐を読み違えると
// 7〜8 サイクル止まり、コンパイラのような分岐の多いコードでは読み違いが多い（GCC は csel をよく使う）。
// 形: ブロック B の終わりが IR_CBR(cond, T, F) で、
//   ひし形: T・F ともに前任が B だけ、中身が分岐だけか安い計算（IR_IFCVT_OPS 個まで）、どちらも同じ J へ飛ぶ。
//   三角形: T（か F）の前任が B だけで、中身が分岐だけか安い計算、もう一方が J そのもの
//   どちらも、中身が分岐だけの腕は、ほかからも来てよい（if (A && B) x = y; の偽の腕など。2026-12-22）
// で、J の phi のうち 2 つの道で値が違うものがすべて整数で IR_IFCVT_PHIS 個まで。T・F の計算を B の分岐の前に移し（止まらない・副作用のない
// 整数の計算だけなので、先に計算してもよい）、phi を IR_SELECT にして、B を J へまっすぐ飛ぶようにする。
// 計算を先にするので、片方の道しか通らないときより命令は増える。数を小さく抑える
//
#define IR_IFCVT_OPS 2
#define IR_IFCVT_PHIS 2
// 浮動小数点（fcsel。2026-12-28。if (x < lo) x = lo; など）は 1 つまで: fcmp と fcsel で 3 サイクルの待ちになる
#define IR_IFCVT_FPHIS 1

// 先に計算してよい（止まらない・副作用がない・安い整数の計算）
static bool ir_ifcvt_ok(IrInst *in) {
  if (in->fp)
    return in->op == IR_FCONST;
  switch (in->op) {
  case IR_CONST: case IR_ADD: case IR_SUB: case IR_AND: case IR_OR: case IR_XOR:
  case IR_SHL: case IR_SHR: case IR_SAR: case IR_NEG: case IR_NOT: case IR_BSWAP: case IR_RBIT: case IR_CLZ: case IR_EXT: case IR_BOOL:
  case IR_CMP:
    return true;
  default:
    return false;
  }
}

// 腕 arm（B の後の小さなブロック）の中身が、安い計算 IR_IFCVT_OPS 個までと、J への分岐だけか
static bool ir_ifcvt_arm(IrBlock *arm, IrBlock *b, IrBlock *j) {
  if (arm == b || arm == j || !arm->last || arm->last->op != IR_BR || arm->nsucc != 1 || arm->succ[0] != j)
    return false;
  if (arm->first == arm->last)
    return true;
  if (arm->npreds != 1)
    return false;
  int n = 0;
  for (IrInst *in = arm->first; in != arm->last; in = in->next)
    if (in->op == IR_PHI || !ir_ifcvt_ok(in) || ++n > IR_IFCVT_OPS)
      return false;
  return true;
}

// arm の計算（分岐の前まで）を pos の前に移す
static void ir_ifcvt_hoist(IrBlock *arm, IrInst *pos) {
  for (IrInst *in = arm->first, *next; in && in != arm->last; in = next) {
    next = in->next;
    arm->first = next;
    next->prev = NULL;
    ir_insert_before(pos, in);
  }
}

// 前任が 1 つになった合流 j の phi を、その値に置き換える
static void ir_single_phis(IrBlock *j) {
  if (j->npreds != 1)
    return;
  for (IrInst *in = j->first; in; in = in->next)
    if (in->op == IR_PHI && !in->repl) {
      in->repl = ir_resolve(in->args[0]);
      ir_repl_pending = true;
    }
}

// j の前任のうち p の番号（いくつもあれば最後のもの。なければ -1）
static int ir_pred_index(IrBlock *j, IrBlock *p) {
  int k = -1;
  for (int i = 0; i < j->npreds; i++)
    if (j->preds[i] == p)
      k = i;
  return k;
}

// b の分岐をやめて、j へまっすぐ飛ぶ（j の前任の edge 番目が b になる）
static void ir_go_straight(IrBlock *b, IrBlock *j, int edge) {
  b->last->op = IR_BR;
  b->last->a = NULL;
  b->succ[0] = j;
  b->nsucc = 1;
  j->preds[edge] = b;
}

// if の形: 合流 J、腕（なければ NULL）、J の前任のうち真・偽のときに来る辺の番号、B からの辺にする番号
typedef struct {
  IrBlock *j, *ta, *fa;
  int ti, fi, edge;
} IfShape;

static bool ir_if_shape(IrBlock *b, IfShape *s) {
  IrInst *br = b->last;
  if (!b->reachable || !br || br->op != IR_CBR || br->a->fp || b->nsucc != 2)
    return false;
  IrBlock *t = b->succ[0], *f = b->succ[1], *j;
  IrBlock *ta, *fa;           // 腕（なければ NULL）。ta・fa から J に来る値が、真・偽のときの値
  if (t != f && t->nsucc == 1 && f->nsucc == 1 && t->succ[0] == f->succ[0] && ir_ifcvt_arm(t, b, t->succ[0]) &&
      ir_ifcvt_arm(f, b, t->succ[0])) {
    j = t->succ[0], ta = t, fa = f;                       // ひし形
  } else if (t->nsucc == 1 && t->succ[0] == f && ir_ifcvt_arm(t, b, f)) {
    j = f, ta = t, fa = NULL;                             // 三角形（真のときだけ T を通る）
  } else if (f->nsucc == 1 && f->succ[0] == t && ir_ifcvt_arm(f, b, t)) {
    j = t, ta = NULL, fa = f;                             // 三角形（偽のときだけ F を通る）
  } else {
    return false;
  }
  if (j == b)
    return false;
  // J の前任のうち、真のとき・偽のときに来る辺の番号
  int ti = ir_pred_index(j, ta ? ta : b), fi = ir_pred_index(j, fa ? fa : b);
  if (ti < 0 || fi < 0 || ti == fi)
    return false;
  // B から J への辺にする番号: B がもう前任ならそれ、なければ B だけから来る腕の辺（どちらの腕もほかから来るならやめる）
  bool tx = ta && ta->npreds == 1, fx = fa && fa->npreds == 1;
  int bi2 = !ta || tx ? ti : !fa || fx ? fi : -1;
  if (!fa)
    bi2 = fi;
  if (bi2 < 0)
    return false;
  int nphi = 0, nfp = 0;
  bool ok = true;
  for (IrInst *in = j->first; in && ok; in = in->next)
    if (in->op == IR_PHI && !in->repl && ir_resolve(in->args[ti]) != ir_resolve(in->args[fi]))
      ok = ++nphi <= IR_IFCVT_PHIS && (!in->fp || (in->fsz != VEC_FSZ && ++nfp <= IR_IFCVT_FPHIS));
  if (!ok)
    return false;
  *s = (IfShape){j, ta, fa, ti, fi, bi2};
  return true;
}

static void ir_if_apply(IrBlock *b, const IfShape *s) {
  IrInst *br = b->last;
  IrBlock *j = s->j, *ta = s->ta, *fa = s->fa;
  int ti = s->ti, fi = s->fi, bi2 = s->edge;
  // 変える: 腕の計算を B の分岐の前へ（分岐のすぐ前の比較があればその前へ。比較と csel をまとめるため）、
  // phi を IR_SELECT へ、B を J へまっすぐ
  IrInst *pos = br->prev && br->prev == br->a && (br->a->op == IR_CMP || br->a->op == IR_FCMP) ? br->a : br;
  while (pos->op == IR_CMP && pos->c && pos->c == pos->prev)
    pos = pos->c;     // ccmp の続き（ir_ccmp_chain）の頭の前へ（間にフラグを変える命令を入れない）
  if (ta)
    ir_ifcvt_hoist(ta, pos);
  if (fa)
    ir_ifcvt_hoist(fa, pos);
  for (IrInst *in = j->first; in; in = in->next) {
    if (in->op != IR_PHI || in->repl)
      continue;
    IrInst *vt = ir_resolve(in->args[ti]), *vf = ir_resolve(in->args[fi]);
    if (vt == vf) {
      in->args[bi2] = vt;
      continue;
    }
    IrInst *sel = ir_new(IR_SELECT);
    sel->a = br->a;
    sel->b = vt;
    sel->c = vf;
    sel->size = in->size;
    sel->sign = in->sign;
    sel->fp = in->fp;
    sel->fsz = in->fsz;
    ir_insert_before(br, sel);
    in->args[bi2] = sel;
  }
  ir_go_straight(b, j, bi2);
  for (int i = 0; i < 2; i++) {
    IrBlock *arm = i ? fa : ta;
    if (!arm)
      continue;
    if (arm->npreds > 1) {
      ir_remove_edge(b, arm);     // ほかから来る腕（空）は残す
      continue;
    }
    ir_remove_edge(arm, j);       // B の辺にしたものなら、もう前任にいない
    arm->reachable = false;
    arm->npreds = 0;
  }
  ir_single_phis(j);
}

static bool ir_if_convert1(void) {
  bool changed = false;
  for (int bi = 0; bi < ir_nblocks; bi++) {
    IfShape s;
    if (ir_if_shape(ir_blocks[bi], &s)) {
      ir_if_apply(ir_blocks[bi], &s);
      changed = true;
    }
  }
  if (changed)
    ir_fixup();
  return changed;
}

// 入れ子の if（2026-12-23）: 腕 X が、上の変換で「安い計算、比べ c2、csel」だけになり、選ぶ値の片方が、X を通らないときの値と
// 同じ（if (a) if (b) n = w; の形）なら、B の条件と c2 を ccmp でつないで 1 つの csel にする:
//   B: CBR(c1) → X か J;  X: s = c2 ? w : v0; → J;  J: phi(v0, s)   →   B: c1; c2（ccmp）; s = 両方なら w、ほかは v0; → J
static bool ir_ifcvt_nested1(IrBlock *b) {
  IrInst *br = b->last;
  if (!b->reachable || !br || br->op != IR_CBR || br->a->fp || b->nsucc != 2 || b->succ[0] == b->succ[1])
    return false;
  // もう一方の道は、J そのものか、J へ飛ぶだけの空のブロック e
  int xi = -1;
  IrBlock *j = NULL, *e = NULL;
  for (int i = 0; i < 2 && xi < 0; i++) {
    IrBlock *t = b->succ[i], *o = b->succ[1 - i];
    if (t->nsucc != 1 || !t->last || t->first == t->last)
      continue;
    if (t->succ[0] == o)
      xi = i, j = o;
    else if (o->nsucc == 1 && o->succ[0] == t->succ[0] && o->npreds == 1 && o->first == o->last && o->last->op == IR_BR)
      xi = i, j = t->succ[0], e = o;
  }
  if (xi < 0)
    return false;
  IrBlock *x = b->succ[xi];
  if (x == b || j == b || e == b || x == j || x->npreds != 1 || x->nsucc != 1 || x->succ[0] != j || x->last->op != IR_BR)
    return false;
  IrInst *s = x->last->prev;
  if (!s || s->op != IR_SELECT || s->fp || s->uses != 1 || s->a->fp)
    return false;
  // c2 は、s のすぐ前の比べ。条件が比べでない値（if (!in) など）なら、0 と比べるものを後で作る（NULL）
  IrInst *c2 = s->prev;
  if (!c2 || c2 != s->a || c2->op != IR_CMP || c2->fp || c2->c || c2->uses != 1)
    c2 = NULL;
  int n = 0;
  for (IrInst *in = x->first; in != (c2 ? c2 : s); in = in->next)
    if (!ir_ifcvt_ok(in) || in->op == IR_CMP || (in->op != IR_CONST && ++n > IR_IFCVT_OPS))
      return false;
  int pb = ir_pred_index(j, e ? e : b), px = ir_pred_index(j, x);
  if (pb < 0 || px < 0)
    return false;
  IrInst *phi = NULL;
  for (IrInst *in = j->first; in; in = in->next)
    if (in->op == IR_PHI && !in->repl && ir_resolve(in->args[pb]) != ir_resolve(in->args[px])) {
      if (phi)
        return false;
      phi = in;
    }
  if (!phi || ir_resolve(phi->args[px]) != s)
    return false;
  IrInst *v0 = ir_resolve(phi->args[pb]), *sb = ir_resolve(s->b), *sc = ir_resolve(s->c);
  if (v0 == s || (sb == v0) == (sc == v0))
    return false;

  if (!c2) {
    c2 = ir_new(IR_CMP);
    c2->a = s->a;
    c2->b = ir_const_before(s, 0);
    c2->cond = CC_NE;
    ir_insert_before(s, c2);
    s->a = c2;
  }
  IrInst *c1 = br->a;
  if (c1->op != IR_CMP || c1->next != br || c1->uses != 1) {
    c1 = ir_new(IR_CMP);
    c1->a = br->a;
    c1->b = ir_const_before(br, 0);
    c1->cond = CC_NE;
    ir_insert_before(br, c1);
  }
  IrInst *head = c1;
  while (head->c && head->c == head->prev)
    head = head->c;
  ir_ifcvt_hoist(x, head);      // c2・s も動くので、下で置き直す
  ir_remove(c2);
  ir_remove(s);
  c2->ccond = xi == 0 ? c1->cond : cc_inverse[c1->cond];
  c2->c = c1;
  if (sc != v0)
    c2->cond = cc_inverse[c2->cond];
  s->b = sc != v0 ? sc : sb;
  s->c = v0;
  ir_insert_before(br, c2);
  ir_insert_before(br, s);
  phi->args[pb] = s;
  ir_go_straight(b, j, pb);
  if (e) {
    e->reachable = false;
    e->npreds = 0;
  }
  ir_remove_edge(x, j);
  x->reachable = false;
  x->npreds = 0;
  ir_single_phis(j);
  return true;
}

// 作った csel の条件（2026-12-29）: 0 か 1 の値 v を見るだけの比べ（v != 0・v == 0・v == 1）は、v そのものの条件に。v が
// 定数 1・0 を選ぶ csel なら、その条件に（if (x) c = 1; else c = 0; … if (c) … の形）
static void ir_select_conds(void) {
  for (int b = 0; b < ir_nblocks; b++)
    for (IrInst *in = ir_blocks[b]->reachable ? ir_blocks[b]->first : NULL; in; in = in->next) {
      if (in->op != IR_SELECT || in->repl)
        continue;
      for (int n = 0; n < 4; n++) {
        IrInst *c = in->a = ir_resolve(in->a);
        bool flip = false;
        if (c->op == IR_CMP && !c->fp && !c->c && c->b->op == IR_CONST && (c->cond == CC_EQ || c->cond == CC_NE) &&
            (c->b->imm == 0 || (c->b->imm == 1 && ir_fits(c->a, 1, false))) &&
            (c->a->op == IR_CMP || c->a->op == IR_SELECT) && !c->a->fp) {
          flip = (c->cond == CC_EQ) == (c->b->imm == 0);
          c = c->a;
        }
        if (c->op == IR_SELECT && !c->fp && c->b->op == IR_CONST && c->c->op == IR_CONST && !c->b->imm != !c->c->imm) {
          flip ^= !c->b->imm;
          c = c->a;
        }
        if (c == in->a)
          break;
        in->a = c;
        if (flip) {
          IrInst *t = in->b;
          in->b = in->c;
          in->c = t;
        }
      }
      // 離れた所の比べの結果を使うなら、値にして（cset）から 0 と比べるより、もう一度比べる
      IrInst *c = in->a;
      if (c->op == IR_CMP && !c->fp && !c->c && c != in->prev && c->b->op == IR_CONST) {
        IrInst *k = ir_new(IR_CMP);
        k->a = c->a;
        k->b = c->b;
        k->cond = c->cond;
        ir_insert_before(in, k);
        in->a = k;
      }
    }
}

// 同じ条件の csel が、ずらす命令をはさんで続く形（CRC を 1 ビットずつ進める if (bit) { crc ^= K; } crc >>= 1; if (bit) crc |= T;。
// 2026-12-29）を、1 つの xor に:
//   y = c ? x ^ K : x;  z = y >> n;  w = c ? z | T : z   →   w = (x >> n) ^ (c ? (K >> n) | T : 0)
// c が 1 ビットを見るだけなら、選ぶ代わりに、そのビットを 64 ビットに広げた値との & で作る（比べと csel がなくなる）
//
// もう幅に収まっている値の & を除いた値
static IrInst *ir_strip_mask(IrInst *v) {
  v = ir_resolve(v);
  if (v->op == IR_AND && !v->fp && !v->bshift && !v->bnot && v->b->op == IR_CONST && v->b->imm > 0 &&
      !(v->b->imm & (v->b->imm + 1)) && ir_fits(v->a, __builtin_ctzll(~(uint64_t)v->b->imm), false))
    return ir_resolve(v->a);
  return v;
}

// v が c ? base op K : base か。base と K を返す
static bool ir_sel_const_op(IrInst *v, IrOp op, IrInst **base, uint64_t *k) {
  if (v->op != IR_SELECT || v->fp || v->bshift || v->repl)
    return false;
  IrInst *t = ir_resolve(v->b), *f = ir_strip_mask(v->c);
  if ((t->op != op && t->op != IR_XOR) || t->bshift || t->bnot || t->b->op != IR_CONST || ir_strip_mask(t->a) != f)
    return false;
  *base = f;
  *k = (uint64_t)t->b->imm;
  return *k && *k >> 32 == 0;
}

static IrInst *ir_op_const(IrOp op, IrInst *a, int64_t k, IrInst *pos) {
  IrInst *in = ir_new(op);
  in->a = a;
  in->b = ir_const_before(pos, k);
  ir_insert_before(pos, in);
  return in;
}

// x がループの頭の phi なら、定数を作る場所をループの前に（LICM はもう済んでいる）。わからなければ pos
static IrInst *ir_before_loop(IrInst *x, IrInst *pos) {
  IrBlock *h = x->bb;
  if (x->op != IR_PHI || h->npreds != 2)
    return pos;
  for (int i = 0; i < 2; i++) {
    IrBlock *p = h->preds[i], *q = h->preds[1 - i];
    if (p->idom && q->idom && p->nsucc == 1 && p->last && p->last->op == IR_BR && !ir_dominates(h, p) && ir_dominates(p, h) &&
        ir_dominates(h, q))
      return p->last;
  }
  return pos;
}

static bool ir_select_chain1(IrInst *w) {
  IrInst *z, *x;
  uint64_t t, k;
  if (!ir_sel_const_op(w, IR_OR, &z, &t) || z->op != IR_SHR || z->bshift || z->b->op != IR_CONST)
    return false;
  int64_t n = z->b->imm;
  IrInst *y = ir_resolve(z->a);
  if (n <= 0 || n >= 32 || !ir_sel_const_op(y, IR_XOR, &x, &k) || !ir_fits(x, 32, false) ||
      !ir_fits(z, __builtin_ctzll(t), false))     // z と T のビットが重ならない（| は ^ と同じ）
    return false;
  IrInst *c = ir_resolve(w->a), *c1 = ir_resolve(y->a);
  bool same = c->op == IR_CMP && c1->op == IR_CMP && !c->fp && !c1->fp && !c->c && !c1->c && c->cond == c1->cond && c->a == c1->a &&
              (c->b == c1->b || (c->b->op == IR_CONST && c1->b->op == IR_CONST && c->b->imm == c1->b->imm));
  if (!same && (c != c1 || c->fp))
    return false;
  IrInst *bit = c->op != IR_CMP ? c : c->cond == CC_NE && c->b->op == IR_CONST && c->b->imm == 0 ? c->a : NULL;
  int64_t mask = (int64_t)(k >> n ^ t);
  IrInst *m;
  if (bit && ir_fits(bit, 1, false)) {
    if (bit->op == IR_AND && bit->b->op == IR_CONST && bit->b->imm == 1 && !bit->bshift && !bit->bnot)
      bit = bit->a;
    m = ir_new(IR_AND);
    m->a = ir_op_const(IR_SAR, ir_op_const(IR_SHL, bit, 63, w), 63, w);
    m->b = ir_const_before(ir_before_loop(x, w), mask);
    ir_insert_before(w, m);
  } else {
    IrInst *k0 = ir_const_before(w, mask), *zero = ir_const_before(w, 0);
    m = ir_new(IR_SELECT);
    m->a = w->a;
    m->b = k0;
    m->c = zero;
    m->size = w->size;
    m->sign = w->sign;
    ir_insert_before(w, m);
  }
  IrInst *r = ir_new(IR_XOR);
  r->a = m;
  r->b = ir_op_const(IR_SHR, x, n, w);
  ir_insert_before(w, r);
  w->repl = r;
  ir_repl_pending = true;
  return true;
}

static void ir_select_chain(void) {
  for (int b = 0; b < ir_nblocks; b++)
    for (IrInst *in = ir_blocks[b]->reachable ? ir_blocks[b]->first : NULL; in; in = in->next)
      ir_select_chain1(in);
  if (ir_repl_pending)
    ir_fixup();
}

bool ir_if_convert(void) {
  if (!IR_HAS_SELECT || !ir_if_convert1())
    return false;
  // 内側を変えた後の、外側（3 段まで）
  for (int round = 0; round < 3; round++) {
    bool changed = false;
    ir_count_uses();
    for (int i = 0; i < ir_nblocks; i++)
      changed |= ir_ifcvt_nested1(ir_blocks[i]);
    if (ir_repl_pending)
      ir_fixup();
    if (!changed)
      break;
  }
  ir_select_conds();
  ir_select_chain();
  return true;
}

//
// 比べを続ける（ccmp。2026-11-27）: a && b・a || b のように、比べの分岐の先が、また比べて分岐するだけのブロックで、
// 2 つの分岐が同じ先 S を持つ形
//   B: … CMP1; CBR(CMP1) → X か S（どちらの向きでも）
//   X: （定数）; CMP2; CBR(CMP2) → S か N（どちらの向きでも）。X の前任は B だけ
// を、B: … CMP1; CMP2（ccmp）; CBR(CMP2) → N・S にする（「B から X へ行く条件」かつ「X から N へ行く条件」で N）。
// X の定数は CMP1 の前へ。S の phi は、B から来る値と X から来る値が同じときだけ。3 つ以上も続けてつなぐ。
// 分岐が 1 つ減り、その後の if 変換（1・0 を選ぶ形なら cset）にもかかるようになる
//
static bool ir_ccmp_block(IrBlock *x) {
  IrInst *br = x->last;
  if (!br || br->op != IR_CBR || x->nsucc != 2 || x->succ[0] == x->succ[1])
    return false;
  IrInst *c2 = br->a;
  if (c2->op != IR_CMP || c2->fp || c2->bb != x || c2->next != br || c2->uses != 1)
    return false;
  for (IrInst *in = x->first; in != c2; in = in->next)
    if (in->op != IR_CONST)
      return false;
  return true;
}

bool ir_ccmp_chain(void) {
  if (!IR_HAS_CCMP)
    return false;
  bool changed = false;
  for (int bi = 0; bi < ir_nblocks; bi++) {
    IrBlock *b = ir_blocks[bi];
    while (b->reachable) {
      IrInst *br = b->last;
      if (!br || br->op != IR_CBR || b->nsucc != 2 || b->succ[0] == b->succ[1])
        break;
      IrInst *c1 = br->a;
      if (c1->op != IR_CMP || c1->fp || c1->next != br || c1->uses != 1)
        break;
      IrBlock *x = NULL, *s = NULL, *n = NULL;
      int xi = -1;
      for (int i = 0; i < 2 && !x; i++) {
        IrBlock *cand = b->succ[i], *other = b->succ[1 - i];
        if (cand == b || cand->npreds != 1 || !ir_ccmp_block(cand))
          continue;
        if (cand->succ[0] != other && cand->succ[1] != other)
          continue;
        x = cand, s = other, xi = i;
        n = cand->succ[0] == other ? cand->succ[1] : cand->succ[0];
      }
      if (!x || n == b || n == x || n == s || s == x)
        break;
      // S の phi は、B から来る値と X から来る値が同じこと
      int pb = ir_pred_index(s, b), px = ir_pred_index(s, x);
      if (pb < 0 || px < 0)
        break;
      bool ok = true;
      for (IrInst *in = s->first; in && ok; in = in->next)
        if (in->op == IR_PHI && !in->repl && in->nargs == s->npreds)
          ok = ir_resolve(in->args[pb]) == ir_resolve(in->args[px]);
      if (!ok)
        break;
      // 変える
      IrInst *xbr = x->last, *c2 = xbr->a;
      c2->ccond = xi == 0 ? c1->cond : cc_inverse[c1->cond];   // B から X へ行く条件
      if (x->succ[0] != n)
        c2->cond = cc_inverse[c2->cond];                      // 成り立てば N
      IrInst *head = c1;      // 続いた ccmp の頭（間にほかの命令を入れない）
      while (head->c && head->c == head->prev)
        head = head->c;
      for (IrInst *in = x->first, *next; in != c2; in = next) {
        next = in->next;
        ir_remove(in);
        ir_insert_before(head, in);
      }
      ir_remove(c2);
      ir_insert_before(br, c2);
      c2->c = c1;
      br->a = c2;
      b->succ[0] = n;
      b->succ[1] = s;
      for (int i = 0; i < n->npreds; i++)
        if (n->preds[i] == x)
          n->preds[i] = b;
      ir_remove_edge(x, s);
      x->reachable = false;
      x->npreds = 0;
      x->first = x->last = NULL;
      changed = true;
    }
  }
  return changed;
}
