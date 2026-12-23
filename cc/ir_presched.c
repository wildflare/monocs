// 中間表現: レジスタを割り当てる前の並べ替え（浮動小数点。2026-12-23）
//
// 命令の並べ替え（sched_*.c）はレジスタを割り当てた後なので、同じレジスタの使い回しに縛られ、読み書きする番地も土台の
// レジスタでしか比べられない。待ちの長い浮動小数点の計算（足し算 4、積和 8、割り算・平方根 22 サイクル）では、その間に
// 入れられる仕事が残っていても動かせず、待ちがそのまま積もっていた（nbody の平方根の間の掛け算、fft の re と im）。
// そこで、ループの中の浮動小数点の計算があるブロックだけ、割り当ての前に、値の依存とメモリの重なり（ir_may_alias）だけを
// 守って並べ替える。同時に生きる値が多くなりすぎないよう数え、上限に近ければ、減らすものから出す。
// 同じ模型で数えて速くならなければ、元の順のまま。細かい詰めは、今までどおり割り当ての後の並べ替えがする。

#include "ir_int.h"

#define PS_MAX 96         // 1 回に並べ替える命令の数
#define PS_WORDS 2
#define PS_MIN_COLD 4     // ループの外で並べ替える、小数の計算の数
#define PS_FP_LIVE 17     // 同時に生きる浮動小数点の値の上限（割り当てられるのは 21 個。v8〜v15 は退避が要る）
#define PS_INT_LIVE 14

typedef enum { PP_NONE, PP_ALU, PP_LS, PP_FP, PP_FMA, PP_FDIV } PsPipe;

typedef struct {
  IrInst *in;
  uint8_t lat;            // 結果ができるまで
  uint8_t pipe;
  int height;             // 終わりまでの長さ
  uint64_t preds[PS_WORDS];
} PsNode;

typedef struct {
  PsNode n[PS_MAX];
  int cnt;
  int8_t dep[PS_MAX][PS_MAX];   // i の後、j を出せるまで（依存がなければ -1）
  int *idx;                     // 値の番号 → 今の並びの中の番号 + 1
  int *left;                    // 値の番号 → この並びに残っている、使う所の数
} PreSched;

// 動かさない命令（呼び出し・まとまりで出すもの・volatile など。並びはここで切る）
static bool ps_fixed(IrInst *in) {
  switch (in->op) {
  case IR_ADD: case IR_SUB: case IR_MUL: case IR_AND: case IR_OR: case IR_XOR: case IR_SHL: case IR_SHR: case IR_SAR:
  case IR_NEG: case IR_NOT: case IR_MULH: case IR_ROR: case IR_MADD: case IR_MSUB: case IR_BSWAP: case IR_EXT:
  case IR_CONST: case IR_FCONST: case IR_LADDR: case IR_GADDR: case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV:
  case IR_FMADD: case IR_FMSUB: case IR_FNMSUB: case IR_FNEG: case IR_FABS: case IR_I2F: case IR_F2I: case IR_F2F:
    return in->fp && in->fsz == VEC_FSZ;
  case IR_LOAD: case IR_STORE:
    return in->vol || in->acq || (in->fp && in->fsz == VEC_FSZ) || in->size > 8;
  case IR_FSQRT:
    return !in->sqrt_nonneg;
  default:
    return true;
  }
}

static bool ps_is_fp_arith(IrInst *in) {
  return in->op == IR_FADD || in->op == IR_FSUB || in->op == IR_FMUL || in->op == IR_FDIV || in->op == IR_FMADD ||
         in->op == IR_FMSUB || in->op == IR_FNMSUB || in->op == IR_FSQRT;
}

// 遅れと出し口（sched_model.c の頭の表と同じ値）
static void ps_model(PsNode *n) {
  IrInst *in = n->in;
  n->lat = 1;
  n->pipe = PP_ALU;
  switch (in->op) {
  case IR_CONST: case IR_FCONST: case IR_LADDR:     // 多くは命令の中に入るか、ループの外にある
    n->lat = 0;
    n->pipe = PP_NONE;
    break;
  case IR_LOAD:
    n->lat = in->fp ? 3 : 2;
    n->pipe = PP_LS;
    break;
  case IR_STORE:
    n->pipe = PP_LS;
    break;
  case IR_MUL: case IR_MULH: case IR_MADD: case IR_MSUB:
    n->lat = 3;
    break;
  case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FNEG: case IR_FABS: case IR_I2F: case IR_F2I: case IR_F2F:
    n->lat = 4;
    n->pipe = PP_FP;
    break;
  case IR_FMADD: case IR_FMSUB: case IR_FNMSUB:
    n->lat = 8;
    n->pipe = PP_FMA;
    break;
  case IR_FDIV: case IR_FSQRT:
    n->lat = in->fsz == 8 ? 22 : 13;
    n->pipe = PP_FDIV;
    break;
  default:
    break;
  }
}

