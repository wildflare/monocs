// 中間表現: 片付け（到達しないブロックと自明な phi を除く、続くブロックをつなぐ、置き換えた値をたどる）と、使われる回数

#include "ir_int.h"

void ir_remove(IrInst *in) {
  IrBlock *bb = in->bb;
  if (in->prev)
    in->prev->next = in->next;
  else
    bb->first = in->next;
  if (in->next)
    in->next->prev = in->prev;
  else
    bb->last = in->prev;
}

// まっすぐ続くブロック（前任が 1 つだけで、その前任の行き先も 1 つだけ）を、前任につなぐ（2026-12-23）。関数をその場に展開した
// 続き・ループの本体の後ろ（continue の行き先）などが細かく分かれたままで、ブロックの中だけを見る段（命令の並べ替え・
// 番地のまとめなど）が、短い並びごとにしか働いていなかった。つないだら true（支配木は作り直す）
bool ir_merge_blocks(void) {
  bool any = false;
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    while (bb->reachable && bb->last && bb->last->op == IR_BR) {
      IrBlock *s = bb->succ[0];
      if (s == bb || s == ir_blocks[0] || s->npreds != 1 || s->jmp_id || !s->first || s->first->op == IR_PHI)
        break;
      ir_remove(bb->last);
      for (IrInst *in = s->first; in; in = in->next)
        in->bb = bb;
      s->first->prev = bb->last;
      if (bb->last)
        bb->last->next = s->first;
      else
        bb->first = s->first;
      bb->last = s->last;
      bb->nsucc = s->nsucc;
      if (s->succ == s->succ_buf) {
        bb->succ = bb->succ_buf;
        memcpy(bb->succ_buf, s->succ_buf, sizeof s->succ_buf);
        bb->capsucc = s->capsucc;
      } else {
        bb->succ = s->succ;
        bb->capsucc = s->capsucc;
      }
      for (int k = 0; k < bb->nsucc; k++) {
        IrBlock *t = bb->succ[k];
        for (int p = 0; p < t->npreds; p++)
          if (t->preds[p] == s)
            t->preds[p] = bb;
      }
      s->reachable = false;
      s->first = s->last = NULL;
      s->npreds = s->nsucc = 0;
      any = true;
    }
  }
  return any;
}

void ir_cleanup(void) {
  ir_mark_reachable(ir_blocks[0]);
  // 到達しない前任を、phi の引数と一緒に除く
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable)
      continue;
    int k = 0;
    for (int i = 0; i < bb->npreds; i++) {
      if (!bb->preds[i]->reachable)
        continue;
      // phi はブロックの頭に並ぶ（作るのは ir_new_phi の ir_prepend だけ）ので、phi でない命令で止める（2026-11-27。
      // 前はブロックの命令を毎回最後までたどり、Pi 5 で ir_cleanup が全体の 3%）
      for (IrInst *in = bb->first; in && in->op == IR_PHI; in = in->next)
        if (in->nargs == bb->npreds)
          in->args[k] = in->args[i];
      bb->preds[k++] = bb->preds[i];
    }
    for (IrInst *in = bb->first; in && in->op == IR_PHI; in = in->next)
      if (in->nargs == bb->npreds)
        in->nargs = k;
    bb->npreds = k;
  }
  // 自明な phi（引数がすべて同じか自分自身）を置き換える。変わらなくなるまで
  for (bool changed = true; changed;) {
    changed = false;
    for (int b = 0; b < ir_nblocks; b++) {
      IrBlock *bb = ir_blocks[b];
      if (!bb->reachable)
        continue;
      for (IrInst *in = bb->first; in && in->op == IR_PHI; in = in->next) {
        if (in->repl)
          continue;
        ir_resolve_operands(in);
        IrInst *same = NULL;
        bool trivial = true;
        for (int i = 0; i < in->nargs; i++) {
          IrInst *op = in->args[i];
          if (op == same || op == in)
            continue;
          if (same) {
            trivial = false;
            break;
          }
          same = op;
        }
        if (trivial && same) {
          in->repl = same;
          ir_repl_pending = true;
          changed = true;
        }
      }
    }
  }
  ir_fixup();
}

// 使われる回数
void ir_count_uses(void) {
  for (int b = 0; b < ir_nblocks; b++)
    for (IrInst *in = ir_blocks[b]->first; in; in = in->next)
      in->uses = 0;
  for (int b = 0; b < ir_nblocks; b++) {
    if (!ir_blocks[b]->reachable)
      continue;
    for (IrInst *in = ir_blocks[b]->first; in; in = in->next) {
      if (in->a)
        in->a->uses++;
      if (in->b && in->op != IR_COPY) // コピーの b は書き込む先
        in->b->uses++;
      if (in->c)
        in->c->uses++;
      for (int i = 0; i < in->nargs; i++)
        in->args[i]->uses++;
    }
  }
}

// 置き換えた値をたどり、置き換えた命令を除く
void ir_fixup(void) {
  ir_repl_pending = false;
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable)
      continue;
    for (IrInst *in = bb->first, *next; in; in = next) {
      next = in->next;
      if (in->repl) {
        ir_remove(in);
        continue;
      }
      ir_resolve_operands(in);
    }
  }
}
