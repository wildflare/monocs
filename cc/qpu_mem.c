// OpenMP の target を GPU に: 配列の読み書き（DMA・TMU・ばらばらの番地）

#include "qpu_int.h"

// 添字の 1 次式: lane[0]・lane[1] の係数、Y * W の数、定数、外の変数の項
typedef struct {
  int64_t lane[2], yw, c0;
  int nv;
  Node *var[4];
  int64_t vc[4];
  bool bad;
} QLin;

static void qg_lin(QGen *g, Node *n, int64_t mul, QLin *L) {
  if (L->bad)
    return;
  add_type(n);
  n = qg_strip_int_casts(n);
  int64_t v;
  if (!is_integer(n->ty)) {
    L->bad = true;
    return;
  }
  if (is_const_expr(n, &v)) {
    L->c0 += mul * v;
    return;
  }
  switch (n->kind) {
  case ND_VAR: {
    int d = qg_lane(g, n->m.var);
    if (d >= 0) {
      L->lane[d] += mul;
      return;
    }
    if (qg_is_body_local(g, n->m.var) || !qg_is_i32(n->m.var->ty) || qg_red_index(g, n) >= 0 || qg_is_priv(g, n))
      break;
    for (int k = 0; k < L->nv; k++)
      if (L->var[k]->m.var == n->m.var) {
        L->vc[k] += mul;
        return;
      }
    if (L->nv == 4)
      break;
    L->var[L->nv] = n;
    L->vc[L->nv++] = mul;
    return;
  }
  case ND_ADD:
    qg_lin(g, n->m.lhs, mul, L);
    qg_lin(g, n->m.rhs, mul, L);
    return;
  case ND_SUB:
    qg_lin(g, n->m.lhs, mul, L);
    qg_lin(g, n->m.rhs, -mul, L);
    return;
  case ND_NEG:
    qg_lin(g, n->m.lhs, -mul, L);
    return;
  case ND_MUL: {
    if (is_const_expr(n->m.rhs, &v)) {
      qg_lin(g, n->m.lhs, mul * v, L);
      return;
    }
    if (is_const_expr(n->m.lhs, &v)) {
      qg_lin(g, n->m.rhs, mul * v, L);
      return;
    }
    // Y * W（W は collapse(2) の内側の数）
    Node *a = qg_strip_int_casts(n->m.lhs), *b = qg_strip_int_casts(n->m.rhs);
    if (g->dims == 2 && a->kind == ND_VAR && a->m.var == g->lane[0] && qg_same(b, g->wnode)) {
      L->yw += mul;
      return;
    }
    if (g->dims == 2 && b->kind == ND_VAR && b->m.var == g->lane[0] && qg_same(a, g->wnode)) {
      L->yw += mul;
      return;
    }
    break;
  }
  default:
    break;
  }
  L->bad = true;
}

