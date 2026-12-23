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
// すべての前任の表で一致するものだけを引き継ぐ（戻る辺の前任がまだなら、ループの中の書き込みで変わりうるものを消す:
// ir_avail_loop）。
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

// ブロック p の終わりの条件分岐で bb へ来たなら、y（整数）は 1 以上か
static bool ir_edge_positive(IrInst *y, IrBlock *p, IrBlock *bb) {
  IrInst *c = p->last->op == IR_CBR ? ir_resolve(p->last->a) : NULL;
  if (!c || c->op != IR_CMP || c->c || p->succ[0] == p->succ[1])
    return false;
  static const uint8_t swap[] = {[CC_EQ] = CC_EQ, [CC_NE] = CC_NE, [CC_LT] = CC_GT, [CC_LE] = CC_GE, [CC_GT] = CC_LT,
                                 [CC_GE] = CC_LE, [CC_LO] = CC_HI, [CC_LS] = CC_HS, [CC_HI] = CC_LO, [CC_HS] = CC_LS};
  static const uint8_t inv[] = {[CC_EQ] = CC_NE, [CC_NE] = CC_EQ, [CC_LT] = CC_GE, [CC_LE] = CC_GT, [CC_GT] = CC_LE,
                                [CC_GE] = CC_LT, [CC_LO] = CC_HS, [CC_LS] = CC_HI, [CC_HI] = CC_LS, [CC_HS] = CC_LO};
  if (c->cond > CC_HS)
    return false;
  int cc = p->succ[0] == bb ? c->cond : inv[c->cond];
  IrInst *a = ir_resolve(c->a), *b = ir_resolve(c->b);
  if (b == y) {
    b = a;
    a = y;
    cc = swap[cc];
  }
  return a == y && cc == CC_GT && ir_nonneg(b);     // y > b、b は 0 以上
}

// ブロック bb では y が必ず 1 以上か。来る道のどれもが、そうとわかる条件分岐を通るとき（for (k = 0; k < y; k++) の中など）。
// y は bb より前で決まっていて、さかのぼる間も同じ値のもの
static bool ir_positive_in(IrInst *y, IrBlock *bb, int depth) {
  if (depth > 4 || bb->npreds == 0 || bb->jmp_id || y->bb == bb || !ir_dominates(y->bb, bb))
    return false;
  for (int i = 0; i < bb->npreds; i++) {
    IrBlock *p = bb->preds[i];
    if (!ir_dominates(y->bb, p) || (!ir_edge_positive(y, p, bb) && !ir_positive_in(y, p, depth + 1)))
      return false;
  }
  return true;
}

// 同じ配列の添字 X と X + Y で、Y が 1 以上とわかるもの（FFT の re[i + k] と re[i + k + half] など。2026-12-23）。
// st は今いるブロックの書き込み
static bool ir_step_apart(IrInst *x, IrInst *st) {
  if (x->vol || st->vol || x->fp_base || st->fp_base || x->a != st->a || x->shift != st->shift || !x->c || !st->c)
    return false;
  for (int i = 0; i < 2; i++) {
    IrInst *lo = i ? st : x, *hi = i ? x : st, *add = ir_resolve(hi->c), *base = ir_resolve(lo->c);
    if (add->op != IR_ADD || add->fp || add->wform)
      continue;
    IrInst *p = ir_resolve(add->a), *q = ir_resolve(add->b);
    IrInst *y = p == base ? q : q == base ? p : NULL;
    if (y && !y->fp && y->op != IR_CONST && (1LL << lo->shift) + hi->imm - lo->imm >= lo->size && hi->imm >= lo->imm &&
        ir_positive_in(y, st->bb, 0))
      return true;
  }
  return false;
}

