// 中間表現: 冗長な読み出しの除去、平方根の確認の省略

#include "ir_int.h"

// 番地 v の元になる変数（IR_GADDR・IR_LADDR）。わからなければ NULL
static IrInst *ir_addr_root(IrInst *v, int depth) {
  if (!v || v->op == IR_GADDR || v->op == IR_LADDR)
    return v;
  if (v->op != IR_ADD || depth > 6)
    return NULL;
  IrInst *a = ir_addr_root(v->a, depth + 1), *b = ir_addr_root(v->b, depth + 1);
  return a && b ? NULL : a ? a : b;
}

// 別々の変数の中の読み書きか（2026-12-22）。変数の番地から足し引きした番地は、その変数の中しか指さない（C の規則）。
// 弱い記号・別名の記号・名前が同じもの（関数の中の extern の宣言）は、同じ変数かもしれない
static bool ir_distinct_vars(IrInst *x, IrInst *y) {
  IrInst *r[2];
  bool local[2];
  for (int i = 0; i < 2; i++) {
    IrInst *m = i ? y : x;
    r[i] = m->fp_base ? NULL : ir_addr_root(m->a, 0);
    if (!m->fp_base && !r[i] && !(r[i] = ir_addr_root(m->c, 0)))
      return false;
    local[i] = m->fp_base || r[i]->op == IR_LADDR;
  }
  if (local[0] || local[1])
    return local[0] != local[1];
  Obj *a = r[0]->sym, *b = r[1]->sym;
  return a != b && !a->is_weak && !b->is_weak && !a->alias_name && !b->alias_name && !a->asm_name && !b->asm_name &&
         a->name && b->name && strcmp(a->name, b->name);
}

// 読み書き x と y が重なりうるか（LOAD・STORE）。わからなければ true
bool ir_may_alias(IrInst *x, IrInst *y) {
  if (x->vol || y->vol)
    return true;
  // 同じ土台・同じ添字なら、ずれの範囲で決まる
  if (x->fp_base == y->fp_base && x->a == y->a && x->c == y->c && x->shift == y->shift)
    return x->imm < y->imm + y->size && y->imm < x->imm + x->size;
  // 同じ構造体の、重ならない別のメンバー
  if (x->mem_struct && x->mem_struct == y->mem_struct)
    return x->mem_off < y->mem_off + y->size && y->mem_off < x->mem_off + x->size;
  // 型の組の違う読み書き（土台が同じものは上で決めるので、共用体の型の読み替えはここに来ない）
  if (x->tbaa && y->tbaa && x->tbaa != y->tbaa)
    return false;
  return !ir_distinct_vars(x, y);
}

// x と y が同じ場所の同じ大きさの読み書きか
static bool ir_same_location(IrInst *x, IrInst *y) {
  return x->fp_base == y->fp_base && x->a == y->a && x->c == y->c && x->shift == y->shift &&
         x->imm == y->imm && x->size == y->size;
}

// 冗長な読み出しの除去: 同じ場所をもう一度読むとき、書いた直後に読むときは、メモリを読まずにその値を使う。
// 基本ブロックごとに「わかっている中身」の表を持ち、前任が 1 つならその終わりの表を、2 つ以上なら
// すべての前任の表で一致するものだけを引き継ぐ（戻る辺の前任がまだなら、何も引き継がない）。
// 書き込みは重なりうるもの（ir_may_alias）を消す。呼び出し・memcpy・インラインアセンブリはすべて消す。
// FSQRT は負の数のとき sqrt を呼んで errno（int）を書くので、整数の読み出しだけ消す
#define IR_AVAIL_MAX 64

typedef struct {
  IrInst *mem;  // LOAD か STORE（場所）
  IrInst *val;  // その場所の値
} IrAvail;

// e は buf の中の窓（いっぱいになったら古いものを捨てるのに、先頭を進めるだけで済むように。端に来たら
// まとめて buf の先頭に戻す。2026-11-16。前は捨てるたびに 64 個をずらしていた）
typedef struct {
  IrAvail *e;
  int n;
  IrAvail buf[IR_AVAIL_MAX * 4];
} IrAvailSet;

