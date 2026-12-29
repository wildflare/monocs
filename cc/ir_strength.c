// 中間表現: 誘導変数の強度の削減

#include "ir_int.h"

// 誘導変数の強度の削減（2026-12-11）: ループの頭の phi P が 1 回ごとに定数 s を足す変数（64 ビットか、あふれない
// 符号つき int）のとき、ループの中の P * K と (P + c) * K（K はループの外で決まる値）を、新しい phi Q（初めは
// P の初めの値 * K、1 回ごとに s * K を足す）と Q + c * K に置き換える（掛け算をループの中から除く。2 次元配列の
// 行の番地 a[k][j] の k * 行の大きさ など）。符号なしの 32 ビット（wform）は 2^32 で回るので、32 ビットのまま進める（4.）。
// 置き換えるのはループの中の使い道だけ（外の使い道は元の掛け算のまま。使われなければ ir_dce が除く）
#define IR_SR_MAX 4

// 1 回ごとに定数を足す（あふれない）値か
static bool ir_sr_add_ok(IrInst *v) {
  return v->op == IR_ADD && !v->fp && !v->wform;
}

// m が T * K（T は P か P + c、P はループの頭の、1 回ごとに定数を足す phi）か。足す命令 *inc、c、K を返す
static bool ir_sr_match(IrInst *m, IrLoopInfo *L, int il, IrInst **phi_out, int64_t *c_out, IrInst **k_out,
                        IrInst **inc_out) {
  // 2 のべき乗を掛けたもの（構造体の配列の番地など）は、ずらす命令になっている（2026-12-23）
  bool shl = m->op == IR_SHL && m->b->op == IR_CONST && m->b->imm > 0 && m->b->imm < 32;
  if ((m->op != IR_MUL && !shl) || m->fp || m->wform || m->repl || !L->in[m->bb->id])
    return false;
  for (int side = 0; side < 2; side++) {
    IrInst *t = side ? m->b : m->a, *k = side ? m->a : m->b;
    if (shl ? side == 1 : !ir_licm_outside(k, L->in))
      continue;
    IrInst *phi = t;
    int64_t c = 0;
    if (t->op == IR_ADD && ir_sr_add_ok(t) && t->b->op == IR_CONST && t->a->op == IR_PHI) {
      phi = t->a;
      c = t->b->imm;
    }
    if (phi->op != IR_PHI || phi->bb != L->head || phi->fp || phi->nargs != 2)
      continue;
    IrInst *inc = phi->args[il];
    if (!ir_sr_add_ok(inc) || inc->a != phi || inc->b->op != IR_CONST || !L->in[inc->bb->id])
      continue;
    // 64 ビットか、あふれない int（nsw）のどちらかで、P・P + c・P * K がそろっていること
    if ((t != phi && t->nsw != inc->nsw) || (m->nsw && !inc->nsw))
      continue;
    *phi_out = phi;
    *c_out = c;
    *k_out = shl ? ir_const_before(m, 1LL << k->imm) : k;
    *inc_out = inc;
    return true;
  }
  return false;
}

// x * K（K がループの外の値）をプリヘッダーで作る（定数なら畳む）
static IrInst *ir_sr_mul_pre(IrBlock *pre, IrInst *x, int64_t xc, IrInst *k) {
  if (k->op == IR_CONST && (!x || x->op == IR_CONST))
    return ir_const_before(pre->last, (int64_t)((uint64_t)(x ? x->imm : xc) * (uint64_t)k->imm));
  if (!x || x->op == IR_CONST) {      // 0 から始める・1 ずつ増やすなら、掛けない（2026-12-27）
    int64_t v = x ? x->imm : xc;
    if (v == 0 || v == 1)
      return v ? k : ir_const_before(pre->last, 0);
  }
  IrInst *mul = ir_new(IR_MUL);
  mul->a = x ? x : ir_const_before(pre->last, xc);
  mul->b = k;
  ir_insert_before(pre->last, mul);
  return mul;
}

static IrInst *ir_sr_add_pre(IrBlock *pre, IrInst *x, IrInst *y) {
  if (y->op == IR_CONST && !y->imm)
    return x;
  IrInst *add = ir_new(IR_ADD);
  add->a = x;
  add->b = y;
  ir_insert_before(pre->last, add);
  return add;
}

