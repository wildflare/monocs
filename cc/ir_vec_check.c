// ループのベクトル化: 配列の重なりと、ループの中で変わらない読み出しを、実行のときに確かめる命令

#include "ir_vec_int.h"

// 仲間 i と j の番地の差 D = j - i が、避ける範囲（L < D < H）にあれば no へ。ないとわかっていれば何もしない。
// 必ず重なる順なら false（仲間の中の読み書きは、差が定数なのでここで決まる）
static bool ir_vec_overlap(VecPlan *P, int i, int j, int64_t *lo, int64_t *hi) {
  int64_t W = P->block * P->groups[i].lin.c;    // 1 回に進む量
  *lo = INT64_MAX;
  *hi = INT64_MIN;
  for (int x = 0; x < P->nrefs; x++)
    for (int y = x + 1; y < P->nrefs; y++) {
      VecRef *X = &P->refs[x], *Y = &P->refs[y];    // X は Y より前に出てくる
      if (!X->store && !Y->store)
        continue;
      // 型の違う読み書きも調べる（共用体の u.i[i] と u.f[i - 1] は重なる。型の規則で省けるが、比べ 1 つなので省かない）
      int64_t l;
      if (X->group == i && Y->group == j)
        l = X->off - Y->off;            // 0 < D + Y.off - X.off < W
      else if (X->group == j && Y->group == i)
        l = Y->off - X->off - W;        // 0 < Y.off - D - X.off < W
      else
        continue;
      if (i == j) {
        if (l < 0 && 0 < l + W)
          return false;
        continue;
      }
      *lo = MIN(*lo, l);
      *hi = MAX(*hi, l + W);
    }
  return true;
}

bool ir_vec_static_ok(VecPlan *P) {
  int64_t lo, hi;
  for (int g = 0; g < P->ngroups; g++)
    if (P->groups[g].m == 1 && !ir_vec_overlap(P, g, g, &lo, &hi))
      return false;
  return true;
}

static void ir_vec_require(IrInst *a, IrInst *b, int cond, IrBlock *no) {
  IrInst *c = ir_bin(IR_CMP, a, b);
  c->cond = cond;
  IrBlock *ok = ir_new_block();
  ir_branch(c, ok, no);
  ir_seal(ok);
  ir_cur = ok;
}

// 仲間 g の読み書きが、base からどこまで広がるか（最初の要素の始めと終わり）
void ir_vec_extent(VecPlan *P, int g, int64_t *lo, int64_t *hi, bool *store) {
  *lo = INT64_MAX;
  *hi = INT64_MIN;
  *store = false;
  for (int i = 0; i < P->nrefs; i++)
    if (P->refs[i].group == g) {
      *lo = MIN(*lo, P->refs[i].off);
      *hi = MAX(*hi, P->refs[i].off);
      *store |= P->refs[i].store;
    }
}

// 重なりを実行のときに調べる。n は回数
void ir_vec_check_overlap(VecPlan *P, IrInst **base, IrInst *n, IrBlock *no) {
  for (int i = 0; i < P->ngroups; i++)
    for (int j = i + 1; j < P->ngroups; j++) {
      if (P->groups[i].inner || P->groups[j].inner)
        continue;       // ir_vec_check_nest が調べる
      if (ir_vec_distinct(&P->groups[i].lin, &P->groups[j].lin))
        continue;
      int64_t lo, hi;
      if (P->groups[i].lin.c == P->groups[j].lin.c && P->groups[i].m == 1 && P->groups[j].m == 1 && !P->inner) {
        ir_vec_overlap(P, i, j, &lo, &hi);
        if (lo > hi)
          continue;
        // lo < D < hi なら避ける: (unsigned)(D - lo - 1) < hi - lo - 1
        ir_vec_require(ir_vec_offset(ir_bin(IR_SUB, base[j], base[i]), -lo - 1), ir_const(hi - lo - 1), CC_HS, no);
        continue;
      }
      // 要素の大きさが違うか、飛び飛び（読み書きをまとめるので、順も変わる）: 全体が離れているときだけ。D = j - i で、D + lo_j >= n * c_i + hi_i か、
      // -D + lo_i >= n * c_j + hi_j（番地の差は符号つきで比べられる）
      int64_t li, hi_i, lj, hj;
      bool si, sj;
      ir_vec_extent(P, i, &li, &hi_i, &si);
      ir_vec_extent(P, j, &lj, &hj, &sj);
      if (!si && !sj)
        continue;
      IrInst *d = ir_bin(IR_SUB, base[j], base[i]);
      IrInst *ei = ir_vec_offset(ir_bin(IR_MUL, n, ir_const(P->groups[i].lin.c)), hi_i - lj);
      IrInst *ej = ir_vec_offset(ir_bin(IR_MUL, n, ir_const(P->groups[j].lin.c)), hj - li);
      IrInst *c = ir_bin(IR_CMP, d, ei);
      c->cond = CC_GE;
      IrBlock *ok = ir_new_block(), *other = ir_new_block();
      ir_branch(c, ok, other);
      ir_seal(other);
      ir_cur = other;
      c = ir_bin(IR_CMP, ir_un(IR_NEG, d), ej);
      c->cond = CC_GE;
      ir_branch(c, ok, no);
      ir_seal(ok);
      ir_cur = ok;
    }
}

// 変わらないとみなす読み出しが、書き込みの範囲に入っていないか
void ir_vec_check_invloads(VecPlan *P, IrInst **base, IrInst *n, IrBlock *no) {
  for (int g = 0; g < P->ngroups; g++) {
    int64_t lo = INT64_MAX, hi = INT64_MIN, c = P->groups[g].lin.c;
    for (int i = 0; i < P->nrefs; i++)
      if (P->refs[i].group == g && P->refs[i].store) {
        lo = MIN(lo, P->refs[i].off);
        hi = MAX(hi, P->refs[i].off);
      }
    for (int i = 0; i < P->ninvload && lo <= hi; i++) {
      VecLin l;
      if (ir_vec_lin_addr(P, P->invload[i], &l) && ir_vec_distinct(&l, &P->groups[g].lin))
        continue;
      // 重なる: base + lo - size < 番地 < base + hi + n * c。(unsigned)(番地 - base - lo + size - 1) < 幅
      int size = P->invload[i]->ty->size;
      IrInst *d = ir_bin(IR_SUB, ir_addr(P->invload[i]), base[g]);
      ir_vec_require(ir_vec_offset(d, size - 1 - lo),
                     ir_vec_offset(ir_bin(IR_MUL, n, ir_const(c)), hi - lo + size - 1), CC_HS, no);
    }
  }
}
