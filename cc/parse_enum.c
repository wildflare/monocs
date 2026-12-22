// 構文解析: enum と typeof

#include "parse_int.h"

static uint64_t enum_ovf_val(Type *ty) {
  int64_t shft = bit_size(ty) - !ty->is_unsigned;
  return shft < 64 ? ((uint64_t)1 << shft) : 0;
}

static bool chk_enum_fixed_range(bool is_neg, Type *ty, uint64_t val, uint64_t ovf_val) {
  if (is_neg) {
    if (ty->is_unsigned)
      return true;

    // ovf_val == 2^(n-1), valid negative range of val is [-2^(n-1), -1]
    return (int64_t)(ovf_val + val) < 0;
  }
  return val > (ovf_val - 1);
}

static Type *enum_ty_tag(Token *tag, Type *tag_ty) {
  if (tag_ty) {
    if (!tag_ty->is_enum)
      error_tok(tag, "mismatched tag type");
    return tag_ty;
  }

  Type *ty = new_type(TY_ENUM_INCMP, -1, 0);
  ty->is_enum = true;

  if (tag)
    push_tag_scope(tag, ty);
  return ty;
}

// 列挙の本体を読んでいる間の状態
typedef struct {
  Type *ty;
  Type *dyn_ty;         // 今の値の型（下の型が決まっていれば NULL）
  uint64_t ovf_val;     // 1 つ足してこの値になったら、あふれた
  uint64_t val;
  bool is_neg;
  bool first;
  int64_t min_val;
  uint64_t max_val;
  bool is_redecl;       // C23: 同じ中身でもう一度書いたもの
  HashMap redecl_map;   // もう一度書かれた名前
  EnumVal *cur;         // 並びの最後
} EnumParse;

// 「: 型」を読む（tag_ty は前の宣言）
static void enum_underlying(Token **rest, Token *tok, Type *ty, Token *tag, Type *tag_ty) {
  Type *fixed_ty = unqual(typename(&tok, tok));
  *rest = tok;

  if (fixed_ty->is_enum || !is_int_class(fixed_ty))
    error_tok(tok, "invalid enum underlying type");
  if (fixed_ty->kind == TY_BITINT && fixed_ty->bit_cnt > 64)
    error_tok(tok, "large _BitInt unsupported here");

  if (tag_ty) {
    if (fixed_ty->kind != tag_ty->kind ||
        fixed_ty->is_unsigned != tag_ty->is_unsigned ||
        (fixed_ty->kind == TY_BITINT && fixed_ty->bit_cnt != tag_ty->bit_cnt))
      error_tok(tag, "enum redeclared with mismatched fixed underlying type");
    return;
  }
  *ty = *fixed_ty;
  ty->is_enum = ty->is_fixed_enum = true;
  ty->tag = tag;
}

static void enum_set_int(EnumParse *e) {
  // assume 32-bit int
  e->dyn_ty = ty_int;
  e->ovf_val = (uint64_t)INT32_MAX + 1;
}

// 「= 値」を読む
static void enum_explicit_val(Token **rest, Token *tok, EnumParse *e, Token *name) {
  Type *val_ty;
  e->val = const_expr2(rest, tok, &val_ty);
  e->is_neg = (!val_ty->is_unsigned && (int64_t)e->val < 0);

  if (!e->dyn_ty) {
    if (chk_enum_fixed_range(e->is_neg, e->ty, e->val, e->ovf_val))
      error_tok(name, "enum value out of underlying type range");
    return;
  }
  // assume 32-bit int
  if (e->is_neg ? (int64_t)e->val >= INT32_MIN : e->val <= INT32_MAX) {
    enum_set_int(e);
  } else {
    e->dyn_ty = unqual(val_ty);
    e->ovf_val = enum_ovf_val(e->dyn_ty);
  }
}

// 値を書いていないとき（前の値 + 1）: あふれるなら型を広げる
static void enum_next_val(EnumParse *e, Token *name) {
  if (e->val == 0)
    e->is_neg = false;
  if (e->val != e->ovf_val)
    return;
  if (!e->dyn_ty) {
    if (!e->first)
      error_tok(name, "enum value overflowed");
    return;
  }
  // assume 32-bit int
  if (!e->dyn_ty->is_unsigned && (e->ovf_val - 1 < INT64_MAX)) {
    e->dyn_ty = enum_ty[ETY_I64];
    e->ovf_val = (uint64_t)INT64_MAX + 1;
  } else if (e->dyn_ty->is_unsigned && (e->ovf_val - 1 < UINT64_MAX)) {
    e->dyn_ty = enum_ty[ETY_U64];
    e->ovf_val = (uint64_t)UINT64_MAX + 1;
  } else {
    error_tok(name, "enum value overflowed");
  }
}

// 名前を今のスコープに入れる
static void enum_declare(EnumParse *e, Token *name) {
  HashEntry *ent = hashmap_get_or_insert(&decl_scope()->vars, name->loc, name->len);
  VarScope *vsc = ent->val;
  if (vsc) {
    if (e->is_redecl && vsc->enum_val && vsc->enum_val->ty == e->ty && vsc->enum_val->val == e->val) {
      HashEntry *re_ent = hashmap_get_or_insert(&e->redecl_map, name->loc, name->len);
      if (!re_ent->val) {
        re_ent->val = (void *)1;
        return;
      }
    }
    error_tok(name, "redefinition of '%.*s'", name->len, name->loc);
  }
  EnumVal *ev = arena_malloc(&cc1_arena, sizeof(EnumVal));
  ev->val = e->val;
  ev->ty = e->dyn_ty ? e->dyn_ty : e->ty;
  ev->name = name;
  name->is_live = true;
  e->cur = e->cur->next = ev;

  vsc = ent->val = arena_calloc(fnctx ? &ast_arena : &cc1_arena, sizeof(VarScope));
  vsc->enum_val = ev;

  if (e->is_neg)
    e->min_val = MIN(e->min_val, (int64_t)e->val);
  else
    e->max_val = MAX(e->max_val, e->val);
}