// 頭に phi（初めは init、1 回ごとに step を足す）を作る。足す命令は P の足す命令 inc のすぐ後
static IrInst *ir_sr_new_iv(IrBlock *h, int ip, int il, IrInst *init, IrInst *step, IrInst *inc) {
  IrInst *q = ir_new(IR_PHI);
  ir_prepend(h, q);
  q->args = ir_alloc(sizeof(IrInst *) * 2);
  q->nargs = q->capargs = 2;
  IrInst *qn = ir_new(IR_ADD);
  qn->a = q;
  qn->b = step;
  ir_insert_before(inc->next, qn);
  q->args[ip] = init;
  q->args[il] = qn;
  return q;
}

// v がループの中で使われているか。使っている命令が純粋な計算なら、その命令がどこかで使われているかも見る
// （depth 段まで。1. で番地を置き換えた後に残る、使われない番地の足し算を数えない）
static bool ir_sr_used_in_loop(IrInst *v, IrLoopInfo *L, int depth) {
  for (int j = 0; j < ir_nrpo; j++) {
    IrBlock *ub = ir_rpo[j];
    if (!ub->reachable)
      continue;
    for (IrInst *u = ub->first; u; u = u->next) {
      bool uses = u->a == v || u->b == v || u->c == v;
      for (int a = 0; a < u->nargs && !uses; a++)
        uses = u->args[a] == v;
      if (!uses)
        continue;
      if (!L->in[ub->id] && depth == 1)
        continue;   // ループの外の使い道は元の掛け算のまま
      if (depth > 0 && ir_is_pure(u) && u->op != IR_PHI) {
        if (ir_sr_used_in_loop(u, L, depth - 1))
          return true;
        continue;
      }
      return true;
    }
  }
  return false;
}

// 作った Q。1. の読み書きの番地では [base + phi * K + idx << shift]、2. の掛け算では phi * K（base・idx は NULL）
typedef struct {
  IrInst *phi;
  IrInst *k;          // K。1. で K が定数なら NULL（kval で比べる）
  int64_t kval;
  IrInst *base, *idx;
  int shift;
  IrInst *q;
} SrIv;

typedef struct {
  IrLoopInfo *L;
  IrBlock *pre;
  int ip, il;                 // 頭の phi の引数の番号: ループの前から・回ってきたとき
  int made;                   // 作った phi の数（IR_SR_MAX まで）
  SrIv addrs[IR_SR_MAX], muls[IR_SR_MAX];
  int naddrs, nmuls;
} IrSr;

// 読み書き m の番地を [base + mul << kshift] か [base + mul + idx << shift] に分ける（base・idx はループの外の値か
// NULL）。分けられなければ false
static bool ir_sr_split_addr(IrInst *m, IrLoopInfo *L, SrIv *iv, IrInst **mul, int *kshift) {
  IrInst *x = m->a;
  *kshift = 0;
  if (m->c && !ir_licm_outside(m->c, L->in)) {
    if (!ir_licm_outside(x, L->in))
      return false;
    iv->base = x;
    *mul = m->c;
    *kshift = m->shift;
    return true;
  }
  iv->idx = m->c;
  iv->shift = m->c ? m->shift : 0;
  *mul = x;
  if (x->op == IR_ADD && !x->fp && !x->wform) {
    if (ir_licm_outside(x->a, L->in)) {
      iv->base = x->a;
      *mul = x->b;
    } else if (ir_licm_outside(x->b, L->in)) {
      iv->base = x->b;
      *mul = x->a;
    }
  }
  return true;
}

static IrInst *ir_sr_find(const SrIv *ivs, int n, const SrIv *iv) {
  for (int j = 0; j < n; j++)
    if (ivs[j].phi == iv->phi && ivs[j].k == iv->k && ivs[j].kval == iv->kval && ivs[j].base == iv->base &&
        ivs[j].idx == iv->idx && ivs[j].shift == iv->shift)
      return ivs[j].q;
  return NULL;
}

