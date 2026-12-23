// 中間表現: 支配木、共通部分式の除去、不要なコードの除去

#include "ir_int.h"

static void ir_rpo_dfs(IrBlock *bb, bool *seen) {
  seen[bb->id] = true;
  for (int i = 0; i < bb->nsucc; i++)
    if (!seen[bb->succ[i]->id])
      ir_rpo_dfs(bb->succ[i], seen);
  ir_rpo[ir_nrpo++] = bb;
}

static IrBlock *ir_intersect(IrBlock *a, IrBlock *b) {
  while (a != b) {
    while (a->rpo > b->rpo)
      a = a->idom;
    while (b->rpo > a->rpo)
      b = b->idom;
  }
  return a;
}

void ir_dominators(void) {
  ir_rpo = ir_alloc(sizeof(IrBlock *) * ir_nblocks);
  ir_nrpo = 0;
  bool *seen = ir_alloc(ir_nblocks);
  ir_rpo_dfs(ir_blocks[0], seen);
  for (int i = 0; i < ir_nrpo / 2; i++) {
    IrBlock *t = ir_rpo[i];
    ir_rpo[i] = ir_rpo[ir_nrpo - 1 - i];
    ir_rpo[ir_nrpo - 1 - i] = t;
  }
  for (int i = 0; i < ir_nrpo; i++) {
    ir_rpo[i]->rpo = i;
    ir_rpo[i]->idom = NULL;
  }
  IrBlock *entry = ir_rpo[0];
  entry->idom = entry;
  for (bool changed = true; changed;) {
    changed = false;
    for (int i = 1; i < ir_nrpo; i++) {
      IrBlock *bb = ir_rpo[i];
      IrBlock *nd = NULL;
      for (int k = 0; k < bb->npreds; k++) {
        IrBlock *p = bb->preds[k];
        if (!p->idom)
          continue;
        nd = nd ? ir_intersect(p, nd) : p;
      }
      if (nd && bb->idom != nd) {
        bb->idom = nd;
        changed = true;
      }
    }
  }
}

bool ir_dominates(IrBlock *a, IrBlock *b) {
  for (;;) {
    if (a == b)
      return true;
    if (b->idom == b)
      return false;
    b = b->idom;
  }
}

bool ir_cse_candidate(IrInst *in) {
  switch (in->op) {
  case IR_CONST: case IR_ADD: case IR_SUB: case IR_MUL: case IR_SDIV: case IR_UDIV:
  case IR_SREM: case IR_UREM: case IR_AND: case IR_OR: case IR_XOR: case IR_SHL: case IR_SHR:
  case IR_SAR: case IR_MULH: case IR_ROR: case IR_NEG: case IR_NOT: case IR_BSWAP: case IR_EXT: case IR_BOOL: case IR_CMP:
  case IR_LADDR: case IR_GADDR: case IR_TP: case IR_TLSADDR: // TLS のアドレスは関数の中では変わらない
  case IR_FCONST: // 浮動小数点の演算は除く（fesetround で丸めモードを変えるコードがあるため）
    return true;
  default:
    return false;
  }
}

static uint64_t ir_expr_hash(IrInst *in) {
  uint64_t h = in->op * 0x9E3779B97F4A7C15ULL;
  h ^= (uint64_t)(in->a ? in->a->id + 1 : 0) * 0xC2B2AE3D27D4EB4FULL;
  h ^= (uint64_t)(in->b ? in->b->id + 1 : 0) * 0x165667B19E3779F9ULL;
  h ^= (uint64_t)in->imm * 0x27D4EB2F165667C5ULL;
  h ^= (uint64_t)(in->size * 2 + in->sign + in->cond * 16);
  h ^= (uint64_t)(uintptr_t)in->sym;
  return h ^ (h >> 29);
}

// 共通部分式の除去: 逆後順にたどり、自分を支配する同じ計算があれば置き換える
void ir_cse(void) {
  int cap = 1;
  while (cap < ir_nvals * 2 + 16)
    cap *= 2;
  IrInst **table = ir_alloc(sizeof(IrInst *) * cap);
  IrInst **chain = ir_alloc_nz(sizeof(IrInst *) * (ir_nvals + 1)); // 同じ hash の次（番号で引く。表に入れるときに書く）
  for (int i = 0; i < ir_nrpo; i++) {
    IrBlock *bb = ir_rpo[i];
    for (IrInst *in = bb->first; in; in = in->next) {
      if (in->repl || !ir_cse_candidate(in))
        continue;
      if (ir_repl_pending)
        ir_resolve_operands(in);
      uint64_t h = ir_expr_hash(in) & (cap - 1);
      IrInst *found = NULL;
      for (IrInst *c = table[h]; c; c = chain[c->id])
        if (ir_same_expr(c, in) && ir_dominates(c->bb, bb)) {
          found = c;
          break;
        }
      if (found) {
        in->repl = found;
        ir_repl_pending = true;
        continue;
      }
      if (in->id < ir_nvals) {
        chain[in->id] = table[h];
        table[h] = in;
      }
    }
  }
  if (ir_repl_pending)
    ir_fixup();
}

bool ir_is_pure(IrInst *in) {
  switch (in->op) {
  case IR_STORE: case IR_CALL: case IR_RET: case IR_BR: case IR_CBR: case IR_UNREACH: case IR_COPY:
  case IR_INDBR: case IR_SWTAB:
  case IR_FSQRT: // 負の数では sqrt を呼んで errno を設定する
    return in->sqrt_nonneg;
  case IR_MEMZERO:
  case IR_MEMCPY:
  case IR_VST:
  case IR_PARAM_STRUCT:
  case IR_ASM:
  case IR_CAS:
  case IR_XCHG:
  case IR_ALLOCA:   // 呼ぶたびに別のメモリ（まとめない・消さない）
  case IR_X1:       // 呼び出しのすぐ後でなければならない
    return false;
  case IR_LOAD:
    return !in->vol;
  default:
    return true;
  }
}

// 不要なコードの除去: 使われない純粋な計算を除く（使う命令が消えると、その引数も見直す）
// 後ろから（ブロックも後ろから）たどる（2026-11-27）: 使う命令を先に消すので、使われなくなる命令の鎖が 1 回でほとんど
// 消える（前から順にたどると、鎖の長さだけ関数全体をくり返していた）。消える命令の組は同じ
void ir_dce(void) {
  ir_count_uses();
  for (bool changed = true; changed;) {
    changed = false;
    for (int b = ir_nblocks - 1; b >= 0; b--) {
      IrBlock *bb = ir_blocks[b];
      if (!bb->reachable)
        continue;
      for (IrInst *in = bb->last, *prev; in; in = prev) {
        prev = in->prev;
        if (in->uses > 0 || !ir_is_pure(in))
          continue;
        if (in->a)
          in->a->uses--;
        if (in->b)
          in->b->uses--;
        if (in->c)
          in->c->uses--;
        for (int i = 0; i < in->nargs; i++)
          in->args[i]->uses--;
        ir_remove(in);
        changed = true;
      }
    }
  }
}
