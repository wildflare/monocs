// ---- #pragma omp target のループを GPU（VideoCore IV の QPU）の機械語にする（2026-12-04。段階 2）----
// omp.inc から取り込む。ループの本体を木に読み、次の形だけなら QPU のアセンブリを作り、コンパイルの時点で
// 機械語にする（cc/qpu_asm.c = lib/qpu/qpu_asm.c）。どこで動かすか（GPU か CPU か）は実行のときに
// ランタイム（os/libc/omp.c の __monocs_omp_target）が決める。直せないループは CPU で動く（理由は
// MONOCS_OMP_REPORT=1 で出る）。
//   for (int VAR = LB; VAR < UB; VAR++)（<= も。++VAR・VAR += 1 も）
//   本体: 宣言・代入・複合代入の文の並び（if・ループ・関数の呼び出しはまだ）
//   読み書き: 外の配列・ポインタ P の P[VAR]（要素は 4 バイトの float・int・unsigned）、外の変数（読むだけ。
//     float・int・unsigned）、本体の中で宣言した変数、VAR そのもの（int）
//   計算: float の + - * と単項の -、int・unsigned の + - & | ^ ~ << >> と 2 のべき乗の定数の掛け算、
//     int → float、float → int。double は「float を double にして + - * し、すぐ float に戻す」形だけ
//     （double で計算して float に丸めたものは float の計算と同じ。Figueroa の二重丸めの結果）
// 1 つの QPU は 16 回分の繰り返しを 16 の要素で計算する。q 番目の QPU は 16 回分の塊 q、q + nqpu、… を受け持つ。
// 配列ごとに DMA で VPM の 1 行（QPU ごとに別。qpu_num 行目）に読み、計算し、VPM から DMA で書き出す。

int qpu_asm(const char *src, uint32_t **out, char *err, size_t errlen);   // cc/qpu_asm.c

#define QG_MAX_ARR 8
#define QG_MAX_SC 16
#define QG_MAX_CST 24
#define QG_MAX_LOC 64

// レジスタの番号: 0〜31 = ra0〜ra31、32〜63 = rb0〜rb31、64〜67 = r0〜r3（アキュムレーター）
enum { QG_ACC = 64 };

typedef struct {
  OmpStr text;              // 本体のアセンブリ
  OmpStr pro;               // 前置き
  const char *why;          // 直せない理由
  Obj *ivar;
  int i_reg;
  bool usedA[32], usedB[32];
  bool toggle;
  int last_w;               // 直前の命令が書いた regfile（すぐ次で読めない）。なければ -1
  int narr;
  Obj *arr[QG_MAX_ARR];
  Token *arr_tok[QG_MAX_ARR];
  int arr_reg[QG_MAX_ARR];
  int arr_val[QG_MAX_ARR];  // この塊で読んだ・書いた値（なければ -1）
  bool arr_written[QG_MAX_ARR];
  int nsc;
  Obj *sc[QG_MAX_SC];
  Token *sc_tok[QG_MAX_SC];
  int sc_reg[QG_MAX_SC];
  int ncst;
  uint32_t cst[QG_MAX_CST];
  int cst_reg[QG_MAX_CST];
  int nloc;
  Obj *loc[QG_MAX_LOC];
  int loc_reg[QG_MAX_LOC];
  Scope *body_scope;        // 本体の中で宣言した変数を見分ける
  int setup_dmald, setup_vpmrd, setup_vpmwr, setup_dmast, stride_reg;
  int nops, nmem;           // 16 回分の塊ごとの演算の命令の数、DMA の読み書きの数（ランタイムが GPU か CPU かを決める）
} QGen;

