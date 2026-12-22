// OpenMP の target を GPU に: regfile の A・B を付け直す

#include "qpu_int.h"

// regfile の A・B の割り当てを直す: 並べ替えで組みたい 2 つの演算が同じ側の regfile を読むと組めない（A・B から
// 1 つずつしか読めない）。近くにあり add と mul に分かれる演算どうしが読むレジスタ（ループの中ほど重く数える）を、
// 違う側に置く。1 つの命令が一緒に読むレジスタ（違う側でないと読めない）・一緒に書くレジスタは、組にして一緒に
// 動かす。小さな即値・elem_num・qpu_num と一緒に読むものは動かさない。名前を付け直した文を返す（NULL なら直さない）
#define QF_NREG 64

static int qf_reg_at(const char *p, const char *line) {
  if (p > line && qs_alnum(p[-1]))
    return -1;
  if (p[0] != 'r' || (p[1] != 'a' && p[1] != 'b') || p[2] < '0' || p[2] > '9')
    return -1;
  int n = p[2] - '0', m = 3;
  if (p[3] >= '0' && p[3] <= '9')
    n = n * 10 + p[3] - '0', m = 4;
  if (qs_alnum(p[m]) || n > 31)
    return -1;
  return (p[1] == 'b') * 32 + n;
}

typedef struct {
  int reads[4], nreads;     // この部分（; で分けたもの）が読む regfile
  int dst;                  // 書く regfile（-1）
  bool special_a, special_b;  // A・B の読み出しの枠をほかが使う（小さな即値・rot・qpu_num は B、elem_num は A）
} QfPart;

static void qf_part(QfPart *q, const char *s, const char *e) {
  memset(q, 0, sizeof *q);
  q->dst = -1;
  const char *p = s;
  while (p < e && *p == ' ')
    p++;
  const char *op = p;
  while (p < e && *p != ' ')
    p++;
  bool first = true;
  bool is_ldi = !strncmp(op, "ldi", 3) && op[3] == ' ';
  bool is_br = !strncmp(op, "brr", 3);
  while (p < e) {
    while (p < e && (*p == ' ' || *p == ','))
      p++;
    const char *t = p;
    while (p < e && *p != ',' && *p != ' ')
      p++;
    if (t == p)
      break;
    int r = qf_reg_at(t, s);
    if (first) {
      first = false;
      if (r >= 0)
        q->dst = r;
      continue;
    }
    if (is_ldi || is_br)
      continue;
    if (r >= 0) {
      if (q->nreads < 4)
        q->reads[q->nreads++] = r;
    } else if (!strncmp(t, "elem_num", 8))
      q->special_b = true;          // elem_num は A の 38 番を読む: 一緒に読む regfile は B に
    else if (!strncmp(t, "qpu_num", 7))
      q->special_a = true;
    else if ((*t >= '0' && *t <= '9') || *t == '-' || *t == '.')
      q->special_a = true;          // 小さな即値は B の枠: 一緒に読む regfile は A に
  }
}

typedef struct {
  // 行
  const char **ls;
  int nl;
  int *depth;               // ループの深さ
  QfPart *parts;            // 行ごとに 2 つ（; の前と後）
  int *side;                // 並べ替えで組みたい演算: 1 add、2 mul、3 どちらも、0 組めない
  // レジスタ
  bool used[QF_NREG];
  bool fixed[QF_NREG];      // 今の側のまま（組み立てられていたので、それで合っている）
  bool hard[QF_NREG][QF_NREG];  // 違う側でなければならない
  int w[QF_NREG][QF_NREG];  // 違う側だと得をする重み
  int file[QF_NREG];        // 置く側（0 A、1 B）
  int comp[QF_NREG];        // 組（hard のつながり）の番号
  bool comp_fixed[QF_NREG];
  int ncomp;
} QfRegs;

static size_t qf_len(const char *line) {
  return strcspn(line, "\n");
}

