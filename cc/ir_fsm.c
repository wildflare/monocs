// 中間表現: 状態機械のループで、次の状態が決まっている所から switch を通らずに飛ぶ（2026-12-29。GCC の jump threading と同じ考え）
//
//   for (; *p && state != BAD; p++)          H: s = phi(…); *p を調べる; s を調べる; switch (s)
//     switch (state) {                       →  次の状態が c とわかっている辺ごとに、H から振り分けまでを写し、s を調べる所を
//     case A: if (…) state = B; … break;        c で決めて、case c へ直接飛ぶ。同じ c の辺は、同じ写しに入る
//     …
//
// 表引きの分岐（br）は行き先を読み違えやすく、状態は 1 文字ごとに変わらないことも多い。写した後は、状態ごとの小さなループになる。
// c がわかるのは、定数のとき（state = B）と、switch の case の中で state をそのままにしたとき（known_at）。
// 辺が合流してから H に来るとき（break の先・p++）は、合流のブロックから H までも写す（Seg。合流の中の合流も）。
//
// 写したブロックで決まる値は、元のものと合わせて 2 つ以上になる。使う所ごとに、そこに届く値を SSA を作るときと同じ方法
// （ir_read_var）で探し直す（合流には phi ができる）。写すときの入力は元のままにしておき、最後にまとめて直す（fix_uses）。

#include "ir_int.h"

#define MAX_SEGS    32      // 合流のブロック（H も 1 つ）
#define MAX_GROUPS  128     // 写し（合流 × 状態）
#define MAX_PATH    16      // 1 つの写しのブロック
#define MAX_EDGES   256
#define MAX_COPY    24      // 1 つの写しの命令（飛ぶだけのものは除く）
#define MAX_TOTAL   256     // 1 つのループで写す命令

typedef struct {
  IrBlock *x;               // 合流のブロック。path は x から、次の合流（parent の x）の前まで
  IrInst *phi;              // その状態の phi
  int parent;               // 次の合流（H なら -1）
  IrBlock *path[MAX_PATH];
  int n;
} Seg;

typedef struct {
  int seg;
  int64_t c;
  IrBlock *old[MAX_PATH], *new[MAX_PATH];
  int next[MAX_PATH];       // 後続のうち、写しの次へ行くもの（-1 は、決まった行き先 to へ）
  int n;
  IrBlock *to, *via;        // 決まった行き先と、元の CFG でそこへ入るブロック（phi の引数を引く）
} Group;

typedef struct {
  int group;
  IrBlock *from;            // 元のブロック（写しから来るものは NULL で、child の写しの終わり）
  int child;
} Edge;

typedef struct {
  IrBlock *H;
  IrInst *s;
  bool *disp;               // ブロックの番号 → その木の中に s を調べる分岐がある
  int ndisp, ntab;
  Seg seg[MAX_SEGS];
  int nseg;
  Group grp[MAX_GROUPS];
  int ngrp;
  Edge edge[MAX_EDGES];
  int nedge;
  bool fail;
} Fsm;