// iv の Q を作る（K は k、P の足す命令は inc）
static IrInst *ir_sr_make(IrSr *S, const SrIv *iv, IrInst *k, IrInst *inc) {
  IrBlock *pre = S->pre;
  IrInst *init = ir_sr_mul_pre(pre, iv->phi->args[S->ip], 0, k);
  if (iv->base)
    init = ir_sr_add_pre(pre, iv->base, init);
  if (iv->idx) {
    IrInst *ix = iv->idx;
    if (iv->shift) {
      IrInst *sh = ir_new(IR_SHL);
      sh->a = ix;
      sh->b = ir_const_before(pre->last, iv->shift);
      ir_insert_before(pre->last, sh);
      ix = sh;
    }
    init = ir_sr_add_pre(pre, init, ix);
  }
  IrInst *step = ir_sr_mul_pre(pre, NULL, inc->b->imm, k);
  S->made++;
  return ir_sr_new_iv(S->L->head, S->ip, S->il, init, step, inc);
}

// q + c * k を m の前に作る
static IrInst *ir_sr_add_ck(IrInst *m, IrInst *q, int64_t c, IrInst *k) {
  IrInst *ck;
  if (k->op == IR_CONST) {
    ck = ir_const_before(m, (int64_t)((uint64_t)c * (uint64_t)k->imm));
  } else {
    ck = ir_new(IR_MUL);
    ck->a = ir_const_before(m, c);
    ck->b = k;
    ir_insert_before(m, ck);
  }
  IrInst *r = ir_new(IR_ADD);
  r->a = q;
  r->b = ck;
  ir_insert_before(m, r);
  return r;
}

// 読み書きの添字 x が P か P + c（P はループの頭の、1 回ごとに定数を足す phi）か
static bool ir_sr_index(IrInst *x, IrLoopInfo *L, int il, IrInst **phi, int64_t *c, IrInst **inc) {
  *phi = x;
  *c = 0;
  if (x->op == IR_SUB && !x->fp && !x->wform && x->b->op == IR_CONST && x->a->op == IR_PHI) {
    *phi = x->a;
    *c = -x->b->imm;
  } else if (x->op == IR_ADD && ir_sr_add_ok(x) && x->b->op == IR_CONST && x->a->op == IR_PHI) {
    *phi = x->a;
    *c = x->b->imm;
  }
  if ((*phi)->op != IR_PHI || (*phi)->bb != L->head || (*phi)->fp || (*phi)->nargs != 2)
    return false;
  *inc = (*phi)->args[il];
  return ir_sr_add_ok(*inc) && (*inc)->a == *phi && (*inc)->b->op == IR_CONST && L->in[(*inc)->bb->id] &&
         (x == *phi || x->nsw == (*inc)->nsw);
}

// 0. w[i]・w[i - 15]・w[i - 2] のように、同じ配列を、添字を定数だけずらして 3 か所以上で読み書きするなら、進めるポインタ Q から
//    [Q + 位置] で（添字の足し算がなくなる。2026-12-23）
static void ir_sr_offsets(IrSr *S) {
  enum { MAX = 16 };
  IrLoopInfo *L = S->L;
  IrInst *ref[MAX], *phi0 = NULL, *inc0 = NULL;
  int64_t ofs[MAX];
  int n = 0, adds = 0;
  for (int i = 0; i < ir_nrpo; i++)
    for (IrInst *m = L->in[ir_rpo[i]->id] ? ir_rpo[i]->first : NULL; m; m = m->next) {
      IrInst *phi, *inc;
      int64_t c;
      if ((m->op != IR_LOAD && m->op != IR_STORE) || m->fp_base || m->acq || !m->a || !m->c || n == MAX ||
          !ir_licm_outside(m->a, L->in) || !ir_sr_index(m->c, L, S->il, &phi, &c, &inc))
        continue;
      if (n && (m->a != ref[0]->a || m->shift != ref[0]->shift || phi != phi0))
        continue;
      if (c < -4096 || c > 4096)
        continue;
      int64_t o = m->imm + c * (1LL << m->shift);
      if (o < -256 || o > 255)      // どの大きさの読み書きにも書ける範囲
        continue;
      bool dup = c == 0;
      for (int j = 0; j < n; j++)
        dup |= ofs[j] == o;
      adds += !dup;
      phi0 = phi;
      inc0 = inc;
      ref[n] = m;
      ofs[n++] = o;
    }
  if (adds < 3)
    return;
  SrIv iv = {.phi = phi0, .base = ref[0]->a};
  IrInst *q = ir_sr_make(S, &iv, ir_const_before(S->pre->last, 1LL << ref[0]->shift), inc0);
  for (int j = 0; j < n; j++) {
    ref[j]->a = q;
    ref[j]->c = NULL;
    ref[j]->shift = 0;
    ref[j]->imm = ofs[j];
  }
  ir_sr_changed = true;
}