static const char *qg_name(int r) {
  static const char *const acc[] = {"r0", "r1", "r2", "r3"};
  static const char *const ra[] = {"ra0",  "ra1",  "ra2",  "ra3",  "ra4",  "ra5",  "ra6",  "ra7",
                                   "ra8",  "ra9",  "ra10", "ra11", "ra12", "ra13", "ra14", "ra15",
                                   "ra16", "ra17", "ra18", "ra19", "ra20", "ra21", "ra22", "ra23",
                                   "ra24", "ra25", "ra26", "ra27", "ra28", "ra29", "ra30", "ra31"};
  static const char *const rb[] = {"rb0",  "rb1",  "rb2",  "rb3",  "rb4",  "rb5",  "rb6",  "rb7",
                                   "rb8",  "rb9",  "rb10", "rb11", "rb12", "rb13", "rb14", "rb15",
                                   "rb16", "rb17", "rb18", "rb19", "rb20", "rb21", "rb22", "rb23",
                                   "rb24", "rb25", "rb26", "rb27", "rb28", "rb29", "rb30", "rb31"};
  if (r >= QG_ACC)
    return acc[r - QG_ACC];
  return r < 32 ? ra[r] : rb[r - 32];
}

static bool qg_fail(QGen *g, const char *why) {
  if (!g->why)
    g->why = why;
  return false;
}

// regfile を 1 つ取る（file: 0 = A、1 = B、-1 = 交互）。なければ -1
static int qg_alloc(QGen *g, int file) {
  if (file < 0) {
    file = g->toggle;
    g->toggle = !g->toggle;
  }
  for (int k = 0; k < 2; k++, file = !file) {
    bool *used = file ? g->usedB : g->usedA;
    for (int i = 0; i < 32; i++)
      if (!used[i]) {
        used[i] = true;
        return file * 32 + i;
      }
  }
  qg_fail(g, "too many values for the GPU registers");
  return -1;
}

static bool qg_is_rf(int r) {
  return r >= 0 && r < QG_ACC;
}

// 命令を 1 つ書く。srcs の regfile が A・B のどちらかで 2 つになれば片方をアキュムレーターに写し、
// 直前の命令が書いた regfile を読むなら nop を挟む（QPU の決まり。qpu_asm も誤りにする）
static void qg_line(QGen *g, OmpStr *s, const char *line, int dst, const int *src, int nsrc) {
  bool hazard = false;
  for (int i = 0; i < nsrc; i++)
    if (qg_is_rf(src[i]) && src[i] == g->last_w)
      hazard = true;
  if (hazard)
    omp_add(s, "nop\n");
  omp_add(s, line);
  omp_add(s, "\n");
  g->last_w = qg_is_rf(dst) ? dst : -1;
}

static void qg_op(QGen *g, const char *op, int dst, int a, int b) {
  int src[2] = {a, b};
  int n = b < 0 ? 1 : 2;
  // 同じ側の regfile を 2 つ読むなら、a を r0 に写す
  if (n == 2 && qg_is_rf(a) && qg_is_rf(b) && a != b && (a < 32) == (b < 32)) {
    char line[64];
    snprintf(line, sizeof line, "mov r0, %s", qg_name(a));
    qg_line(g, &g->text, line, QG_ACC, &a, 1);
    src[0] = a = QG_ACC;
  }
  g->nops++;
  char line[96];
  if (n == 1)
    snprintf(line, sizeof line, "%s %s, %s", op, qg_name(dst), qg_name(a));
  else
    snprintf(line, sizeof line, "%s %s, %s, %s", op, qg_name(dst), qg_name(a), qg_name(b));
  qg_line(g, &g->text, line, dst, src, n);
}

