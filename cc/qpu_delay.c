// OpenMP の target を GPU に: 分岐の遅延を埋める

#include "qpu_int.h"

// 分岐の遅延の 3 命令を埋める: ループの戻りの分岐 brr.anynz -, L の後ろの nop に、L の先頭の命令を写し、分岐の先を
// 写した分の後ろ（新しいラベル）にする。写した命令はループを出るときにも動くので、写せるのは
//   - アキュムレーターだけに書き、ループを出た後でその値を読む前に書き直すもの（道をたどって確かめる）
//   - 条件 .ifnz で書くもの（brr.anynz が落ちるのはすべての要素の Z が立っているときなので、どれも書かない）
// で、フラグを変えず、特別なレジスタを使わないもの。
static int fd_nlines;
static const char **fd_lines;
static bool *fd_vis;      // 1 回の問い合わせでたどった飛び先（輪になった道を 2 回たどらない）

static size_t fd_len(int i) {
  return strcspn(fd_lines[i], "\n");
}

static bool fd_is_label(int i) {
  size_t n = fd_len(i);
  return n && fd_lines[i][n - 1] == ':';
}

static int fd_find_label(const char *name, size_t n) {
  for (int i = 0; i < fd_nlines; i++)
    if (fd_len(i) == n + 1 && !strncmp(fd_lines[i], name, n) && fd_lines[i][n] == ':')
      return i;
  return -1;
}

// 行 i に名前 r（アキュムレーター）が出るか。書くだけ（条件なしで先頭のオペランド、ほかに出ない）なら 2、
// 読むなら 1、出ないなら 0
static int fd_use(int i, const char *r) {
  size_t n = fd_len(i);
  const char *s = fd_lines[i];
  int res = 0;
  const char *part = s;
  while (part < s + n) {
    const char *e = memchr(part, ';', (size_t)(s + n - part));
    if (!e)
      e = s + n;
    // オペランドを順に
    const char *p = part;
    while (p < e && *p == ' ')
      p++;
    const char *op = p;
    while (p < e && *p != ' ')
      p++;
    bool cond = false;
    for (const char *c = op; c < p - 2; c++)
      if (c[0] == '.' && c[1] == 'i' && c[2] == 'f')
        cond = true;
    int idx = 0;
    while (p < e) {
      while (p < e && (*p == ' ' || *p == ','))
        p++;
      const char *t = p;
      while (p < e && *p != ',' && *p != ' ')
        p++;
      if (t == p)
        break;
      if ((size_t)(p - t) == strlen(r) && !strncmp(t, r, (size_t)(p - t))) {
        if (idx == 0 && !cond) {
          if (!res)
            res = 2;
        } else
          return 1;
      }
      idx++;
    }
    part = e + 1;
  }
  return res;
}

// 行 i から先で、アキュムレーター r を読む前に必ず書き直すか（depth は分岐をたどる深さ）
static bool fd_dead(int i, const char *r, int depth) {
  if (i < fd_nlines) {
    if (fd_vis[i])
      return true;          // 前にたどった所（そこから先は調べている）
    fd_vis[i] = true;
  }
  for (; i < fd_nlines; i++) {
    if (fd_is_label(i))
      continue;
    if (!strncmp(fd_lines[i], "brr", 3)) {
      // 遅延の 3 命令の後、飛ぶ先と（条件付きなら）続き
      if (depth > 32)
        return false;
      int k = i + 1, m = 0;
      for (; k < fd_nlines && m < 3; k++) {
        if (fd_is_label(k))
          continue;
        int u = fd_use(k, r);
        if (u == 1)
          return false;
        if (u == 2)
          return true;
        m++;
      }
      const char *c = strchr(fd_lines[i], ',');
      if (!c || c > fd_lines[i] + fd_len(i))
        return false;
      c++;
      while (*c == ' ')
        c++;
      size_t n = fd_len(i) - (size_t)(c - fd_lines[i]);
      int t = fd_find_label(c, n);
      if (t < 0 || !fd_dead(t, r, depth + 1))
        return false;
      if (!strncmp(fd_lines[i], "brr ", 4) || !strncmp(fd_lines[i], "brr -", 5))
        return true;                 // 条件なしの分岐
      i = k - 1;
      depth++;
      continue;
    }
    int u = fd_use(i, r);
    if (u == 1)
      return false;
    if (u == 2)
      return true;
  }
  return true;                       // 終わり（thrend の後）
}

