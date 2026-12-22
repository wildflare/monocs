// 内蔵アセンブラ: .macro と .endm

#include "asm_int.h"

//
// 文の処理
//

TLS static Macro *asm_macros;
TLS Macro *asm_defining_macro;
TLS static int macro_depth, macro_counter;

void asm_free_macros(void) {
  while (asm_macros) {
    Macro *m = asm_macros->next;
    free(asm_macros->name);
    for (int i = 0; i < asm_macros->nparam; i++) {
      free(asm_macros->params[i]);
      free(asm_macros->defaults[i]);
    }
    free(asm_macros->body);
    free(asm_macros);
    asm_macros = m;
  }
  asm_defining_macro = NULL;
  macro_depth = macro_counter = 0;
}

Macro *asm_find_macro(const char *name) {
  for (Macro *m = asm_macros; m; m = m->next)
    if (!strcmp(m->name, name))
      return m;
  return NULL;
}

void asm_dir_macro(const char *args) {
  const char *p = skip_space(args);
  char *name = read_symbol(&p, p);
  if (!name)
    asm_error("expected a macro name");
  Macro *m = calloc(1, sizeof(Macro));
  m->name = strdup(name);
  for (;;) {
    p = skip_space(p);
    if (*p == ',')
      p = skip_space(p + 1);
    if (!*p)
      break;
    const char *start = p;
    while (is_sym_char(*p))
      p++;
    if (p == start)
      asm_error("bad macro parameter: '%s'", start);
    if (m->nparam == 32)
      asm_error("too many macro parameters");
    m->params[m->nparam] = strndup(start, p - start);
    p = skip_space(p);
    if (*p == '=') {
      p = skip_space(p + 1);
      start = p;
      while (*p && *p != ',' && *p != ' ' && *p != '\t')
        p++;
      m->defaults[m->nparam] = strndup(start, p - start);
    }
    m->nparam++;
  }
  m->next = asm_macros;
  asm_macros = m;
  asm_defining_macro = m;
}

#define MACRO_MAX_ARGS 32

// 引数を分ける（カンマ、またはカンマがなければ空白。引数が 1 つなら全体）。返すのは数
static int split_macro_args(Macro *m, const char *args, char **vals) {
  char *buf = tmp_strdup(skip_space(args));
  int nval = 0;
  if (m->nparam == 1) {
    if (*buf)
      vals[nval++] = buf;
  } else if (*buf) {
    bool comma = strchr(buf, ',') != NULL;
    char *p = buf;
    for (;;) {
      p = (char *)skip_space(p);
      if (nval == MACRO_MAX_ARGS)
        asm_error("too many macro arguments");
      vals[nval++] = p;
      while (*p && *p != ',' && (comma || (*p != ' ' && *p != '\t')))
        p++;
      if (!*p)
        break;
      *p++ = '\0';
      if (!comma && !*skip_space(p))
        break;
    }
  }
  for (int i = 0; i < nval; i++) {
    // 末尾の空白を取る
    char *e = vals[i] + strlen(vals[i]);
    while (e > vals[i] && (e[-1] == ' ' || e[-1] == '\t'))
      *--e = '\0';
  }
  return nval;
}

// v が name=value の形なら、その名前の引数の番号と、*value に値。違えば -1
static int keyword_arg(Macro *m, char *v, char **value) {
  char *q = v;
  while (is_sym_char(*q))
    q++;
  if (q == v || *q != '=')
    return -1;
  int k = -1;
  for (int j = 0; j < m->nparam; j++)
    if (strlen(m->params[j]) == (size_t)(q - v) && !strncmp(m->params[j], v, q - v))
      k = j;
  *value = q + 1;
  return k;
}

// キーワード引数（name=value）を、その名前の引数に当てる。それ以外は前から順に
static void assign_macro_args(Macro *m, char **vals, int nval) {
  char *args[MACRO_MAX_ARGS] = {0};
  int pos = 0;
  for (int i = 0; i < nval; i++) {
    char *value;
    int k = keyword_arg(m, vals[i], &value);
    if (k >= 0) {
      args[k] = value;
      continue;
    }
    while (pos < m->nparam && args[pos])
      pos++;
    if (pos >= m->nparam)
      asm_error("too many arguments for macro '%s'", m->name);
    args[pos++] = vals[i];
  }
  for (int i = 0; i < m->nparam; i++)
    vals[i] = args[i] ? args[i] : "";
}

// p（\ を指す）を置き換える文字列と、読んだ長さ。置き換えないなら NULL。num は \@（展開の番号）の置き場所
static const char *macro_subst(Macro *m, char **vals, const char *p, int id, char num[16], size_t *skip) {
  if (p[1] == '@') {
    snprintf(num, 16, "%d", id);
    *skip = 2;
    return num;
  }
  if (p[1] == '(' && p[2] == ')') {
    *skip = 3;
    return "";
  }
  const char *q = p + 1;
  while (is_sym_char(*q))
    q++;
  for (int i = 0; i < m->nparam; i++)
    if (strlen(m->params[i]) == (size_t)(q - p - 1) && !strncmp(m->params[i], p + 1, q - p - 1)) {
      *skip = q - p;
      return *vals[i] ? vals[i] : m->defaults[i] ? m->defaults[i] : "";
    }
  return NULL;
}

void asm_expand_macro(Macro *m, const char *args) {
  if (++macro_depth > 100)
    asm_error("macro nesting too deep");

  char *vals[MACRO_MAX_ARGS] = {0};
  int nval = split_macro_args(m, args, vals);
  if (nval > m->nparam)
    asm_error("too many arguments for macro '%s'", m->name);
  assign_macro_args(m, vals, nval);

  // 本体の \名前 を置き換える
  size_t cap = m->len * 2 + 64, len = 0;
  char *out = tmp_alloc(cap);
  int id = macro_counter++;
  for (const char *p = m->body; *p;) {
    char num[16];
    size_t skip = 1;
    const char *rep = *p == '\\' ? macro_subst(m, vals, p, id, num, &skip) : NULL;
    if (!rep) {
      rep = num;
      num[0] = *p;
      num[1] = '\0';
    }
    size_t rl = strlen(rep);
    if (len + rl + 1 >= cap) {
      while (len + rl + 1 >= cap)
        cap *= 2;
      out = memcpy(tmp_alloc(cap), out, len);
    }
    memcpy(out + len, rep, rl);
    len += rl;
    p += skip;
  }
  out[len] = '\0';

  int line = asm_src_line;
  assemble_text(out);
  asm_src_line = line;
  macro_depth--;
}
