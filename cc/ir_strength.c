// 中間表現: 誘導変数の強度の削減

#include "ir_int.h"

// 誘導変数の強度の削減（2026-12-11）: ループの頭の phi P が 1 回ごとに定数 s を足す変数（64 ビットか、あふれない
// 符号つき int）のとき、ループの中の P * K と (P + c) * K（K はループの外で決まる値）を、新しい phi Q（初めは
// P の初めの値 * K、1 回ごとに s * K を足す）と Q + c * K に置き換える（掛け算をループの中から除く。2 次元配列の
// 行の番地 a[k][j] の k * 行の大きさ など）。符号なしの 32 ビット（wform）は 2^32 で回るので扱わない。
// 置き換えるのはループの中の使い道だけ（外の使い道は元の掛け算のまま。使われなければ ir_dce が除く）
#define IR_SR_MAX 4

// 1 回ごとに定数を足す（あふれない）値か
static bool ir_sr_add_ok(IrInst *v) {
  return v->op == IR_ADD && !v->fp && !v->wform;
}

// m が T * K（T は P か P + c、P はループの頭の、1 回ごとに定数を足す phi）か。足す命令 *inc、c、K を返す
static bool ir_sr_match(IrInst *m, IrLoopInfo *L, int il, IrInst **phi_out, int64_t *c_out, IrInst **k_out,
                        IrInst **inc_out) {
  if (m->op != IR_MUL || m->fp || m->wform || m->repl || !L->in[m->bb->id])
    return false;
  for (int side = 0; side < 2; side++) {
    IrInst *t = side ? m->b : m->a, *k = side ? m->a : m->b;
    if (!ir_licm_outside(k, L->in))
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
    *k_out = k;
    *inc_out = inc;
    return true;
  }
  return false;
}

// x * K（K がループの外の値）をプリヘッダーで作る（定数なら畳む）
static IrInst *ir_sr_mul_pre(IrBlock *pre, IrInst *x, int64_t xc, IrInst *k) {
  if (k->op == IR_CONST && (!x || x->op == IR_CONST))
    return ir_const_before(pre->last, (int64_t)((uint64_t)(x ? x->imm : xc) * (uint64_t)k->imm));
  IrInst *mul = ir_new(IR_MUL);
  mul->a = x ? x : ir_const_before(pre->last, xc);
  mul->b = k;
  ir_insert_before(pre->last, mul);
  return mul;
}

