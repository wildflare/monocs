// 中間表現: ループの中で変わらない計算を外に出す（LICM）

#include "ir_int.h"

//
// ループの中で変わらない計算をループの外に出す（LICM。2026-11-15）
//
// 戻る辺（支配する頭への辺）から自然ループを見つけ、外から入る前任が 1 つでそこからの行き先が頭だけ
// （プリヘッダー）のとき、ループの中の副作用がなく止まらない計算のうち、入力がすべてループの外で
// 決まるものを、プリヘッダーの最後（分岐の前）に移す。内側のループから順に行うので、外のループの
// 外まで出ていく。割り算（0 で割ると止まる）・浮動小数点の演算（丸めモード）・ロード・比較（分岐と
// まとめる）は動かさない。レジスタが足りなくならないよう、1 つのループで動かすのは IR_LICM_MAX 個まで
// （即値に入る定数は数えない）。実機で、配列の和のループが 2 倍速くなった（大域の配列の番地の計算が
// ループの中で毎回くり返されていた）。
#define IR_LICM_MAX 12

static bool ir_licm_op(IrInst *in) {
  switch (in->op) {
  case IR_FCONST:   // 浮動小数点の定数は丸めがないので動かしてよい（2026-12-11）
    return true;
  case IR_CONST: case IR_GADDR: case IR_LADDR: case IR_TP: case IR_TLSADDR:
  case IR_ADD: case IR_SUB: case IR_MUL: case IR_AND: case IR_OR: case IR_XOR:
  case IR_SHL: case IR_SHR: case IR_SAR: case IR_NEG: case IR_NOT: case IR_BSWAP: case IR_EXT:
    return !in->fp;
  default:
    return false;
  }
}

// ループの中の読み出し ld を外に出せるか（2026-11-16）: 番地がループの中で変わらず、ループの中に重なり
// うる書き込みがなく、外で読んでも止まらない（必ず読める番地: 局所変数・大域変数・TLS、またはループを出る
// までに必ず通るブロックの読み出し）。前は読み出しを動かさず、ループの中で大域変数・ポインタのメンバーを
// 毎回読み直していた
static bool ir_licm_load(IrInst *ld, IrLoopInfo *L, IrBlock *bb, IrInst **stores, int nst,
                         IrBlock **exits, int nexit) {
  if (ld->vol || ld->acq || !ir_licm_outside(ld->a, L->in) || !ir_licm_outside(ld->c, L->in))
    return false;
  for (int i = 0; i < nst; i++)
    if (ir_may_alias(stores[i], ld))
      return false;
  if (ld->fp_base)
    return true;
  IrInst *a = ld->a;
  if (!ld->c && a && (a->op == IR_LADDR || a->op == IR_TLSADDR || (a->op == IR_GADDR && !a->sym->is_weak)))
    return true;
  for (int i = 0; i < nexit; i++)
    if (!ir_dominates(bb, exits[i]))
      return false;
  return nexit > 0;
}