static IrInst *ps_operand(IrInst *in, int k) {
  if (k == 0)
    return (in->op == IR_LOAD || in->op == IR_STORE) && in->fp_base ? NULL : in->a;
  return k == 1 ? in->b : k == 2 ? in->c : k - 3 < in->nargs ? in->args[k - 3] : NULL;
}

static int ps_noperands(IrInst *in) { return 3 + in->nargs; }

static void ps_edge(PreSched *P, int i, int j, int lat) {
  if (lat > P->dep[i][j])
    P->dep[i][j] = (int8_t)lat;
  P->n[j].preds[i / 64] |= 1ULL << (i % 64);
}

// x の値を j が使うまでの遅れ
static int ps_latency(const PsNode *x, const PsNode *j) {
  IrInst *u = j->in;
  if (j->pipe == PP_FMA && u->c == x->in && u->a != x->in && u->b != x->in)
    return x->lat > 4 ? x->lat - 4 : 1;     // 積和の足す側は遅くてよい
  if (j->pipe == PP_LS && (u->a == x->in || u->c == x->in) && x->lat)
    return x->lat + 1;                      // 番地は 1 サイクル早く要る
  return x->lat;
}

typedef struct {
  int cyc, slots, fp, ls, div;
} PsClock;

static bool ps_fits(const PsClock *c, int pipe) {
  if (pipe == PP_NONE)
    return true;
  if (c->slots >= 2)
    return false;
  switch (pipe) {
  case PP_LS: return c->ls <= c->cyc;
  case PP_FP: return c->fp < 2;
  case PP_FMA: return c->fp == 0;
  case PP_FDIV: return c->fp < 2 && c->div <= c->cyc;
  }
  return true;
}

static void ps_tick(PsClock *c) {
  c->cyc++;
  c->slots = c->fp = 0;
}

static void ps_issue(PsClock *c, const PsNode *n) {
  if (n->pipe == PP_NONE)
    return;
  c->slots++;
  if (n->pipe == PP_LS)
    c->ls = c->cyc + 1;
  else if (n->pipe == PP_FP)
    c->fp++;
  else if (n->pipe == PP_FMA)
    c->fp = 2;
  else if (n->pipe == PP_FDIV) {
    c->fp++;
    c->div = c->cyc + n->lat - 3;
  }
}

// order の順に出したときの、終わりまでのサイクル数
static int ps_simulate(PreSched *P, const int *order) {
  PsClock c = {0};
  int ready[PS_MAX] = {0}, end = 0;
  for (int k = 0; k < P->cnt; k++) {
    int i = order[k];
    while (c.cyc < ready[i] || !ps_fits(&c, P->n[i].pipe))
      ps_tick(&c);
    ps_issue(&c, &P->n[i]);
    for (int j = 0; j < P->cnt; j++)
      if (P->dep[i][j] >= 0 && c.cyc + P->dep[i][j] > ready[j])
        ready[j] = c.cyc + P->dep[i][j];
    if (c.cyc + P->n[i].lat > end)
      end = c.cyc + P->n[i].lat;
  }
  return end;
}

static bool ps_counts(IrInst *v) { return v && v->op != IR_CONST && v->op != IR_LADDR && v->op != IR_UNDEF; }

// i を出すと、生きている値がいくつ増えるか（fp・整数）
static void ps_pressure(PreSched *P, int i, int *fp, int *gp) {
  IrInst *in = P->n[i].in;
  *fp = *gp = 0;
  if (in->op != IR_STORE && ps_counts(in))
    *(in->fp ? fp : gp) += 1;
  int no = ps_noperands(in);
  for (int k = 0; k < no; k++) {
    IrInst *v = ps_operand(in, k);
    if (!ps_counts(v))
      continue;
    int n = 0;
    bool first = true;
    for (int m = 0; m < no; m++)
      if (ps_operand(in, m) == v) {
        n++;
        first &= m >= k;
      }
    if (first && P->left[v->id] == n)
      *(v->fp ? fp : gp) -= 1;
  }
}