// 写せる命令か（exit はループを出たときに続く行）
static bool fd_movable(int i, int exit) {
  const char *s = fd_lines[i];
  size_t n = fd_len(i);
  char buf[160];
  if (n >= sizeof buf || fd_is_label(i) || !strncmp(s, "brr", 3) || !strncmp(s, "nop", 3) || !strncmp(s, "ldi", 3))
    return false;
  memcpy(buf, s, n);
  buf[n] = '\0';
  static const char *const special[] = {"vpm", "vw_", "vr_", "unif", "tmu", "sfu", "r4", "r5", "mutex", "host_int",
                                        "varying", "thrend", "rot", ".setf", "sacq", "srel", "elem_num", "qpu_num"};
  for (size_t k = 0; k < sizeof special / sizeof *special; k++)
    if (strstr(buf, special[k]))
      return false;
  for (char *part = buf; part;) {
    char *e = strchr(part, ';');
    if (e)
      *e = '\0';
    char *p = part;
    while (*p == ' ')
      p++;
    char *op = p;
    while (*p && *p != ' ')
      p++;
    char save = *p;
    *p = '\0';
    bool ifnz = strstr(op, ".ifnz") != NULL, cond = strstr(op, ".if") != NULL;
    *p = save;
    while (*p == ' ')
      p++;
    char d[8];
    int m = 0;
    while (p[m] && p[m] != ',' && p[m] != ' ' && m < 7)
      m++;
    snprintf(d, sizeof d, "%.*s", m, p);
    if (strcmp(d, "-") && !ifnz) {
      bool acc = d[0] == 'r' && d[1] >= '0' && d[1] <= '3' && !d[2];
      memset(fd_vis, 0, (size_t)fd_nlines);
      if (!acc || cond || !fd_dead(exit, d, 0))
        return false;
    }
    part = e ? e + 1 : NULL;
  }
  return true;
}

char *qg_fill_delay(const char *src) {
  int cap = 64;
  fd_nlines = 0;
  fd_lines = malloc(sizeof(char *) * cap);
  for (const char *p = src; *p;) {
    if (fd_nlines == cap)
      fd_lines = realloc(fd_lines, sizeof(char *) * (cap *= 2));
    fd_lines[fd_nlines++] = p;
    const char *e = strchr(p, '\n');
    p = e ? e + 1 : p + strlen(p);
  }
  fd_vis = malloc((size_t)fd_nlines + 1);
  // 決める: 分岐の行ごとに、写す数 k と、ラベルを置く行
  int *kk = calloc((size_t)fd_nlines + 1, sizeof(int)), *lab_at = calloc((size_t)fd_nlines + 1, sizeof(int));
  bool any = false;
  for (int i = 0; i + 3 < fd_nlines; i++) {
    if (strncmp(fd_lines[i], "brr.anynz -, ", 13) || strncmp(fd_lines[i + 1], "nop\n", 4) ||
        strncmp(fd_lines[i + 2], "nop\n", 4) || strncmp(fd_lines[i + 3], "nop\n", 4))
      continue;
    int t = fd_find_label(fd_lines[i] + 13, fd_len(i) - 13);
    if (t < 0 || t >= i)
      continue;
    int k = 0;
    while (k < 3 && t + 1 + k < i && !fd_is_label(t + 1 + k) && !lab_at[t + 1 + k] && fd_movable(t + 1 + k, i + 4))
      k++;
    if (k) {
      kk[i] = k;
      lab_at[t + 1 + k] = i + 1;    // ここに置くラベルは、分岐 i の番号
      any = true;
    }
  }
  OmpStr out = {0};
  if (any)
    for (int i = 0; i < fd_nlines; i++) {
      if (lab_at[i])
        omp_addf(&out, "dslot%d:\n", lab_at[i] - 1);
      if (kk[i]) {
        int t = fd_find_label(fd_lines[i] + 13, fd_len(i) - 13);
        omp_addf(&out, "brr.anynz -, dslot%d\n", i);
        for (int m = 0; m < 3 - kk[i]; m++)
          omp_add(&out, "nop\n");
        for (int m = 0; m < kk[i]; m++)
          omp_addf(&out, "%.*s\n", (int)fd_len(t + 1 + m), fd_lines[t + 1 + m]);
        i += 3;
        continue;
      }
      omp_addf(&out, "%.*s\n", (int)fd_len(i), fd_lines[i]);
    }
  free(kk);
  free(lab_at);
  free(fd_lines);
  free(fd_vis);
  return any ? out.p : NULL;
}
