// 中間表現: 合流の読み出しを前へ（選んだ番地を読み直さない）

#include "ir_int.h"

//
// 合流の読み出しを前へ（2026-12-22）: 合流のブロック J の読み出し L の番地が J の phi から決まり、前任のどれかでは同じ番地を
// もう読んである（SELECT で選んだ番地なら、両方を読んである）とき、読んでいない前任でだけ読み、値を phi でつなぐ。
//   m = a[l] < a[r] ? l : r; … a[m]      （2 つの子の小さいほう・いちばん大きい要素を探すループなど）
// 番地を csel で選んでから読み直すと、選ぶのを待ってから読むことになる（ヒープの取り出しが実機で 166 → 140）。
// ループの頭（戻りの辺のある合流）は扱わない（docs/slimcc-codegen.md の 29）
//
#define IR_PRE_SCAN 24    // 前任で、終わりからさかのぼって調べる命令の数

// 番地の式の中にあってよい計算
static bool ir_pre_op(IrOp op) {
  return op == IR_ADD || op == IR_SUB || op == IR_AND || op == IR_SHL || op == IR_EXT;
}

// v が、t の中の J の phi を k 番目の引数に読み替えたものと同じ値か（arg は読み替えの代わりに使う値。NULL なら引数）
static bool ir_pre_same(IrInst *v, IrInst *t, IrBlock *j, int k, IrInst *from, IrInst *to) {
  if (t && t->op == IR_PHI && t->bb == j) {
    t = ir_resolve(t->args[k]);
    if (t == from)
      t = to;
    return v == t;
  }
  if (v == t)
    return !t || t->bb != j || t->op == IR_CONST;
  if (!v || !t || v->op != t->op || v->fp || v->wform != t->wform || v->nsw != t->nsw || v->size != t->size ||
      v->sign != t->sign || v->imm != t->imm)
    return false;
  if (!ir_pre_op(t->op) && t->op != IR_CONST)
    return false;
  return ir_pre_same(v->a, t->a, j, k, from, to) && ir_pre_same(v->b, t->b, j, k, from, to);
}

// 前任 p の終わりで、L の場所（読み替えたもの）の値がわかっていれば返す
static IrInst *ir_pre_avail(IrInst *L, IrBlock *j, int k, IrInst *from, IrInst *to) {
  IrBlock *p = j->preds[k];
  int left = IR_PRE_SCAN;
  for (int depth = 0; depth < 3; depth++) {
    for (IrInst *in = p->last; in; in = in->prev) {
      if (--left < 0)
        return NULL;
      switch (in->op) {
      case IR_LOAD:
        if (!in->vol && in->size == L->size && in->sign == L->sign && in->fp == L->fp && in->fp_base == L->fp_base &&
            in->shift == L->shift && in->imm == L->imm && ir_pre_same(in->a, L->a, j, k, from, to) &&
            ir_pre_same(in->c, L->c, j, k, from, to))
          return in;
        break;
      case IR_STORE:
        // 番地が phi から決まるので、変数が違うか型の組が違うときだけ重ならないとする
        if (in->vol || !((in->tbaa && L->tbaa && in->tbaa != L->tbaa) || ir_distinct_vars(in, L)))
          return NULL;
        break;
      case IR_CALL: case IR_MEMCPY: case IR_MEMZERO: case IR_VST: case IR_ASM: case IR_ASMOUT: case IR_CAS: case IR_XCHG:
      case IR_PARAM_STRUCT: case IR_ALLOCA:
        return NULL;
      default:
        if (in->op == IR_FSQRT && !in->sqrt_nonneg)
          return NULL;
        break;
      }
    }
    if (p->npreds != 1)
      return NULL;
    p = p->preds[0];
  }
  return NULL;
}

// 番地の式 t を、phi を k 番目の引数に読み替えて pos の前に作る
static IrInst *ir_pre_copy(IrInst *t, IrBlock *j, int k, IrInst *pos) {
  if (!t || (t->bb != j && t->op != IR_CONST))
    return t;
  if (t->op == IR_PHI)
    return ir_resolve(t->args[k]);
  if (t->op == IR_CONST)
    return ir_const_before(pos, t->imm);
  IrInst *n = ir_new(t->op);
  n->a = ir_pre_copy(t->a, j, k, pos);
  n->b = ir_pre_copy(t->b, j, k, pos);
  n->size = t->size;
  n->sign = t->sign;
  n->wform = t->wform;
  n->nsw = t->nsw;
  ir_insert_before(pos, n);
  return n;
}

