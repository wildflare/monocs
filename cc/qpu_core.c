// OpenMP の target を GPU に: 命令の行、レジスタの割り当て、定数

#include "qpu_int.h"

const char *qg_name(int r) {
  static const char *const acc[] = {"r0", "r1", "r2", "r3"};
  static const char *const ra[] = {"ra0",  "ra1",  "ra2",  "ra3",  "ra4",  "ra5",  "ra6",  "ra7",
                                   "ra8",  "ra9",  "ra10", "ra11", "ra12", "ra13", "ra14", "ra15",
                                   "ra16", "ra17", "ra18", "ra19", "ra20", "ra21", "ra22", "ra23",
                                   "ra24", "ra25", "ra26", "ra27", "ra28", "ra29", "ra30", "ra31"};
  static const char *const rb[] = {"rb0",  "rb1",  "rb2",  "rb3",  "rb4",  "rb5",  "rb6",  "rb7",
                                   "rb8",  "rb9",  "rb10", "rb11", "rb12", "rb13", "rb14", "rb15",
                                   "rb16", "rb17", "rb18", "rb19", "rb20", "rb21", "rb22", "rb23",
                                   "rb24", "rb25", "rb26", "rb27", "rb28", "rb29", "rb30", "rb31"};
  if (r >= QG_IMM) {
    static char imm[48][16];
    int c = r - QG_IMM;
    if (c < 32)
      snprintf(imm[c], sizeof imm[c], "%d", c < 16 ? c : c - 32);
    else if (c < 40)
      snprintf(imm[c], sizeof imm[c], "%d.0", 1 << (c - 32));
    else
      snprintf(imm[c], sizeof imm[c], "%.8g", 1.0 / (256 >> (c - 40)));
    return imm[c];
  }
  if (r >= QG_ACC)
    return acc[r - QG_ACC];
  return r < 32 ? ra[r] : rb[r - 32];
}

// regfile を 1 つ取る（file: 0 = A、1 = B、-1 = 交互）。なければ -1
int qg_alloc_own(QGen *g, int file, int own) {
  if (file < 0) {
    file = g->toggle;
    g->toggle = !g->toggle;
  }
  for (int k = 0; k < 2; k++, file = !file)
    for (int i = 0; i < 32; i++)
      if (g->owner[file * 32 + i] == OWN_FREE) {
        g->owner[file * 32 + i] = (unsigned char)own;
        if (own == OWN_TEMP && g->ntemps < QG_MAX_TEMP)
          g->temps[g->ntemps++] = file * 32 + i;
        return file * 32 + i;
      }
  qg_fail(g, "too many values for the GPU registers");
  return -1;
}

// 一時の値: 空いていればアキュムレーター r1〜r3（すぐ次の命令でも読め、A・B の読み出しの枠も使わない）
// 前に使ったものの次から探す（同じアキュムレーターを使い回すと、並べ替えで動かせない依存ができる）
int qg_temp(QGen *g) {
  for (int k = 0; k < 3; k++) {
    int r = QG_ACC + 1 + (g->temp_rr + k) % 3;
    if (g->owner[r] == OWN_FREE) {
      g->temp_rr = (r - QG_ACC) % 3;
      g->owner[r] = OWN_TEMP;
      if (g->ntemps < QG_MAX_TEMP)
        g->temps[g->ntemps++] = r;
      return r;
    }
  }
  return qg_alloc_own(g, -1, OWN_TEMP);
}

// 命令を 1 つ書く。直前の命令が書いた regfile を読むなら nop を挟む（QPU の決まり。qpu_asm も誤りにする）
void qg_line(QGen *g, const char *line, int dst, const int *src, int nsrc) {
  bool hazard = false;
  for (int i = 0; i < nsrc; i++)
    if (qg_is_rf(src[i]) && src[i] == g->last_w)
      hazard = true;
  if (hazard)
    omp_add(&g->text, "nop\n");
  g->last_off = g->text.len;
  g->last_dst = -1;
  omp_add(&g->text, line);
  omp_add(&g->text, "\n");
  g->last_w = qg_is_rf(dst) ? dst : -1;
  if (dst >= 0 && dst == g->flags_mask)
    g->flags_mask = -1;
}

// 2 つまでの入力の命令（cond は ".ifnz" など、なければ ""。setf でフラグも）。同じ側の regfile を 2 つ読むなら、
// a を r0 に写す。dst が -1 なら結果を捨てる
void qg_op2(QGen *g, const char *op, const char *cond, bool setf, int dst, int a, int b) {
  if (a < 0 || (b < 0 && b != -1))
    return;
  int src[2] = {a, b};
  int n = b < 0 ? 1 : 2;
  // 即値は B の枠を使う: B の regfile か別の即値と一緒なら、片方を r0 に写す
  bool ai = a >= QG_IMM, bi = b >= QG_IMM, ab = qg_is_rf(a) && a >= 32, bb = qg_is_rf(b) && b >= 32;
  if (n == 2 && ((ai && bi && a != b) || (ai && bb) || (bi && ab))) {
    int c = bi ? a : a;    // 即値でないほう（両方が即値なら a）
    if (ai && bb)
      c = b;
    char line[64];
    snprintf(line, sizeof line, "mov r0, %s", qg_name(c));
    qg_line(g, line, QG_ACC, &c, 1);
    if (c == a)
      src[0] = a = QG_ACC;
    else
      src[1] = b = QG_ACC;
  } else if (n == 2 && qg_is_rf(a) && qg_is_rf(b) && a != b && (a < 32) == (b < 32)) {
    char line[64];
    snprintf(line, sizeof line, "mov r0, %s", qg_name(a));
    qg_line(g, line, QG_ACC, &a, 1);
    src[0] = a = QG_ACC;
  }
  if (strcmp(op, "mov"))
    g->nops++;
  char line[112];
  const char *d = dst < 0 ? "-" : qg_name(dst);
  if (n == 1)
    snprintf(line, sizeof line, "%s%s%s %s, %s", op, cond, setf ? ".setf" : "", d, qg_name(a));
  else
    snprintf(line, sizeof line, "%s%s%s %s, %s, %s", op, cond, setf ? ".setf" : "", d, qg_name(a), qg_name(b));
  qg_line(g, line, dst, src, n);
  if (setf)
    g->flags_mask = -1;
  else if (!*cond && dst >= 0)
    g->last_dst = dst;
}

