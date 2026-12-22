// コード生成: 変数の表（run -g）

#include "gen_int.h"

// run -g の変数の表（.slimcc_vars。os/slimcc/run.c が落ちたときと、run -d のデバッガー（os/arch/aarch64/debug.c）が
// 読む。2026-12-03、型の形は 2026-12-04）。表ごとに:
//   .quad 関数（0 なら大域変数の表）, .quad 数, .quad 構造体の表の文字列
//   変数ごとに .quad 名前, .quad 型の文字列, .quad 番地（局所変数は x29 からの位置、大域変数は記号）, .long 大きさ, .long 種類
// 型の文字列は「表示用の名前|型の形」。型の形（os/arch/aarch64/debug.c が読む）:
//   v void, b _Bool, c・C char（符号あり・なし）, iN・uN 整数（N バイト）, f float, d double, L long double,
//   pT T へのポインタ, F 関数, aN:T 長さ N の配列, sK 構造体の表の K 番目, xN わからない N バイト
// 構造体の表は「;」で区切った項目で、K 番目は SN{メンバー,…}（共用体も同じ）。メンバーは 名前@位置:型 か、
// ビットフィールドなら 名前@位置:kビットの位置.幅.(s|u)。名前のないメンバー（無名の構造体）は名前が空
enum { DV_SIGNED = 1, DV_UNSIGNED, DV_BOOL, DV_FLOAT, DV_DOUBLE, DV_PTR, DV_CHARPTR, DV_CHARARRAY, DV_OTHER, DV_CHAR };

static bool is_char_type(Type *ty) {
  return ty->kind == TY_CHAR || ty->kind == TY_PCHAR;
}

static void type_str(Type *ty, char *buf, size_t cap) {
  if (cap < 2) {
    if (cap) *buf = '\0';
    return;
  }
  if ((ty->qual & Q_CONST) && ty->kind != TY_PTR && ty->kind != TY_ARRAY && cap > 7) {
    memcpy(buf, "const ", 6);
    Type t2 = *ty;
    t2.qual &= ~Q_CONST;
    type_str(&t2, buf + 6, cap - 6);
    return;
  }
  const char *u = ty->is_unsigned ? "unsigned " : "";
  switch (ty->kind) {
  case TY_VOID: snprintf(buf, cap, "void"); return;
  case TY_BOOL: snprintf(buf, cap, "_Bool"); return;
  case TY_PCHAR: snprintf(buf, cap, "char"); return;
  case TY_CHAR: snprintf(buf, cap, "%schar", ty->is_unsigned ? "unsigned " : "signed "); return;
  case TY_SHORT: snprintf(buf, cap, "%sshort", u); return;
  case TY_INT: snprintf(buf, cap, "%sint", u); return;
  case TY_LONG: snprintf(buf, cap, "%slong", u); return;
  case TY_LONGLONG: snprintf(buf, cap, "%slong long", u); return;
  case TY_FLOAT: snprintf(buf, cap, "float"); return;
  case TY_DOUBLE: snprintf(buf, cap, "double"); return;
  case TY_LDOUBLE: snprintf(buf, cap, "long double"); return;
  case TY_STRUCT:
  case TY_UNION: {
    const char *k = ty->kind == TY_STRUCT ? "struct" : "union";
    if (ty->tag)
      snprintf(buf, cap, "%s %.*s", k, ty->tag->len, ty->tag->loc);
    else
      snprintf(buf, cap, "%s", k);
    return;
  }
  case TY_PTR:
    if (ty->base && (ty->base->kind == TY_FUNC || ty->base->kind == TY_FUNC_INCMP)) {
      snprintf(buf, cap, "function pointer");
      return;
    }
    if (ty->base) {
      type_str(ty->base, buf, cap);
      size_t n = strlen(buf);
      snprintf(buf + n, cap - n, n && buf[n - 1] == '*' ? "*" : " *");
      return;
    }
    break;
  case TY_ARRAY:
    if (ty->base) {
      type_str(ty->base, buf, cap);
      size_t n = strlen(buf);
      snprintf(buf + n, cap - n, "[%" PRIi64 "]", ty->array_len);
      return;
    }
    break;
  default:
    break;
  }
  snprintf(buf, cap, "?");
}