// 1. 読み書き m の番地 [B + T * K + c' << shift + imm]（B・c' はループの外）を、1 回ごとに進めるポインタ Q に
//    （[Q + c * K + imm]。2 次元配列 b[k][j] の k のループ。掛け算も番地の足し算もなくなる）。
//    同じ P・K・B・添字の読み書きは、同じ Q を使う（K は定数なら値で比べる）。もう作れなければ false
static bool ir_sr_addr(IrSr *S, IrInst *m) {
  SrIv iv = {0};
  IrInst *mul, *k, *inc;
  int kshift;
  int64_t c;
  if (!ir_sr_split_addr(m, S->L, &iv, &mul, &kshift) || !ir_sr_match(mul, S->L, S->il, &iv.phi, &c, &k, &inc))
    return true;
  bool kc = k->op == IR_CONST;
  if (kshift && !kc)
    return true;
  if (kc)
    iv.kval = (int64_t)((uint64_t)k->imm << kshift);
  else
    iv.k = k;
  IrInst *q = ir_sr_find(S->addrs, S->naddrs, &iv);
  if (!q) {
    if (S->made == IR_SR_MAX)
      return false;
    q = iv.q = ir_sr_make(S, &iv, kc ? ir_const_before(S->pre->last, iv.kval) : k, inc);
    S->addrs[S->naddrs++] = iv;
  }
  if (c && kc)
    m->imm += (int64_t)((uint64_t)c * (uint64_t)iv.kval);
  m->a = c && !kc ? ir_sr_add_ck(m, q, c, k) : q;
  m->c = NULL;
  m->shift = 0;
  ir_sr_changed = true;
  return true;
}

// ループの中の m の使い道を r に置き換える（r 自身は除く）
static void ir_sr_replace_in_loop(IrLoopInfo *L, IrInst *m, IrInst *r) {
  for (int j = 0; j < ir_nrpo; j++) {
    IrBlock *ub = ir_rpo[j];
    if (!L->in[ub->id])
      continue;
    for (IrInst *u = ub->first; u; u = u->next) {
      if (u == r)
        continue;
      if (u->a == m) u->a = r;
      if (u->b == m) u->b = r;
      if (u->c == m) u->c = r;
      for (int a = 0; a < u->nargs; a++)
        if (u->args[a] == m)
          u->args[a] = r;
    }
  }
}

// 2. 残りの T * K（m）を、Q（初めは P の初めの値 * K、1 回ごとに s * K を足す）と Q + c * K に。もう作れなければ false
static bool ir_sr_mul(IrSr *S, IrInst *m) {
  SrIv iv = {0};
  IrInst *inc;
  int64_t c;
  // ループの中で使われていなければ（読み書きの番地を 1. で置き換え、番地の足し算も使われなくなった）、何もしない
  if (m->op != IR_MUL || !ir_sr_match(m, S->L, S->il, &iv.phi, &c, &iv.k, &inc) || !ir_sr_used_in_loop(m, S->L, 1))
    return true;
  IrInst *q = ir_sr_find(S->muls, S->nmuls, &iv);
  if (!q) {
    if (S->made == IR_SR_MAX)
      return false;
    q = iv.q = ir_sr_make(S, &iv, iv.k, inc);
    S->muls[S->nmuls++] = iv;
  }
  ir_sr_replace_in_loop(S->L, m, c ? ir_sr_add_ck(m, q, c, iv.k) : q);
  ir_sr_changed = true;
  return true;
}

// 3. i = i + 1; x = a[i]; のように、足したばかりの添字で読むものは、足す前の添字と、ずらした土台（a + 1。ループの前で 1 回
//    だけ作る）で読み、足すのを読み出しの後に回す（A53 は、番地に使う値を 1 サイクル早く要るので、足し算の結果を待っていた。
//    2026-12-23。クイックソートの while (a[++i] < p) など）。レジスタを 1 つ使うので、1 つのループで 2 つまで
//
// add の後、ld の前で、add の値を使わないか（add から ld まで、まっすぐ続くブロックだけ）
static bool ir_sr_unused_until(IrInst *add, IrInst *ld) {
  IrBlock *bb = add->bb;
  for (IrInst *in = add->next; in != ld; in = in->next) {
    if (!in || in == bb->last) {        // 次のブロックへ
      if (bb == ld->bb || bb->nsucc != 1 || bb->succ[0]->npreds != 1 || bb->succ[0]->first->op == IR_PHI)
        return false;
      bb = bb->succ[0];
      if (bb->first == ld)
        return true;
      in = bb->first;
    }
    if (in->a == add || in->b == add || in->c == add)
      return false;
    for (int k = 0; k < in->nargs; k++)
      if (in->args[k] == add)
        return false;
  }
  return true;
}