static void qf_split_lines(QfRegs *R, const char *src) {
  int cap = 64;
  R->ls = malloc(sizeof(char *) * cap);
  for (const char *p = src; *p;) {
    if (R->nl == cap)
      R->ls = realloc(R->ls, sizeof(char *) * (cap *= 2));
    R->ls[R->nl++] = p;
    const char *e = strchr(p, '\n');
    p = e ? e + 1 : p + strlen(p);
  }
  R->depth = calloc((size_t)R->nl + 1, sizeof(int));
  R->parts = calloc((size_t)R->nl * 2, sizeof(QfPart));
  R->side = calloc((size_t)R->nl, sizeof(int));
}

// 前に戻る分岐（brr.anynz -, L）から、ループの深さを数える
static void qf_loop_depth(QfRegs *R) {
  for (int i = 0; i < R->nl; i++) {
    const char *c = strncmp(R->ls[i], "brr", 3) ? NULL : strchr(R->ls[i], ',');
    if (!c)
      continue;
    c++;
    while (*c == ' ')
      c++;
    size_t n = qf_len(c);
    for (int k = 0; k < i; k++)
      if (!strncmp(R->ls[k], c, n) && R->ls[k][n] == ':')
        for (int m = k; m <= i; m++)
          R->depth[m]++;
  }
}

// i 行目を読み、1 つの命令の中の決まりを集める
static void qf_line(QfRegs *R, int i) {
  const char *s = R->ls[i], *e = s + qf_len(s);
  QfPart *q = &R->parts[2 * i];
  const char *semi = memchr(s, ';', (size_t)(e - s));
  qf_part(&q[0], s, semi ? semi : e);
  q[1].dst = -1;
  if (semi) {
    const char *s2 = semi + 1;
    while (*s2 == ' ')
      s2++;
    if (strncmp(s2, "rot", 3)) {
      qf_part(&q[1], s2, e);
    } else {
      q[0].special_a = true;
      q[1].dst = 0;     // ra0 を書くとみなす（本当は書かない。余分な決まりが付くだけ。外すと出る機械語が変わる）
    }
  }
  int rd[8], nr = 0;
  for (int h = 0; h < 2; h++) {
    for (int k = 0; k < q[h].nreads; k++)
      rd[nr++] = q[h].reads[k];
    if (q[h].dst >= 0)
      R->used[q[h].dst] = true;
  }
  bool special = q[0].special_a || q[0].special_b || q[1].special_a || q[1].special_b;
  for (int k = 0; k < nr; k++) {
    R->used[rd[k]] = true;
    if (special)
      R->fixed[rd[k]] = true;
    for (int m = 0; m < nr; m++)
      if (rd[k] != rd[m])
        R->hard[rd[k]][rd[m]] = true;
  }
  int d0 = q[0].dst, d1 = q[1].dst;
  if (d0 >= 0 && d1 >= 0 && d0 != d1)
    R->hard[d0][d1] = R->hard[d1][d0] = true;
  // 並べ替えて組みたい相手: 1 つの演算の行で、add か mul か
  QsLine L;
  qs_parse(&L, s, (size_t)(e - s));
  R->side[i] = L.kind == 0 ? L.side : 0;
}

static void qf_add_weight(QfRegs *R, int a, int b, int wt) {
  if (a != b) {
    R->w[a][b] += wt;
    R->w[b][a] += wt;
  }
}

// 近い行の組: 側が違い（mov はどちらにも）、間にラベル・分岐がない
static void qf_weights(QfRegs *R) {
  for (int i = 0; i < R->nl; i++) {
    if (!R->side[i])
      continue;
    int wt = 1;
    for (int d = 0; d < R->depth[i] && d < 3; d++)
      wt *= 16;
    for (int k = i + 1; k < R->nl && k <= i + 4; k++) {
      if (!R->side[k]) {
        if (R->ls[k][qf_len(R->ls[k]) - 1] == ':' || !strncmp(R->ls[k], "brr", 3))
          break;
        continue;
      }
      if (!((R->side[i] & 1 && R->side[k] & 2) || (R->side[i] & 2 && R->side[k] & 1)))
        continue;
      QfPart *a = &R->parts[2 * i], *b = &R->parts[2 * k];
      for (int x = 0; x < a->nreads; x++)
        for (int y = 0; y < b->nreads; y++)
          qf_add_weight(R, a->reads[x], b->reads[y], wt);
      if (a->dst >= 0 && b->dst >= 0)
        qf_add_weight(R, a->dst, b->dst, wt);
    }
  }
}