static void ps_list(PreSched *P, int *order, int live_fp, int live_gp) {
  PsClock c = {0};
  int ready[PS_MAX] = {0};
  uint64_t done[PS_WORDS] = {0};
  for (int k = 0; k < P->cnt; k++) {
    for (;;) {
      int best = -1, wait = -1;
      bool tight = live_fp >= PS_FP_LIVE || live_gp >= PS_INT_LIVE;
      int bestgain = 0;
      for (int i = 0; i < P->cnt; i++) {
        PsNode *n = &P->n[i];
        if (done[i / 64] >> (i % 64) & 1 || (n->preds[0] & ~done[0]) || (n->preds[1] & ~done[1]))
          continue;
        int gain = 0;
        if (tight) {      // 生きている値が多い: 減らすものから。待ってでも、増やすものは後にする
          int f, g;
          ps_pressure(P, i, &f, &g);
          gain = (live_fp >= PS_FP_LIVE ? f : 0) + (live_gp >= PS_INT_LIVE ? g : 0);
          if (wait < 0 || gain < bestgain) {
            wait = i;
            bestgain = gain;
          }
          continue;
        }
        if (ready[i] > c.cyc || !ps_fits(&c, n->pipe))
          continue;
        if (best < 0 || n->height > P->n[best].height)
          best = i;
      }
      if (tight) {
        best = wait;
        while (ready[best] > c.cyc || !ps_fits(&c, P->n[best].pipe))
          ps_tick(&c);
      }
      if (best < 0) {
        ps_tick(&c);
        continue;
      }
      int f, g;
      ps_pressure(P, best, &f, &g);
      live_fp += f;
      live_gp += g;
      IrInst *in = P->n[best].in;
      for (int m = 0; m < ps_noperands(in); m++) {
        IrInst *v = ps_operand(in, m);
        if (v)
          P->left[v->id]--;
      }
      order[k] = best;
      done[best / 64] |= 1ULL << (best % 64);
      ps_issue(&c, &P->n[best]);
      for (int j = 0; j < P->cnt; j++)
        if (P->dep[best][j] >= 0 && c.cyc + P->dep[best][j] > ready[j])
          ready[j] = c.cyc + P->dep[best][j];
      break;
    }
  }
}

// first から cnt 個（動かしてよいものだけ）を並べ替える。next はその後ろの命令
static void ps_region(PreSched *P, IrBlock *bb, IrInst *first, IrInst *next) {
  int nfp = 0;
  for (int i = 0; i < P->cnt; i++)
    nfp += ps_is_fp_arith(P->n[i].in);
  if (nfp < 2 || P->cnt < 4)
    return;
  int cnt = P->cnt;
  for (int i = 0; i < cnt; i++) {
    ps_model(&P->n[i]);
    memset(P->dep[i], -1, cnt);
    P->n[i].preds[0] = P->n[i].preds[1] = 0;
    P->idx[P->n[i].in->id] = i + 1;
  }
  int live_fp = 0, live_gp = 0;
  for (int j = 0; j < cnt; j++) {
    IrInst *in = P->n[j].in;
    for (int k = 0; k < ps_noperands(in); k++) {
      IrInst *v = ps_operand(in, k);
      if (!v)
        continue;
      int i = P->idx[v->id] - 1;
      if (i >= 0 && i < j)
        ps_edge(P, i, j, ps_latency(&P->n[i], &P->n[j]));
      if (P->left[v->id]++ == 0 && i < 0 && ps_counts(v))
        *(v->fp ? &live_fp : &live_gp) += 1;
    }
    if (in->op == IR_LOAD || in->op == IR_STORE)
      for (int i = 0; i < j; i++) {
        IrInst *m = P->n[i].in;
        if ((m->op == IR_STORE || (m->op == IR_LOAD && in->op == IR_STORE)) && ir_may_alias(m, in))
          ps_edge(P, i, j, m->op == IR_STORE && in->op == IR_LOAD ? 1 : 0);
      }
  }
  // 並びの外でも使う値は、ここでは終わらない（left を 1 つ多く数える）。合流へ写す値（ループの変数の次の値）は、前の値を
  // 使い終わってから作る（同じレジスタに置けるように）
  for (int i = 0; i < cnt; i++) {
    IrInst *v = P->n[i].in;
    if (P->left[v->id] < v->uses)
      P->left[v->id] += v->uses;
  }
  for (IrInst *cp = next; cp; cp = cp->next) {
    if (cp->op != IR_COPY || !cp->b || !cp->a)
      continue;
    int d = P->idx[cp->a->id] - 1;
    for (int u = 0; d >= 0 && u < d; u++)
      for (int k = 0; k < ps_noperands(P->n[u].in); k++)
        if (ps_operand(P->n[u].in, k) == cp->b)
          ps_edge(P, u, d, 0);
  }
  for (int i = cnt - 1; i >= 0; i--) {
    int h = P->n[i].lat;
    for (int j = i + 1; j < cnt; j++)
      if (P->dep[i][j] >= 0 && P->dep[i][j] + P->n[j].height > h)
        h = P->dep[i][j] + P->n[j].height;
    P->n[i].height = h;
  }
  // 外で決まる値は、全部の使う所がこの並びの中とは限らないので、減らさない
  for (int j = 0; j < cnt; j++)
    for (int k = 0; k < ps_noperands(P->n[j].in); k++) {
      IrInst *v = ps_operand(P->n[j].in, k);
      if (v && !P->idx[v->id])
        P->left[v->id] = 1 << 20;
    }
  int order[PS_MAX], orig[PS_MAX];
  for (int i = 0; i < cnt; i++)
    orig[i] = i;
  ps_list(P, order, live_fp, live_gp);
  if (ps_simulate(P, order) < ps_simulate(P, orig)) {
    IrInst *prev = first->prev;
    for (int k = 0; k < cnt; k++) {
      IrInst *in = P->n[order[k]].in;
      in->prev = prev;
      if (prev)
        prev->next = in;
      else
        bb->first = in;
      prev = in;
    }
    prev->next = next;
    if (next)
      next->prev = prev;
    else
      bb->last = prev;
  }
  for (int j = 0; j < cnt; j++) {
    IrInst *in = P->n[j].in;
    P->idx[in->id] = 0;
    P->left[in->id] = 0;
    for (int k = 0; k < ps_noperands(in); k++) {
      IrInst *v = ps_operand(in, k);
      if (v)
        P->left[v->id] = 0;
    }
  }
}

