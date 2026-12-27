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
// 浮動小数点の読み出しは別に数える（2026-12-23）: 外に出しても 1 命令減るだけなのに、数が多いと、作るのに 3 命令かかる定数が
// 出られなくなり、レジスタも足りなくなる（全部開いたループの、構造体の配列の係数など）。4・6・8 を実機で比べて 6
#define IR_LICM_FLOADS 6

static bool ir_licm_op(IrInst *in) {
  switch (in->op) {
  case IR_FCONST:   // 浮動小数点の定数は丸めがないので動かしてよい（2026-12-11）
    return true;
  case IR_CONST: case IR_GADDR: case IR_LADDR: case IR_TP: case IR_TLSADDR:
  case IR_ADD: case IR_SUB: case IR_MUL: case IR_AND: case IR_OR: case IR_XOR:
  case IR_SHL: case IR_SHR: case IR_SAR: case IR_MULH: case IR_ROR: case IR_NEG: case IR_NOT: case IR_BSWAP: case IR_RBIT: case IR_CLZ: case IR_EXT:
    return !in->fp;
  default:
    return false;
  }
}

// ループの中の読み出し ld を外に出せるか（2026-11-16）: 番地がループの中で変わらず、ループの中に重なり
// うる書き込みがなく、外で読んでも止まらない（必ず読める番地: 局所変数・大域変数・TLS、またはループを出る
// までに必ず通るブロックの読み出し）。前は読み出しを動かさず、ループの中で大域変数・ポインタのメンバーを
// 毎回読み直していた
// 浮動小数点の計算も、ループに入れば必ず通るブロックのものなら動かしてよい（2026-12-23。横 1 行の中で変わらない y / 160 など）:
// 呼び出しのあるループは扱わないので丸めモードは変わらず、例外の印も、しないはずの計算で立つことはない
#define IR_LICM_FOPS 4

static bool ir_licm_fp_op(IrInst *in) {
  return in->fp && (in->op == IR_FADD || in->op == IR_FSUB || in->op == IR_FMUL || in->op == IR_FDIV || in->op == IR_I2F ||
                    in->op == IR_F2F);
}

// ブロック bb は、ループを出るまでに必ず通るか
static bool ir_licm_always(IrBlock *bb, IrBlock **exits, int nexit) {
  bool always = nexit > 0;
  for (int i = 0; i < nexit && always; i++)
    always = ir_dominates(bb, exits[i]);
  return always;
}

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
  if (ir_licm_always(bb, exits, nexit))
    return true;
  // ループに来る前に必ず同じ場所を読み書きしていれば、外で読んでも止まらない（2026-12-22。while の条件の後の m->cap など）
  IrBlock *d = L->head->idom;
  for (int i = 0; d && i < 8; i++, d = d->idom == d ? NULL : d->idom)
    for (IrInst *in = d->last; in; in = in->prev)
      if ((in->op == IR_LOAD || in->op == IR_STORE) && !in->vol && in->a == a && in->c == ld->c && !in->fp_base &&
          in->shift == ld->shift && in->imm == ld->imm && in->size >= ld->size)
        return true;
  return false;
}

// 戻る辺 u → h のループの中のブロックを、L に足す
static void ir_loop_add(IrLoopInfo *L, IrBlock *u, IrBlock **work) {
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

// 自然ループを見つけて、内側（小さいもの）から並べる。返すのは数
static int ir_find_loops(IrLoopInfo *loops) {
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
      ir_loop_add(L, u, work);
    }
  }
  for (int i = 1; i < nloops; i++)
    for (int j = i; j > 0 && loops[j].size < loops[j - 1].size; j--) {
      IrLoopInfo t = loops[j];
      loops[j] = loops[j - 1];
      loops[j - 1] = t;
    }
  return nloops;
}

// ループの前のブロック（外からの入口が 1 つだけのとき。前任が条件分岐なら辺の間に作る）。なければ NULL
static IrBlock *ir_preheader(IrLoopInfo *L, IrLoopInfo *loops, int nloops) {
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
    return NULL;
  if (pre->nsucc == 1 && pre->last->op == IR_BR)
    return pre;
  // 前任が条件分岐（do-while の前の if など）: 辺の間にプリヘッダーを作る（phi の引数の並びは
  // 頭の前任の並びと同じなので、前任を差し替えるだけでよい）
  if (pre->last->op != IR_CBR)
    return NULL;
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
  // 外側のループの中に作ったなら、そのループのブロックでもある（2026-12-23。前は数えておらず、ここに出した計算を外側の
  // ループの「外で決まる値」とみなして、それを使う計算をもっと前へ出し、まだない値を読んでいた）。並びにも入れて、
  // ここに出した計算を、さらに外へ出せるようにする
  for (int j = 0; j < nloops; j++)
    if (loops[j].in[pre->id] && loops[j].in[L->head->id])
      loops[j].in[p->id] = true;
  IrBlock **order = ir_alloc(sizeof(IrBlock *) * (ir_nrpo + 1));
  int n = 0;
  for (int i = 0; i < ir_nrpo; i++) {
    if (ir_rpo[i] == L->head)
      order[n++] = p;
    order[n++] = ir_rpo[i];
  }
  ir_rpo = order;
  ir_nrpo = n;
  L->head->idom = p;
  return p;
}

static bool ir_loop_has_call(IrLoopInfo *L) {
  for (int i = 0; i < ir_nrpo; i++)
    if (L->in[ir_rpo[i]->id])
      for (IrInst *in = ir_rpo[i]->first; in; in = in->next)
        if (in->op == IR_CALL || in->op == IR_MEMCPY || in->op == IR_MEMZERO || in->op == IR_ASM)
          return true;
  return false;
}