static void ir_avail_kill(IrAvailSet *s, IrInst *st) {
  int k = 0;
  for (int i = 0; i < s->n; i++)
    if (!ir_may_alias(s->e[i].mem, st))
      s->e[k++] = s->e[i];
  s->n = k;
}

static void ir_avail_add(IrAvailSet *s, IrInst *mem, IrInst *val) {
  if (s->n == IR_AVAIL_MAX) {   // いっぱいなら古いものから捨てる
    s->e++;
    s->n--;
  }
  if (s->e + s->n == s->buf + IR_AVAIL_MAX * 4) {
    memmove(s->buf, s->e, sizeof(IrAvail) * s->n);
    s->e = s->buf;
  }
  s->e[s->n++] = (IrAvail){mem, val};
}

// 読み出し ld を、わかっている値 e で置き換えられるか
static bool ir_avail_match(IrAvail *e, IrInst *ld) {
  if (!ir_same_location(e->mem, ld) || e->val->fp != ld->fp)
    return false;
  if (ld->fp)
    return e->val->fsz == ld->fsz;
  if (e->mem->op == IR_LOAD)
    return e->mem->sign == ld->sign;
  // 書いた値: 読み出しの幅と符号に拡張された値として使えるか（例: int の値を char として書いた後、
  // char として読むなら、下位 8 ビットを符号拡張したものでなければならない）
  return ld->size == 8 || ir_fits(e->val, ld->size * 8, ld->sign);
}

// ブロックの出口の表（使った分だけ持つ。2026-11-16。前は 64 個分の表を丸ごと写し・0 にしていた）
typedef struct {
  IrAvail *e;
  int n;
  bool done;
} IrAvailOut;

void ir_load_elim(void) {
  IrAvailOut *out = ir_alloc(sizeof(IrAvailOut) * ir_nblocks);
  IrAvailSet cur;   // 大きいので、ループの外に置く（ブロックごとに作り直さない）
  bool changed = false;
  for (int i = 0; i < ir_nrpo; i++) {
    IrBlock *bb = ir_rpo[i];
    cur.e = cur.buf;
    cur.n = 0;
    // 前任の表を引き継ぐ
    bool all_done = bb->npreds > 0;
    for (int p = 0; p < bb->npreds; p++)
      if (!out[bb->preds[p]->id].done)
        all_done = false;
    if (all_done) {
      IrAvailOut *o0 = &out[bb->preds[0]->id];
      cur.n = o0->n;
      if (o0->n)
        memcpy(cur.e, o0->e, sizeof(IrAvail) * o0->n);
      for (int p = 1; p < bb->npreds; p++) {
        IrAvailOut *o = &out[bb->preds[p]->id];
        int k = 0;
        for (int x = 0; x < cur.n; x++) {
          bool found = false;
          for (int y = 0; y < o->n && !found; y++)
            found = o->e[y].mem == cur.e[x].mem && o->e[y].val == cur.e[x].val;
          if (found)
            cur.e[k++] = cur.e[x];
        }
        cur.n = k;
      }
    }
    for (IrInst *in = bb->first; in; in = in->next) {
      if (in->op == IR_LOAD || in->op == IR_STORE) {
        // この回の中で置き換えた読み出し（repl）を、土台・添字・書く値にも反映してから比べる（2026-11-27。前は
        // p = 大域変数を読む → p->n を読む の形で、p の 2 回目の読み出しを 1 回目に置き換えても、p->n の読み出しは
        // 土台が違うものに見えて、同じ場所をもう一度読んでいた。zone_malloc の chunks->used）
        in->a = ir_resolve(in->a);
        in->b = ir_resolve(in->b);
        in->c = ir_resolve(in->c);
      }
      switch (in->op) {
      case IR_LOAD: {
        if (in->acq)
          cur.n = 0; // 獲得（acquire）より後の読み出しを、前の値で済ませない
        if (in->vol)
          break;
        IrInst *v = NULL;
        for (int x = cur.n - 1; x >= 0 && !v; x--)
          if (ir_avail_match(&cur.e[x], in))
            v = cur.e[x].val;
        if (v) {
          in->repl = v;
          ir_repl_pending = true;
          changed = true;
        } else {
          ir_avail_add(&cur, in, in);
        }
        break;
      }
      case IR_STORE:
        ir_avail_kill(&cur, in);
        if (!in->vol)
          ir_avail_add(&cur, in, in->b);
        break;
      case IR_FSQRT: {
        if (in->sqrt_nonneg)
          break;
        int k = 0;
        for (int x = 0; x < cur.n; x++)
          if (cur.e[x].mem->size != 4 || cur.e[x].val->fp)
            cur.e[k++] = cur.e[x];
        cur.n = k;
        break;
      }
      case IR_CALL: case IR_MEMZERO: case IR_MEMCPY: case IR_ASM: case IR_ASMOUT:
      case IR_PARAM_STRUCT: case IR_CAS: case IR_XCHG:
        cur.n = 0;
        break;
      default:
        break;
      }
    }
    IrAvailOut *o = &out[bb->id];
    o->done = true;
    o->n = cur.n;
    if (cur.n) {
      o->e = ir_alloc_nz(sizeof(IrAvail) * cur.n);
      memcpy(o->e, cur.e, sizeof(IrAvail) * cur.n);
    }
  }
  if (changed)
    ir_fixup();
}