static void ir_sr_early_loads(IrSr *S) {
  IrLoopInfo *L = S->L;
  int made = 0;
  for (int i = 0; i < ir_nrpo && made < 2; i++)
    for (IrInst *ld = L->in[ir_rpo[i]->id] ? ir_rpo[i]->first : NULL; ld && made < 2; ld = ld->next) {
      if (ld->op != IR_LOAD || ld->vol || ld->acq || ld->fp_base || !ld->a || !ld->c || !ir_licm_outside(ld->a, L->in))
        continue;
      IrInst *add = ld->c;
      if (!(add->op == IR_ADD || add->op == IR_SUB) || add->fp || add->wform || !add->b ||
          add->b->op != IR_CONST || add->a->op != IR_PHI || add->a->bb != L->head)
        continue;
      // 読んだ値で、そのブロックの終わりの分岐を決めるときだけ（ほかの計算があれば、命令の並べ替えが待ちを埋めるので、
      // レジスタが減るだけ損になる。展開した crc のループが 6% 遅くなった）
      IrInst *br = ld->bb->last, *cmp = br->op == IR_CBR ? br->a : NULL;
      if (!cmp || (cmp != ld && cmp->a != ld && cmp->b != ld))
        continue;
      if (!L->in[add->bb->id] || ld->b == add || !ir_sr_unused_until(add, ld))
        continue;
      uint64_t c = add->op == IR_ADD ? (uint64_t)add->b->imm : -(uint64_t)add->b->imm;
      ld->a = ir_sr_add_pre(S->pre, ld->a, ir_const_before(S->pre->last, (int64_t)(c << ld->shift)));
      ld->c = add->a;
      ir_remove(add);
      ir_insert_before(ld->next, add);
      ir_sr_changed = true;
      made++;
    }
}

// 4. 符号なしの 32 ビットの T * K と T * K + c'（行列の a[k * N + j] など。2026-12-29）を、32 ビットのまま K ずつ進める Q に
//    （足し算も掛け算も 2^32 で回るので、答えは同じ）。小さなループだけ: 外のループでは、掛け算 1 回よりレジスタのほうが惜しい
#define IR_SR_WLOOP 4

// x + y（NULL は 0）を 32 ビットで。どちらもなければ 0
static IrInst *ir_sr_wsum(IrBlock *pre, IrInst *x, IrInst *y) {
  if (!x && !y)
    return ir_const_before(pre->last, 0);
  IrInst *one = !x ? y : !y ? x : NULL;
  if (one && ir_fits(one, 32, false))
    return one;
  IrInst *in = ir_new(one ? IR_EXT : IR_ADD);
  in->a = one ? one : x;
  in->b = one ? NULL : y;
  if (one)
    in->size = 4;
  else
    in->wform = true;
  ir_insert_before(pre->last, in);
  return in;
}

// (x + c) * K を 32 ビットで（x は NULL なら 0）。0 なら NULL
static IrInst *ir_sr_wmul_pre(IrBlock *pre, IrInst *x, int64_t c, IrInst *k) {
  if (x && x->op == IR_CONST) {
    c += x->imm;
    x = NULL;
  }
  c &= 0xffffffff;
  if (!x && c == 0)
    return NULL;
  if (!x && k->op == IR_CONST)
    return ir_const_before(pre->last, (int64_t)((uint64_t)c * (uint64_t)k->imm & 0xffffffff));
  if (!x && c == 1)
    return k;
  IrInst *t = !x ? ir_const_before(pre->last, c) : c ? ir_sr_wsum(pre, x, ir_const_before(pre->last, c)) : x;
  IrInst *m = ir_new(IR_MUL);
  m->a = t;
  m->b = k;
  m->wform = true;
  ir_insert_before(pre->last, m);
  return m;
}