// ループの外へ出る辺を持つブロックか
static bool ir_is_exit(IrLoopInfo *L, IrBlock *b) {
  for (int k = 0; k < b->nsucc; k++)
    if (!L->in[b->succ[k]->id])
      return true;
  return false;
}

// 読み出しを外に出すための下調べ（2026-11-16）: ループの中の書き込みと、出口（外へ出る辺を持つブロック）。
// 書き込みを伴うほかの命令（アトミック、errno を書く sqrt、インラインアセンブリの出力）があれば読み出しは
// 動かさない（loads_ok が偽）
typedef struct {
  IrInst **stores;
  IrBlock **exits;
  int nst, nexit;
  bool loads_ok;
} IrLoopMem;

static void ir_scan_loop_mem(IrLoopInfo *L, IrLoopMem *m) {
  *m = (IrLoopMem){.loads_ok = true};
  int capst = 0, capexit = 0;
  for (int i = 0; i < ir_nrpo; i++) {
    IrBlock *b = ir_rpo[i];
    if (!L->in[b->id])
      continue;
    if (ir_is_exit(L, b)) {
      m->exits = ir_grow(m->exits, &capexit, m->nexit + 1, sizeof(IrBlock *));
      m->exits[m->nexit++] = b;
    }
    for (IrInst *in = b->first; in; in = in->next) {
      if (in->op == IR_STORE) {
        m->stores = ir_grow(m->stores, &capst, m->nst + 1, sizeof(IrInst *));
        m->stores[m->nst++] = in;
      } else if (in->op == IR_CAS || in->op == IR_XCHG || in->op == IR_ASMOUT || in->op == IR_VST ||
                 (in->op == IR_FSQRT && !in->sqrt_nonneg)) {
        m->loads_ok = false;
      }
    }
  }
}

// 外に出したもの（同じ計算は 1 つにまとめる。switch の case ごとにある局所変数の番地など、互いに支配しない
// ブロックの同じ計算が外に並び、レジスタを取り合っていた。2026-12-11）
typedef struct {
  IrInst **insts;
  int n, cap;
} IrHoisted;

// in をプリヘッダーに移す。前に出したものと同じ計算なら、それに置き換えて false
static bool ir_hoist(IrInst *in, IrBlock *pre, IrHoisted *hs) {
  ir_remove(in);
  ir_insert_before(pre->last, in);
  if (in->op != IR_LOAD && ir_cse_candidate(in)) {
    in->a = ir_resolve(in->a);
    in->b = ir_resolve(in->b);
    for (int j = 0; j < hs->n; j++)
      if (ir_same_expr(hs->insts[j], in) && hs->insts[j]->fp == in->fp) {
        in->repl = hs->insts[j];
        ir_repl_pending = true;
        ir_sr_changed = true;
        return false;
      }
  }
  hs->insts = ir_grow(hs->insts, &hs->cap, hs->n + 1, sizeof(IrInst *));
  hs->insts[hs->n++] = in;
  return true;
}

// ループの中で変わらない計算を外へ（IR_LICM_MAX 個まで）
static void ir_hoist_loop(IrLoopInfo *L, IrBlock *pre) {
  IrLoopMem mem;
  ir_scan_loop_mem(L, &mem);
  IrHoisted hs = {0};
  int moved = 0, floads = 0, fops = 0;
  for (int i = 0; i < ir_nrpo && moved < IR_LICM_MAX; i++) {
    IrBlock *bb = ir_rpo[i];
    if (!L->in[bb->id])
      continue;
    for (IrInst *in = bb->first, *next; in && moved < IR_LICM_MAX; in = next) {
      next = in->next;
      if (in->repl)
        continue;
      if (in->op == IR_LOAD) {
        if (!mem.loads_ok || (in->fp && floads == IR_LICM_FLOADS) || !ir_licm_load(in, L, bb, mem.stores, mem.nst, mem.exits, mem.nexit))
          continue;
      } else if (ir_licm_fp_op(in)) {
        if (fops == IR_LICM_FOPS || !ir_licm_outside(in->a, L->in) || !ir_licm_outside(in->b, L->in) ||
            !ir_licm_always(bb, mem.exits, mem.nexit))
          continue;
      } else if (!ir_licm_op(in) || !ir_licm_outside(in->a, L->in) || !ir_licm_outside(in->b, L->in)) {
        continue;
      }
      if (ir_hoist(in, pre, &hs) && in->op != IR_CONST)
        *(ir_licm_fp_op(in) ? &fops : in->op == IR_LOAD && in->fp ? &floads : &moved) += 1;
    }
  }
}

void ir_licm(void) {
  ir_dominators();
  IrLoopInfo *loops = ir_alloc(sizeof(IrLoopInfo) * (ir_nrpo + 1));
  int nloops = ir_find_loops(loops);
  for (int i = 0; i < nloops; i++) {
    IrLoopInfo *L = &loops[i];
    IrBlock *pre = ir_preheader(L, loops, nloops);
    // 関数の呼び出しを含むループは外に出さない（呼び出しをまたぐ値は退避が要るレジスタにしか置けず、
    // 足りなくなるとスタックに逃がして、かえって遅くなる。呼び出しの時間のほうが大きい）
    if (!pre || ir_loop_has_call(L))
      continue;
    ir_hoist_loop(L, pre);
    ir_strength_reduce(L, pre);
  }
  if (ir_repl_pending)
    ir_fixup();
}
