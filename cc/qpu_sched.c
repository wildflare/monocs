// OpenMP の target を GPU に: 命令の並べ替えと組み合わせ

#include "qpu_int.h"

// ---- int の掛け算・割り算 ----
// シフトの数 k（0〜31）の小さな即値（QPU のシフトは下の 5 ビットだけを見る: -16 は 16。実機で確かめた）
// ---- 命令の並べ替えと組み合わせ（2026-12-04）----
// QPU は 1 つの命令で add の側と mul の側の 2 つの演算をする。作ったアセンブリ（1 行に 1 つの演算）を、ラベル・分岐
// （と後ろの 3 命令）・特別なレジスタ（vpm・DMA・TMU・SFU・r4・r5・unif など）を使う行で区切った塊ごとに、依存を
// 守って並べ直し、add の側と mul の側を 1 つの命令にまとめる（リスト・スケジューリング）。塊の中の nop は外し、
// regfile を書いてすぐ次で読む所には nop を入れ直す。まとめた命令が組み立てられるか（読む口・書く先）は qpu_asm で
// 1 行ずつ確かめる。組み立てた全体が通らなければ、並べ替えない元のものを使う。SLIMCC_QPU_NO_SCHED=1 で切る。
#define QS_MAX 4096

static bool qs_is_reg(const char *t) {
  return (t[0] == 'r' && t[1] >= '0' && t[1] <= '3' && !t[2]) ||
         ((t[0] == 'r') && (t[1] == 'a' || t[1] == 'b') && (t[2] >= '0' && t[2] <= '9'));
}

static bool qs_is_rf(const char *t) {
  return t[0] == 'r' && (t[1] == 'a' || t[1] == 'b') && (t[2] >= '0' && t[2] <= '9');
}

// 1 行を読む。並べ替えられる演算かを決める
void qs_parse(QsLine *l, const char *s, size_t n) {
  memset(l, 0, sizeof *l);
  if (n >= sizeof l->text)
    n = sizeof l->text - 1;
  memcpy(l->text, s, n);
  l->text[n] = '\0';
  l->kind = 2;
  if (n && l->text[n - 1] == ':') {
    l->kind = 3;
    return;
  }
  if (!strcmp(l->text, "nop")) {
    l->kind = 1;
    return;
  }
  if (strchr(l->text, ';'))
    return;
  static const char *const special[] = {"vpm", "vw_", "vr_", "unif", "tmu", "sfu", "r4", "r5", "mutex", "host_int",
                                        "varying", "ldi", "brr", "sacq", "srel", "nop"};
  for (size_t i = 0; i < sizeof special / sizeof *special; i++)
    if (strstr(l->text, special[i]))
      return;
  char op[24];
  int k = 0;
  const char *p = l->text;
  while (*p && *p != ' ' && k < (int)sizeof op - 1)
    op[k++] = *p++;
  op[k] = '\0';
  l->cond = strstr(op, ".if") != NULL;
  l->setf = strstr(op, ".setf") != NULL;
  char *dot = strchr(op, '.');
  if (dot)
    *dot = '\0';
  static const char *const addops[] = {"fadd", "fsub", "fmin", "fmax", "fminabs", "fmaxabs", "ftoi", "itof", "add",
                                       "sub", "shr", "asr", "ror", "shl", "min", "max", "and", "or", "xor", "not",
                                       "clz"};
  static const char *const mulops[] = {"fmul", "mul24", "v8muld", "v8min", "v8max"};
  for (size_t i = 0; i < sizeof addops / sizeof *addops; i++)
    if (!strcmp(op, addops[i]))
      l->side = 1;
  for (size_t i = 0; i < sizeof mulops / sizeof *mulops; i++)
    if (!strcmp(op, mulops[i]))
      l->side = 2;
  if (!strcmp(op, "mov"))
    l->side = 3;
  if (!l->side)
    return;
  // オペランド
  char tok[4][16];
  int nt = 0;
  while (*p && nt < 4) {
    while (*p == ' ' || *p == ',')
      p++;
    int m = 0;
    while (*p && *p != ',' && *p != ' ' && m < 15)
      tok[nt][m++] = *p++;
    tok[nt][m] = '\0';
    if (m)
      nt++;
  }
  if (nt < 2)
    return;
  if (strcmp(tok[0], "-")) {
    if (!qs_is_reg(tok[0]))
      return;
    snprintf(l->dst, sizeof l->dst, "%s", tok[0]);
  }
  for (int i = 1; i < nt; i++)
    if (qs_is_reg(tok[i]))
      snprintf(l->src[l->nsrc++], sizeof l->src[0], "%s", tok[i]);
  l->kind = 0;
}