// 前置きで作る定数（塊ごとには作り直さない）
static int qg_const(QGen *g, uint32_t bits) {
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

static bool qg_is_f32(Type *ty) {
  return ty->kind == TY_FLOAT;
}

static bool qg_is_i32(Type *ty) {
  return is_integer(ty) && ty->kind != TY_BOOL && ty->size == 4 && ty->kind != TY_BITINT;
}

static bool qg_is_body_local(QGen *g, Obj *var) {
  for (Scope *sc = g->body_scope; sc;) {
    for (Obj *v = sc->locals; v; v = v->next)
      if (v == var)
        return true;
    // 木を深さ優先でたどる
    if (sc->children) {
      sc = sc->children;
      continue;
    }
    while (sc && sc != g->body_scope && !sc->sibling_next)
      sc = sc->parent;
    if (!sc || sc == g->body_scope)
      break;
    sc = sc->sibling_next;
  }
  return false;
}

static Node *qg_strip_int_casts(Node *n) {
  while (n->kind == ND_CAST && is_integer(n->ty) && is_integer(n->m.lhs->ty))
    n = n->m.lhs;
  return n;
}

// P[VAR] の番地（ND_ADD(P, VAR * 4)）なら配列の番号、そうでなければ -1
static int qg_index(QGen *g, Node *addr, Type *elem) {
  if (!(qg_is_f32(elem) || qg_is_i32(elem)))
    return qg_fail(g, "the GPU reads and writes only 4-byte float, int and unsigned elements"), -1;
  if (addr->kind != ND_ADD)
    return qg_fail(g, "the GPU reads and writes only P[i] (i = the loop variable)"), -1;
  Node *base = addr->m.lhs, *ofs = addr->m.rhs;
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
  ofs = qg_strip_int_casts(ofs);
  if (base->kind != ND_VAR || qg_is_body_local(g, base->m.var) || base->m.var == g->ivar || scale != 4 ||
      ofs->kind != ND_VAR || ofs->m.var != g->ivar || !(base->ty->kind == TY_PTR || base->ty->kind == TY_ARRAY))
    return qg_fail(g, "the GPU reads and writes only P[i] (i = the loop variable)"), -1;
  Obj *v = base->m.var;
  for (int j = 0; j < g->narr; j++)
    if (g->arr[j] == v)
      return j;
  if (g->narr == QG_MAX_ARR)
    return qg_fail(g, "too many arrays"), -1;
  int j = g->narr++;
  g->arr[j] = v;
  g->arr_tok[j] = base->tok;
  g->arr_reg[j] = qg_alloc(g, 0);
  g->arr_val[j] = -1;
  return g->arr_reg[j] < 0 ? -1 : j;
}

static int qg_load(QGen *g, int j) {
  if (g->arr_val[j] >= 0)
    return g->arr_val[j];
  int dst = qg_alloc(g, -1);
  if (dst < 0)
    return -1;
  g->nmem++;
  char line[64];
  int s;
  snprintf(line, sizeof line, "mov vr_setup, %s", qg_name(s = g->setup_dmald));
  qg_line(g, &g->text, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vr_addr, %s", qg_name(s = g->arr_reg[j]));
  qg_line(g, &g->text, line, -1, &s, 1);
  qg_line(g, &g->text, "mov -, vr_wait", -1, NULL, 0);
  snprintf(line, sizeof line, "mov vr_setup, %s", qg_name(s = g->setup_vpmrd));
  qg_line(g, &g->text, line, -1, &s, 1);
  qg_line(g, &g->text, "nop", -1, NULL, 0);
  qg_line(g, &g->text, "nop", -1, NULL, 0);
  qg_line(g, &g->text, "nop", -1, NULL, 0);
  snprintf(line, sizeof line, "mov %s, vpm", qg_name(dst));
  qg_line(g, &g->text, line, dst, NULL, 0);
  g->arr_val[j] = dst;
  return dst;
}

static bool qg_store(QGen *g, int j, int v) {
  g->nmem++;
  char line[64];
  int s;
  snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_vpmwr));
  qg_line(g, &g->text, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vpm, %s", qg_name(v));
  qg_line(g, &g->text, line, -1, &v, 1);
  snprintf(line, sizeof line, "mov vw_setup, %s", qg_name(s = g->setup_dmast));
  qg_line(g, &g->text, line, -1, &s, 1);
  snprintf(line, sizeof line, "mov vw_addr, %s", qg_name(s = g->arr_reg[j]));
  qg_line(g, &g->text, line, -1, &s, 1);
  qg_line(g, &g->text, "mov -, vw_wait", -1, NULL, 0);
  // 別の名前の配列が同じメモリを指すかもしれないので、ほかの配列の読んだ値は読み直す
  for (int k = 0; k < g->narr; k++)
    g->arr_val[k] = -1;
  g->arr_val[j] = v;
  g->arr_written[j] = true;
  return true;
}

static int qg_expr(QGen *g, Node *n);

// float にしてから double の + - * をし、すぐ float に戻す形の、double の側（float の値として返す）
static int qg_f64_as_f32(QGen *g, Node *n) {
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
    return qg_expr(g, n->m.lhs);
  return qg_fail(g, "double arithmetic (the GPU computes only float; write 2.0f, or cast to float)"), -1;
}

static int qg_binop(QGen *g, const char *op, int a, int b) {
  if (a < 0 || b < 0)
    return -1;
  int dst = qg_alloc(g, -1);
  if (dst < 0)
    return -1;
  qg_op(g, op, dst, a, b);
  return dst;
}

static int qg_unop(QGen *g, const char *op, int a) {
  if (a < 0)
    return -1;
  int dst = qg_alloc(g, -1);
  if (dst < 0)
    return -1;
  qg_op(g, op, dst, a, -1);
  return dst;
}

static int qg_local(QGen *g, Obj *v) {
  for (int i = 0; i < g->nloc; i++)
    if (g->loc[i] == v)
      return i;
  return -1;
}

static int qg_set_local(QGen *g, Obj *v, int r) {
  int i = qg_local(g, v);
  if (i < 0) {
    if (g->nloc == QG_MAX_LOC)
      return qg_fail(g, "too many variables"), -1;
    i = g->nloc++;
    g->loc[i] = v;
  }
  g->loc_reg[i] = r;
  return r;
}

static int qg_var(QGen *g, Node *n) {
  Obj *v = n->m.var;
  if (v == g->ivar)
    return g->i_reg;
  if (qg_is_body_local(g, v)) {
    int i = qg_local(g, v);
    if (i < 0)
      return qg_fail(g, "a variable is read before it is set"), -1;
    return g->loc_reg[i];
  }
  if (!(qg_is_f32(v->ty) || qg_is_i32(v->ty)) || (v->ty->qual & Q_VOLATILE))
    return qg_fail(g, "the GPU reads only float, int and unsigned variables from outside the loop"), -1;
  for (int k = 0; k < g->nsc; k++)
    if (g->sc[k] == v)
      return g->sc_reg[k];
  if (g->nsc == QG_MAX_SC)
    return qg_fail(g, "too many variables from outside the loop"), -1;
  int k = g->nsc++;
  g->sc[k] = v;
  g->sc_tok[k] = n->tok;
  g->sc_reg[k] = qg_alloc(g, 1);
  return g->sc_reg[k];
}

// 2 の何乗か（でなければ -1）
static int qg_log2(int64_t v) {
  if (v <= 0 || (v & (v - 1)))
    return -1;
  int k = 0;
  while (v > 1)
    v >>= 1, k++;
  return k;
}

static int qg_arith(QGen *g, NodeKind kind, Type *ty, Node *lhs, Node *rhs) {
  if (qg_is_f32(ty)) {
    const char *op = kind == ND_ADD ? "fadd" : kind == ND_SUB ? "fsub" : kind == ND_MUL ? "fmul" : NULL;
    if (!op)
      return qg_fail(g, kind == ND_DIV ? "division (not yet on the GPU)" : "this float operator (not yet on the GPU)"),
             -1;
    return qg_binop(g, op, qg_expr(g, lhs), qg_expr(g, rhs));
  }
  if (ty->kind == TY_DOUBLE)
    return qg_fail(g, "double arithmetic (the GPU computes only float; write 2.0f, or cast to float)"), -1;
  if (!qg_is_i32(ty))
    return qg_fail(g, "the GPU computes only float, int and unsigned"), -1;
  const char *op = NULL;
  switch (kind) {
  case ND_ADD: op = "add"; break;
  case ND_SUB: op = "sub"; break;
  case ND_BITAND: op = "and"; break;
  case ND_BITOR: op = "or"; break;
  case ND_BITXOR: op = "xor"; break;
  case ND_SHL: op = "shl"; break;
  case ND_SHR: op = "shr"; break;
  case ND_SAR: op = "asr"; break;
  case ND_MUL: {
    // 掛け算は 2 のべき乗の定数だけ（QPU の整数の掛け算は 24 ビット）
    int64_t c;
    Node *x = lhs;
    if (is_const_expr(rhs, &c) || (is_const_expr(lhs, &c) && (x = rhs)))
      if (qg_log2(c & 0xffffffff) >= 0)
        return qg_binop(g, "shl", qg_expr(g, x), qg_const(g, (uint32_t)qg_log2(c & 0xffffffff)));
    return qg_fail(g, "integer multiplication by a non-power-of-two (the GPU multiplies only 24-bit integers)"), -1;
  }
  default:
    return qg_fail(g, kind == ND_DIV || kind == ND_REM ? "division (not yet on the GPU)"
                                                       : "this operator (not yet on the GPU)"),
           -1;
  }
  return qg_binop(g, op, qg_expr(g, lhs), qg_expr(g, rhs));
}

static int qg_assign_to(QGen *g, Node *lhs, int v) {
  if (v < 0)
    return -1;
  if (lhs->kind == ND_VAR && qg_is_body_local(g, lhs->m.var)) {
    if (!(qg_is_f32(lhs->ty) || qg_is_i32(lhs->ty)))
      return qg_fail(g, "the GPU computes only float, int and unsigned"), -1;
    return qg_set_local(g, lhs->m.var, v);
  }
  if (lhs->kind == ND_DEREF) {
    int j = qg_index(g, lhs->m.lhs, lhs->ty);
    if (j < 0)
      return -1;
    qg_store(g, j, v);
    return v;
  }
  if (lhs->kind == ND_VAR)
    return qg_fail(g, "the loop writes a variable from outside the loop (a reduction is not yet on the GPU)"), -1;
  return qg_fail(g, "this assignment (not yet on the GPU)"), -1;
}

static int qg_expr(QGen *g, Node *n) {
  if (g->why)
    return -1;
  FPVal fv;
  int64_t iv;
  if (qg_is_f32(n->ty) && is_const_fp(n, &fv))
    return qg_const(g, fv.chunk32[0]);
  if (qg_is_i32(n->ty) && is_const_expr(n, &iv))
    return qg_const(g, (uint32_t)iv);
  switch (n->kind) {
  case ND_VAR:
    return qg_var(g, n);
  case ND_DEREF: {
    int j = qg_index(g, n->m.lhs, n->ty);
    return j < 0 ? -1 : qg_load(g, j);
  }
  case ND_CAST: {
    Type *to = n->ty, *from = n->m.lhs->ty;
    if (qg_is_i32(to) && qg_is_i32(from))
      return qg_expr(g, n->m.lhs);
    if (qg_is_f32(to) && qg_is_f32(from))
      return qg_expr(g, n->m.lhs);
    if (qg_is_f32(to) && qg_is_i32(from)) {
      if (from->is_unsigned)
        return qg_fail(g, "unsigned to float (the GPU converts only signed int)"), -1;
      return qg_unop(g, "itof", qg_expr(g, n->m.lhs));
    }
    if (qg_is_i32(to) && qg_is_f32(from)) {
      if (to->is_unsigned)
        return qg_fail(g, "float to unsigned (the GPU converts only to signed int)"), -1;
      return qg_unop(g, "ftoi", qg_expr(g, n->m.lhs));
    }
    if (qg_is_f32(to) && from->kind == TY_DOUBLE) {
      Node *e = n->m.lhs;
      if (e->kind == ND_ADD || e->kind == ND_SUB || e->kind == ND_MUL) {
        const char *op = e->kind == ND_ADD ? "fadd" : e->kind == ND_SUB ? "fsub" : "fmul";
        return qg_binop(g, op, qg_f64_as_f32(g, e->m.lhs), qg_f64_as_f32(g, e->m.rhs));
      }
      return qg_f64_as_f32(g, e);
    }
    if (to->kind == TY_DOUBLE || from->kind == TY_DOUBLE)
      return qg_fail(g, "double arithmetic (the GPU computes only float; write 2.0f, or cast to float)"), -1;
    return qg_fail(g, "the GPU computes only float, int and unsigned (32-bit)"), -1;
  }
  case ND_ADD:
  case ND_SUB:
  case ND_MUL:
  case ND_DIV:
  case ND_REM:
  case ND_BITAND:
  case ND_BITOR:
  case ND_BITXOR:
  case ND_SHL:
  case ND_SHR:
  case ND_SAR:
    return qg_arith(g, n->kind, n->ty, n->m.lhs, n->m.rhs);
  case ND_POS:
    return qg_expr(g, n->m.lhs);
  case ND_NEG:
    if (qg_is_f32(n->ty))   // 符号のビットを反転（-0.0 も C と同じ）
      return qg_binop(g, "xor", qg_expr(g, n->m.lhs), qg_const(g, 0x80000000u));
    if (qg_is_i32(n->ty))
      return qg_binop(g, "sub", qg_const(g, 0), qg_expr(g, n->m.lhs));
    return qg_fail(g, "the GPU computes only float, int and unsigned"), -1;
  case ND_BITNOT:
    if (!qg_is_i32(n->ty))
      return qg_fail(g, "the GPU computes only float, int and unsigned"), -1;
    return qg_unop(g, "not", qg_expr(g, n->m.lhs));
  case ND_ASSIGN:
    return qg_assign_to(g, n->m.lhs, qg_expr(g, n->m.rhs));
  case ND_ARITH_ASSIGN: {
    Node *lhs = n->m.lhs;
    if (!((qg_is_f32(lhs->ty) && qg_is_f32(n->m.rhs->ty)) || (qg_is_i32(lhs->ty) && qg_is_i32(n->m.rhs->ty))))
      return qg_fail(g, "a compound assignment that mixes types (not yet on the GPU)"), -1;
    if (!(lhs->kind == ND_VAR || lhs->kind == ND_DEREF))
      return qg_fail(g, "this assignment (not yet on the GPU)"), -1;
    return qg_assign_to(g, lhs, qg_arith(g, n->arith_kind, lhs->ty, lhs, n->m.rhs));
  }
  case ND_COMMA:
    if (qg_expr(g, n->m.lhs) < 0 && g->why)
      return -1;
    return qg_expr(g, n->m.rhs);
  case ND_CHAIN:
    if (qg_expr(g, n->m.lhs) < 0 && g->why)
      return -1;
    return qg_expr(g, n->m.rhs);
  case ND_FUNCALL:
    return qg_fail(g, "a function call (not yet on the GPU)"), -1;
  case ND_COND:
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE:
  case ND_NOT:
  case ND_LOGAND:
  case ND_LOGOR:
    return qg_fail(g, "comparisons and ?: (not yet on the GPU)"), -1;
  default:
    return qg_fail(g, "this expression (not yet on the GPU)"), -1;
  }
}

static bool qg_stmt(QGen *g, Node *n) {
  for (; n && !g->why; n = n->next) {
    switch (n->kind) {
    case ND_BLOCK:
      qg_stmt(g, n->blk.body);
      break;
    case ND_EXPR_STMT:
      qg_expr(g, n->m.lhs);
      break;
    case ND_NULL_STMT:
    case ND_NULL_EXPR:
      break;
    default:
      qg_fail(g, "this statement (only declarations and assignments go to the GPU yet)");
    }
  }
  return !g->why;
}

// 本体の字句に、まだ GPU に出せない書き方があれば理由（木に読む前に。読むと関数の状態が変わるもの）
static const char *qg_prescan(Token *tok, Token *end) {
  for (; tok != end && tok->kind != TK_EOF; tok = tok->next) {
    if (tok->kind == TK_STR)
      return "a string (not on the GPU)";
    static const char *const kw[] = {"if",     "else",  "for",      "while", "do",      "switch", "case",
                                     "default", "goto", "return",   "break", "continue", "static", "asm",
                                     "__asm__", "__asm", "_Thread_local", "thread_local", "__label__"};
    for (size_t i = 0; i < sizeof kw / sizeof *kw; i++)
      if (equal(tok, kw[i]))
        return equal(tok, "if") || equal(tok, "else") ? "if (not yet on the GPU)"
               : equal(tok, "for") || equal(tok, "while") || equal(tok, "do") ? "a loop in the loop (not yet on the GPU)"
                                                                                : "this statement (not on the GPU)";
    if (tok->kind == TK_LPAREN && tok->next->kind == TK_LCURLY)
      return "a statement expression (not on the GPU)";
  }
  return NULL;
}

// 結果
typedef struct {
  const char *why;           // 直せないときの理由（このときほかは空）
  char *words;               // 機械語の C の文字列（"0x…, 0x…"）
  int ncode;
  int narr, nsc;
  unsigned wmask;            // 書く配列（ビット 0〜7）| 塊ごとの演算の数 << 8（10 ビット）| DMA の読み書きの数 << 18
  char *args;                // 引数の C の文字列（"(void *)(a), (void *)&s, …"）
} QpuLoop;

// ループの本体（字句 body〜end）を QPU の機械語に。vname・vtok は繰り返しの変数（int）
static QpuLoop qg_compile(Token *body, Token *end, Token *vtok) {
  QpuLoop res = {0};
  res.why = qg_prescan(body, end);
  if (res.why)
    return res;

  // 本体を、使わない木として読む（今のスコープの子にしない。繰り返しの変数を int で宣言しておく）
  // ob_range は字句をつなぎ替えるので、写しを作る（元の字句は後で CPU のループに使う）
  Token head = {0}, *cur = &head;
  for (Token *t = body; t != end; t = t->next) {
    Token *c = calloc(1, sizeof(Token));
    *c = *t;
    cur = cur->next = c;
  }
  cur->next = omp_tokenize("");
  Token *copy = head.next;
  Scope *saved = scope;
  enter_isolated_scope();
  Obj *iv = new_lvar(ty_int);
  push_var_name2(vtok->loc, vtok->len, vtok, iv);
  Token *rest;
  Node *node = stmt(&rest, copy, NULL);
  QGen *g = calloc(1, sizeof(QGen));
  g->body_scope = scope;
  g->ivar = iv;
  g->last_w = -1;
  leave_scope();
  scope = saved;

  // 前置きで使う決まったレジスタ（A: 数・i・配列の番地、B: 歩幅など）
  int cnt = qg_alloc(g, 0);
  g->i_reg = qg_alloc(g, 0);
  int istep = qg_alloc(g, 1);
  g->stride_reg = qg_alloc(g, 1);
  g->setup_dmald = qg_alloc(g, 1);
  g->setup_vpmrd = qg_alloc(g, 1);
  g->setup_vpmwr = qg_alloc(g, 1);
  g->setup_dmast = qg_alloc(g, 1);

  qg_stmt(g, node);
  if (!g->why && g->narr == 0)
    qg_fail(g, "the loop reads or writes no array");
  bool wrote = false;
  for (int j = 0; j < g->narr; j++)
    wrote |= g->arr_written[j];
  if (!g->why && !wrote)
    qg_fail(g, "the loop writes no array");
  if (g->why) {
    res.why = g->why;
    free(g->text.p);
    free(g);
    return res;
  }

  // 前置き: ユニフォームは 塊の数、歩幅（バイト）、最初の i、i の歩幅、配列の番地…、外の変数…
  OmpStr s = {0};
  omp_addf(&s, "mov %s, unif\n", qg_name(cnt));
  omp_addf(&s, "mov %s, unif\n", qg_name(g->stride_reg));
  omp_add(&s, "mov r0, unif\nmov r1, elem_num\n");
  omp_addf(&s, "add %s, r0, r1\n", qg_name(g->i_reg));
  omp_addf(&s, "mov %s, unif\n", qg_name(istep));
  for (int j = 0; j < g->narr; j++)
    omp_addf(&s, "mov %s, unif\n", qg_name(g->arr_reg[j]));
  for (int k = 0; k < g->nsc; k++)
    omp_addf(&s, "mov %s, unif\n", qg_name(g->sc_reg[k]));
  for (int c = 0; c < g->ncst; c++)
    omp_addf(&s, "ldi %s, 0x%x\n", qg_name(g->cst_reg[c]), g->cst[c]);
  // VPM と DMA の設定（docs/qpu.md、samples/qpu_vec.c と同じ。行は qpu_num）
  omp_add(&s, "mov r1, qpu_num\n");
  omp_addf(&s, "ldi r2, 0x81011000\nshl r3, r1, 4\nor %s, r2, r3\n", qg_name(g->setup_dmald));
  omp_addf(&s, "ldi r2, 0x101a00\nor %s, r2, r1\n", qg_name(g->setup_vpmrd));
  omp_addf(&s, "ldi r2, 0x1a00\nor %s, r2, r1\n", qg_name(g->setup_vpmwr));
  omp_addf(&s, "ldi r2, 0x80904000\nshl r3, r1, 7\nor %s, r2, r3\n", qg_name(g->setup_dmast));
  omp_add(&s, "nop\nloop:\n");
  omp_add(&s, g->text.p ? g->text.p : "");
  // 次の塊へ（配列の番地は A、歩幅は B）
  for (int j = 0; j < g->narr; j++)
    omp_addf(&s, "add %s, %s, %s\n", qg_name(g->arr_reg[j]), qg_name(g->arr_reg[j]), qg_name(g->stride_reg));
  omp_addf(&s, "add %s, %s, %s\n", qg_name(g->i_reg), qg_name(g->i_reg), qg_name(istep));
  omp_addf(&s, "sub.setf %s, %s, 1\n", qg_name(cnt), qg_name(cnt));
  omp_add(&s, "brr.anynz -, loop\nnop\nnop\nnop\nnop ; thrend\nnop\nnop\n");

  if (getenv("SLIMCC_QPU_DUMP"))
    fprintf(stderr, "---- QPU (%s:%d)\n%s----\n", vtok->file->name, vtok->line_no, s.p);
  uint32_t *words;
  char err[160];
  int n = qpu_asm(s.p, &words, err, sizeof err);
  if (n < 0) {
    // ここに来るのはこの変換の誤り。CPU で動かす
    res.why = arena_format(&ast_arena, "internal error in the GPU code: %s", err);
  } else {
    OmpStr w = {0};
    for (int k = 0; k < 2 * n; k++)
      omp_addf(&w, "%s0x%xU", k ? ", " : "", words[k]);
    free(words);
    res.words = w.p;
    res.ncode = n;
    res.narr = g->narr;
    res.nsc = g->nsc;
    OmpStr a = {0};
    for (int j = 0; j < g->narr; j++) {
      omp_addf(&a, "%s(void *)(%.*s)", j ? ", " : "", g->arr_tok[j]->len, g->arr_tok[j]->loc);
      if (g->arr_written[j])
        res.wmask |= 1u << j;
    }
    for (int k = 0; k < g->nsc; k++)
      omp_addf(&a, "%s(void *)&(%.*s)", g->narr + k ? ", " : "", g->sc_tok[k]->len, g->sc_tok[k]->loc);
    res.args = a.p;
    res.wmask |= (unsigned)(g->nops < 1023 ? g->nops : 1023) << 8 | (unsigned)(g->nmem < 255 ? g->nmem : 255) << 18;
  }
  free(s.p);
  free(g->text.p);
  free(g);
  return res;
}