// s が c のときの v の値（s と定数だけで決まるなら）
static bool eval(Fsm *F, IrInst *v, int64_t c, int depth, int64_t *out) {
  int64_t a, b;
  if (v == F->s) {
    *out = c;
    return true;
  }
  if (v->op == IR_CONST) {
    *out = v->imm;
    return true;
  }
  if (depth == 0 || v->fp || v->c || v->nargs || !v->a || !eval(F, v->a, c, depth - 1, &a))
    return false;
  if (v->op == IR_BOOL) {
    *out = a != 0;
    return true;
  }
  if (v->op == IR_EXT) {
    int k = 64 - v->size * 8;
    *out = v->sign ? (int64_t)((uint64_t)a << k) >> k : (int64_t)((uint64_t)a << k >> k);
    return true;
  }
  if (!v->b || v->b->fp || v->bshift || !eval(F, v->b, c, depth - 1, &b))
    return false;
  if (v->op == IR_ADD || v->op == IR_SUB) {
    uint64_t r = v->op == IR_ADD ? (uint64_t)a + (uint64_t)b : (uint64_t)a - (uint64_t)b;
    *out = v->wform ? (int64_t)(uint32_t)r : (int64_t)r;
    return true;
  }
  if (v->op != IR_CMP)
    return false;
  switch (v->cond) {
  case CC_EQ: *out = a == b; return true;
  case CC_NE: *out = a != b; return true;
  case CC_LT: *out = a < b; return true;
  case CC_LE: *out = a <= b; return true;
  case CC_GT: *out = a > b; return true;
  case CC_GE: *out = a >= b; return true;
  case CC_LO: *out = (uint64_t)a < (uint64_t)b; return true;
  case CC_LS: *out = (uint64_t)a <= (uint64_t)b; return true;
  case CC_HI: *out = (uint64_t)a > (uint64_t)b; return true;
  case CC_HS: *out = (uint64_t)a >= (uint64_t)b; return true;
  }
  return false;
}

// s が c のときに bb の終わりの分岐が行く後続の番号（決まらなければ -1）
static int taken(Fsm *F, IrBlock *bb, int64_t c) {
  int64_t v;
  IrInst *br = bb->last;
  if (br->op == IR_BR)
    return 0;
  if ((br->op != IR_CBR && br->op != IR_SWTAB) || !eval(F, br->a, c, 4, &v))
    return -1;
  if (br->op == IR_CBR)
    return v ? 0 : 1;
  return v >= 0 && v < br->nswtab ? br->swtab[v] : -1;
}

static bool uses_s(Fsm *F, IrInst *v, int depth) {
  if (v == F->s)
    return true;
  return depth && ((v->a && uses_s(F, v->a, depth - 1)) || (v->b && uses_s(F, v->b, depth - 1)));
}

// H から前任が 1 つのブロックだけをたどった木の中の、s を調べる分岐
static bool find_disp(Fsm *F, IrBlock *bb, int depth) {
  IrInst *br = bb->last;
  int64_t v;
  bool any = false;
  if ((br->op == IR_CBR || br->op == IR_SWTAB) && uses_s(F, br->a, 4) && eval(F, br->a, 0, 4, &v)) {
    any = true;
    F->ndisp++;
    F->ntab += br->op == IR_SWTAB;
  }
  if (depth && br->op != IR_INDBR)
    for (int k = 0; k < bb->nsucc; k++)
      if (bb->succ[k]->npreds == 1 && bb->succ[k] != F->H)
        any |= find_disp(F, bb->succ[k], depth - 1);
  return F->disp[bb->id] = any;
}

// bb に来たときの s の値が、そこまでの switch・比較で決まっているか
static bool known_at(Fsm *F, IrBlock *bb, int64_t *c) {
  for (; bb != F->H && bb->idom != bb; bb = bb->idom) {
    if (bb->npreds != 1)
      continue;
    IrBlock *p = bb->preds[0];
    IrInst *br = p->last;
    if (br->op == IR_SWTAB) {
      IrInst *a = br->a;
      int64_t ofs = 0;
      if (a->op == IR_SUB && !a->wform && !a->bshift && a->b->op == IR_CONST) {
        ofs = a->b->imm;
        a = a->a;
      }
      int hits = 0;
      if (a == F->s)
        for (int i = 0; i < br->nswtab; i++)
          if (p->succ[br->swtab[i]] == bb) {
            hits++;
            *c = i + ofs;
          }
      if (hits == 1)
        return true;
    } else if (br->op == IR_CBR && br->a->op == IR_CMP && !br->a->c && br->a->a == F->s && br->a->b->op == IR_CONST &&
               p->succ[0] != p->succ[1] &&
               ((br->a->cond == CC_EQ && p->succ[0] == bb) || (br->a->cond == CC_NE && p->succ[1] == bb))) {
      *c = br->a->b->imm;
      return true;
    }
  }
  return false;
}