static bool qs_reads(const QsLine *l, const char *r) {
  for (int i = 0; i < l->nsrc; i++)
    if (!strcmp(l->src[i], r))
      return true;
  // 条件付きで書くものは、書かない要素で前の値を残す（読むのと同じ）
  return l->cond && l->dst[0] && !strcmp(l->dst, r);
}

// j（前）の後に i を置くときの最小の間（命令の数。0 なら同じ命令に入れてよい）。依存がなければ -1
static int qs_dep(const QsLine *j, const QsLine *i) {
  int d = -1;
  if (j->dst[0] && qs_reads(i, j->dst))
    d = qs_is_rf(j->dst) ? 2 : 1;          // regfile は 1 命令あける
  if (j->dst[0] && !strcmp(j->dst, i->dst) && d < 1)
    d = 1;
  if (j->setf && (i->cond || i->setf) && d < 1)
    d = 1;
  if (i->dst[0] && qs_reads(j, i->dst) && d < 0)
    d = 0;                                 // 前が読む所を書く: 同じ命令なら前の値を読む
  if (j->cond && i->setf && d < 0)
    d = 0;
  return d;
}

// a（add の側）と m（mul の側）を 1 つの命令にした行が組み立てられるか
static bool qs_pair_text(const QsLine *a, const QsLine *m, char *out, size_t n) {
  if (m->setf)
    return false;
  snprintf(out, n, "%s ; %s", a->text, m->text);
  uint32_t *w;
  char err[160];
  int r = qpu_asm(out, &w, err, sizeof err);
  if (r < 0) {
    if (!strcmp(err, "out of memory"))
      slimcc_out_of_memory();   // 組み立てられないのではない。黙って詰め方を変えない
    return false;
  }
  free(w);
  return r == 1;
}

// 書き出す行と、その命令が書いた regfile（あれば 2 つまで）
typedef struct {
  OmpStr *out;
  char wrote[2][8];      // 直前の命令が書いた regfile
} QsOut;

static void qs_emit(QsOut *o, const char *text, const char *w1, const char *w2) {
  omp_add(o->out, text);
  omp_add(o->out, "\n");
  snprintf(o->wrote[0], 8, "%s", w1 && qs_is_rf(w1) ? w1 : "");
  snprintf(o->wrote[1], 8, "%s", w2 && qs_is_rf(w2) ? w2 : "");
}

// 区切りの行・ラベルの前に、その行が直前の命令の書いた regfile を読むなら nop（区切りの行は名前が出ていれば読むとみなす）
static void qs_guard(QsOut *o, const char *text) {
  for (int k = 0; k < 2; k++) {
    const char *w = o->wrote[k];
    if (!w[0])
      continue;
    for (const char *p = strstr(text, w); p; p = strstr(p + 1, w))
      if (!qs_alnum(p[strlen(w)]) && (p == text || !qs_alnum(p[-1]))) {
        qs_emit(o, "nop", NULL, NULL);
        return;
      }
  }
}

// i を命令 c に置けるか（first が同じ命令に入れる相手。なければ -1）
static bool qs_ready(QsOut *o, QsLine *L, const int *cyc, int i, int c, int first) {
  for (int j = 0; j < i; j++) {
    int d = qs_dep(&L[j], &L[i]);
    if (d < 0)
      continue;
    if (j == first) {
      if (d > 0)
        return false;
    } else if (cyc[j] < 0 || cyc[j] + d > c)
      return false;
  }
  if (first > i && qs_dep(&L[i], &L[first]) > 0)
    return false;
  if (c == 0)
    for (int s = 0; s < L[i].nsrc; s++)
      for (int k = 0; k < 2; k++)
        if (o->wrote[k][0] && !strcmp(L[i].src[s], o->wrote[k]))
          return false;
  return true;
}