// ループの外でも並べ替えるブロックか: 小数の計算が続くもの（ループを持たない小さな関数の中など。2026-12-23。前はループの中
// だけで、呼ばれるたびに待ちが積もっていた）
bool ir_fp_block(IrBlock *bb) {
  int nfp = 0;
  for (IrInst *in = bb->first; in; in = in->next)
    if (in->fp && ps_is_fp_arith(in) && ++nfp == PS_MIN_COLD)
      return true;
  return false;
}

#define HJ_REGION 12      // if の中のブロックの数の上限

// 合流 J の前の if の中（J の直接の支配ブロック D から J まで）のブロックを集める。J を必ず通り、ループがなければその数、
// そうでなければ -1
static int hj_region(IrBlock *D, IrBlock *J, IrBlock **r) {
  int n = 0;
  for (int i = -1; i < n; i++) {
    IrBlock *b = i < 0 ? D : r[i];
    if (b->nsucc == 0 || (i < 0 && b->last->op != IR_CBR))
      return -1;            // 途中で抜ける
    for (int k = 0; k < b->nsucc; k++) {
      IrBlock *s = b->succ[k];
      if (s == J)
        continue;
      if (s->rpo <= b->rpo || !ir_dominates(D, s) || s->rpo > J->rpo)
        return -1;
      bool seen = false;
      for (int m = 0; m < n && !seen; m++)
        seen = r[m] == s;
      if (seen)
        continue;
      if (n == HJ_REGION)
        return -1;
      r[n++] = s;
    }
  }
  return n;
}

// 丸めモードを変えうるもの（fesetround の呼び出しなど）。小数の計算は、これをまたいで動かさない
static bool hj_barrier(IrInst *in) { return in->op == IR_CALL || in->op == IR_ASM || in->op == IR_ASMOUT; }

// 読み出し ld が、if の中（と、合流の頭からそこまで）の書き込みの前でも同じ値か
static bool hj_load_ok(IrInst *ld, IrBlock **r, int n, IrBlock *J) {
  if (ld->vol || ld->acq || (ld->fp && ld->fsz == VEC_FSZ))
    return false;
  for (int i = 0; i <= n; i++)
    for (IrInst *in = (i < n ? r[i] : J)->first; in && in != ld; in = in->next)
      switch (in->op) {
      case IR_STORE:
        if (ir_may_alias(in, ld))
          return false;
        break;
      case IR_CALL: case IR_MEMZERO: case IR_MEMCPY: case IR_VST: case IR_ASM: case IR_ASMOUT:
      case IR_PARAM_STRUCT: case IR_CAS: case IR_XCHG:
        return false;
      case IR_LOAD:
        if (in->acq)
          return false;
        break;
      default:
        break;
      }
  return true;
}

