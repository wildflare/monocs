// 中間表現: 支配木、共通部分式の除去、不要なコードの除去

#include "ir_int.h"

// 支配木（Cooper, Harvey, Kennedy, "A Simple, Fast Dominance Algorithm"）
TLS IrBlock **ir_rpo;
TLS int ir_nrpo;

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
  case IR_SAR: case IR_MULH: case IR_ROR: case IR_NEG: case IR_NOT: case IR_BSWAP: case IR_RBIT: case IR_CLZ: case IR_EXT: case IR_BOOL: case IR_CMP:
  case IR_LADDR: case IR_GADDR: case IR_TP: case IR_TLSADDR: // TLS のアドレスは関数の中では変わらない
  case IR_FCONST: // 浮動小数点の演算は除く（fesetround で丸めモードを変えるコードがあるため）
    return true;
  default:
    return false;
  }
}

//
// 浮動小数点の共通部分式の除去（2026-12-23）
//
// 丸めモードは、関数（fesetround など）かインラインアセンブリでしか変わらない。同じ計算でも、間にそれがあれば答えが
// 変わりうるので、「最後に変わりえた所」を番号（時期）にし、時期が同じときだけまとめる。ブロックの入口の時期は、前任の
// 出口が全部同じならそれ、違えばそのブロックだけの番号（メモリの値の合流 phi と同じ考え）
//
static bool ir_fp_pure(IrInst *in) {
  switch (in->op) {
  case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV: case IR_FMADD: case IR_FMSUB: case IR_FNMSUB:
  case IR_FNEG: case IR_FABS: case IR_FRND: case IR_I2F: case IR_F2F:
    return in->fsz != VEC_FSZ;
  case IR_FSQRT:
    return in->sqrt_nonneg;
  default:
    return false;
  }
}

static bool ir_new_epoch(IrInst *in) { return in->op == IR_CALL || in->op == IR_ASM; }

// 浮動小数点の計算が 2 つ以上あれば、ブロックの入口の時期を返す。なければ NULL
static int *ir_fp_epochs(int **outp) {
  int nfp = 0;
  for (int i = 0; i < ir_nrpo; i++)
    for (IrInst *in = ir_rpo[i]->first; in; in = in->next)
      nfp += ir_fp_pure(in);
  if (nfp < 2)
    return NULL;
  int *ep = ir_alloc(sizeof(int) * ir_nblocks), *out = ir_alloc(sizeof(int) * ir_nblocks);   // 0 は未定
  // 番号: ブロックの合流は id * 2 + 1、最後の呼び出しの後は id * 2 + 2（ブロックの途中の時期は ir_cse_fp が別に数える）
  for (bool changed = true; changed;) {
    changed = false;
    for (int i = 0; i < ir_nrpo; i++) {
      IrBlock *bb = ir_rpo[i];
      int merge = bb->id * 2 + 1, e = i == 0 ? merge : 0;
      for (int k = 0; k < bb->npreds && i > 0; k++) {
        int o = out[bb->preds[k]->id];
        if (o)
          e = !e || e == o ? o : merge;
      }
      if (ep[bb->id] == merge)
        e = merge;        // 1 度分かれたら戻さない（必ず止まるように）
      if (e == ep[bb->id] && out[bb->id])
        continue;
      ep[bb->id] = e;
      int o = e;
      for (IrInst *in = bb->last; in; in = in->prev)
        if (ir_new_epoch(in)) {
          o = bb->id * 2 + 2;
          break;
        }
      if (o != out[bb->id]) {
        out[bb->id] = o;
        changed = true;
      }
    }
  }
  *outp = out;
  return ep;
}

static bool ir_same_fp(IrInst *x, IrInst *y) {
  if (x->op != y->op || x->fsz != y->fsz || x->sign != y->sign || x->size != y->size || x->imm != y->imm || x->c != y->c)
    return false;
  return (x->a == y->a && x->b == y->b) ||
         ((x->op == IR_FMUL || (x->op == IR_FADD && !x->imm)) && x->a == y->b && x->b == y->a);
}

#define FP_TAB 64

typedef struct {
  IrInst *table[FP_TAB];
  IrInst **chain;     // 番号で引く。同じ所の次
  int *when;          // 番号で引く。計算した時期
} FpTable;

static unsigned ir_fp_hash(IrInst *in) {
  return (in->op * 7 + in->a->id + (in->b ? in->b->id : 0)) % FP_TAB;
}