static int pred_index(IrBlock *bb, IrBlock *p) {
  int k = -1;
  for (int i = 0; i < bb->npreds; i++)
    if (bb->preds[i] == p) {
      if (k >= 0)
        return -1;      // 2 本ある
      k = i;
    }
  return k;
}

static void add_edge(Fsm *F, Edge e) {
  if (F->nedge == MAX_EDGES)
    F->fail = true;
  else
    F->edge[F->nedge++] = e;
}

// seg に状態 c で入る写し（なければ作る。その先の合流の写しへの辺も）
static int group_of(Fsm *F, int seg, int64_t c) {
  for (int i = 0; i < F->ngrp; i++)
    if (F->grp[i].seg == seg && F->grp[i].c == c)
      return i;
  if (F->ngrp == MAX_GROUPS) {
    F->fail = true;
    return 0;
  }
  int g = F->ngrp++;
  F->grp[g] = (Group){.seg = seg, .c = c};
  if (F->seg[seg].parent >= 0)
    add_edge(F, (Edge){group_of(F, F->seg[seg].parent, c), NULL, g});
  return g;
}

// 合流 seg に入る辺を調べる
static void scan_seg(Fsm *F, int seg, int depth) {
  IrBlock *x = F->seg[seg].x;
  IrInst *phi = F->seg[seg].phi;
  for (int i = 0; i < x->npreds && !F->fail; i++) {
    IrBlock *p = x->preds[i];
    IrInst *v = phi->args[i];
    int64_t c;
    if (pred_index(x, p) < 0 || (p->last->op != IR_BR && p->last->op != IR_CBR))
      continue;
    if (v->op == IR_CONST || (v == F->s && known_at(F, p, &c))) {
      if (v->op == IR_CONST)
        c = v->imm;
      add_edge(F, (Edge){group_of(F, seg, c), p, -1});
      continue;
    }
    // 合流の中の合流: v の phi のブロックから、まっすぐ x に来る
    if (v->op != IR_PHI || v == F->s || v->bb == x || !depth || F->nseg == MAX_SEGS)
      continue;
    IrBlock *back[MAX_PATH];
    int n = 0;
    IrBlock *q = p;
    for (;; q = q->preds[0]) {
      if (q->nsucc != 1 || q->last->op != IR_BR || q == F->H || q->jmp_id || n == MAX_PATH) {
        n = 0;
        break;
      }
      back[n++] = q;
      if (q == v->bb)
        break;
      if (q->npreds != 1) {
        n = 0;
        break;
      }
    }
    if (!n)
      continue;
    Seg *g = &F->seg[F->nseg++];
    *g = (Seg){.x = q, .phi = v, .parent = seg, .n = n};
    for (int k = 0; k < n; k++)
      g->path[k] = back[n - 1 - k];
    scan_seg(F, F->nseg - 1, depth - 1);
  }
}

static bool copy_ok(IrInst *in) {
  if (in->fp && in->fsz == VEC_FSZ)
    return false;
  if (in->op == IR_LOAD || in->op == IR_STORE)
    return !in->vol && !in->acq && !in->nargs;
  return in->op == IR_PHI || in->op == IR_BR || in->op == IR_CBR || in->op == IR_SWTAB || (ir_is_pure(in) && !in->nargs);
}