// P[添字] の番地（ND_ADD(P, 添字 * 4)）なら流れの番号、そうでなければ -1
int qg_index(QGen *g, Node *addr, Type *elem) {
  if (!(qg_is_f32(elem) || qg_is_i32(elem)))
    return qg_fail(g, "the GPU reads and writes only 4-byte float, int and unsigned elements"), -1;
  if (addr->kind != ND_ADD)
    return qg_fail(g, QG_INDEX_MSG), -1;
  Node *base = addr->m.lhs, *ofs = addr->m.rhs;
  add_type(base);
  add_type(ofs);
  if (base->ty->kind != TY_PTR && base->ty->kind != TY_ARRAY) {
    Node *t = base;
    base = ofs;
    ofs = t;
  }
  while (base->kind == ND_CAST && base->ty->kind == TY_PTR && base->m.lhs->ty->kind == TY_ARRAY)
    base = base->m.lhs;
  int64_t scale = 0;
  if (ofs->kind == ND_MUL && is_const_expr(ofs->m.rhs, &scale))
    ofs = ofs->m.lhs;
  else if (ofs->kind == ND_MUL && is_const_expr(ofs->m.lhs, &scale))
    ofs = ofs->m.rhs;
  else
    scale = 1;
  if (base->kind != ND_VAR || qg_is_body_local(g, base->m.var) || qg_lane(g, base->m.var) >= 0 || scale != 4 ||
      !(base->ty->kind == TY_PTR || base->ty->kind == TY_ARRAY))
    return qg_fail(g, QG_INDEX_MSG), -1;
  QLin L = {0};
  qg_lin(g, ofs, 1, &L);
  // 16 の要素で続いた番地: 1 次元は I の係数 1、collapse(2) は X の係数 1 で Y の係数が W
  bool ok = !L.bad;
  if (ok && g->dims == 1)
    ok = L.lane[0] == 1 && L.yw == 0;
  if (ok && g->dims == 2) {
    int64_t wv;
    if (is_const_expr(g->wnode, &wv))
      ok = L.lane[1] == 1 && L.lane[0] + L.yw * wv == wv;
    else
      ok = L.lane[1] == 1 && L.lane[0] == 0 && L.yw == 1;
  }
  if (!ok)
    return qg_fail(g, QG_INDEX_MSG), -1;
  OmpStr k = {0};
  omp_addf(&k, "(void *)((%.*s) + (%lldLL", base->tok->len, base->tok->loc, (long long)L.c0);
  for (int t = 0; t < L.nv; t++)
    omp_addf(&k, " + (%lldLL) * (%.*s)", (long long)L.vc[t], L.var[t]->tok->len, L.var[t]->tok->loc);
  omp_add(&k, "))");
  for (int j = 0; j < g->narr; j++)
    if (!strcmp(g->arr_key[j], k.p)) {
      free(k.p);
      return j;
    }
  if (g->narr == QG_MAX_ARR) {
    free(k.p);
    return qg_fail(g, "too many arrays"), -1;
  }
  int j = g->narr++;
  g->arr_key[j] = k.p;
  g->arr_reg[j] = qg_alloc(g, 0);
  g->arr_val[j] = -1;
  return g->arr_reg[j] < 0 ? -1 : j;
}

// 道が合わさるところ: 読んだ配列の値は使わない（片方の道でしか読んでいないかもしれない）
void qg_forget_arrays(QGen *g) {
  for (int k = 0; k < g->narr; k++) {
    if (g->pass2 && g->arr_ro[k])
      continue;           // 読むだけの配列の値は、塊の始めに受け取ったもの
    int r = g->arr_val[k];
    if (r >= 0 && g->owner[r] == OWN_CACHE) {
      g->owner[r] = OWN_TEMP;      // 今の文が使い終わったら返す
      if (g->ntemps < QG_MAX_TEMP)
        g->temps[g->ntemps++] = r;
    }
    g->arr_val[k] = -1;
  }
}