static IrInst *ir_sr_add_pre(IrBlock *pre, IrInst *x, IrInst *y) {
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

void ir_strength_reduce(IrLoopInfo *L, IrBlock *pre) {
  IrBlock *h = L->head;
  if (h->npreds != 2)
    return;
  int ip = h->preds[0] == pre ? 0 : h->preds[1] == pre ? 1 : -1;
  if (ip < 0 || !L->in[h->preds[1 - ip]->id])
    return;
  int il = 1 - ip;
  int made = 0;   // 作った phi の数（IR_SR_MAX まで）

  // 1. 読み書きの番地 [B + T * K + c' << shift + imm]（B・c' はループの外）を、1 回ごとに進めるポインタ Q に
  //    （[Q + c * K + imm]。2 次元配列 b[k][j] の k のループ。掛け算も番地の足し算もなくなる）
  // 同じ P・K・B・添字の読み書きは、同じ Q を使う（K は定数なら値で比べる）
  typedef struct { IrInst *phi, *k, *base, *idx; int64_t kval; int shift; IrInst *q; } SrPtr;
  SrPtr ptrs[IR_SR_MAX];
  int nptrs = 0;
  for (int i = 0; i < ir_nrpo && made < IR_SR_MAX; i++) {
    IrBlock *bb = ir_rpo[i];
    if (!L->in[bb->id])
      continue;
    for (IrInst *m = bb->first; m && made <= IR_SR_MAX; m = m->next) {
      if ((m->op != IR_LOAD && m->op != IR_STORE) || m->fp_base || !m->a)
        continue;
      // 形: [T*K + c'<<s]、[B + T*K + c'<<s]（c' はループの外）、[B + (T*K)<<s]（K は定数）
      IrInst *x = m->a, *base = NULL, *mul = NULL, *idx = NULL;
      int shift = 0, kshift = 0;
      if (m->c && !ir_licm_outside(m->c, L->in)) {
        if (!ir_licm_outside(x, L->in))
          continue;
        base = x;
        mul = m->c;
        kshift = m->shift;
      } else {
        idx = m->c;
        shift = m->shift;
        mul = x;
        if (x->op == IR_ADD && !x->fp && !x->wform) {
          if (ir_licm_outside(x->a, L->in))
            base = x->a, mul = x->b;
          else if (ir_licm_outside(x->b, L->in))
            base = x->b, mul = x->a;
        }
      }
      IrInst *phi, *k, *inc;
      int64_t c;
      if (!ir_sr_match(mul, L, il, &phi, &c, &k, &inc))
        continue;
      if (kshift && k->op != IR_CONST)
        continue;
      bool kc = k->op == IR_CONST;
      int64_t kval = kc ? (int64_t)((uint64_t)k->imm << kshift) : 0;
      IrInst *q = NULL;
      for (int j = 0; j < nptrs; j++)
        if (ptrs[j].phi == phi && (kc ? ptrs[j].k == NULL && ptrs[j].kval == kval : ptrs[j].k == k) &&
            ptrs[j].base == base && ptrs[j].idx == idx && (!idx || ptrs[j].shift == shift))
          q = ptrs[j].q;
      if (!q) {
        if (made == IR_SR_MAX)
          break;
        IrInst *kk = kc ? ir_const_before(pre->last, kval) : k;
        IrInst *init = ir_sr_mul_pre(pre, phi->args[ip], 0, kk);
        if (base)
          init = ir_sr_add_pre(pre, base, init);
        if (idx) {
          IrInst *ix = idx;
          if (shift) {
            IrInst *sh = ir_new(IR_SHL);
            sh->a = ix;
            sh->b = ir_const_before(pre->last, shift);
            ir_insert_before(pre->last, sh);
            ix = sh;
          }
          init = ir_sr_add_pre(pre, init, ix);
        }
        IrInst *step = ir_sr_mul_pre(pre, NULL, inc->b->imm, kk);
        q = ir_sr_new_iv(h, ip, il, init, step, inc);
        ptrs[nptrs++] = (SrPtr){phi, kc ? NULL : k, base, idx, kval, shift, q};
        made++;
      }
      if (c && kc) {
        m->imm += (int64_t)((uint64_t)c * (uint64_t)kval);
        m->a = q;
      } else if (c) {
        IrInst *ck = ir_new(IR_MUL);
        ck->a = ir_const_before(m, c);
        ck->b = k;
        ir_insert_before(m, ck);
        IrInst *r = ir_new(IR_ADD);
        r->a = q;
        r->b = ck;
        ir_insert_before(m, r);
        m->a = r;
      } else {
        m->a = q;
      }
      m->c = NULL;
      m->shift = 0;
      ir_sr_changed = true;
    }
  }

  // 2. 残りの T * K を、Q（初めは P の初めの値 * K、1 回ごとに s * K を足す）と Q + c * K に
  IrInst *qp[IR_SR_MAX], *qk[IR_SR_MAX], *qq[IR_SR_MAX];
  int nq = 0;
  for (int i = 0; i < ir_nrpo && made < IR_SR_MAX; i++) {
    IrBlock *bb = ir_rpo[i];
    if (!L->in[bb->id])
      continue;
    for (IrInst *m = bb->first; m; m = m->next) {
      IrInst *phi, *k, *inc;
      int64_t c;
      if (!ir_sr_match(m, L, il, &phi, &c, &k, &inc))
        continue;
      // ループの中で使われていなければ（読み書きの番地を 1. で置き換え、番地の足し算も使われなくなった）、何もしない
      if (!ir_sr_used_in_loop(m, L, 1))
        continue;
      IrInst *q = NULL;
      for (int j = 0; j < nq; j++)
        if (qp[j] == phi && qk[j] == k)
          q = qq[j];
      if (!q) {
        if (made == IR_SR_MAX)
          break;
        IrInst *init = ir_sr_mul_pre(pre, phi->args[ip], 0, k);
        IrInst *step = ir_sr_mul_pre(pre, NULL, inc->b->imm, k);
        q = ir_sr_new_iv(h, ip, il, init, step, inc);
        qp[nq] = phi;
        qk[nq] = k;
        qq[nq++] = q;
        made++;
      }
      IrInst *r = q;
      if (c) {
        IrInst *ck;
        if (k->op == IR_CONST)
          ck = ir_const_before(m, (int64_t)((uint64_t)c * (uint64_t)k->imm));
        else {
          ck = ir_new(IR_MUL);
          ck->a = ir_const_before(m, c);
          ck->b = k;
          ir_insert_before(m, ck);
        }
        r = ir_new(IR_ADD);
        r->a = q;
        r->b = ck;
        ir_insert_before(m, r);
      }
      // ループの中の使い道を置き換える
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
      ir_sr_changed = true;
    }
  }
}