// もう一度書かれた列挙が、前のものと同じ数か
static void enum_check_redecl(EnumParse *e, Token *tag, bool has_new) {
  free(e->redecl_map.buckets);
  int64_t cnt = 0;
  for (EnumVal *ev = e->ty->enums; ev; ev = ev->next)
    cnt++;
  if (cnt != e->redecl_map.used || has_new)
    error_tok(tag, "enum redeclaration mismatch");
}

// 値の範囲が入る、いちばん小さい型
static EnumType enum_smallest(int64_t min_val, uint64_t max_val) {
  EnumType neg = min_val >= INT8_MIN ? ETY_I8 : min_val >= INT16_MIN ? ETY_I16
               : min_val >= INT32_MIN ? ETY_I32 : ETY_I64;
  EnumType pos = max_val <= INT8_MAX ? ETY_I8 : max_val <= UINT8_MAX ? ETY_U8
               : max_val <= INT16_MAX ? ETY_I16 : max_val <= UINT16_MAX ? ETY_U16
               : max_val <= INT32_MAX ? ETY_I32 : max_val <= UINT32_MAX ? ETY_U32
               : max_val <= INT64_MAX ? ETY_I64 : ETY_U64;
  return MAX(neg, pos);
}

// 下の型を値の範囲から決めて、前方宣言の写しにも入れる
static void enum_choose_type(EnumParse *e, Token *tok, bool is_packed) {
  EnumType ety = enum_smallest(e->min_val, e->max_val);
  if (!(is_packed || opt_short_enums))
    ety = MAX(ety, ety_of_int);

  bool is_int = ety <= ety_of_int;
  if ((e->min_val && (ety & 1)) || (!e->min_val && !(ety & 1))) {
    ety++;
    if (ety > ETY_U64)
      error_tok(tok, "unsupported enum value range");
  }

  Type *base_ty = enum_ty[ety];
  for (Type *t = e->ty; t; t = t->decl_next) {
    t->kind = base_ty->kind;
    t->is_unsigned = base_ty->is_unsigned;
    t->size = base_ty->size;
    t->align = MAX(t->align, base_ty->align);
    t->is_int_enum = is_int;
  }
}

Type *enum_specifier(Token **rest, Token *tok) {
  bool is_packed = false;
  bool_attr(tok, TK_ATTR, "packed", &is_packed);
  bool_attr(tok, TK_BATTR, "packed", &is_packed);

  Token *tag = NULL;
  if (tok->kind == TK_IDENT) {
    tag = tok;
    tok = tok->next;
  }

  bool is_fixed = tok->kind == TK_COLON && is_typename(tok->next);

  Type *tag_ty = NULL;
  if (tag) {
    if (tok->kind != TK_LCURLY && !is_fixed) {
      *rest = tok;
      return enum_ty_tag(tag, find_tag(tag));
    }

    if ((tag_ty = find_tag_in_scope(tag)))
      if (tag_ty->is_fixed_enum != is_fixed)
        error_tok(tag, "enum redeclared with%s fixed underlying type",
                  is_fixed ? "" : "out");
  }

  Type *ty = enum_ty_tag(tag, tag_ty);

  if (is_fixed) {
    enum_underlying(&tok, tok->next, ty, tag, tag_ty);
    if (tag && tok->kind == TK_SEMI) {
      *rest = tok;
      return ty;
    }
  }

  tok = skip_tk(tok, TK_LCURLY);

  EnumVal head = {0};
  EnumParse e = {.ty = ty, .cur = &head, .first = true};
  if (tag_ty && tag_ty->kind != TY_ENUM_INCMP) {
    if (opt_std < STD_C23)
      error_tok(tag, "redefinition of '%.*s'", tag->len, tag->loc);
    else if (tag_ty->enums)
      e.is_redecl = true;
  }
  if (ty->is_fixed_enum)
    e.ovf_val = enum_ovf_val(ty);
  else
    enum_set_int(&e);

  for (; braced_list(&tok, &tok, !e.first); e.first = false, e.val++) {
    Token *name = ident_tok(&tok, tok);
    if (consume_tk(&tok, tok, TK_EQ))
      enum_explicit_val(&tok, tok, &e, name);
    else
      enum_next_val(&e, name);
    enum_declare(&e, name);
  }
  e.cur->next = NULL;

  bool_attr(tok, TK_ATTR, "packed", &is_packed);
  *rest = tok;

  if (e.is_redecl) {
    enum_check_redecl(&e, tag, head.next);
    return ty;
  }

  if (!(ty->enums = head.next))
    error_tok(tok, "empty enum specifier");

  if (ty->is_fixed_enum)
    return ty;

  for (EnumVal *ev = ty->enums; ev; ev = ev->next)
    ev->ty = ty;
  enum_choose_type(&e, tok, is_packed);
  return ty;
}

Type *typeof_specifier(Token **rest, Token *tok, VarAttr *attr) {
  tok = skip_tk(tok, TK_LPAREN);

  Type *ty;
  if (is_typename(tok)) {
    ty = declspec(&tok, tok, attr, SC_ALL | SC_INLINE);
    ty = declarator(&tok, tok, ty, NULL);
  } else {
    Node *node = expression(&tok, tok);
    add_type(node);
    ty = node->ty;

    if (is_vm_ty(ty))
      attr->typeof_vm_expr = node;
  }
  *rest = skip_tk(tok, TK_RPAREN);
  return ty;
}