static void ir_avail_kill(IrAvailSet *s, IrInst *st) {
  int k = 0;
  for (int i = 0; i < s->n; i++)
    if (!ir_may_alias(s->e[i].mem, st) || ir_step_apart(s->e[i].mem, st))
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

// 命令 in の後も中身がわかっているものだけを残す
static void ir_avail_clobber(IrAvailSet *s, IrInst *in) {
  switch (in->op) {
  case IR_LOAD:
    if (in->acq)
      s->n = 0;     // 獲得（acquire）より後の読み出しを、前の値で済ませない
    break;
  case IR_STORE:
    ir_avail_kill(s, in);
    break;
  case IR_FSQRT: {
    if (in->sqrt_nonneg)
      break;
    int k = 0;
    for (int x = 0; x < s->n; x++)
      if (s->e[x].mem->size != 4 || s->e[x].val->fp)
        s->e[k++] = s->e[x];
    s->n = k;
    break;
  }
  case IR_CALL: case IR_MEMZERO: case IR_MEMCPY: case IR_VST: case IR_ASM: case IR_ASMOUT:
  case IR_PARAM_STRUCT: case IR_CAS: case IR_XCHG:
    s->n = 0;
    break;
  default:
    break;
  }
}

// ループの頭 h（戻りの辺の前任がまだ済んでいない）で、入口から引き継いだもののうち、ループの中の書き込みで変わりうるものを
// 消す（2026-12-23。前は全部消していて、読むだけのループを挟むと同じ場所を読み直していた。クイックソートの入れ替えなど）。
// ループのブロックは、戻りの前任から前任をさかのぼって h まで。大きなループ・h が支配しない形はあきらめる
static void ir_avail_loop(IrAvailSet *s, IrBlock *h, IrAvailOut *out) {
  enum { MAX = 64 };
  IrBlock *work[MAX];
  int n = 0;
  for (int p = 0; p < h->npreds; p++)
    if (!out[h->preds[p]->id].done && h->preds[p] != h) {
      if (n == MAX) {
        s->n = 0;
        return;
      }
      work[n++] = h->preds[p];
    }
  for (int i = 0; i < n && s->n; i++) {
    if (!ir_dominates(h, work[i])) {
      s->n = 0;
      return;
    }
    for (int p = 0; p < work[i]->npreds; p++) {
      IrBlock *q = work[i]->preds[p];
      bool seen = q == h;
      for (int k = 0; k < n && !seen; k++)
        seen = work[k] == q;
      if (seen)
        continue;
      if (n == MAX) {
        s->n = 0;
        return;
      }
      work[n++] = q;
    }
  }
  // 小数の値は持ち越さない（読むのを省くより、ループの間レジスタを占める損が大きい。双二次フィルターの係数で逃がした値が
  // 増えて 5% 遅くなった）
  int k = 0;
  for (int i = 0; i < s->n; i++)
    if (!s->e[i].val->fp)
      s->e[k++] = s->e[i];
  s->n = k;
  for (int i = -1; i < n && s->n; i++)
    for (IrInst *in = (i < 0 ? h : work[i])->first; in && s->n; in = in->next)
      ir_avail_clobber(s, in);
}

void ir_load_elim(void) {
  IrAvailOut *out = ir_alloc(sizeof(IrAvailOut) * ir_nblocks);
  IrAvailSet cur;   // 大きいので、ループの外に置く（ブロックごとに作り直さない）
  bool changed = false;
  for (int i = 0; i < ir_nrpo; i++) {
    IrBlock *bb = ir_rpo[i];
    cur.e = cur.buf;
    cur.n = 0;
    // 前任の表を引き継ぐ
    bool all_done = true, first = true;
    for (int p = 0; p < bb->npreds; p++) {
      IrAvailOut *o = &out[bb->preds[p]->id];
      if (!o->done) {
        all_done = false;
      } else if (first) {
        first = false;
        cur.n = o->n;
        if (o->n)
          memcpy(cur.e, o->e, sizeof(IrAvail) * o->n);
      } else {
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
    if (!all_done && cur.n)
      ir_avail_loop(&cur, bb, out);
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
      default:
        ir_avail_clobber(&cur, in);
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

// ここに来るまでの分岐で、v が負でない（か NaN）とわかっているか（if (q > 0) … sqrt(q) など。2026-12-22）。NaN なら
// sqrt は errno を変えないので、「v < c が偽」でもよい
static bool ir_fp_guarded(IrInst *v, IrBlock *bb) {
  for (int i = 0; bb && i < 32; i++, bb = bb->idom == bb ? NULL : bb->idom) {
    if (bb->npreds != 1)
      continue;
    IrBlock *p = bb->preds[0];
    IrInst *br = p->last, *c = br && br->op == IR_CBR ? br->a : NULL;
    if (!c || c->op != IR_FCMP || p->succ[0] == p->succ[1])
      continue;
    bool on = p->succ[0] == bb, left = ir_resolve(c->a) == v;
    IrInst *k = ir_resolve(left ? c->b : c->a);
    if ((!left && ir_resolve(c->b) != v) || k->op != IR_FCONST)
      continue;
    // k は 0 か正の数
    if (k->fsz == 8 ? k->imm < 0 || (uint64_t)k->imm > 0x7ff0000000000000ULL
                    : ((uint32_t)k->imm >> 31) || (uint32_t)k->imm > 0x7f800000u)
      continue;
    bool gt = c->cond == CC_FGT || c->cond == CC_FGE, lt = c->cond == CC_FLT || c->cond == CC_FLE;
    if ((left ? gt : lt) ? on : (left ? lt : gt) && !on)
      return true;
  }
  return false;
}

void ir_mark_sqrt(void) {
  if (!ir_has_fsqrt)
    return;   // この関数に平方根の命令はない（作るのは ir_math_builtin だけ。2026-11-27）
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (bb->reachable)
      for (IrInst *in = bb->first; in; in = in->next)
        if (in->op == IR_FSQRT && !in->sqrt_nonneg && (ir_fp_nonneg(in->a, 0) || ir_fp_guarded(ir_resolve(in->a), bb)))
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
