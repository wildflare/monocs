// 中間表現: ループの変数の次の値を、前の値を使い終わってから作る

#include "ir_int.h"

//
// *p++ = x は、p + 1 を作ってから p の番地に書く。両方が同時に生きるので別々のレジスタになり、ループの終わりに mov が要る。
// 次の値（合流 p へ戻る p + 定数など）を、同じブロックで前の値を最後に使った後ろへ下げれば、同じレジスタの add 1 つになる（2026-12-28）
//
static bool sink_uses(IrInst *in, IrInst *v) {
  if (in->a == v || in->b == v || in->c == v)
    return true;
  for (int i = 0; i < in->nargs; i++)
    if (in->args[i] == v)
      return true;
  return false;
}

static void sink_step(IrInst *p, IrInst *n) {
  if ((n->op != IR_ADD && n->op != IR_SUB) || n->fp || (n->a != p && n->b != p) || n->c)
    return;
  IrInst *last = NULL;
  int steps = 0;
  for (IrInst *in = n->next; in; in = in->next) {
    if (++steps > 200)
      return;
    if (sink_uses(in, n))
      break;
    if (sink_uses(in, p))
      last = in;
  }
  // 前の値を後でも使うなら下げても同じ。分岐と、そのすぐ前の比べの後ろには置かない
  if (!last || !last->next || last->op == IR_CBR || last->op == IR_CMP || last->op == IR_FCMP || last->op == IR_CALL)
    return;
  for (IrInst *in = last->next; in; in = in->next)
    if (sink_uses(in, p))
      return;
  IrInst *before = last->next;
  if (before == n)
    return;
  ir_remove(n);
  ir_insert_before(before, n);
}

void ir_sink_steps(void) {
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable)
      continue;
    for (IrInst *p = bb->first; p && p->op == IR_PHI; p = p->next)
      for (int k = 0; k < p->nargs; k++) {
        IrInst *n = p->args[k];
        if (n->bb == bb->preds[k])
          sink_step(p, n);
      }
  }
}