// v を使う命令がすべてループの中なら、その数と最後のものを返す。外にもあれば 0
static int ir_sr_loop_users(IrInst *v, IrLoopInfo *L, IrInst **user) {
  int n = 0;
  for (int j = 0; j < ir_nrpo; j++)
    for (IrInst *u = ir_rpo[j]->first; u; u = u->next) {
      bool uses = u->a == v || u->b == v || u->c == v;
      for (int a = 0; a < u->nargs && !uses; a++)
        uses = u->args[a] == v;
      if (!uses)
        continue;
      if (!L->in[ir_rpo[j]->id])
        return 0;
      *user = u;
      n++;
    }
  return n;
}

static void ir_sr_wmul(IrSr *S, IrInst *m) {
  IrLoopInfo *L = S->L;
  if (m->op != IR_MUL || !m->wform || m->fp || m->repl)
    return;
  for (int side = 0; side < 2; side++) {
    IrInst *t = side ? m->b : m->a, *k = side ? m->a : m->b, *phi = t;
    int64_t c = 0;
    if (!ir_licm_outside(k, L->in) || (k->op == IR_CONST && !(k->imm & (k->imm - 1))))
      continue;
    if (t->op == IR_ADD && !t->fp && t->b->op == IR_CONST && t->a->op == IR_PHI) {
      phi = t->a;
      c = t->b->imm;
    }
    if (phi->op != IR_PHI || phi->bb != L->head || phi->fp || phi->nargs != 2)
      continue;
    IrInst *inc = phi->args[S->il];
    if (inc->op != IR_ADD || inc->fp || inc->a != phi || inc->b->op != IR_CONST || !L->in[inc->bb->id])
      continue;
    // 1 つの足し算にだけ使うなら、その足し算ごと
    IrInst *u = NULL, *ofs = NULL, *target = m;
    int n = ir_sr_loop_users(m, L, &u);
    if (!n)
      return;
    if (n == 1 && u->op == IR_ADD && u->wform && !u->fp && u->a != u->b) {
      IrInst *o = u->a == m ? u->b : u->a, *dummy;
      if (ir_licm_outside(o, L->in) && ir_sr_loop_users(u, L, &dummy)) {
        ofs = o;
        target = u;
      }
    }
    IrInst *init = ir_sr_wsum(S->pre, ir_sr_wmul_pre(S->pre, phi->args[S->ip], c, k), ofs);
    IrInst *step = ir_sr_wmul_pre(S->pre, NULL, inc->b->imm, k);
    if (!step)
      return;
    IrInst *q = ir_sr_new_iv(L->head, S->ip, S->il, init, step, inc);
    q->args[S->il]->wform = true;
    ir_sr_replace_in_loop(L, target, q);
    ir_sr_changed = true;
    S->made++;
    return;
  }
}

void ir_strength_reduce(IrLoopInfo *L, IrBlock *pre) {
  IrBlock *h = L->head;
  if (h->npreds != 2)
    return;
  int ip = h->preds[0] == pre ? 0 : h->preds[1] == pre ? 1 : -1;
  if (ip < 0 || !L->in[h->preds[1 - ip]->id])
    return;
  IrSr S = {.L = L, .pre = pre, .ip = ip, .il = 1 - ip};
  ir_sr_offsets(&S);

  for (int i = 0; i < ir_nrpo && S.made < IR_SR_MAX; i++)
    if (L->in[ir_rpo[i]->id])
      for (IrInst *m = ir_rpo[i]->first; m; m = m->next)
        if ((m->op == IR_LOAD || m->op == IR_STORE) && !m->fp_base && m->a && !ir_sr_addr(&S, m))
          break;
  for (int i = 0; i < ir_nrpo && S.made < IR_SR_MAX; i++)
    if (L->in[ir_rpo[i]->id])
      for (IrInst *m = ir_rpo[i]->first; m; m = m->next)
        if (!ir_sr_mul(&S, m))
          break;
  for (int i = 0; i < ir_nrpo && L->size <= IR_SR_WLOOP; i++)
    if (L->in[ir_rpo[i]->id])
      for (IrInst *m = ir_rpo[i]->first; m && S.made < IR_SR_MAX; m = m->next)
        ir_sr_wmul(&S, m);
  ir_sr_early_loads(&S);
}
