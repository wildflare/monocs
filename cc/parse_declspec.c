// 構文解析: 宣言の型の指定（declspec）

#include "parse_int.h"

static bool chk_storage_class(StorageClass msk, StorageClass allow) {
  if (msk == SC_NONE)
    return false;
  if (msk & ~allow)
    return true;
  if (msk & SC_AUTO)
    return msk & SC_TYPEDEF;
  if (msk & SC_CONSTEXPR)
    return msk & ~(SC_CONSTEXPR | SC_AUTO | SC_REGISTER | SC_STATIC);
  if (msk & SC_THREAD)
    return msk & ~(SC_THREAD | SC_STATIC | SC_EXTERN);
  return 1 < Pop64(msk & (SC_EXTERN | SC_REGISTER | SC_STATIC | SC_TYPEDEF));
}

// 型の語の数え方（同じ語が 2 回出ても見分けられるように 2 ビットずつ）
enum {
  TS_VOID = 1 << 0,
  TS_BOOL = 1 << 2,
  TS_CHAR = 1 << 4,
  TS_SHORT = 1 << 6,
  TS_INT = 1 << 8,
  TS_LONG = 1 << 10,
  TS_FLOAT = 1 << 12,
  TS_DOUBLE = 1 << 14,
  TS_SIGNED = 1 << 16,
  TS_UNSIGNED = 1 << 18,
  TS_OTHER = 1 << 20,
  TS_BITINT = 1 << 21,
};

// 記憶域の語（static など）・inline・alignas。違えば false
static bool storage_specifier(Token **rest, Token *tok, TokenKind kind, VarAttr *attr) {
  switch (kind) {
  case TK_auto:         attr->strg |= SC_AUTO; return true;
  case TK_extern:       attr->strg |= SC_EXTERN; return true;
  case TK_register:     attr->strg |= SC_REGISTER; return true;
  case TK_static:       attr->strg |= SC_STATIC; return true;
  case TK_typedef:      attr->strg |= SC_TYPEDEF; return true;
  case TK_thread_local: attr->strg |= SC_THREAD; return true;
  case TK_inline:       attr->strg |= SC_INLINE; return true;
  case TK_constexpr:    attr->strg |= SC_CONSTEXPR; return true;
  case TK_Noreturn:     attr->is_noreturn = true; return true;
  case TK_alignas: {
    tok = skip_tk(tok, TK_LPAREN);
    int align;
    if (is_typename(tok)) {
      VarAttr attr2 = {0};
      Type *ty2 = typename2(&tok, tok, &attr2);
      align = attr2.align ? attr2.align : ty2->align;
    } else {
      align = align_expr(&tok, tok);
    }
    attr->align = MAX(attr->align, align);
    *rest = skip_tk(tok, TK_RPAREN);
    return true;
  }
  }
  return false;
}

// const など。違えば false。_Atomic(型) なら *ty も決める
static bool type_qualifier(Token **rest, Token *tok, TokenKind kind, QualMask *qual, Type **ty) {
  switch (kind) {
  case TK_const:    *qual |= Q_CONST; return true;
  case TK_restrict: *qual |= Q_RESTRICT; return true;
  case TK_volatile: *qual |= Q_VOLATILE; return true;
  case TK_Atomic:
    *qual |= Q_ATOMIC;
    if (consume_tk(&tok, tok, TK_LPAREN)) {
      if (*ty)
        error_tok(tok, "invalid type");
      *ty = typename(&tok, tok);
      *rest = skip_tk(tok, TK_RPAREN);
    }
    return true;
  }
  return false;
}

// 1 語で型が決まるもの（struct・enum・typeof など）。違えば NULL
static Type *compound_specifier(Token **rest, Token *tok, TokenKind kind, VarAttr *attr) {
  switch (kind) {
  case TK_struct:        return struct_union_decl(rest, tok, TY_STRUCT);
  case TK_union:         return struct_union_decl(rest, tok, TY_UNION);
  case TK_enum:          return enum_specifier(rest, tok);
  case TK_typeof:        return typeof_specifier(rest, tok, attr);
  case TK_typeof_unqual: return tyof_unqual(typeof_specifier(rest, tok, attr));
  case TK_auto_type:     return new_type(TY_AUTO, -1, 0);
  }
  return NULL;
}

// 並べて書く語（int・long など）の数え方
static int32_t basic_specifier(TokenKind kind, Token *tok) {
  switch (kind) {
  case TK_void:     return TS_VOID;
  case TK_bool:     return TS_BOOL;
  case TK_char:     return TS_CHAR;
  case TK_short:    return TS_SHORT;
  case TK_int:      return TS_INT;
  case TK_long:     return TS_LONG;
  case TK_float:    return TS_FLOAT;
  case TK_double:   return TS_DOUBLE;
  case TK_signed:   return TS_SIGNED;
  case TK_unsigned: return TS_UNSIGNED;
  case TK_BitInt:
  case TK_int128:   return TS_BITINT;
  }
  error_tok(tok, "invalid type");
}

