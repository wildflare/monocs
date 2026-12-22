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

Type *declspec(Token **rest, Token *tok, VarAttr *attr, StorageClass ctx) {
  enum {
    VOID = 1 << 0,
    BOOL = 1 << 2,
    CHAR = 1 << 4,
    SHORT = 1 << 6,
    INT = 1 << 8,
    LONG = 1 << 10,
    FLOAT = 1 << 12,
    DOUBLE = 1 << 14,
    SIGNED = 1 << 16,
    UNSIGNED = 1 << 18,
    OTHER = 1 << 20,
    BITINT = 1 << 21,
  };

  Type *ty = NULL;
  int32_t counter = 0;
  QualMask qual = 0;
  bool is_complex = false;
  Token *complex_tok = NULL;

  if (tok->attr_next)
    tyspec_attr(tok, attr, TK_BATTR);

  for (;;) {
    if (tok->attr_next)
      tyspec_attr(tok, attr, TK_ATTR);

    TokenKind tk_kind = tok->kind;
    if (!is_type_kw(tk_kind)) {
      if (!ty && (ty = find_typedef(tok))) {
        tok = tok->next;
        counter |= OTHER;
        continue;
      }
      break;
    }
    tok = tok->next;

    switch (tk_kind) {
    case TK_auto:         attr->strg |= SC_AUTO; continue;
    case TK_extern:       attr->strg |= SC_EXTERN; continue;
    case TK_register:     attr->strg |= SC_REGISTER; continue;
    case TK_static:       attr->strg |= SC_STATIC; continue;
    case TK_typedef:      attr->strg |= SC_TYPEDEF; continue;
    case TK_thread_local: attr->strg |= SC_THREAD; continue;
    case TK_inline:       attr->strg |= SC_INLINE; continue;
    case TK_constexpr:    attr->strg |= SC_CONSTEXPR; continue;
    case TK_Noreturn:     attr->is_noreturn = true; continue;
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
      tok = skip_tk(tok, TK_RPAREN);
      continue;
    }
    }

    switch (tk_kind) {
    case TK_const:    qual |= Q_CONST; continue;
    case TK_restrict: qual |= Q_RESTRICT; continue;
    case TK_volatile: qual |= Q_VOLATILE; continue;
    case TK_Atomic:
      qual |= Q_ATOMIC;
      if (consume_tk(&tok, tok, TK_LPAREN)) {
        if (ty)
          error_tok(tok, "invalid type");
        ty = typename(&tok, tok);
        tok = skip_tk(tok, TK_RPAREN);
        counter |= OTHER;
      }
      continue;
    }

    if (!ty) {
      switch (tk_kind) {
      case TK_struct:        ty = struct_union_decl(&tok, tok, TY_STRUCT); break;
      case TK_union:         ty = struct_union_decl(&tok, tok, TY_UNION); break;
      case TK_enum:          ty = enum_specifier(&tok, tok); break;
      case TK_typeof:        ty = typeof_specifier(&tok, tok, attr); break;
      case TK_typeof_unqual: ty = tyof_unqual(typeof_specifier(&tok, tok, attr)); break;
      case TK_auto_type:     ty = new_type(TY_AUTO, -1, 0); break;
      }
      if (ty) {
        counter |= OTHER;
        continue;
      }
    }

    switch (tk_kind) {
    case TK_void:     counter += VOID; break;
    case TK_bool:     counter += BOOL; break;
    case TK_char:     counter += CHAR; break;
    case TK_short:    counter += SHORT; break;
    case TK_int:      counter += INT; break;
    case TK_long:     counter += LONG; break;
    case TK_float:    counter += FLOAT; break;
    case TK_double:   counter += DOUBLE; break;
    case TK_signed:   counter += SIGNED; break;
    case TK_unsigned: counter += UNSIGNED; break;
    case TK_Complex:
      if (is_complex)
        error_tok(tok, "duplicate _Complex");
      is_complex = true;
      complex_tok = tok;
      continue;
    case TK_BitInt:
      counter += BITINT;
      ty = new_bitint(const_expr(&tok, skip_tk(tok, TK_LPAREN)), tok);
      tok = skip_tk(tok, TK_RPAREN);
      break;
    case TK_int128:
      // 当面は _BitInt(128) として扱う（大きさ 16、境界 16 は __int128 と同じ）。
      // aarch64 の glibc・カーネルヘッダーが __uint128_t を条件なしに使うため必要。
      // 整数の格上げなど、拡張整数型としての細かい規則は _BitInt に従う
      counter += BITINT;
      ty = new_bitint(128, tok);
      break;
    default: error_tok(tok, "invalid type");
    }

    switch (counter) {
    case VOID:                         ty = ty_void; break;
    case BOOL:                         ty = ty_bool; break;
    case CHAR:                         ty = ty_pchar; break;
    case SIGNED + CHAR:                ty = ty_char; break;
    case UNSIGNED + CHAR:              ty = ty_uchar; break;
    case SHORT:
    case SHORT + INT:
    case SIGNED + SHORT:
    case SIGNED + SHORT + INT:         ty = ty_short; break;
    case UNSIGNED + SHORT:
    case UNSIGNED + SHORT + INT:       ty = ty_ushort; break;
    case INT:
    case SIGNED:
    case SIGNED + INT:                 ty = ty_int; break;
    case UNSIGNED:
    case UNSIGNED + INT:               ty = ty_uint; break;
    case LONG:
    case LONG + INT:
    case SIGNED + LONG:
    case SIGNED + LONG + INT:          ty = ty_long; break;
    case LONG + LONG:
    case LONG + LONG + INT:
    case SIGNED + LONG + LONG:
    case SIGNED + LONG + LONG + INT:   ty = ty_llong; break;
    case UNSIGNED + LONG:
    case UNSIGNED + LONG + INT:        ty = ty_ulong; break;
    case UNSIGNED + LONG + LONG:
    case UNSIGNED + LONG + LONG + INT: ty = ty_ullong; break;
    case FLOAT:                        ty = ty_float; break;
    case DOUBLE:                       ty = ty_double; break;
    case LONG + DOUBLE:                ty = ty_ldouble; break;
    case BITINT:
    case BITINT + SIGNED:              break;
    case BITINT + UNSIGNED:            ty->is_unsigned = true; break;
    default:                           error_tok(tok, "invalid type");
    }
  }
  *rest = tok;
  if (is_complex && !ty)
    ty = ty_double;   // _Complex だけは double _Complex（GCC と同じ）

  if (chk_storage_class(attr->strg, ctx)) {
    if ((attr->strg & SC_INLINE) > (ctx & SC_INLINE))
      error_tok(tok, "'inline' not allowed here");
    error_tok(tok, "invalid storage class");
  }

  if (!ty) {
    if (opt_std < STD_C99) {
      ty = ty_int;
    } else if (opt_std >= STD_C23 && (attr->strg & SC_AUTO)) {
      ty = new_type(TY_AUTO, -1, 0);
    } else {
      if (tok->kind == TK_IDENT)
        error_tok(tok, "unknown type name");
      error_tok(tok, "implicit int only supported under -std=c89");
    }
  }

  if (ty->kind == TY_AUTO)
    if (tok->kind != TK_IDENT || tok->next->kind != TK_EQ)
      error_tok(tok, "unsupported form for type inference");

  if (is_complex)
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