static int dv_kind(Type *ty) {
  switch (ty->kind) {
  case TY_BOOL: return DV_BOOL;
  case TY_PCHAR:
  case TY_CHAR: return DV_CHAR;
  case TY_SHORT:
  case TY_INT:
  case TY_LONG:
  case TY_LONGLONG: return ty->is_unsigned ? DV_UNSIGNED : DV_SIGNED;
  case TY_FLOAT: return DV_FLOAT;
  case TY_DOUBLE: return DV_DOUBLE;
  case TY_PTR: return ty->base && is_char_type(ty->base) ? DV_CHARPTR : DV_PTR;
  case TY_ARRAY: return ty->base && is_char_type(ty->base) ? DV_CHARARRAY : DV_OTHER;
  default: return DV_OTHER;
  }
}

static void collect_dbg_vars(Scope *sc, Obj **list, int *n, int max) {
  int start = *n;
  for (Obj *var = sc->locals; var && *n < max; var = var->next) {
    if (!var->name || !var->name[0] || !strncmp(var->name, "__", 2) || var->ptr != x29 || var->reg)
      continue;
    list[(*n)++] = var;
  }
  for (int i = start, j = *n - 1; i < j; i++, j--) {   // 宣言の順に
    Obj *t = list[i];
    list[i] = list[j];
    list[j] = t;
  }
  for (Scope *sub = sc->children; sub; sub = sub->sibling_next)
    collect_dbg_vars(sub, list, n, max);
}

// 型の形を作る（上の説明）。構造体は表 dt_structs に足して番号で指す（連結リストのように自分を指すものも）
enum { DT_MAX_STRUCTS = 64 };

TLS static Type *dt_structs[DT_MAX_STRUCTS];
TLS static int dt_nstructs;

typedef struct {
  char *buf;
  size_t len, cap;
  bool full;
} DtBuf;

static void dt_put(DtBuf *b, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char tmp[64];
  int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
  va_end(ap);
  if (n < 0 || b->len + (size_t)n + 1 > b->cap) {
    b->full = true;
    return;
  }
  memcpy(b->buf + b->len, tmp, (size_t)n + 1);
  b->len += (size_t)n;
}

static int dt_struct_index(Type *ty) {
  Type *o = ty->origin ? ty->origin : ty;
  for (int i = 0; i < dt_nstructs; i++)
    if (dt_structs[i] == o)
      return i;
  if (dt_nstructs == DT_MAX_STRUCTS)
    return -1;
  dt_structs[dt_nstructs] = o;
  return dt_nstructs++;
}

static void type_desc(Type *ty, DtBuf *b, int depth) {
  if (depth > 16) {
    dt_put(b, "x%" PRIi64, ty->size < 0 ? (int64_t)0 : ty->size);
    return;
  }
  switch (ty->kind) {
  case TY_VOID: dt_put(b, "v"); return;
  case TY_BOOL: dt_put(b, "b"); return;
  case TY_PCHAR:
  case TY_CHAR: dt_put(b, ty->is_unsigned ? "C" : "c"); return;
  case TY_SHORT:
  case TY_INT:
  case TY_LONG:
  case TY_LONGLONG: dt_put(b, "%c%" PRIi64, ty->is_unsigned ? 'u' : 'i', ty->size); return;
  case TY_FLOAT: dt_put(b, "f"); return;
  case TY_DOUBLE: dt_put(b, "d"); return;
  case TY_LDOUBLE: dt_put(b, "L"); return;
  case TY_FUNC:
  case TY_FUNC_INCMP: dt_put(b, "F"); return;
  case TY_NULLPTR: dt_put(b, "pv"); return;
  case TY_PTR:
    dt_put(b, "p");
    if (ty->base)
      type_desc(ty->base, b, depth + 1);
    else
      dt_put(b, "v");
    return;
  case TY_ARRAY:
  case TY_ARRAY_INCMP:
  case TY_VLA:
    dt_put(b, "a%" PRIi64 ":", ty->kind == TY_ARRAY && ty->array_len > 0 ? ty->array_len : (int64_t)0);
    if (ty->base)
      type_desc(ty->base, b, depth + 1);
    else
      dt_put(b, "x0");
    return;
  case TY_STRUCT:
  case TY_UNION: {
    int k = ty->size >= 0 ? dt_struct_index(ty) : -1;
    if (k >= 0)
      dt_put(b, "s%d", k);
    else
      dt_put(b, "x%" PRIi64, ty->size < 0 ? (int64_t)0 : ty->size);
    return;
  }
  default:
    dt_put(b, "x%" PRIi64, ty->size < 0 ? (int64_t)0 : ty->size);
    return;
  }
}

// 型の文字列（表示用の名前|型の形）
static void type_full(Type *ty, char *buf, size_t cap) {
  type_str(ty, buf, cap);
  size_t n = strlen(buf);
  if (n + 2 >= cap)
    return;
  buf[n++] = '|';
  DtBuf b = {buf + n, 0, cap - n, false};
  b.buf[0] = '\0';
  type_desc(ty, &b, 0);
  if (b.full)
    snprintf(buf + n, cap - n, "x%" PRIi64, ty->size < 0 ? (int64_t)0 : ty->size);
}

