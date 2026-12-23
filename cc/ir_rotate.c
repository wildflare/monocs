// 中間表現: 条件がメモリを読むループの反転（2026-12-23）
//
//   P: …; b H                          P: …; H の写し; 条件で B か E
//   H: c = *p; 条件で B か E      →    B: …（本体）
//   B: …（本体）                       L: p = p + 1; H の写し; 条件で B か E
//   L: p = p + 1; b H
//
// while (*p) のような条件は、本体と終わりの処理と同じブロックにないので、読んだ値をすぐ使って待ちになっていた。条件を
// 終わりの処理のブロックに写すと、読み出しを早めに出せる（命令の並べ替え）。b も 1 つ減る。入口の写しは 1 回しか通らない。
// 構文から作るときの反転（ir_loop.c）は、メモリを読まない条件だけ（本体の同じ読み出しを省けなくなるため）。ここは
// 同じ読み出しを省いた後なので、H で読んだ値は、2 つの写しを合流させて（B・E の phi）使える。

#include "ir_int.h"

#define ROT_MAX_OPS 6       // 写す命令の数
#define ROT_MAX_VALS 16     // H で決まる値（phi も）の数
#define ROT_MAX_WORK 400000 // 1 つの関数で、たどり直す命令・ブロックの数の目安

typedef struct {
  IrBlock *H, *P, *L, *B, *E;
  int ip, il;               // H の phi の引数の番号: P から・L から
  int n;
  IrInst *v[ROT_MAX_VALS];  // H で決まる値
  IrInst *p[ROT_MAX_VALS], *l[ROT_MAX_VALS];    // P・L での値
  IrInst *b[ROT_MAX_VALS], *e[ROT_MAX_VALS];    // B・E の phi（使う所があれば作る）
} Rot;

static int rot_index(Rot *R, IrInst *v) {
  if (v && v->bb == R->H)
    for (int i = 0; i < R->n; i++)
      if (R->v[i] == v)
        return i;
  return -1;
}

static bool rot_copy_ok(IrInst *in) {
  if (in->op == IR_LOAD)
    return !in->vol && !in->acq && !in->nargs && !(in->fp && in->fsz == VEC_FSZ);
  return ir_is_pure(in) && in->op != IR_PHI && !in->nargs;
}

// 反転できる形か
static bool rot_match(Rot *R, IrBlock *H) {
  *R = (Rot){.H = H};
  if (!H->reachable || H->npreds != 2 || !H->last || H->last->op != IR_CBR || H->nsucc != 2 || H->succ[0] == H->succ[1])
    return false;
  R->il = ir_dominates(H, H->preds[1]) ? 1 : 0;
  R->ip = 1 - R->il;
  R->L = H->preds[R->il];
  R->P = H->preds[R->ip];
  if (R->L == H || !ir_dominates(H, R->L) || ir_dominates(H, R->P) || R->L->last->op != IR_BR || R->P->last->op != IR_BR)
    return false;
  int k = ir_dominates(H->succ[0], R->L) ? 0 : 1;
  R->B = H->succ[k];
  R->E = H->succ[1 - k];
  if (R->B->npreds != 1 || !ir_dominates(R->B, R->L) || R->E == H || R->B == H || H->jmp_id || R->B->first->op == IR_PHI)
    return false;
  int ops = 0;
  bool load = false;
  for (IrInst *in = H->first; in != H->last; in = in->next) {
    if (R->n == ROT_MAX_VALS || (in->op != IR_PHI && (!rot_copy_ok(in) || ++ops > ROT_MAX_OPS)))
      return false;
    if (in->op == IR_PHI && (in->nargs != 2 || in->repl || (in->fp && in->fsz == VEC_FSZ)))
      return false;
    load |= in->op == IR_LOAD;
    R->v[R->n++] = in;
  }
  return load;
}

// H で決まる値を、U（phi なら、その値が来る前任）で使ってよいか。使えば true で、その場所の phi の並びを返す
static bool rot_place(Rot *R, IrBlock *U, IrInst ***to) {
  if (ir_dominates(R->B, U))
    *to = R->b;
  else if (R->E->npreds == 1 && ir_dominates(R->E, U))
    *to = R->e;
  else
    return false;
  return true;
}

// ループの外・中の、H の値を使う所をたどる。change なら書き換え、そうでなければ、できるかを調べる
static bool rot_uses(Rot *R, bool change) {
  for (int i = 0; i < ir_nrpo; i++) {
    IrBlock *U = ir_rpo[i];
    if (U == R->H)
      continue;
    for (IrInst *in = U->first; in; in = in->next) {
      IrInst **op[3] = {&in->a, &in->b, &in->c};
      for (int k = 0; k < 3 + in->nargs; k++) {
        IrInst **o = k < 3 ? op[k] : &in->args[k - 3];
        int x = rot_index(R, *o);
        if (x < 0)
          continue;
        IrBlock *at = in->op == IR_PHI && k >= 3 ? U->preds[k - 3] : U;
        if (at == R->H)
          continue;         // E の phi の、H から来る値（後で 2 つに分ける）
        IrInst **to;
        if (!rot_place(R, at, &to))
          return false;
        if (!to[x]) {
          IrInst *phi = ir_new(IR_PHI);
          phi->fp = R->v[x]->fp;
          phi->fsz = R->v[x]->fsz;
          phi->size = R->v[x]->size;
          phi->sign = R->v[x]->sign;
          to[x] = phi;
        }
        if (change)
          *o = to[x];
      }
    }
  }
  return true;
}

