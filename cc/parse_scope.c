// 構文解析: スコープ、名前の登録と検索、近い名前の案内

#include "parse_int.h"

TLS JumpContext *jump_ctx;
TLS PackStack pack_stk;
TLS Obj globals_head;
TLS Scope file_scope;

#ifdef SLIMCC_LIBRARY
// TLS の変数の初期値に TLS の変数のアドレスは使えない。ライブラリでは parse_reset が設定する
TLS Obj *globals;
TLS Scope *scope;
#else
Obj *globals = &globals_head;
Scope *scope = &file_scope;
#endif

TLS HashMap symbols;
TLS Obj *empty_name; // __func__ を関数の外で使ったときの空文字列
TLS int64_t anon_gvar_id;   // .L.gv.N の番号
TLS int lvar_cnt;           // 局所変数の番号（Obj の id）
TLS int64_t static_lvar_id; // .L.pv.N などの番号
TLS FuncContext *fnctx;
TLS HashMap file_strlits; // 関数の外の文字列リテラル（string_literal_var）
TLS bool *eval_recover;
TLS bool eval_strict;

bool leave_scope(void) {
  if (fnctx) {
    free(scope->vars.buckets);
    free(scope->tags.buckets);
  }
  bool has_label = scope->has_label;
  bool has_alloca = scope->has_alloca;
  scope = scope->parent;
  scope->has_label |= has_label;
  scope->has_alloca |= has_alloca;
  return !has_label;
}

Node *leave_stmt_scope(DeferStmt *defr, Node *stmt_node) {
  bool no_label = leave_scope();

  if (stmt_node->kind == ND_RETURN || stmt_node->kind == ND_GOTO)
    fnctx->defr = defr;

  if (defr == fnctx->defr && !stmt_node->next) {
    stmt_node->no_label = no_label;
    return stmt_node;
  }
  Node *blk = new_node(ND_BLOCK, stmt_node->tok);
  blk->dfr_from = fnctx->defr;
  blk->dfr_dest = fnctx->defr = defr;
  blk->blk.body = stmt_node;
  blk->no_label = no_label;
  return blk;
}

Scope *base_scope(void) {
  Scope *sc = scope;
  while (sc->parent && !sc->is_fn_base)
    sc = sc->parent;
  if (!sc->is_fn_base)
    internal_error();
  return sc;
}

TLS bool find_var_past_base; // find_var が、関数のいちばん外のスコープより外で見つけた（OpenMP の切り出し）

// --- 誤りの文の補い（2026-12-03。名前の打ちまちがいの「did you mean」、足りない #include の案内） ---

// 編集距離（入れ替えも 1 と数える。Damerau-Levenshtein の制限版）。長い名前は比べない
static int name_distance(const char *a, int na, const char *b, int nb) {
  enum { N = 40 };
  if (na >= N || nb >= N)
    return N;
  int d[N][N];
  for (int i = 0; i <= na; i++)
    d[i][0] = i;
  for (int j = 0; j <= nb; j++)
    d[0][j] = j;
  for (int i = 1; i <= na; i++) {
    for (int j = 1; j <= nb; j++) {
      int c = a[i - 1] != b[j - 1];
      int v = d[i - 1][j] + 1;
      if (d[i][j - 1] + 1 < v)
        v = d[i][j - 1] + 1;
      if (d[i - 1][j - 1] + c < v)
        v = d[i - 1][j - 1] + c;
      if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] && d[i - 2][j - 2] + 1 < v)
        v = d[i - 2][j - 2] + 1;
      d[i][j] = v;
    }
  }
  return d[na][nb];
}

