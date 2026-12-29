// 中間表現: 冗長な読み出しの除去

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
bool ir_distinct_vars(IrInst *x, IrInst *y) {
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

// 型 t の中に、構造体 s が入っているか（t そのものも）
static bool ir_type_holds(Type *t, Type *s, int depth) {
  while (t->kind == TY_ARRAY)
    t = t->base;
  if (t->origin)
    t = t->origin;
  if (t->kind != TY_STRUCT && t->kind != TY_UNION)
    return false;
  if (t == s || depth > 8 || is_compatible(t, s))
    return true;
  if (t->size < s->size)
    return false;
  for (Member *m = t->members; m; m = m->next)
    if (ir_type_holds(m->ty, s, depth + 1))
      return true;
  return false;
}

// 構造体 x->base_ty の中を読み書きする x が、構造体 y->base_ty の中にあるか、y の読み書きと重なりうるか（片側だけ）
static bool ir_base_inside(IrInst *x, IrInst *y) {
  if (!y->tbaa && x->base_ty->size <= y->base_ty->size)
    return true;      // 文字の配列のメンバーの中に、別の構造体を作っているかもしれない
  return ir_type_holds(y->base_ty, x->base_ty, 0);
}

// 別々の構造体の中の読み書きか（2026-12-28。GCC の -O2 と同じ、C の型の規則）: どちらの構造体も、もう一方の中に入っていなければ、
// 同じ場所のはずがない（p->n と q->v[i] など。Quake の頂点の計算で、書くたびに読むほうを全部読み直していた）。
// 構造体より小さい変数も、その構造体の中の読み書きとは重ならない
static bool ir_distinct_structs(IrInst *x, IrInst *y) {
  if (x->base_ty && y->base_ty)
    return x->base_ty != y->base_ty && !ir_base_inside(x, y) && !ir_base_inside(y, x);
  IrInst *s = x->base_ty ? x : y, *v = x->base_ty ? y : x;
  if (!s->base_ty || v->fp_base)
    return false;
  IrInst *r = ir_addr_root(v->a, 0);
  return r && r->op == IR_GADDR && r->sym->ty->size > 0 && r->sym->ty->size < s->base_ty->size;
}

// 読み書き x と y が重なりうるか（LOAD・STORE）。わからなければ true。types が偽なら、読み書きの型は見ない: 読んだ後（書いた後）の
// 場所に、別の型の値を書いて使い回すのは正しい（自分でメモリを配るプログラム）ので、書き込みを前へ動かすときは型で決められない
static bool ir_overlap(IrInst *x, IrInst *y, bool types) {
  if (x->vol || y->vol)
    return true;
  // 同じ土台・同じ添字なら、ずれの範囲で決まる
  if (x->fp_base == y->fp_base && x->a == y->a && x->c == y->c && x->shift == y->shift && x->w32 == y->w32)
    return x->imm < y->imm + y->size && y->imm < x->imm + x->size;
  // 同じ構造体の、重ならない別のメンバー
  if (x->mem_struct && x->mem_struct == y->mem_struct)
    return x->mem_off < y->mem_off + y->size && y->mem_off < x->mem_off + x->size;
  if (types) {
    // 型の組の違う読み書き（土台が同じものは上で決めるので、共用体の型の読み替えはここに来ない）
    if (x->tbaa && y->tbaa && x->tbaa != y->tbaa)
      return false;
    if ((x->base_ty || y->base_ty) && ir_distinct_structs(x, y))
      return false;
  }
  return !ir_distinct_vars(x, y);
}

// 書き込みが、その後の読み出しの値を変えうるか（読み出しを前へ動かす・前に読んだ値を使うとき）
bool ir_may_alias(IrInst *x, IrInst *y) { return ir_overlap(x, y, true); }

// 順を入れ替えると答えが変わりうるか（書き込みを、前の読み書きより前へ動かすとき）
bool ir_may_clobber(IrInst *x, IrInst *y) { return ir_overlap(x, y, false); }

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

bool *ir_load_elim(void) {
  IrAvailOut *out = ir_alloc(sizeof(IrAvailOut) * ir_nblocks);
  IrAvailSet cur;   // 大きいので、ループの外に置く（ブロックごとに作り直さない）
  bool *changed = NULL;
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
          if (!changed)
            changed = ir_alloc(ir_nvals + 1);
          changed[v->id] = true;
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
  return changed;
}
