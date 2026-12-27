// 中間表現: スタックに組み立ててから写すだけの構造体を、写す先に直接書く（2026-12-23）
//
// `*p = (T){.a = x, .b = y};` は、名前のない局所変数を 0 にし、メンバーを書いてから、全体を *p に写す（T の大きさの分の
// 読み書きが余分）。右辺が *p を読んでいてもよいように（p->a = p->b を入れ替えるなど）写す形になっているが、値の計算は書く前に
// 済んでいるので、0 にするのと書くのを、写す所まで遅らせて、写す先に直接すればよい（GCC と同じ結果）。
// 局所変数が、同じブロックの中の「0 にする → 書く（ビットフィールドのために読み直す）→ 写す」だけに使われているときだけ。
// 32 バイトまでの構造体は、もっと前に値にしてある（ir_piece_ty・ir_mem2reg）。

#include "ir_int.h"

#define LIT_MAX_SIZE 256
#define LIT_MAX_OPS 48

typedef struct {
  IrInst *in;       // 読み書き
  int64_t off;      // 局所変数の中の位置。-1 は、読み出した値から作る計算
} LitOp;

typedef struct {
  int64_t ofs, size;    // 局所変数の場所
  int *addr;            // 命令の番号で引く。その中を指す番地なら、位置 + 1
  LitOp ops[LIT_MAX_OPS];
  int nops, nuse;       // nuse は読み書きの数
  bool *dep;            // 命令の番号で引く。写す所まで遅らせるもの
} Lit;

// 局所変数の中を指す番地に印を付ける
static void lit_mark(Lit *T) {
  for (int i = 0; i < ir_nrpo; i++)
    for (IrInst *in = ir_rpo[i]->first; in; in = in->next) {
      if (in->op == IR_LADDR && in->imm >= T->ofs && in->imm < T->ofs + T->size)
        T->addr[in->id] = (int)(in->imm - T->ofs) + 1;
      else if (in->op == IR_ADD && !in->fp && in->a && T->addr[in->a->id] && in->b && in->b->op == IR_CONST) {
        int64_t o = T->addr[in->a->id] - 1 + in->b->imm;
        if (o >= 0 && o < T->size)
          T->addr[in->id] = (int)o + 1;
      }
    }
}

// 印の付いた番地を使う所の数（番地の足し算は、足した先で数える）。命令が直接書くなら -1
static int lit_count(Lit *T) {
  int n = 0;
  for (int i = 0; i < ir_nrpo; i++)
    for (IrInst *in = ir_rpo[i]->first; in; in = in->next) {
      if (((in->op == IR_CALL && in->ty) || in->op == IR_PARAM_STRUCT) && in->rtn_slot >= T->ofs &&
          in->rtn_slot < T->ofs + T->size)
        return -1;
      if (T->addr[in->id])
        continue;
      n += in->a && T->addr[in->a->id];
      n += in->b && T->addr[in->b->id];
      n += in->c && T->addr[in->c->id];
      for (int k = 0; k < in->nargs; k++)
        n += in->args[k] && T->addr[in->args[k]->id];
    }
  return n;
}

// 読み出し ld（位置 off）より前に、重なる所を書いているか
static bool lit_written(Lit *T, IrInst *ld, int64_t off) {
  for (int k = 0; k < T->nops; k++)
    if (T->ops[k].in->op == IR_STORE && T->ops[k].off < off + ld->size && off < T->ops[k].off + T->ops[k].in->size)
      return true;
  return false;
}

static bool lit_uses_dep(Lit *T, IrInst *in) {
  return (in->a && T->dep[in->a->id]) || (in->b && T->dep[in->b->id]) || (in->c && T->dep[in->c->id]);
}