// if の合流の後で必ず通る小数の計算を、if の前に寄せる（2026-12-23）:
//   A の計算; if (a > 0) { … } B の計算; if (b > 0) { … }   →   A と B の計算; if (a > 0) { … } if (b > 0) { … }
// 小数の計算は待ちが長い（1 つ 4 サイクル）ので、別々の計算を重ねると待ちが埋まる。必ず通る計算だけなので、余分にはならない。
// 開いたループの、4 つの球との当たりの判定など。寄せるのは、両方のブロックに小数の計算が続くときだけ
#define HJ_MAX 88         // 寄せた後のブロックの大きさ（1 回に並べ替えられる数まで）
void ir_hoist_joins(void) {
  for (int i = ir_nrpo - 1; i > 0; i--) {
    IrBlock *J = ir_rpo[i], *D = J->idom, *r[HJ_REGION];
    if (J->npreds < 2 || !D || D == J || !D->last || D->last->op != IR_CBR || !ir_fp_block(J) || !ir_fp_block(D))
      continue;
    int n = hj_region(D, J, r);
    for (int k = 0; k < n; k++)
      for (IrInst *in = r[k]->first; in && n > 0; in = in->next)
        if (hj_barrier(in))
          n = -1;
    if (n < 0)
      continue;
    int size = 0;
    bool moved = false;
    for (IrInst *in = D->first; in; in = in->next)
      size++;
    for (IrInst *in = J->first, *next; in && size < HJ_MAX; in = next) {
      next = in->next;
      if (in->op == IR_PHI)
        continue;
      if (hj_barrier(in))
        break;
      if (in == J->last || ps_fixed(in) || in->op == IR_STORE || (in->op == IR_LOAD && !hj_load_ok(in, r, n, J)))
        continue;
      bool ok = true;
      for (int k = 0; k < ps_noperands(in) && ok; k++) {
        IrInst *v = ps_operand(in, k);
        ok = !v || (v->bb != J && ir_dominates(v->bb, D));
      }
      if (!ok)
        continue;
      ir_remove(in);
      ir_insert_before(D->last, in);
      size++;
      moved = true;
    }
    // 分岐を決める比較は、分岐のすぐ前に（離れると、フラグをほかの命令が壊さないよう cset と cbz に分かれる）
    IrInst *c = D->last->a;
    if (!moved || c->bb != D || (c->op != IR_FCMP && c->op != IR_CMP))
      continue;
    bool used = false;
    for (IrInst *in = c->next; in != D->last && !used; in = in->next)
      for (int k = 0; k < ps_noperands(in) && !used; k++)
        used = ps_operand(in, k) == c;
    if (!used) {
      ir_remove(c);
      ir_insert_before(D->last, c);
    }
  }
}

void ir_presched(void) {
  bool *hot = ir_hot_blocks();
  PreSched *P = NULL;
  for (int b = 0; b < ir_norder; b++) {
    IrBlock *bb = ir_order[b];
    if (!(hot && hot[b]) && !ir_fp_block(bb))
      continue;
    int nfp = 0;
    for (IrInst *in = bb->first; in; in = in->next)
      nfp += ps_is_fp_arith(in);
    if (nfp < 2)
      continue;
    if (!P) {
      P = ir_alloc(sizeof(PreSched));
      P->idx = ir_alloc(sizeof(int) * (ir_nvals + 1));
      P->left = ir_alloc(sizeof(int) * (ir_nvals + 1));
    }
    IrInst *first = NULL;
    P->cnt = 0;
    for (IrInst *in = bb->first, *next; in; in = next) {
      next = in->next;
      if (ps_fixed(in)) {
        if (first)
          ps_region(P, bb, first, in);
        first = NULL;
        P->cnt = 0;
        continue;
      }
      if (!first)
        first = in;
      P->n[P->cnt++].in = in;
      if (P->cnt == PS_MAX) {
        ps_region(P, bb, first, next);
        first = NULL;
        P->cnt = 0;
      }
    }
    if (first)
      ps_region(P, bb, first, NULL);
  }
}