// 写しの道を決める。写す命令の数（できなければ -1）
static int plan(Fsm *F, Group *g) {
  Seg *S = &F->seg[g->seg];
  if (S->parent >= 0) {
    g->n = S->n;
    memcpy(g->old, S->path, sizeof(IrBlock *) * S->n);
  } else {
    for (IrBlock *bb = F->H;;) {
      if (g->n == MAX_PATH)
        return -1;
      int j = g->n++;
      g->old[j] = bb;
      int k = taken(F, bb, g->c);
      if (k < 0) {
        if (bb->last->op != IR_CBR || bb->succ[0] == bb->succ[1])
          return -1;
        // s では決まらない: s を調べる分岐のあるほうへ続ける
        bool d[2];
        for (int i = 0; i < 2; i++)
          d[i] = bb->succ[i]->npreds == 1 && bb->succ[i] != F->H && F->disp[bb->succ[i]->id];
        if (d[0] == d[1])
          return -1;
        g->next[j] = d[0] ? 0 : 1;
        bb = bb->succ[g->next[j]];
        continue;
      }
      IrBlock *t = bb->succ[k];
      if (t->npreds == 1 && t != F->H && F->disp[t->id]) {
        g->next[j] = k;
        bb = t;
        continue;
      }
      g->next[j] = -1;
      g->via = bb;
      if (bb->last->op == IR_SWTAB) {
        // 表の行き先のブロックは前任が 1 つ、という約束を守る: 飛ぶだけのブロックなので、その先へ
        if (t->first != t->last || t->last->op != IR_BR)
          return -1;
        g->via = t;
        t = t->succ[0];
      }
      if (pred_index(t, g->via) < 0)
        return -1;
      g->to = t;
      break;
    }
  }
  int n = 0;
  for (int j = 0; j < g->n; j++) {
    if (g->old[j]->jmp_id)
      return -1;
    for (IrInst *in = g->old[j]->first; in; in = in->next) {
      if (!copy_ok(in))
        return -1;
      n += in->op != IR_PHI && in->op != IR_BR;
    }
  }
  return n > MAX_COPY ? -1 : n;
}

static IrInst *copy(IrInst *in, IrBlock *to) {
  IrInst *c = ir_new(in->op);
  int id = c->id;
  *c = *in;
  c->id = id;
  c->next = c->prev = NULL;
  c->args = NULL;
  c->nargs = c->capargs = 0;
  ir_append(to, c);
  return c;
}

// from から to への辺を足す。phi の引数は、元の via からの辺のもの（後で from に届く値に直す）
static void link_edge(IrBlock *from, int k, IrBlock *to, IrBlock *via) {
  int i = pred_index(to, via);
  from->succ[k] = to;
  ir_add_pred(to, from);
  for (IrInst *in = to->first; in && in->op == IR_PHI; in = in->next)
    ir_add_arg(in, in->args[i]);
}


static void build(Fsm *F, int gi) {
  Group *g = &F->grp[gi];
  Seg *S = &F->seg[g->seg];
  for (int j = 0; j < g->n; j++) {
    IrBlock *o = g->old[j], *b = g->new[j];
    if (j == 0) {
      for (IrInst *in = o->first; in && in->op == IR_PHI; in = in->next) {
        if (in == S->phi)
          continue;
        IrInst *phi = copy(in, b);
        for (int e = 0; e < F->nedge; e++)
          if (F->edge[e].group == gi) {
            Edge *E = &F->edge[e];
            Group *ch = E->from ? NULL : &F->grp[E->child];
            ir_add_arg(phi, in->args[pred_index(o, E->from ? E->from : ch->old[ch->n - 1])]);
          }
      }
      IrInst *k = copy(S->phi, b);
      k->op = IR_CONST;
      k->imm = g->c;
      for (int e = 0; e < F->nedge; e++)
        if (F->edge[e].group == gi) {
          Group *ch = &F->grp[F->edge[e].from ? 0 : F->edge[e].child];
          ir_add_pred(b, F->edge[e].from ? F->edge[e].from : ch->new[ch->n - 1]);
        }
    } else {
      ir_add_pred(b, g->new[j - 1]);
    }
    for (IrInst *in = o->first; in; in = in->next) {
      if (in->op == IR_PHI) {
        if (j)
          ir_add_arg(copy(in, b), in->args[0]);
        continue;
      }
      IrInst *c = copy(in, b);
      if (in != o->last)
        continue;
      if (S->parent >= 0) {
        b->nsucc = 1;       // 行き先（次の合流の写し）は下で
        for (int e = 0; e < F->nedge; e++)
          if (!F->edge[e].from && F->edge[e].child == gi && j == g->n - 1)
            b->succ[0] = F->grp[F->edge[e].group].new[0];
        if (j < g->n - 1)
          b->succ[0] = g->new[j + 1];
      } else if (g->next[j] < 0) {
        c->op = IR_BR;
        c->a = NULL;
        b->nsucc = 1;
        link_edge(b, 0, g->to, g->via);
      } else if (taken(F, o, g->c) >= 0) {
        c->op = IR_BR;
        c->a = NULL;
        b->nsucc = 1;
        b->succ[0] = g->new[j + 1];
      } else {
        b->nsucc = 2;
        b->succ[g->next[j]] = g->new[j + 1];
        link_edge(b, 1 - g->next[j], o->succ[1 - g->next[j]], o);
      }
    }
  }
}