int qg_load(QGen *g, int j) {
  g->arr_loaded[j] = true;
  if (g->arr_val[j] >= 0)
    return g->arr_val[j];
  int dst = qg_alloc_own(g, -1, OWN_CACHE);
  if (dst < 0)
    return -1;
  g->nmem++;
  char line[64];
  int s;
  if (g->stored)
    qg_raw(g, "mov -, vw_wait");      // 書き出しが終わってから読む（同じ番地かもしれない）
  snprintf(line, sizeof line, "mov vr_setup, %s", qg_name(s = g->setup_dmald));
  qg_line(g, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vr_addr, %s", qg_name(s = g->arr_reg[j]));
  qg_line(g, line, -1, &s, 1);
  qg_raw(g, "mov -, vr_wait");
  snprintf(line, sizeof line, "mov vr_setup, %s", qg_name(s = g->setup_vpmrd));
  qg_line(g, line, -1, &s, 1);
  qg_raw(g, "nop");
  qg_raw(g, "nop");
  qg_raw(g, "nop");
  snprintf(line, sizeof line, "mov %s, vpm", qg_name(dst));
  qg_line(g, line, dst, NULL, 0);
  g->arr_val[j] = dst;
  return dst;
}

// ばらばらの番地の P[添字]（添字は要素ごとに違ってよい int）の P を表（読むなら gather、書くなら scatter）に足し、
// 番号を返す（*ofs に添字）。P は外の配列か、map(P[lo:len]) を付けたポインタ（GPU に渡す前後に、ARM のキャッシュを
// その範囲で書き出す）
static int qg_scat_entry(QGen *g, Node *addr, Type *elem, bool write, Node **ofs_out) {
  if (!(qg_is_f32(elem) || qg_is_i32(elem)) || addr->kind != ND_ADD)
    return qg_fail(g, QG_INDEX_MSG), -1;
  Node *base = addr->m.lhs, *ofs = addr->m.rhs;
  add_type(base);
  add_type(ofs);
  if (base->ty->kind != TY_PTR && base->ty->kind != TY_ARRAY) {
    Node *t = base;
    base = ofs;
    ofs = t;
  }
  while (base->kind == ND_CAST && base->ty->kind == TY_PTR && base->m.lhs->ty->kind == TY_ARRAY)
    base = base->m.lhs;
  int64_t scale = 0;
  if (ofs->kind == ND_MUL && is_const_expr(ofs->m.rhs, &scale))
    ofs = ofs->m.lhs;
  else if (ofs->kind == ND_MUL && is_const_expr(ofs->m.lhs, &scale))
    ofs = ofs->m.rhs;
  ofs = qg_strip_int_casts(ofs);
  if (base->kind != ND_VAR || qg_is_body_local(g, base->m.var) || qg_lane(g, base->m.var) >= 0 || scale != 4 ||
      !qg_is_i32(ofs->ty))
    return qg_fail(g, QG_INDEX_MSG), -1;
  Obj *v = base->m.var;
  int *n = write ? &g->nsct : &g->ngat, max = write ? QG_MAX_SCT : QG_MAX_GAT;
  Obj **objs = write ? g->sct_obj : g->gat_obj;
  int *regs = write ? g->sct_reg : g->gat_reg;
  char **args = write ? g->sct_args : g->gat_args;
  int k = 0;
  while (k < *n && objs[k] != v)
    k++;
  if (k == *n) {
    if (k == max)
      return qg_fail(g, write ? "too many arrays written at scattered indexes" : "too many arrays read at scattered indexes"),
             -1;
    Token *nt = base->tok;
    OmpStr a = {0};
    if (v->ty->kind == TY_ARRAY) {
      omp_addf(&a, "(void *)(%.*s), (void *)(%.*s), (void *)(unsigned long)sizeof(%.*s)", nt->len, nt->loc, nt->len,
               nt->loc, nt->len, nt->loc);
    } else {
      int m = -1;
      for (int t = 0; g->cl && t < g->cl->nmap; t++)
        if (g->cl->map_len[t] && g->cl->map_name[t]->len == nt->len && !memcmp(g->cl->map_name[t]->loc, nt->loc, nt->len))
          m = t;
      if (m < 0)
        return qg_fail(g, write ? "writing a pointer at scattered indexes needs map(tofrom: P[0:n]) (the GPU must know the range)"
                                : "reading a pointer at scattered indexes needs map(to: P[0:n]) (the GPU must know the range)"),
               -1;
      omp_addf(&a, "(void *)(%.*s), (void *)((%.*s) + (%s)), (void *)(unsigned long)((%s) * sizeof(*(%.*s)))", nt->len,
               nt->loc, nt->len, nt->loc, g->cl->map_lo[m], g->cl->map_len[m], nt->len, nt->loc);
    }
    objs[k] = v;
    args[k] = a.p;
    regs[k] = qg_alloc(g, 1);
    (*n)++;
    if (regs[k] < 0)
      return -1;
  }
  *ofs_out = ofs;
  return k;
}

// ばらばらの番地からの読み出し P[添字]。TMU で 16 の要素の番地を一度に読む
int qg_gather(QGen *g, Node *addr, Type *elem, int cur) {
  Node *ofs;
  int k = qg_scat_entry(g, addr, elem, false, &ofs);
  if (k < 0)
    return -1;
  int ii = qg_expr(g, ofs, cur);
  int idx = qg_temp(g);
  if (ii < 0 || idx < 0)
    return -1;
  qg_op(g, "mov", idx, ii, -1);
  qg_consume(g, ii);
  if (cur != QG_ALL) {           // 動いていない要素は 0 番目を読む（でたらめな番地を読まない）
    qg_flags_of(g, cur);
    qg_op2(g, "mov", ".ifz", false, idx, QG_IMM + 0, -1);
  }
  qg_op(g, "shl", idx, idx, QG_IMM + 2);
  qg_op(g, "add", idx, idx, g->gat_reg[k]);
  char line[64];
  snprintf(line, sizeof line, "mov tmu0_s, %s", qg_name(idx));
  qg_line(g, line, -1, &idx, 1);
  qg_consume(g, idx);
  qg_raw(g, "nop ; ldtmu0");
  int dst = qg_temp(g);
  if (dst < 0)
    return -1;
  snprintf(line, sizeof line, "mov %s, r4", qg_name(dst));
  qg_line(g, line, dst, NULL, 0);
  g->nmem++;
  return dst;
}

int qg_scatter(QGen *g, Node *addr, Type *elem, int v, int cur) {
  Node *ofs;
  int k = qg_scat_entry(g, addr, elem, true, &ofs);
  if (k < 0 || v < 0)
    return -1;
  if (g->dummy_reg < 0) {
    g->dummy_reg = qg_alloc(g, 1);
    g->sct_setup_reg = qg_alloc(g, 1);
    g->sct_su_reg = qg_alloc(g, 0);
    g->sct_rot_reg = qg_alloc(g, -1);
    if (g->sct_rot_reg < 0)
      return -1;
  }
  int ii = qg_expr(g, ofs, cur);
  int ad = qg_temp(g), rot = g->sct_rot_reg, su = g->sct_su_reg;
  if (ii < 0 || ad < 0)
    return -1;
  qg_op(g, "shl", ad, ii, QG_IMM + 2);
  qg_consume(g, ii);
  qg_op(g, "add", ad, ad, g->sct_reg[k]);
  if (cur != QG_ALL) {
    qg_flags_of(g, cur);
    qg_op2(g, "mov", ".ifz", false, ad, g->dummy_reg, -1);
  }
  char line[64];
  int s;
  qg_raw(g, "mov -, vw_wait");
  snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_vpmwr));
  qg_line(g, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vpm, %s", qg_name(v));
  qg_line(g, line, -1, &v, 1);
  snprintf(line, sizeof line, "mov r0, %s", qg_name(ad));
  qg_line(g, line, QG_ACC, &ad, 1);
  // 16 の番地が 4 バイトずつ続いて上がっていれば（P[k[i]] の k が並んでいるときなど）、16 語を 1 回の DMA で書く
  char fast[24], done[24];
  qg_newlabel(g, fast, sizeof fast, "sct_run");
  qg_newlabel(g, done, sizeof done, "sct_done");
  int t = qg_temp(g);
  if (t < 0)
    return -1;
  qg_raw(g, "mov r5rep, r0");
  snprintf(line, sizeof line, "shl %s, elem_num, 2", qg_name(t));
  qg_line(g, line, t, NULL, 0);
  snprintf(line, sizeof line, "add %s, %s, r5", qg_name(t), qg_name(t));
  qg_line(g, line, t, &t, 1);
  snprintf(line, sizeof line, "sub.setf -, %s, r0", qg_name(t));
  qg_line(g, line, -1, &t, 1);
  g->flags_mask = -1;
  qg_consume(g, t);
  qg_branch(g, ".allz", fast);
  snprintf(line, sizeof line, "mov %s, %s", qg_name(su), qg_name(g->sct_setup_reg));
  qg_line(g, line, su, &g->sct_setup_reg, 1);
  for (int e = 0; e < 16; e++) {
    if (e == 0)
      qg_raw(g, (snprintf(line, sizeof line, "mov %s, r0", qg_name(rot)), line));
    else
      qg_raw(g, (snprintf(line, sizeof line, "v8min %s, r0, r0 ; rot %d", qg_name(rot), 16 - e), line));
    g->last_w = qg_is_rf(rot) ? rot : -1;
    qg_raw(g, "mov -, vw_wait");
    snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(su));
    qg_line(g, line, -1, &su, 1);
    snprintf(line, sizeof line, "mov vw_addr, %s", qg_name(rot));
    qg_line(g, line, -1, &rot, 1);
    if (e < 15) {
      snprintf(line, sizeof line, "add %s, %s, 8", qg_name(su), qg_name(su));   // VPM の次の要素（X が 1 つ先）
      qg_line(g, line, su, &su, 1);
    }
  }
  qg_branch(g, "", done);
  qg_label(g, fast);
  qg_raw(g, "mov -, vw_wait");
  snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_dmast));
  qg_line(g, line, -1, &s, 1);
  qg_raw(g, "mov vw_addr, r0");
  qg_label(g, done);
  qg_consume(g, ad);
  g->nmem += 16;
  g->stored = true;
  qg_forget_arrays(g);
  return v;
}