static void guess_name(NameGuess *g, Token *tok, const char *name, int len) {
  if (tok->len < 3)     // 短い名前は、近い名前がたくさんあって当てにならない
    return;
  if (len == tok->len && !memcmp(name, tok->loc, len))
    return;
  if (len > 2 && name[0] == '_' && name[1] == '_')    // 処理系の名前は案内しない
    return;
  int limit = tok->len / 3 > 1 ? tok->len / 3 : 1;
  int dist = name_distance(tok->loc, tok->len, name, len);
  if (dist <= limit && (!g->name || dist < g->dist)) {
    g->name = name;
    g->len = len;
    g->dist = dist;
  }
}

// 見えている変数・関数（want_fn なら関数だけ、でなければ関数以外）から近い名前
NameGuess guess_var(Token *tok, bool want_fn) {
  NameGuess g = {0};
  for (Scope *sc = scope; sc; sc = sc->parent) {
    for (int i = 0; i < sc->vars.capacity; i++) {
      HashEntry *e = &sc->vars.buckets[i];
      if (!e->key || e->key == TOMBSTONE)
        continue;
      VarScope *vs = e->val;
      if (!vs || vs->type_def)
        continue;
      bool is_fn = vs->var && vs->var->ty->kind == TY_FUNC;
      if (is_fn == want_fn)
        guess_name(&g, tok, e->key, e->keylen);
    }
  }
  return g;
}

// 宣言のない関数を使ったとき、よく使う標準の関数なら、読むべきヘッダー
const char *header_of(Token *tok) {
  static const char *const tbl[][2] = {
    {"printf", "stdio.h"}, {"fprintf", "stdio.h"}, {"sprintf", "stdio.h"}, {"snprintf", "stdio.h"},
    {"puts", "stdio.h"}, {"putchar", "stdio.h"}, {"getchar", "stdio.h"}, {"fgets", "stdio.h"},
    {"fopen", "stdio.h"}, {"fclose", "stdio.h"}, {"fread", "stdio.h"}, {"fwrite", "stdio.h"},
    {"scanf", "stdio.h"}, {"sscanf", "stdio.h"}, {"perror", "stdio.h"}, {"fputs", "stdio.h"},
    {"fflush", "stdio.h"}, {"getline", "stdio.h"},
    {"malloc", "stdlib.h"}, {"calloc", "stdlib.h"}, {"realloc", "stdlib.h"}, {"free", "stdlib.h"},
    {"exit", "stdlib.h"}, {"atoi", "stdlib.h"}, {"atof", "stdlib.h"}, {"strtol", "stdlib.h"},
    {"strtod", "stdlib.h"}, {"rand", "stdlib.h"}, {"srand", "stdlib.h"}, {"qsort", "stdlib.h"},
    {"abs", "stdlib.h"}, {"getenv", "stdlib.h"}, {"system", "stdlib.h"},
    {"strlen", "string.h"}, {"strcpy", "string.h"}, {"strncpy", "string.h"}, {"strcmp", "string.h"},
    {"strncmp", "string.h"}, {"strcat", "string.h"}, {"strchr", "string.h"}, {"strrchr", "string.h"},
    {"strstr", "string.h"}, {"strdup", "string.h"}, {"memcpy", "string.h"}, {"memmove", "string.h"},
    {"memset", "string.h"}, {"memcmp", "string.h"}, {"strerror", "string.h"},
    {"sqrt", "math.h"}, {"pow", "math.h"}, {"sin", "math.h"}, {"cos", "math.h"}, {"tan", "math.h"},
    {"atan2", "math.h"}, {"exp", "math.h"}, {"log", "math.h"}, {"fabs", "math.h"}, {"floor", "math.h"},
    {"ceil", "math.h"}, {"round", "math.h"}, {"fmod", "math.h"},
    {"isdigit", "ctype.h"}, {"isalpha", "ctype.h"}, {"isspace", "ctype.h"}, {"toupper", "ctype.h"},
    {"tolower", "ctype.h"}, {"isalnum", "ctype.h"},
    {"time", "time.h"}, {"clock", "time.h"}, {"clock_gettime", "time.h"}, {"nanosleep", "time.h"},
    {"sleep", "unistd.h"}, {"usleep", "unistd.h"}, {"read", "unistd.h"}, {"write", "unistd.h"},
    {"close", "unistd.h"}, {"open", "fcntl.h"},
    {"pthread_create", "pthread.h"}, {"pthread_join", "pthread.h"},
    {"assert", "assert.h"},
  };
  for (size_t i = 0; i < sizeof(tbl) / sizeof(*tbl); i++)
    if (strlen(tbl[i][0]) == (size_t)tok->len && !memcmp(tbl[i][0], tok->loc, tok->len))
      return tbl[i][1];
  if (tok->len > 7 && !memcmp(tok->loc, "monocs_", 7))
    return "monocs.h";
  return NULL;
}