static bool is_copied(Fsm *F, IrBlock *bb) {
  for (int g = 0; g < F->ngrp; g++)
    for (int j = 0; j < F->grp[g].n; j++)
      if (F->grp[g].old[j] == bb)
        return true;
  return false;
}

// 写したブロックで決まる値を使う所を、そこに届く値に直す
static void fix_uses(Fsm *F, int nvals) {
  Obj **var = ir_alloc(sizeof(Obj *) * nvals);
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!is_copied(F, bb))
      continue;
    for (IrInst *in = bb->first; in; in = in->next) {
      Obj *v = ir_alloc(sizeof(Obj));
      v->ty = in->fp ? (in->fsz == 4 ? ty_float : ty_double) : ty_long;
      if (in->id >= nvals)
        continue;
      var[in->id] = v;
      ir_write_var(v, bb, in);
    }
  }
  // 写しは元と同じ順に並ぶ（状態の phi だけは、phi の後の定数）
  for (int i = 0; i < F->ngrp; i++) {
    Group *g = &F->grp[i];
    for (int j = 0; j < g->n; j++) {
      IrInst *sphi = j ? NULL : F->seg[g->seg].phi;
      IrInst *c = g->new[j]->first;
      for (IrInst *in = g->old[j]->first; in; in = in->next) {
        if (in == sphi || (in->op != IR_PHI && sphi)) {
          if (in == sphi)
            continue;
          ir_write_var(var[sphi->id], g->new[j], c);    // phi の終わり
          c = c->next;
          sphi = NULL;
        }
        ir_write_var(var[in->id], g->new[j], c);
        c = c->next;
      }
    }
  }
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable)
      continue;
    for (IrInst *in = bb->first; in; in = in->next) {
      IrInst **op[3] = {&in->a, &in->b, &in->c};
      for (int k = 0; k < 3; k++) {
        IrInst *v = *op[k];
        if (v && v->id < nvals && var[v->id])
          *op[k] = ir_read_var(var[v->id], bb);
      }
      for (int k = 0; k < in->nargs; k++) {
        IrInst *v = in->args[k];
        if (v->id < nvals && var[v->id])
          in->args[k] = ir_read_var(var[v->id], in->op == IR_PHI ? bb->preds[k] : bb);
      }
    }
  }
}

// 表の行き先に、飛ぶだけのブロックをはさむ（case の本体とつながっていることがある。写しから本体へ飛べるように）
static void split_tables(Fsm *F, int nblocks) {
  for (int b = 0; b < nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable || !F->disp[b] || bb->last->op != IR_SWTAB)
      continue;
    for (int k = 0; k < bb->nsucc; k++) {
      IrBlock *t = bb->succ[k];
      if (t->first == t->last && t->last->op == IR_BR)
        continue;
      IrBlock *e = ir_new_block();
      e->sealed = e->reachable = true;
      ir_append(e, ir_new(IR_BR));
      e->succ[0] = t;
      e->nsucc = 1;
      ir_add_pred(e, bb);
      bb->succ[k] = e;
      t->preds[pred_index(t, bb)] = e;
    }
  }
  if (ir_nblocks == nblocks)
    return;
  ir_dominators();
  F->disp = ir_alloc(ir_nblocks);
  find_disp(F, F->H, 40);
}