// cur のマスクの要素だけ書く（cur が QG_ALL なら全部）。v は書く値
void qg_store(QGen *g, int j, int v, int cur) {
  if (cur != QG_ALL) {
    // 動いていない要素には今の値を書き戻す
    int old = qg_load(g, j);
    int m = qg_temp(g);
    if (old < 0 || m < 0)
      return;
    qg_op(g, "mov", m, old, -1);
    qg_flags_of(g, cur);
    qg_op2(g, "mov", ".ifnz", false, m, v, -1);
    v = m;
  }
  g->nmem++;
  char line[64];
  int s;
  if (g->pass2 && g->arr_batch[j]) {
    // VPM の（行の始め + ためた数）行目に書く。DMA はたまってから（qg_flush）
    qg_raw(g, "mov -, vw_wait");
    int src[2] = {g->bvpm_reg[j], g->sub_reg};
    snprintf(line, sizeof line, "add r0, %s, %s", qg_name(src[0]), qg_name(src[1]));
    qg_line(g, line, QG_ACC, src, 2);
    qg_raw(g, "mov vw_setup, r0");
    snprintf(line, sizeof line, "mov vpm, %s", qg_name(v));
    qg_line(g, line, -1, &v, 1);
    qg_forget_arrays(g);
    g->arr_written[j] = true;
    return;
  }
  // 前の書き出しの DMA が終わるのを待ってから VPM の行を書き換える（書き出しの DMA は、次の計算と重なって進む）
  qg_raw(g, "mov -, vw_wait");
  snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_vpmwr));
  qg_line(g, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vpm, %s", qg_name(v));
  qg_line(g, line, -1, &v, 1);
  snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_dmast));
  qg_line(g, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vw_addr, %s", qg_name(s = g->arr_reg[j]));
  qg_line(g, line, -1, &s, 1);
  g->stored = true;
  // 別の名前の配列が同じメモリを指すかもしれないので、ほかの配列の読んだ値は読み直す
  qg_forget_arrays(g);
  g->arr_written[j] = true;
  if (qg_is_rf(v) && g->owner[v] == OWN_TEMP) {
    g->owner[v] = OWN_CACHE;
    g->arr_val[j] = v;
  }
}