// "struct P" などの名前（誤りの文に使う）
static void type_name_of(Type *ty, char *buf, int size) {
  const char *kw = ty->kind == TY_UNION ? "union" : "struct";
  if (ty->tag)
    snprintf(buf, size, "%s %.*s", kw, ty->tag->len, ty->tag->loc);
  else
    snprintf(buf, size, "anonymous %s", kw);
}

static void guess_member(NameGuess *g, Type *ty, Token *tok) {
  for (Member *mem = ty->members; mem; mem = mem->next) {
    if (mem->name)
      guess_name(g, tok, mem->name->loc, mem->name->len);
    else if (mem->ty->kind == TY_STRUCT || mem->ty->kind == TY_UNION)
      guess_member(g, mem->ty, tok);
  }
}

NORETURN void error_no_member(Token *tok, Type *ty) {
  char name[96];
  type_name_of(ty, name, sizeof name);
  NameGuess g = {0};
  guess_member(&g, ty, tok);
  if (g.name)
    error_tok_replace(tok, g.name, g.len, "'%s' has no member named '%.*s'; did you mean '%.*s'?", name, tok->len,
                      tok->loc, g.len, g.name);
  error_tok(tok, "'%s' has no member named '%.*s'", name, tok->len, tok->loc);
}

VarScope *find_var(Token *tok) {
  bool past = false;
  for (Scope *sc = scope; sc; sc = sc->parent) {
    VarScope *sc2 = hashmap_get2h(&sc->vars, tok->loc, tok->len, tok_hash(tok));
    if (sc2) {
      find_var_past_base = past;
      return sc2;
    }
    if (sc->is_fn_base)
      past = true;
  }
  return NULL;
}

Type *find_tag(Token *tok) {
  for (Scope *sc = scope; sc; sc = sc->parent) {
    Type *ty = hashmap_get2h(&sc->tags, tok->loc, tok->len, tok_hash(tok));
    if (ty)
      return ty;
  }
  return NULL;
}

Obj *get_symbol_var(const char *name) {
  return hashmap_get(&symbols, name);
}

bool is_vm_ty(Type *ty) {
  do {
    if (ty->kind == TY_VLA)
      return true;
  } while (vmty_iter(&ty));

  return false;
}

bool equal_tok(Token *a, Token *b) {
  return a->len == b->len && !memcmp(a->loc, b->loc, b->len);
}

static VarScope *push_var_scope(HashEntry *ent, Obj *var) {
  VarScope *vsc = ent->val;
  if (vsc)
    return vsc;
  vsc = ent->val = arena_calloc(fnctx ? &ast_arena : &cc1_arena, sizeof(VarScope));
  vsc->var = var;
  return NULL;
}

void push_var_name2(const char *key, int keylen, Token *tok, Obj *var) {
  VarScope *vsc = push_var_scope(hashmap_get_or_insert(&decl_scope()->vars, key, keylen), var);
  if (vsc)
    error_tok(tok, "redeclaration of '%.*s'", keylen, key);
}