// 番地の式が、J の phi と J の外の値から、ir_pre_op の計算だけでできているか（*phi に phi を 1 つ）
static bool ir_pre_expr(IrInst *t, IrBlock *j, IrInst **phi, int depth) {
  if (!t || t->bb != j || t->op == IR_CONST)
    return true;
  if (t->op == IR_PHI) {
    if (t->fp || t->nargs != j->npreds || (*phi && *phi != t))
      return false;
    *phi = t;
    return true;
  }
  if (!ir_pre_op(t->op) || t->fp || depth > 4)
    return false;
  return ir_pre_expr(t->a, j, phi, depth + 1) && ir_pre_expr(t->b, j, phi, depth + 1);
}

static bool ir_load_pre1(IrInst *L, IrBlock *j) {
  IrInst *phi = NULL;
  if (L->vol || L->acq || !ir_pre_expr(L->a, j, &phi, 0) || !ir_pre_expr(L->c, j, &phi, 0) || !phi || j->npreds > 8)
    return false;
  IrInst *val[8], *val2[8] = {0};
  int missing = 0, have = 0;
  for (int k = 0; k < j->npreds; k++) {
    IrInst *arg = ir_resolve(phi->args[k]);
    val[k] = ir_pre_avail(L, j, k, NULL, NULL);
    if (!val[k] && arg->op == IR_SELECT && !L->fp) {
      val[k] = ir_pre_avail(L, j, k, arg, ir_resolve(arg->b));
      val2[k] = val[k] ? ir_pre_avail(L, j, k, arg, ir_resolve(arg->c)) : NULL;
      if (!val2[k])
        val[k] = NULL;
    }
    if (val[k]) {
      have++;
      continue;
    }
    if (++missing > 1 || j->preds[k]->nsucc != 1)    // 読み足すのは、J だけへ行く前任 1 つまで
      return false;
  }
  if (!have)
    return false;
  IrInst *m = ir_new(IR_PHI);
  m->fp = L->fp;
  m->fsz = L->fsz;
  m->size = L->size;
  for (int k = 0; k < j->npreds; k++) {
    IrInst *pos = j->preds[k]->last, *v = val[k];
    if (v && val2[k]) {
      IrInst *arg = ir_resolve(phi->args[k]);
      v = ir_new(IR_SELECT);
      v->a = arg->a;
      v->b = val[k];
      v->c = val2[k];
      // 番地の csel のすぐ後（同じ比較のフラグを使う）。その後に読み出しがあるかもしれなければ、前任の終わり
      IrInst *q = arg->next;
      while (q && q->op == IR_SELECT)
        q = q->next;
      ir_insert_before(arg->bb == j->preds[k] && q == pos ? arg->next : pos, v);
    } else if (!v) {
      v = ir_new(IR_LOAD);
      v->a = ir_pre_copy(L->a, j, k, pos);
      v->c = ir_pre_copy(L->c, j, k, pos);
      v->imm = L->imm;
      v->shift = L->shift;
      v->fp_base = L->fp_base;
      v->size = L->size;
      v->sign = L->sign;
      v->fp = L->fp;
      v->fsz = L->fsz;
      v->tbaa = L->tbaa;
      v->base_ty = L->base_ty;
      v->mem_struct = L->mem_struct;
      v->mem_off = L->mem_off;
      ir_insert_before(pos, v);
    }
    ir_add_arg(m, v);
  }
  ir_prepend(j, m);
  L->repl = m;
  ir_repl_pending = true;
  return true;
}

bool ir_load_pre(void) {
  bool changed = false;
  for (int i = 0; i < ir_nrpo; i++) {
    IrBlock *j = ir_rpo[i];
    bool ok = j->reachable && j->npreds >= 2;
    for (int k = 0; k < j->npreds && ok; k++)
      ok = j->preds[k]->rpo < j->rpo && j->preds[k]->reachable;    // 戻りの辺がない
    if (!ok)
      continue;
    // J の頭から、書き込み・呼び出しまでの読み出し
    for (IrInst *in = j->first, *next; in; in = next) {
      next = in->next;
      if (in->op == IR_LOAD && !in->repl)
        changed |= ir_load_pre1(in, j);
      else if (in->op != IR_PHI && !ir_cse_candidate(in) && in->op != IR_LOAD && in->op != IR_SELECT)
        break;
    }
  }
  if (ir_repl_pending)
    ir_fixup();
  return changed;
}