static bool thread_loop(Fsm *F) {
  F->seg[0] = (Seg){.x = F->H, .phi = F->s, .parent = -1};
  F->nseg = 1;
  scan_seg(F, 0, 8);
  if (F->fail || F->ngrp < 2)
    return false;
  split_tables(F, ir_nblocks);
  int total = 0;
  for (int i = 0; i < F->ngrp; i++) {
    int n = plan(F, &F->grp[i]);
    if (n < 0 || (total += n) > MAX_TOTAL)
      return false;
  }
  int nvals = ir_nvals + 1;
  for (int i = 0; i < F->ngrp; i++)
    for (int j = 0; j < F->grp[i].n; j++) {
      F->grp[i].new[j] = ir_new_block();
      F->grp[i].new[j]->sealed = F->grp[i].new[j]->reachable = true;
    }
  // 写すブロックの定数は、関数の入口へ（どこからでも使える。写すと、合流するたびに phi になる）
  for (int i = 0; i < F->ngrp; i++)
    for (int j = 0; j < F->grp[i].n; j++)
      for (IrInst *in = F->grp[i].old[j]->first, *next; in; in = next) {
        next = in->next;
        if (in->op != IR_CONST || in->bb == ir_blocks[0])
          continue;
        ir_remove(in);
        ir_insert_before(ir_blocks[0]->last, in);
      }
  int from = ir_nvals;
  // 元の CFG から写す（辺を足すだけで、外すのは後。前任の番号が変わらないように）
  for (int i = 0; i < F->ngrp; i++)
    build(F, i);
  ir_dup_range(from, ir_nvals);     // インライン展開の大きさには数えない
  for (int e = 0; e < F->nedge; e++) {
    IrBlock *p = F->edge[e].from, *x = F->seg[F->grp[F->edge[e].group].seg].x;
    if (!p)
      continue;
    ir_remove_edge(p, x);
    p->succ[p->succ[0] == x ? 0 : 1] = F->grp[F->edge[e].group].new[0];
  }
  for (int b = 0; b < ir_nblocks; b++)
    ir_blocks[b]->reachable = false;
  ir_mark_reachable(ir_blocks[0]);
  for (int b = 0; b < ir_nblocks; b++)
    if (!ir_blocks[b]->reachable)
      for (int k = 0; k < ir_blocks[b]->nsucc; k++)
        if (ir_blocks[b]->succ[k]->reachable)
          ir_remove_edge(ir_blocks[b], ir_blocks[b]->succ[k]);
  fix_uses(F, nvals);
  ir_cleanup();
  ir_dominators();
  return true;
}

// 変えたら true（支配木は作り直してある）
bool ir_thread_states(void) {
  bool any = false, tab = false;
  for (int i = 0; i < ir_nrpo && !tab; i++)
    tab = ir_rpo[i]->reachable && ir_rpo[i]->last && ir_rpo[i]->last->op == IR_SWTAB;
  if (!tab || ir_has_labelval)
    return false;
  int n0 = ir_nrpo;
  IrBlock **heads = ir_alloc(sizeof(IrBlock *) * n0);
  memcpy(heads, ir_rpo, sizeof(IrBlock *) * n0);
  for (int i = 0; i < n0; i++) {
    IrBlock *H = heads[i];
    bool loop = false;
    if (!H->reachable)
      continue;
    for (int k = 0; k < H->npreds; k++)
      loop |= ir_dominates(H, H->preds[k]);
    if (!loop)
      continue;
    for (IrInst *s = H->first; s && s->op == IR_PHI; s = s->next) {
      if (s->fp || s->repl)
        continue;
      Fsm *F = ir_alloc(sizeof(Fsm));
      F->H = H;
      F->s = s;
      F->disp = ir_alloc(ir_nblocks);
      find_disp(F, H, 40);
      if (F->ntab && thread_loop(F)) {
        any = true;
        break;
      }
    }
  }
  return any;
}