// 0 にする z から写す m までの読み書きを集める。書いた後の読み出し（ビットフィールド）は、その値から作る計算も一緒に
// 遅らせる。ほかの使い方があれば false
static bool lit_collect(Lit *T, IrInst *z, IrInst *m) {
  for (IrInst *in = z->next; in != m; in = in->next) {
    bool mem = (in->op == IR_LOAD || in->op == IR_STORE) && in->a && T->addr[in->a->id];
    if (!mem) {
      bool dep = lit_uses_dep(T, in);
      for (int k = 0; k < in->nargs; k++)
        dep |= in->args[k] && T->dep[in->args[k]->id];
      if (!dep)
        continue;       // 番地をほかに使っていれば、使う所の数が合わない
      if (!ir_is_pure(in) || in->op == IR_PHI || in->fp || in->nargs || T->nops == LIT_MAX_OPS)
        return false;
      T->dep[in->id] = true;
      T->ops[T->nops++] = (LitOp){in, -1};
      continue;
    }
    int64_t off = T->addr[in->a->id] - 1 + in->imm;
    if (T->nops == LIT_MAX_OPS || in->vol || in->acq || in->c || in->fp_base || off < 0 || off + in->size > T->size)
      return false;
    if (in->op == IR_LOAD) {
      if (in->fp)
        return false;
      T->dep[in->id] = lit_written(T, in, off);
    }
    T->ops[T->nops++] = (LitOp){in, off};
    T->nuse++;
  }
  return lit_count(T) == T->nuse + 2;
}

// 0 にする z のうち、後の書き込みがすべて上書きする頭と終わり（8 バイトずつ）を省く（2026-12-27）。全部なら z を消す。
// 書く前に読み直すもの（ビットフィールド）があるときは、そのまま
static void lit_trim_zero(Lit *T, IrInst *z) {
  bool set[LIT_MAX_SIZE] = {0};
  for (int k = 0; k < T->nops; k++) {
    if (T->ops[k].in->op != IR_STORE)
      return;
    memset(set + T->ops[k].off, true, T->ops[k].in->size);
  }
  int lo = 0, hi = (int)T->size;
  while (lo < hi && set[lo])
    lo++;
  while (hi > lo && set[hi - 1])
    hi--;
  if (lo == hi) {
    ir_remove(z);
    return;
  }
  lo &= -8;
  hi = MIN((hi + 7) & -8, (int)T->size);
  z->imm = hi - lo;
  if (lo) {
    IrInst *at = ir_new(IR_ADD);
    at->a = z->a;
    at->b = ir_const_before(z, lo);
    ir_insert_before(z, at);
    z->a = at;
  }
}

static bool lit_sink(IrInst *m) {
  IrInst *src = m->b;
  if (src->op != IR_LADDR || m->vol || m->imm > LIT_MAX_SIZE)
    return false;
  IrInst *z = m->prev;
  while (z && !(z->op == IR_MEMZERO && z->a->op == IR_LADDR && z->a->imm == src->imm && z->imm == m->imm))
    z = z->prev;
  if (!z)
    return false;
  Lit *T = ir_alloc(sizeof(Lit));
  T->ofs = src->imm;
  T->size = m->imm;
  T->addr = ir_alloc(sizeof(int) * (ir_nvals + 1));
  T->dep = ir_alloc(ir_nvals + 1);
  lit_mark(T);
  if (T->addr[m->a->id] || !lit_collect(T, z, m))
    return false;

  ir_remove(z);
  z->a = m->a;
  ir_insert_before(m, z);
  for (int k = 0; k < T->nops; k++) {
    IrInst *in = T->ops[k].in;
    int64_t off = T->ops[k].off;
    if (in->op == IR_LOAD && !T->dep[in->id]) {
      in->repl = ir_const_before(in, 0);      // まだ書いていない所
      ir_repl_pending = true;
      continue;
    }
    ir_remove(in);
    if (off >= 0) {
      in->a = m->a;
      in->imm = 0;
      if (off) {
        in->a = ir_new(IR_ADD);
        in->a->a = m->a;
        in->a->b = ir_const_before(m, off);
        ir_insert_before(m, in->a);
      }
    }
    ir_insert_before(m, in);
  }
  lit_trim_zero(T, z);
  ir_remove(m);
  return true;
}

// 直したものがあれば true
bool ir_sink_literals(void) {
  bool any = false;
  for (int i = 0; i < ir_nrpo; i++)
    for (IrInst *in = ir_rpo[i]->first, *next; in; in = next) {
      next = in->next;
      if (in->op == IR_MEMCPY)
        any |= lit_sink(in);
    }
  if (ir_repl_pending)
    ir_fixup();
  return any;
}