// ここまでの語の並びの型
static Type *basic_type(int32_t counter, Type *ty, Token *tok) {
  switch (counter) {
  case TS_VOID:                                return ty_void;
  case TS_BOOL:                                return ty_bool;
  case TS_CHAR:                                return ty_pchar;
  case TS_SIGNED + TS_CHAR:                    return ty_char;
  case TS_UNSIGNED + TS_CHAR:                  return ty_uchar;
  case TS_SHORT:
  case TS_SHORT + TS_INT:
  case TS_SIGNED + TS_SHORT:
  case TS_SIGNED + TS_SHORT + TS_INT:          return ty_short;
  case TS_UNSIGNED + TS_SHORT:
  case TS_UNSIGNED + TS_SHORT + TS_INT:        return ty_ushort;
  case TS_INT:
  case TS_SIGNED:
  case TS_SIGNED + TS_INT:                     return ty_int;
  case TS_UNSIGNED:
  case TS_UNSIGNED + TS_INT:                   return ty_uint;
  case TS_LONG:
  case TS_LONG + TS_INT:
  case TS_SIGNED + TS_LONG:
  case TS_SIGNED + TS_LONG + TS_INT:           return ty_long;
  case TS_LONG + TS_LONG:
  case TS_LONG + TS_LONG + TS_INT:
  case TS_SIGNED + TS_LONG + TS_LONG:
  case TS_SIGNED + TS_LONG + TS_LONG + TS_INT: return ty_llong;
  case TS_UNSIGNED + TS_LONG:
  case TS_UNSIGNED + TS_LONG + TS_INT:         return ty_ulong;
  case TS_UNSIGNED + TS_LONG + TS_LONG:
  case TS_UNSIGNED + TS_LONG + TS_LONG + TS_INT: return ty_ullong;
  case TS_FLOAT:                               return ty_float;
  case TS_DOUBLE:                              return ty_double;
  case TS_LONG + TS_DOUBLE:                    return ty_ldouble;
  case TS_BITINT:
  case TS_BITINT + TS_SIGNED:                  return ty;
  case TS_BITINT + TS_UNSIGNED:                ty->is_unsigned = true; return ty;
  }
  error_tok(tok, "invalid type");
}

// 型の語がなかったとき
static Type *implicit_type(VarAttr *attr, Token *tok) {
  if (opt_std < STD_C99)
    return ty_int;
  if (opt_std >= STD_C23 && (attr->strg & SC_AUTO))
    return new_type(TY_AUTO, -1, 0);
  if (tok->kind == TK_IDENT)
    error_tok(tok, "unknown type name");
  error_tok(tok, "implicit int only supported under -std=c89");
}

Type *declspec(Token **rest, Token *tok, VarAttr *attr, StorageClass ctx) {
  Type *ty = NULL;
  int32_t counter = 0;
  QualMask qual = 0;
  Token *complex_tok = NULL;   // _Complex の後ろ

  if (tok->attr_next)
    tyspec_attr(tok, attr, TK_BATTR);

  for (;;) {
    if (tok->attr_next)
      tyspec_attr(tok, attr, TK_ATTR);

    TokenKind kind = tok->kind;
    if (!is_type_kw(kind)) {
      if (!ty && (ty = find_typedef(tok))) {
        tok = tok->next;
        counter |= TS_OTHER;
        continue;
      }
      break;
    }
    tok = tok->next;

    if (storage_specifier(&tok, tok, kind, attr))
      continue;

    bool had_ty = ty;
    if (type_qualifier(&tok, tok, kind, &qual, &ty) ||
        (!ty && (ty = compound_specifier(&tok, tok, kind, attr)))) {
      if (ty && !had_ty)
        counter |= TS_OTHER;
      continue;
    }

    if (kind == TK_Complex) {
      if (complex_tok)
        error_tok(tok, "duplicate _Complex");
      complex_tok = tok;
      continue;
    }
    counter += basic_specifier(kind, tok);
    if (kind == TK_BitInt) {
      ty = new_bitint(const_expr(&tok, skip_tk(tok, TK_LPAREN)), tok);
      tok = skip_tk(tok, TK_RPAREN);
    } else if (kind == TK_int128) {
      // 当面は _BitInt(128) として扱う（大きさ 16、境界 16 は __int128 と同じ）。
      // aarch64 の glibc・カーネルヘッダーが __uint128_t を条件なしに使うため必要。
      // 整数の格上げなど、拡張整数型としての細かい規則は _BitInt に従う
      ty = new_bitint(128, tok);
    }
    ty = basic_type(counter, ty, tok);
  }
  *rest = tok;
  if (complex_tok && !ty)
    ty = ty_double;   // _Complex だけは double _Complex（GCC と同じ）

  if (chk_storage_class(attr->strg, ctx)) {
    if ((attr->strg & SC_INLINE) > (ctx & SC_INLINE))
      error_tok(tok, "'inline' not allowed here");
    error_tok(tok, "invalid storage class");
  }

  if (!ty)
    ty = implicit_type(attr, tok);
  if (ty->kind == TY_AUTO)
    if (tok->kind != TK_IDENT || tok->next->kind != TK_EQ)
      error_tok(tok, "unsupported form for type inference");

  if (complex_tok)
    ty = complex_type(ty, complex_tok);

  return add_qual(qual, ty, tok);
}

Type *qual_constexpr(Type *ty, VarAttr *attr, Token *tok) {
  if (attr->strg & SC_CONSTEXPR) {
    if (ty->qual & (Q_VOLATILE | Q_ATOMIC | Q_RESTRICT))
      error_tok(tok, "invalid qualifier for 'constexpr'");
    return add_qual(Q_CONST, ty, tok);
  }
  return ty;
}