void ir_licm(void) {
  ir_dominators();
  IrLoopInfo *loops = ir_alloc(sizeof(IrLoopInfo) * (ir_nrpo + 1));
  int nloops = 0;
  IrBlock **work = ir_alloc(sizeof(IrBlock *) * (ir_nblocks + 1));
  for (int i = 0; i < ir_nrpo; i++) {
    IrBlock *u = ir_rpo[i];
    for (int k = 0; k < u->nsucc; k++) {
      IrBlock *h = u->succ[k];
      if (!h->idom || !ir_dominates(h, u))
        continue;
      // 同じ頭のループはまとめる
      IrLoopInfo *L = NULL;
      for (int j = 0; j < nloops; j++)
        if (loops[j].head == h)
          L = &loops[j];
      if (!L) {
        L = &loops[nloops++];
        L->head = h;
        L->in = ir_alloc(ir_nblocks + ir_nrpo + 1); // プリヘッダーを作ると番号が増える
        L->in[h->id] = true;
        L->size = 1;
      }
      int nw = 0;
      if (!L->in[u->id]) {
        L->in[u->id] = true;
        L->size++;
        work[nw++] = u;
      }
      while (nw) {
        IrBlock *b = work[--nw];
        for (int q = 0; q < b->npreds; q++) {
          IrBlock *pb = b->preds[q];
          if (!pb->idom || L->in[pb->id])
            continue;
          L->in[pb->id] = true;
          L->size++;
          work[nw++] = pb;
        }
      }
    }
  }
  // 内側（小さい）ループから
  for (int i = 1; i < nloops; i++)
    for (int j = i; j > 0 && loops[j].size < loops[j - 1].size; j--) {
      IrLoopInfo t = loops[j];
      loops[j] = loops[j - 1];
      loops[j - 1] = t;
    }
  for (int li = 0; li < nloops; li++) {
    IrLoopInfo *L = &loops[li];
    IrBlock *pre = NULL;
    int outside = 0;
    for (int q = 0; q < L->head->npreds; q++) {
      IrBlock *pb = L->head->preds[q];
      if (!L->in[pb->id]) {
        pre = pb;
        outside++;
      }
    }
    if (outside != 1 || !pre->idom || !pre->last)
      continue;
    if (pre->nsucc != 1 || pre->last->op != IR_BR) {
      // 前任が条件分岐（do-while の前の if など）: 辺の間にプリヘッダーを作る（phi の引数の並びは
      // 頭の前任の並びと同じなので、前任を差し替えるだけでよい）
      if (pre->last->op != IR_CBR)
        continue;
      IrBlock *p = ir_new_block();
      p->reachable = p->sealed = true;
      IrInst *br = ir_new(IR_BR);
      ir_append(p, br);
      p->succ[0] = L->head;
      p->nsucc = 1;
      ir_add_pred(p, pre);
      for (int k = 0; k < pre->nsucc; k++)
        if (pre->succ[k] == L->head)
          pre->succ[k] = p;
      for (int q = 0; q < L->head->npreds; q++)
        if (L->head->preds[q] == pre)
          L->head->preds[q] = p;
      p->idom = pre;
      pre = p;
    }
    // 関数の呼び出しを含むループは外に出さない（呼び出しをまたぐ値は退避が要るレジスタにしか置けず、
    // 足りなくなるとスタックに逃がして、かえって遅くなる。呼び出しの時間のほうが大きい）
    bool has_call = false;
    for (int i = 0; i < ir_nrpo && !has_call; i++)
      if (L->in[ir_rpo[i]->id])
        for (IrInst *in = ir_rpo[i]->first; in; in = in->next)
          if (in->op == IR_CALL || in->op == IR_MEMCPY || in->op == IR_MEMZERO || in->op == IR_ASM)
            has_call = true;
    if (has_call)
      continue;
    // 読み出しを外に出すための下調べ（2026-11-16）: ループの中の書き込みと、出口（外へ出る辺を持つブロック）。
    // 書き込みを伴うほかの命令（アトミック、errno を書く sqrt、インラインアセンブリの出力）があれば読み出しは
    // 動かさない
    int nst = 0, nexit = 0;
    bool loads_ok = true;
    for (int i = 0; i < ir_nrpo; i++) {
      IrBlock *b = ir_rpo[i];
      if (!L->in[b->id])
        continue;
      for (int k = 0; k < b->nsucc; k++)
        if (!L->in[b->succ[k]->id]) {
          nexit++;
          break;
        }
      for (IrInst *in = b->first; in; in = in->next) {
        if (in->op == IR_STORE)
          nst++;
        else if (in->op == IR_CAS || in->op == IR_XCHG || in->op == IR_ASMOUT ||
                 (in->op == IR_FSQRT && !in->sqrt_nonneg))
          loads_ok = false;
      }
    }
    IrInst **stores = ir_alloc(sizeof(IrInst *) * (nst + 1));
    IrBlock **exits = ir_alloc(sizeof(IrBlock *) * (nexit + 1));
    nst = nexit = 0;
    for (int i = 0; i < ir_nrpo; i++) {
      IrBlock *b = ir_rpo[i];
      if (!L->in[b->id])
        continue;
      for (int k = 0; k < b->nsucc; k++)
        if (!L->in[b->succ[k]->id]) {
          exits[nexit++] = b;
          break;
        }
      for (IrInst *in = b->first; in; in = in->next)
        if (in->op == IR_STORE)
          stores[nst++] = in;
    }
    int moved = 0;
    // 外に出したもの（同じ計算は 1 つにまとめる。switch の case ごとにある局所変数の番地など、互いに支配しない
    // ブロックの同じ計算が外に並び、レジスタを取り合っていた。2026-12-11）
    IrInst **hoisted = NULL;
    int nhoisted = 0, caphoisted = 0;
    for (int i = 0; i < ir_nrpo && moved < IR_LICM_MAX; i++) {
      IrBlock *bb = ir_rpo[i];
      if (!L->in[bb->id])
        continue;
      for (IrInst *in = bb->first, *next; in && moved < IR_LICM_MAX; in = next) {
        next = in->next;
        if (in->repl)
          continue;
        if (in->op == IR_LOAD) {
          if (!loads_ok || !ir_licm_load(in, L, bb, stores, nst, exits, nexit))
            continue;
        } else if (!ir_licm_op(in) || !ir_licm_outside(in->a, L->in) || !ir_licm_outside(in->b, L->in)) {
          continue;
        }
        ir_remove(in);
        ir_insert_before(pre->last, in);
        IrInst *dup = NULL;
        if (in->op != IR_LOAD && ir_cse_candidate(in)) {
          in->a = ir_resolve(in->a);
          in->b = ir_resolve(in->b);
          for (int j = 0; j < nhoisted && !dup; j++)
            if (ir_same_expr(hoisted[j], in) && hoisted[j]->fp == in->fp)
              dup = hoisted[j];
        }
        if (dup) {
          in->repl = dup;
          ir_repl_pending = true;
          ir_sr_changed = true;
          continue;
        }
        hoisted = ir_grow(hoisted, &caphoisted, nhoisted + 1, sizeof(IrInst *));
        hoisted[nhoisted++] = in;
        if (in->op != IR_CONST)
          moved++;
      }
    }
    ir_strength_reduce(L, pre);
  }
  if (ir_repl_pending)
    ir_fixup();
}
