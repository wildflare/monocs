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

char *qg_regfiles(const char *src) {
  int w[QF_NREG][QF_NREG];
  memset(w, 0, sizeof w);
  int hard[QF_NREG][QF_NREG];
  memset(hard, 0, sizeof hard);     // 1: 違う側でなければならない、2: 同じ側（動かさない組）
  int fixed[QF_NREG];
  bool used[QF_NREG] = {0};
  for (int i = 0; i < QF_NREG; i++)
    fixed[i] = -1;
  // 行に分け、ループの深さを数える
  int nl = 0, cap = 64;
  const char **ls = malloc(sizeof(char *) * cap);
  for (const char *p = src; *p;) {
    if (nl == cap)
      ls = realloc(ls, sizeof(char *) * (cap *= 2));
    ls[nl++] = p;
    const char *e = strchr(p, '\n');
    p = e ? e + 1 : p + strlen(p);
  }
  int *depth = calloc((size_t)nl + 1, sizeof(int));
  for (int i = 0; i < nl; i++)
    if (!strncmp(ls[i], "brr", 3)) {
      const char *c = strchr(ls[i], ',');
      if (!c)
        continue;
      c++;
      while (*c == ' ')
        c++;
      size_t n = strcspn(c, "\n");
      for (int k = 0; k < i; k++)
        if (!strncmp(ls[k], c, n) && ls[k][n] == ':')
          for (int m = k; m <= i; m++)
            depth[m]++;
    }
  QfPart *parts = calloc((size_t)nl * 2, sizeof(QfPart));
  int *side = calloc((size_t)nl, sizeof(int));
  for (int i = 0; i < nl; i++) {
    const char *e = ls[i] + strcspn(ls[i], "\n");
    const char *semi = memchr(ls[i], ';', (size_t)(e - ls[i]));
    qf_part(&parts[2 * i], ls[i], semi ? semi : e);
    if (semi) {
      const char *s2 = semi + 1;
      while (*s2 == ' ')
        s2++;
      if (strncmp(s2, "rot", 3))
        qf_part(&parts[2 * i + 1], s2, e);
      else
        parts[2 * i].special_a = true;
    } else
      parts[2 * i + 1].dst = -1;
    // 1 つの命令の中の決まり
    int rd[8], nr = 0;
    bool sa = false, sb = false;
    for (int h = 0; h < 2; h++) {
      QfPart *q = &parts[2 * i + h];
      for (int k = 0; k < q->nreads; k++)
        rd[nr++] = q->reads[k];
      sa |= q->special_a;
      sb |= q->special_b;
      if (q->dst >= 0)
        used[q->dst] = true;
    }
    for (int k = 0; k < nr; k++) {
      used[rd[k]] = true;
      if (sa)
        fixed[rd[k]] = rd[k] / 32;    // 今の側のまま（組み立てられていたので、それで合っている）
      if (sb)
        fixed[rd[k]] = rd[k] / 32;
      for (int m = 0; m < nr; m++)
        if (rd[k] != rd[m])
          hard[rd[k]][rd[m]] = 1;
    }
    int d0 = parts[2 * i].dst, d1 = parts[2 * i + 1].dst;
    if (d0 >= 0 && d1 >= 0 && d0 != d1)
      hard[d0][d1] = hard[d1][d0] = 1;
    // 並べ替えて組みたい相手: 1 つの演算の行で、add か mul か
    QsLine L;
    size_t len = strcspn(ls[i], "\n");
    qs_parse(&L, ls[i], len);
    side[i] = L.kind == 0 ? L.side : 0;
  }
  // 近い行の組: 側が違い（mov はどちらにも）、間にラベル・分岐がない
  for (int i = 0; i < nl; i++) {
    if (!side[i])
      continue;
    for (int k = i + 1; k < nl && k <= i + 4; k++) {
      if (!side[k]) {
        if (ls[k][strcspn(ls[k], "\n") - 1] == ':' || !strncmp(ls[k], "brr", 3))
          break;
        continue;
      }
      if (!((side[i] & 1 && side[k] & 2) || (side[i] & 2 && side[k] & 1)))
        continue;
      int wt = 1;
      for (int d = 0; d < depth[i] && d < 3; d++)
        wt *= 16;
      QfPart *a = &parts[2 * i], *b = &parts[2 * k];
      for (int x = 0; x < a->nreads; x++)
        for (int y = 0; y < b->nreads; y++)
          if (a->reads[x] != b->reads[y]) {
            w[a->reads[x]][b->reads[y]] += wt;
            w[b->reads[y]][a->reads[x]] += wt;
          }
      if (a->dst >= 0 && b->dst >= 0 && a->dst != b->dst) {
        w[a->dst][b->dst] += wt;
        w[b->dst][a->dst] += wt;
      }
    }
  }
  free(parts);
  free(side);
  free(depth);
  free(ls);
  // 組（違う側でなければならないレジスタのつながり）ごとに、側を入れ替えるかを決める
  int comp[QF_NREG], ncomp = 0;
  for (int i = 0; i < QF_NREG; i++)
    comp[i] = -1;
  bool comp_fixed[QF_NREG] = {0};
  for (int i = 0; i < QF_NREG; i++) {
    if (!used[i] || comp[i] >= 0)
      continue;
    int stack[QF_NREG], sp = 0;
    stack[sp++] = i;
    comp[i] = ncomp;
    while (sp) {
      int r = stack[--sp];
      if (fixed[r] >= 0)
        comp_fixed[ncomp] = true;
      for (int v = 0; v < QF_NREG; v++)
        if (hard[r][v] && used[v] && comp[v] < 0) {
          comp[v] = ncomp;
          stack[sp++] = v;
        }
    }
    ncomp++;
  }
  int file[QF_NREG];
  for (int i = 0; i < QF_NREG; i++)
    file[i] = i / 32;
  for (int iter = 0; iter < 8; iter++) {
    bool changed = false;
    for (int c = 0; c < ncomp; c++) {
      if (comp_fixed[c])
        continue;
      int gain = 0, na = 0, nb = 0;
      for (int r = 0; r < QF_NREG; r++) {
        if (!used[r])
          continue;
        if (comp[r] == c) {
          for (int v = 0; v < QF_NREG; v++)
            if (used[v] && comp[v] != c && w[r][v])
              gain += file[v] == file[r] ? w[r][v] : -w[r][v];
        } else if (file[r])
          nb++;
        else
          na++;
      }
      // 入れ替えた後に 32 個に収まるか
      int ca = 0, cb = 0;
      for (int r = 0; r < QF_NREG; r++)
        if (used[r] && comp[r] == c) {
          if (file[r])
            ca++;      // 入れ替えると A に来る数 = 今 B にある数
          else
            cb++;
        }
      if (gain > 0 && na + ca <= 32 && nb + cb <= 32) {
        for (int r = 0; r < QF_NREG; r++)
          if (used[r] && comp[r] == c)
            file[r] = !file[r];
        changed = true;
      }
    }
    if (!changed)
      break;
  }
  // 名前を付け直す（側ごとに、元の番号の順）
  int map[QF_NREG], next[2] = {0, 0};
  bool any = false;
  for (int r = 0; r < QF_NREG; r++)
    map[r] = r;
  for (int r = 0; r < QF_NREG; r++)
    if (used[r] && file[r] != r / 32)
      any = true;
  if (!any)
    return NULL;
  for (int r = 0; r < QF_NREG; r++)
    if (used[r])
      map[r] = file[r] * 32 + next[file[r]]++;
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