// 浮動小数点の値が負にならないか（-0.0 は負とみなさない。NaN は sqrt で errno を設定しないので構わない）
static bool ir_fp_nonneg(IrInst *v, int depth) {
  v = ir_resolve(v);
  if (depth > 8)
    return false;
  switch (v->op) {
  case IR_FMUL:
    return ir_resolve(v->a) == ir_resolve(v->b) ||    // x * x
           (ir_fp_nonneg(v->a, depth + 1) && ir_fp_nonneg(v->b, depth + 1));
  case IR_FADD:
    return ir_fp_nonneg(v->a, depth + 1) && ir_fp_nonneg(v->b, depth + 1);
  case IR_FMADD:                                      // c + a*b
    return (ir_resolve(v->a) == ir_resolve(v->b) ||
            (ir_fp_nonneg(v->a, depth + 1) && ir_fp_nonneg(v->b, depth + 1))) &&
           ir_fp_nonneg(v->c, depth + 1);
  case IR_FABS:
  case IR_FSQRT:
    return true;
  case IR_FCONST:
    return v->fsz == 8 ? !((uint64_t)v->imm >> 63) : !(((uint64_t)v->imm >> 31) & 1);
  default:
    return false;
  }
}

void ir_mark_sqrt(void) {
  if (!ir_has_fsqrt)
    return;   // この関数に平方根の命令はない（作るのは ir_math_builtin だけ。2026-11-27）
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (bb->reachable)
      for (IrInst *in = bb->first; in; in = in->next)
        if (in->op == IR_FSQRT && !in->sqrt_nonneg && ir_fp_nonneg(in->a, 0))
          in->sqrt_nonneg = true;
  }
}

// 中間表現の指紋（ir_optimize が、1 回まわして何も変わらなかったかを見る）
uint64_t ir_fingerprint(void) {
  uint64_t h = 1469598103934665603ULL;
#define IR_FP(x) (h = (h ^ (uint64_t)(x)) * 1099511628211ULL)
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable)
      continue;
    IR_FP(bb->id);
    IR_FP(bb->nsucc);
    for (int k = 0; k < bb->nsucc; k++)
      IR_FP(bb->succ[k]->id);
    IR_FP(bb->npreds);
    for (IrInst *in = bb->first; in; in = in->next) {
      IR_FP(in->op);
      IR_FP(in->id);
      IR_FP(in->a ? in->a->id + 1 : 0);
      IR_FP(in->b ? in->b->id + 1 : 0);
      IR_FP(in->c ? in->c->id + 1 : 0);
      IR_FP(in->nargs);
      for (int i = 0; i < in->nargs; i++)
        IR_FP(in->args[i] ? in->args[i]->id + 1 : 0);
      IR_FP(in->imm);
      IR_FP(in->cond);
      IR_FP(in->size);
      IR_FP(in->sign | in->sqrt_nonneg << 1 | in->fp << 2 | in->vol << 3);
      IR_FP((uintptr_t)in->sym);
      IR_FP(in->shift);
    }
  }
#undef IR_FP
  return h;
}