// float にしてから double の + - * をし、すぐ float に戻す形の、double の側（float の値として返す）
int qg_f64_as_f32(QGen *g, Node *n, int cur) {
  FPVal fv;
  if (n->ty->kind == TY_DOUBLE && is_const_fp(n, &fv)) {
    double d;
    memcpy(&d, &fv.chunk[0], 8);
    float f = (float)d;
    if ((double)f != d && !(d != d))
      return qg_fail(g, "double constants that are not exact in float (write 1.5f)"), -1;
    uint32_t bits;
    memcpy(&bits, &f, 4);
    return qg_const(g, bits);
  }
  if (n->kind == ND_CAST && n->ty->kind == TY_DOUBLE && qg_is_f32(n->m.lhs->ty))
    return qg_expr(g, n->m.lhs, cur);
  return qg_fail(g, "double arithmetic (the GPU computes only float; write 2.0f, or cast to float)"), -1;
}

// ためた sub_reg 個の塊を、ためる配列ごとに 1 回の DMA で書き出す（配列の番地はもう次の塊へ進めてある:
// 始めはそこから 歩幅 × sub_reg 前）
void qg_flush(QGen *g) {
  char line[64];
  for (int j = 0; j < g->narr; j++)
    if (g->arr_batch[j]) {
      qg_raw(g, "mov -, vw_wait");
      int src[2] = {g->stride_reg, g->sub_reg};
      snprintf(line, sizeof line, "mul24 r1, %s, %s", qg_name(src[0]), qg_name(src[1]));
      qg_line(g, line, QG_ACC + 1, src, 2);
      snprintf(line, sizeof line, "sub r1, %s, r1", qg_name(g->arr_reg[j]));
      qg_line(g, line, QG_ACC + 1, &g->arr_reg[j], 1);
      snprintf(line, sizeof line, "shl r2, %s, -9", qg_name(g->sub_reg));    // << 23（-9 の下の 5 ビット）
      qg_line(g, line, QG_ACC + 2, &g->sub_reg, 1);
      snprintf(line, sizeof line, "or r2, r2, %s", qg_name(g->bdma_reg[j]));
      qg_line(g, line, QG_ACC + 2, &g->bdma_reg[j], 1);
      qg_raw(g, "mov vw_setup, r2");
      qg_raw(g, "mov vw_addr, r1");
    }
}