static void qs_block(QsOut *o, QsLine *L, int n) {
  int *cyc = malloc(sizeof(int) * (size_t)n), *height = malloc(sizeof(int) * (size_t)n);
  bool *tried = malloc((size_t)n);
  // 終わりまでの最も長い道（優先の順）
  for (int i = n - 1; i >= 0; i--) {
    height[i] = 1;
    for (int k = i + 1; k < n; k++) {
      int d = qs_dep(&L[i], &L[k]);
      if (d >= 0 && height[k] + d > height[i])
        height[i] = height[k] + d;
    }
    cyc[i] = -1;
  }
  int done = 0;
  for (int c = 0; done < n; c++) {
    int first = -1;
    for (int i = 0; i < n; i++)
      if (cyc[i] < 0 && qs_ready(o, L, cyc, i, c, -1) && (first < 0 || height[i] > height[first]))
        first = i;
    if (first < 0) {
      qs_emit(o, "nop", NULL, NULL);
      continue;
    }
    // 組む相手: 側が違い、同じ命令に置けるもの。高いものから試す
    memset(tried, 0, (size_t)n);
    char t[200];
    int second = -1;
    for (int tries = 0; tries < 6 && second < 0; tries++) {
      int best = -1;
      for (int i = 0; i < n; i++) {
        if (cyc[i] >= 0 || i == first || tried[i])
          continue;
        const QsLine *a = &L[first], *b = &L[i];
        if (!((a->side & 1 && b->side & 2) || (a->side & 2 && b->side & 1)))
          continue;
        if (qs_ready(o, L, cyc, i, c, first) && (best < 0 || height[i] > height[best]))
          best = i;
      }
      if (best < 0)
        break;
      tried[best] = true;
      const QsLine *a = &L[first], *b = &L[best];
      if (((a->side & 1) && (b->side & 2) && qs_pair_text(a, b, t, sizeof t)) ||
          ((b->side & 1) && (a->side & 2) && qs_pair_text(b, a, t, sizeof t)))
        second = best;
    }
    cyc[first] = c;
    done++;
    if (second >= 0) {
      cyc[second] = c;
      done++;
      qs_emit(o, t, L[first].dst, L[second].dst);
    } else
      qs_emit(o, L[first].text, L[first].dst, NULL);
  }
  free(cyc);
  free(height);
  free(tried);
}

char *qg_schedule(const char *src) {
  int cap = 64, n = 0;
  QsLine *L = malloc(sizeof(QsLine) * cap);
  for (const char *s = src; *s;) {
    const char *e = strchr(s, '\n');
    size_t len = e ? (size_t)(e - s) : strlen(s);
    if (n == cap)
      L = realloc(L, sizeof(QsLine) * (cap *= 2));
    qs_parse(&L[n++], s, len);
    s += len + (e != NULL);
  }
  // 分岐の後ろの 3 命令は動かさない
  for (int i = 0; i < n; i++)
    if (!strncmp(L[i].text, "brr", 3))
      for (int k = i + 1, m = 0; k < n && m < 3; k++)
        if (L[k].kind != 3) {
          L[k].kind = 2;
          m++;
        }
  OmpStr out = {0};
  QsOut o = {&out, {"", ""}};
  for (int i = 0; i < n;) {
    if (L[i].kind == 2 || L[i].kind == 3) {
      qs_guard(&o, L[i].text);
      if (L[i].kind == 3) {
        omp_add(&out, L[i].text);
        omp_add(&out, "\n");
      } else {
        // 区切りの行が書く regfile（名前が出ているものは書くとみなす。先頭のオペランド）
        char d[8] = "";
        const char *p = strchr(L[i].text, ' ');
        if (p) {
          while (*p == ' ')
            p++;
          int m = 0;
          while (p[m] && p[m] != ',' && p[m] != ' ' && m < 7)
            m++;
          snprintf(d, sizeof d, "%.*s", m, p);
        }
        qs_emit(&o, L[i].text, d, NULL);
      }
      i++;
      continue;
    }
    // 塊: 並べ替える演算と nop の続き
    int j = i;
    while (j < n && (L[j].kind == 0 || L[j].kind == 1) && j - i < QS_MAX)
      j++;
    QsLine *B = malloc(sizeof(QsLine) * (size_t)(j - i));
    int nb = 0;
    for (int k = i; k < j; k++)
      if (L[k].kind == 0)
        B[nb++] = L[k];
    if (nb)
      qs_block(&o, B, nb);
    else
      for (int k = i; k < j; k++)
        qs_emit(&o, "nop", NULL, NULL);
    free(B);
    i = j;
  }
  free(L);
  return out.p;
}