// in と同じ計算で、時期が e、bb を支配するもの
static IrInst *ir_fp_find(FpTable *T, IrInst *in, int e, IrBlock *bb) {
  IrInst *c = T->table[ir_fp_hash(in)];
  while (c && !(T->when[c->id] == e && ir_same_fp(c, in) && ir_dominates(c->bb, bb)))
    c = T->chain[c->id];
  return c;
}

// 合流した値の計算が、どの前任でも済んでいれば、その結果を合流させて使う（while (x * x + y * y < 4) の判定で計算した
// x * x を、次の回の頭で使うなど）
static bool ir_fp_phi_cse(FpTable *T, int *out, int n) {
  bool any = false;
  for (int i = 0; i < ir_nrpo; i++) {
    IrBlock *bb = ir_rpo[i];
    if (bb->npreds < 2 || bb->npreds > 4)
      continue;
    for (IrInst *in = bb->first; in && !ir_new_epoch(in); in = in->next) {
      if (in->repl || !ir_fp_pure(in) || in->id >= n || in->imm)
        continue;
      IrInst *op[3] = {in->a, in->b, in->c}, *val[4];
      int nphi = 0;
      bool ok = true;
      for (int k = 0; k < 3 && ok; k++)
        if (op[k] && (op[k] = ir_resolve(op[k]))->bb == bb) {
          ok = op[k]->op == IR_PHI;
          nphi++;
        }
      if (!ok || !nphi)
        continue;
      for (int p = 0; p < bb->npreds && ok; p++) {
        IrInst t = *in;
        IrInst **to[3] = {&t.a, &t.b, &t.c};
        for (int k = 0; k < 3; k++)
          if (op[k])
            *to[k] = op[k]->bb == bb ? ir_resolve(op[k]->args[p]) : op[k];
        val[p] = ir_fp_find(T, &t, out[bb->preds[p]->id], bb->preds[p]);
        ok = val[p] && val[p] != in;
      }
      if (!ok)
        continue;
      IrInst *m = ir_new(IR_PHI);
      m->fp = true;
      m->fsz = in->fsz;
      m->size = in->size;
      for (int p = 0; p < bb->npreds; p++)
        ir_add_arg(m, val[p]);
      ir_prepend(bb, m);
      in->repl = m;
      ir_repl_pending = any = true;
    }
  }
  return any;
}

// 置き換えたものがあれば true
bool ir_cse_fp(void) {
  int *out, *ep = ir_fp_epochs(&out);
  if (!ep)
    return false;
  FpTable T = {0};
  T.chain = ir_alloc(sizeof(IrInst *) * (ir_nvals + 1));
  T.when = ir_alloc(sizeof(int) * (ir_nvals + 1));
  int next = ir_nblocks * 2 + 3, n = ir_nvals;
  bool any = false;
  for (int i = 0; i < ir_nrpo; i++) {
    IrBlock *bb = ir_rpo[i];
    int e = ep[bb->id], left = 0;
    for (IrInst *in = bb->first; in; in = in->next)
      left += ir_new_epoch(in);
    for (IrInst *in = bb->first; in; in = in->next) {
      if (ir_new_epoch(in)) {
        e = --left ? next++ : bb->id * 2 + 2;
        continue;
      }
      if (in->repl || !ir_fp_pure(in) || in->id >= n)
        continue;
      if (ir_repl_pending)
        ir_resolve_operands(in);
      IrInst *c = ir_fp_find(&T, in, e, bb);
      if (c) {
        in->repl = c;
        ir_repl_pending = any = true;
        continue;
      }
      unsigned h = ir_fp_hash(in);
      T.when[in->id] = e;
      T.chain[in->id] = T.table[h];
      T.table[h] = in;
    }
  }
  if (ir_repl_pending)
    ir_fixup();
  return ir_fp_phi_cse(&T, out, n) || any;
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
// only があれば、印の付いた値（読み出しをまとめて、新しく同じになった入力）を使う計算と、前の回より後に作られた計算だけを見る: ほかは前の回と同じなので、
// 新しくまとまることはない（2026-12-29。全部を見直すと、コンパイルが 0.5% 遅くなった）
TLS static int ir_cse_seen;    // 全部を見た最後の回までに作られた値の数

void ir_cse(bool *only) {
  int cap = 1;
  while (cap < (only ? 64 : ir_nvals * 2 + 16))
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
      if (only && in->id < ir_cse_seen && !(in->a && only[in->a->id]) && !(in->b && only[in->b->id]))
        continue;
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
        if (only)
          only[found->id] = true;
        continue;
      }
      if (in->id < ir_nvals) {
        chain[in->id] = table[h];
        table[h] = in;
      }
    }
  }
  if (!only)
    ir_cse_seen = ir_nvals;
  ir_cse_fp();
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