void push_var_name(Token *name, Obj *var) {
  if (push_var_scope(hashmap_tok_entry(&decl_scope()->vars, name), var))
    error_tok(name, "redeclaration of '%.*s'", name->len, name->loc);
  // run -g の変数の表（gen_debug.c の emit_var_table）のため、局所変数に名前を持たせる（2026-12-03）
  if (opt_debug_vars && var->kind == OBJ_LOCAL && !var->name) {
    char *s = arena_calloc(&ast_arena, name->len + 1);
    memcpy(s, name->loc, name->len);
    var->name = s;
  }
}

void push_gvar_name(Token *name, Obj *var) {
  VarScope *vsc = push_var_scope(hashmap_tok_entry(&decl_scope()->vars, name), var);
  if (vsc && var != vsc->var)
    error_tok(name, "invalid redefinition of '%.*s'", name->len, name->loc);
}

// 今の関数の中に、fn（関数を指す式）の呼び出しがあった
void note_call(Node *fn) {
  bool in_loop = false;
  for (JumpContext *c = jump_ctx; c; c = c->next)
    in_loop |= c->node && c->node->kind != ND_SWITCH;
  job_note_call(fnctx ? fnctx->fn : NULL, fn, in_loop);
}

Obj *new_lvar(Type *ty) {
  return new_lvar2(ty, scope);
}

static Obj *alloc_var(char *name, Type *ty) {
  Obj *var = calloc(1, sizeof(Obj));
  var->ty = ty;
  var->name = name;
  return var;
}

Obj *new_param(char *name, Type *ty) {
  gen_par_check();
  Obj *var = alloc_var(name, ty);
  var->id = ++lvar_cnt;
  var->kind = OBJ_LOCAL;
  var->next = scope->locals;
  scope->locals = var;
  return var;
}

Obj *new_gvar(char *name, Type *ty) {
  gen_par_check();
  return globals = globals->next = alloc_var(name, ty);
}

Obj *new_static_lvar(Type *ty) {
  char *name = arena_format(&ast_arena, ".L.pv.%" PRIi64, static_lvar_id++);

  Obj *var = alloc_ast_var(ty);
  var->name = name;
  var->is_definition = true;
  var->is_static = true;
  var->is_static_lvar = true;
  var->next = fnctx->fn->static_lvars;
  fnctx->fn->static_lvars = var;
  return var;
}

Obj *new_anon_gvar(Type *ty) {
  if (fnctx)
    return new_static_lvar(ty);

  char *name = arena_format(&cc1_arena, ".L.gv.%" PRIi64, anon_gvar_id++);

  Obj *var = new_gvar(name, ty);
  var->is_definition = true;
  var->is_static = true;
  return var;
}

// 文字列リテラルの変数。同じ関数の中（関数の外なら関数の外どうし）で、型と中身が同じものは 1 つにまとめる
// （2026-11-16。GCC と同じく同じ文字列は同じ番地になる。"HOME", "HOME" + 4 のように同じ文字列を 2 回書いて
// 範囲にするコードが、まとめないと別の場所を指して誤った。どちらも .rodata なので書き換えられない）。
// 関数をまたいではまとめない（関数の中の文字列はその関数の静的な局所変数で、関数と一緒に出力されるため）
Obj *string_literal_var(Token *tok) {
  Type *ty = tok->ty;
  Type *base = ty->base;
  HashMap *map = fnctx ? &fnctx->strlits : &file_strlits;
  int64_t n = ty->size;
  char *key = NULL;
  int keylen = 0;
  if (base && n >= 0 && n < (1 << 20)) {
    keylen = (int)n + 3;
    key = arena_calloc(fnctx ? &ast_arena : &cc1_arena, keylen);
    key[0] = (char)base->kind;
    key[1] = (char)base->size;
    key[2] = (char)base->is_unsigned;
    memcpy(key + 3, tok->str, n);
    Obj *old = hashmap_get2(map, key, keylen);
    if (old)
      return old;
  }
  Obj *var = new_anon_gvar(ty);
  var->init_data = tok->str;
  var->is_string_lit = true;
  if (key)
    hashmap_put2(map, key, keylen, var);
  return var;
}