// H の値 v の、写し（m は P か L での値の並び）での値
static IrInst *rot_map(Rot *R, IrInst **m, IrInst *v) {
  int x = rot_index(R, v);
  return x < 0 ? v : m[x];
}

// H の命令を、bb の終わりの b の前に写し、b を H と同じ条件分岐にする
static void rot_clone(Rot *R, IrBlock *bb, IrInst **m) {
  for (int i = 0; i < R->n; i++) {
    IrInst *in = R->v[i];
    if (in->op == IR_PHI)
      continue;
    IrInst *c = ir_new(in->op);
    int id = c->id;
    *c = *in;
    c->id = id;
    c->a = rot_map(R, m, in->a);
    c->b = rot_map(R, m, in->b);
    c->c = rot_map(R, m, in->c);
    ir_insert_before(bb->last, c);
    m[i] = c;
  }
  bb->last->op = IR_CBR;
  bb->last->a = rot_map(R, m, R->H->last->a);
  bb->succ[0] = R->H->succ[0];
  bb->succ[1] = R->H->succ[1];
  bb->nsucc = 2;
}

// L に写した読み出し ld の番地が、L で足した値（p + 1）なら、足す前の値から [p, #1] で読み、足すのを読み出しの後に回す
// （足し算の結果を待たずに読める。足す前と後の値が同時に要らないように、順を入れ替える）
static void rot_early_load(IrInst *ld) {
  IrInst *add = ld->a;
  if (ld->c || ld->fp_base || !add || add->bb != ld->bb || add->op != IR_ADD || add->fp || add->wform || add->nsw ||
      add->b->op != IR_CONST)
    return;
  int64_t ofs = ld->imm + add->b->imm;
  if (ofs < -256 || ofs > 255)
    return;
  for (IrInst *in = add->next; in != ld; in = in->next) {
    if (in->a == add || in->b == add || in->c == add)
      return;
    for (int k = 0; k < in->nargs; k++)
      if (in->args[k] == add)
        return;
  }
  ld->a = add->a;
  ld->imm = ofs;
  ir_remove(add);
  ir_insert_before(ld->next, add);
}

static void rot_change(Rot *R) {
  IrBlock *H = R->H;
  rot_uses(R, true);
  for (int i = 0; i < R->n; i++)
    if (R->v[i]->op == IR_PHI) {
      R->p[i] = R->v[i]->args[R->ip];
      R->l[i] = R->v[i]->args[R->il];     // L は B に支配されるので、H の値なら B の phi
      int x = rot_index(R, R->l[i]);
      if (x >= 0)
        R->l[i] = R->b[x];
    }
  int from = ir_nvals;
  rot_clone(R, R->P, R->p);
  ir_dup_range(from, ir_nvals);           // インライン展開の大きさには数えない
  rot_clone(R, R->L, R->l);
  for (int i = 0; i < R->n; i++)
    if (R->v[i]->op == IR_LOAD)
      rot_early_load(R->l[i]);

  // B の前任は P と L。E の前任は、H の代わりに P と L
  R->B->preds[0] = R->P;
  ir_add_pred(R->B, R->L);
  int eh = 0;
  while (R->E->preds[eh] != H)
    eh++;
  for (IrInst *in = R->E->first; in; in = in->next)
    if (in->op == IR_PHI) {
      IrInst *v = in->args[eh];
      in->args[eh] = rot_map(R, R->p, v);
      ir_add_arg(in, rot_map(R, R->l, v));
    }
  R->E->preds[eh] = R->P;
  ir_add_pred(R->E, R->L);
  for (int i = 0; i < R->n; i++)
    for (int k = 0; k < 2; k++) {
      IrInst *phi = k ? R->e[i] : R->b[i];
      if (!phi)
        continue;
      ir_add_arg(phi, R->p[i]);
      ir_add_arg(phi, R->l[i]);
      ir_prepend(k ? R->E : R->B, phi);
    }
  H->reachable = false;
  H->npreds = H->nsucc = 0;
  H->first = H->last = NULL;
}

// 反転したものがあれば true（支配木は作り直してある）
bool ir_rotate_mem_loops(void) {
  bool any = false;
  int work = 0;
  for (int i = 0; i < ir_nrpo; i++) {
    IrBlock *H = ir_rpo[i];
    Rot R;
    if (!rot_match(&R, H))
      continue;
    if ((work += ir_nvals + ir_nblocks) > ROT_MAX_WORK)
      break;
    if (!rot_uses(&R, false))
      continue;
    // L の終わりで使う phi の引数も、B の値になる（H の phi の、L から来る引数）
    for (int k = 0; k < R.n; k++)
      if (R.v[k]->op == IR_PHI) {
        int x = rot_index(&R, R.v[k]->args[R.il]);
        if (x >= 0 && !R.b[x]) {
          R.b[x] = ir_new(IR_PHI);
          R.b[x]->fp = R.v[x]->fp;
          R.b[x]->fsz = R.v[x]->fsz;
          R.b[x]->size = R.v[x]->size;
          R.b[x]->sign = R.v[x]->sign;
        }
      }
    rot_change(&R);
    ir_dominators();
    any = true;
    i = -1;       // 並びが変わったので、頭から（反転したループは、もう合わない）
  }
  return any;
}