// 違う側でなければならないレジスタのつながりを、組にする
static void qf_components(QfRegs *R) {
  for (int i = 0; i < QF_NREG; i++)
    R->comp[i] = -1;
  for (int i = 0; i < QF_NREG; i++) {
    if (!R->used[i] || R->comp[i] >= 0)
      continue;
    int stack[QF_NREG], sp = 0;
    stack[sp++] = i;
    R->comp[i] = R->ncomp;
    while (sp) {
      int r = stack[--sp];
      if (R->fixed[r])
        R->comp_fixed[R->ncomp] = true;
      for (int v = 0; v < QF_NREG; v++)
        if (R->hard[r][v] && R->used[v] && R->comp[v] < 0) {
          R->comp[v] = R->ncomp;
          stack[sp++] = v;
        }
    }
    R->ncomp++;
  }
}

// 組 c の側を入れ替えると得をし、32 個ずつに収まるなら入れ替える
static bool qf_try_swap(QfRegs *R, int c) {
  int gain = 0, n[2] = {0, 0};    // n は入れ替えた後の A・B の数
  for (int r = 0; r < QF_NREG; r++) {
    if (!R->used[r])
      continue;
    if (R->comp[r] != c) {
      n[R->file[r]]++;
      continue;
    }
    n[!R->file[r]]++;
    for (int v = 0; v < QF_NREG; v++)
      if (R->used[v] && R->comp[v] != c)
        gain += R->file[v] == R->file[r] ? R->w[r][v] : -R->w[r][v];
  }
  if (gain <= 0 || n[0] > 32 || n[1] > 32)
    return false;
  for (int r = 0; r < QF_NREG; r++)
    if (R->used[r] && R->comp[r] == c)
      R->file[r] = !R->file[r];
  return true;
}

// 名前を付け直した文を作る（側ごとに、元の番号の順）。どれも動かなければ NULL
static char *qf_rename(QfRegs *R, const char *src) {
  int map[QF_NREG], next[2] = {0, 0};
  bool any = false;
  for (int r = 0; r < QF_NREG; r++) {
    map[r] = r;
    if (R->used[r]) {
      any |= R->file[r] != r / 32;
      map[r] = R->file[r] * 32 + next[R->file[r]]++;
    }
  }
  if (!any)
    return NULL;
  OmpStr out = {0};
  for (const char *p = src; *p;) {
    int r = qf_reg_at(p, src);
    if (r >= 0) {
      omp_addf(&out, "r%c%d", map[r] >= 32 ? 'b' : 'a', map[r] % 32);
      p += r % 32 >= 10 ? 4 : 3;
    } else {
      char c[2] = {*p, 0};
      omp_add(&out, c);
      p++;
    }
  }
  return out.p;
}

char *qg_regfiles(const char *src) {
  QfRegs *R = calloc(1, sizeof(QfRegs));
  qf_split_lines(R, src);
  qf_loop_depth(R);
  for (int i = 0; i < R->nl; i++)
    qf_line(R, i);
  qf_weights(R);
  qf_components(R);
  for (int i = 0; i < QF_NREG; i++)
    R->file[i] = i / 32;
  bool changed = true;
  for (int iter = 0; iter < 8 && changed; iter++) {
    changed = false;
    for (int c = 0; c < R->ncomp; c++)
      if (!R->comp_fixed[c] && qf_try_swap(R, c))
        changed = true;
  }
  char *out = qf_rename(R, src);
  free(R->parts);
  free(R->side);
  free(R->depth);
  free(R->ls);
  free(R);
  return out;
}