// 構造体の表（dt_structs の順。メンバーの型が新しい構造体を足すので、増える間たどる）
static char *struct_table(void) {
  size_t cap = 1 << 14;
  char *out = calloc(1, cap);
  DtBuf b = {out, 0, cap, false};
  for (int i = 0; i < dt_nstructs; i++) {
    Type *ty = dt_structs[i];
    if (i)
      dt_put(&b, ";");
    dt_put(&b, "S%" PRIi64 "{", ty->size);
    bool first = true;
    for (Member *m = ty->members; m; m = m->next) {
      if (!first)
        dt_put(&b, ",");
      first = false;
      char name[80] = "";
      if (m->name)
        snprintf(name, sizeof name, "%.*s", (int)MIN(m->name->len, 79), m->name->loc);
      dt_put(&b, "%s@%" PRIi64 ":", name, m->offset);
      if (m->is_bitfield)
        dt_put(&b, "k%d.%d.%c", m->bit_offset, m->bit_width, m->ty->is_unsigned ? 'u' : 's');
      else
        type_desc(m->ty, &b, 1);
    }
    dt_put(&b, "}");
  }
  if (b.full)
    out[0] = '\0';  // 入りきらなければ表なし（構造体の中は見えない）
  return out;
}

static void emit_dbg_table(const char *fn_name, Obj **vars, int n, bool global) {
  int64_t id = count();
  char **types = calloc(n ? n : 1, sizeof(char *));
  dt_nstructs = 0;
  for (int i = 0; i < n; i++) {
    types[i] = calloc(1, 1024);
    type_full(vars[i]->ty, types[i], 1024);
  }
  char *structs = struct_table();
  Printstn(".pushsection .slimcc_vars,\"a\",@progbits");
  Printstn(".balign 8");
  if (fn_name)
    Printftn(".quad \"%s\"", fn_name);
  else
    Printstn(".quad 0");
  Printftn(".quad %d", n);
  Printftn(".quad .L.dvs.%" PRIi64, id);
  for (int i = 0; i < n; i++) {
    Printftn(".quad .L.dvn.%" PRIi64 ".%d", id, i);
    Printftn(".quad .L.dvt.%" PRIi64 ".%d", id, i);
    if (global)
      Printftn(".quad \"%s\"", asm_name(vars[i]));
    else
      Printftn(".quad %d", vars[i]->ofs);
    Printftn(".long %d", (int)MIN(vars[i]->ty->size, INT32_MAX));
    Printftn(".long %d", dv_kind(vars[i]->ty));
  }
  for (int i = 0; i < n; i++) {
    Printfsn(".L.dvn.%" PRIi64 ".%d:", id, i);
    Printftn(".asciz \"%s\"", vars[i]->name);
    Printfsn(".L.dvt.%" PRIi64 ".%d:", id, i);
    Printftn(".asciz \"%s\"", types[i]);
    free(types[i]);
  }
  Printfsn(".L.dvs.%" PRIi64 ":", id);
  Printftn(".asciz \"%s\"", structs);
  free(structs);
  free(types);
  Printstn(".balign 8");
  Printstn(".popsection");
}

void emit_var_table(Obj *fn, const char *fn_name) {
  enum { MAX_DBG = 256 };
  Obj *vars[MAX_DBG];
  int n = 0;
  if (lvar_ptr == x29)    // 境界の大きな変数のある関数（x19 が土台）は出さない
    collect_dbg_vars(fn->ty->scopes, vars, &n, MAX_DBG);
  emit_dbg_table(fn_name, vars, n, false);
}

// 大域変数の表（run -g。翻訳単位ごとに 1 つ。TLS は番地が違うので出さない）
void emit_global_var_table(Obj *prog) {
  int n = 0, cap = 64;
  Obj **vars = malloc(cap * sizeof(Obj *));
  for (Obj *var = prog; var; var = var->next) {
    if (!var->is_definition || !var->is_live || var->ty->kind == TY_FUNC || var->ty->kind == TY_ASM ||
        var->kind == OBJ_TLS || !var->name || !var->name[0] || !strncmp(var->name, "__", 2) ||
        strchr(var->name, '.') || strchr(var->name, '"'))
      continue;
    if (n == cap)
      vars = realloc(vars, (cap *= 2) * sizeof(Obj *));
    vars[n++] = var;
  }
  if (n)
    emit_dbg_table(NULL, vars, n, true);
  free(vars);
}