// 直前の命令の書き先を home に替え、条件 cond を付ける（t = a + b の a + b を home に直接書く）。できなければ false
bool qg_retarget(QGen *g, int v, int home, const char *cond) {
  if (v < 0 || v != g->last_dst || home == v || g->owner[v] != OWN_TEMP)
    return false;
  const char *line = g->text.p + g->last_off;
  const char *sp = strchr(line, ' '), *comma = sp ? strchr(sp, ',') : NULL;
  if (!sp || !comma)
    return false;
  // 入力に home があれば、条件付きでも同じ（読んでから書く）。ほかの命令の入力の hazard は、home の側で見直す
  OmpStr nl = {0};
  omp_addn(&nl, line, sp - line);
  omp_addf(&nl, "%s %s%s", cond, qg_name(home), comma);
  g->text.len = g->last_off;
  g->text.p[g->text.len] = '\0';
  omp_add(&g->text, nl.p);
  free(nl.p);
  g->last_w = qg_is_rf(home) ? home : -1;
  g->last_dst = -1;
  if (home == g->flags_mask)
    g->flags_mask = -1;
  qg_free(g, v);
  return true;
}

// 前置きで作る定数（塊ごとには作り直さない）
// 小さな即値にできる値なら、その符号（qpu_asm の small_imm と同じ並び）。できなければ -1
static int qg_small_imm(uint32_t bits) {
  int32_t i = (int32_t)bits;
  if (i >= -16 && i <= 15)
    return i >= 0 ? i : 32 + i;
  for (int k = 0; k < 8; k++) {
    float f = (float)(1 << k), h = 1.0f / (float)(256 >> k);
    uint32_t fb, hb;
    memcpy(&fb, &f, 4);
    memcpy(&hb, &h, 4);
    if (bits == fb)
      return 32 + k;
    if (bits == hb)
      return 40 + k;
  }
  return -1;
}

int qg_const(QGen *g, uint32_t bits) {
  int si = qg_small_imm(bits);
  if (si >= 0)
    return QG_IMM + si;
  for (int i = 0; i < g->ncst; i++)
    if (g->cst[i] == bits)
      return g->cst_reg[i];
  if (g->ncst == QG_MAX_CST)
    return qg_fail(g, "too many constants"), -1;
  int r = qg_alloc(g, 1);
  if (r < 0)
    return -1;
  g->cst[g->ncst] = bits;
  g->cst_reg[g->ncst++] = r;
  return r;
}

static bool qg_scope_has(Scope *root, Obj *var) {
  for (Scope *sc = root; sc;) {
    for (Obj *v = sc->locals; v; v = v->next)
      if (v == var)
        return true;
    if (sc->children) {
      sc = sc->children;
      continue;
    }
    while (sc && sc != root && !sc->sibling_next)
      sc = sc->parent;
    if (!sc || sc == root)
      break;
    sc = sc->sibling_next;
  }
  return false;
}

bool qg_is_body_local(QGen *g, Obj *var) {
  return qg_scope_has(g->body_scope, var);
}

// 名前が節（reduction・private）にあるか。あれば番号
static int qg_in_vars(OmpVars *vs, Token *name) {
  if (!vs)
    return -1;
  for (int k = 0; k < vs->n; k++)
    if (vs->names[k]->len == name->len && !memcmp(vs->names[k]->loc, name->loc, name->len))
      return k;
  return -1;
}

// 外の変数が reduction・private か（本体の変数・繰り返しの変数は違う）
int qg_red_index(QGen *g, Node *n) {
  if (qg_is_body_local(g, n->m.var) || qg_lane(g, n->m.var) >= 0)
    return -1;
  return qg_in_vars(g->red, n->tok);
}

bool qg_is_priv(QGen *g, Node *n) {
  return !qg_is_body_local(g, n->m.var) && qg_lane(g, n->m.var) < 0 && qg_in_vars(g->priv, n->tok) >= 0;
}

// 同じ値か（W の照合: 同じ定数か、同じ変数）
bool qg_same(Node *a, Node *b) {
  a = qg_strip_int_casts(a);
  b = qg_strip_int_casts(b);
  int64_t x, y;
  if (is_const_expr(a, &x) && is_const_expr(b, &y))
    return x == y;
  return a->kind == ND_VAR && b->kind == ND_VAR && a->m.var == b->m.var;
}
