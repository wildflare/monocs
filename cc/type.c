// 組み込みの型、型を作る・調べる（中の構成は type_int.h）

#include "type_int.h"

// 組み込みの型。ライブラリ（SLIMCC_LIBRARY）では、コアごとに持ち、コンパイルのたびに初期値に戻す
// （-fsigned-char などで書き換えることがあり、ほかのコアのコンパイルに影響しないように。type_reset）
// AArch64 の char は符号なし（AAPCS64 10.1.1 節）。-fsigned-char で変えられる
#define BUILTIN_TYPES \
  X(ty_void, .kind = TY_VOID, .size = 1, .align = 1) \
  X(ty_bool, .kind = TY_BOOL, .size = 1, .align = 1, .is_unsigned = true) \
  X(ty_nullptr, .kind = TY_NULLPTR, .size = 8, .align = 8) \
  X(ty_pchar, .kind = TY_PCHAR, .size = 1, .align = 1, .is_unsigned = true) \
  X(ty_char, .kind = TY_CHAR, .size = 1, .align = 1) \
  X(ty_short, .kind = TY_SHORT, .size = 2, .align = 2) \
  X(ty_int, .kind = TY_INT, .size = 4, .align = 4) \
  X(ty_long, .kind = TY_LONG, .size = 8, .align = 8) \
  X(ty_llong, .kind = TY_LONGLONG, .size = 8, .align = 8) \
  X(ty_uchar, .kind = TY_CHAR, .size = 1, .align = 1, .is_unsigned = true) \
  X(ty_ushort, .kind = TY_SHORT, .size = 2, .align = 2, .is_unsigned = true) \
  X(ty_uint, .kind = TY_INT, .size = 4, .align = 4, .is_unsigned = true) \
  X(ty_ulong, .kind = TY_LONG, .size = 8, .align = 8, .is_unsigned = true) \
  X(ty_ullong, .kind = TY_LONGLONG, .size = 8, .align = 8, .is_unsigned = true) \
  X(ty_float, .kind = TY_FLOAT, .size = 4, .align = 4) \
  X(ty_double, .kind = TY_DOUBLE, .size = 8, .align = 8) \
  X(ty_ldouble, .kind = TY_LDOUBLE, .size = 16, .align = 16) \

#ifdef SLIMCC_LIBRARY
#define X(name, ...) TLS static Type name##_obj; TLS Type *name;
BUILTIN_TYPES
#undef X
#else
#define X(name, ...) Type *name = &(Type){__VA_ARGS__};
BUILTIN_TYPES
#undef X
#endif

TLS Type *ty_size_t;
TLS Type *ty_ptrdiff_t;
TLS Type *ty_intmax_t;
TLS Type *ty_uintmax_t;
TLS Type *ty_eval_int;
TLS Type *ty_char16_t;
TLS Type *ty_char32_t;
TLS Type *ty_wchar_t;
TLS Type *enum_ty[8];
TLS EnumType ety_of_int;

void init_ty_lp64(void) {
  define_macro("_LP64", "1");
  define_macro("__LP64__", "1");
  define_macro("__SIZEOF_POINTER__", "8");

  define_macro("__SIZEOF_LONG_DOUBLE__", "16");
  define_macro("__SIZEOF_DOUBLE__", "8");
  define_macro("__SIZEOF_FLOAT__", "4");
  define_macro("__SIZEOF_LONG_LONG__", "8");
  define_macro("__SIZEOF_LONG__", "8");
  define_macro("__SIZEOF_INT__", "4");
  define_macro("__SIZEOF_SHORT__", "2");

  define_macro("__LONG_LONG_MAX__", "0x7fffffffffffffffLL");
  define_macro("__LONG_MAX__", "0x7fffffffffffffffL");
  define_macro("__INT_MAX__", "0x7fffffff");
  define_macro("__SHRT_MAX__", "0x7fff");
  define_macro("__SCHAR_MAX__", "0x7f");

  define_macro("__SIZEOF_SIZE_T__", "8");
  define_macro("__SIZEOF_PTRDIFF_T__", "8");
  define_macro("__SIZEOF_WCHAR_T__", "4");

  define_macro("__SIZE_TYPE__", "long unsigned int");
  define_macro("__PTRDIFF_TYPE__", "long int");
  define_macro("__WCHAR_TYPE__", "unsigned int");

  define_macro("__INTMAX_TYPE__", "long int");
  define_macro("__UINTMAX_TYPE__", "long unsigned int");

  ty_size_t = ty_ulong;
  ty_ptrdiff_t = ty_long;
  ty_wchar_t = ty_uint;

  ty_intmax_t = ty_long;
  ty_uintmax_t = ty_ulong;

  ty_char16_t = ty_ushort;
  ty_char32_t = ty_uint;

  enum_ty[ETY_I8] = ty_char;
  enum_ty[ETY_U8] = ty_uchar;
  enum_ty[ETY_I16] = ty_short;
  enum_ty[ETY_U16] = ty_ushort;
  enum_ty[ETY_I32] = ty_int;
  enum_ty[ETY_U32] = ty_uint;
  enum_ty[ETY_I64] = ty_long;
  enum_ty[ETY_U64] = ty_ulong;

  ety_of_int = ETY_I32;
}

// void * の型（cc1_arena にあるので、type_reset で作り直す）
TLS static Type *vp;

// _Complex の型（要素の型ごとに 1 つ。2026-12-11）: 実部・虚部の 2 つのメンバーの構造体。
// AAPCS64 の HFA と同じ形なので、引数・戻り値・可変長引数が GCC と同じになる
static TLS Type *cx_types[3];

Type *complex_type(Type *elem, Token *tok) {
  elem = unqual(elem);
  int k;
  switch (elem->kind) {
  case TY_FLOAT:   k = 0; break;
  case TY_DOUBLE:  k = 1; break;
  case TY_LDOUBLE: k = 2; break;
  default:
    if (tok)
      error_tok(tok, "_Complex is supported only for float, double and long double");
    internal_error();
  }
  if (cx_types[k])
    return cx_types[k];
  Type *ty = new_type(TY_STRUCT, elem->size * 2, elem->align);
  Member *re = arena_calloc(&cc1_arena, sizeof(Member));
  Member *im = arena_calloc(&cc1_arena, sizeof(Member));
  re->ty = elem;
  im->ty = elem;
  im->offset = elem->size;
  im->idx = 1;
  re->next = im;
  ty->members = re;   // base は使わない（base はポインタ・配列の印）
  ty->is_complex = true;
  return cx_types[k] = ty;
}

bool cx_involved(Type *ty) {
  return ty && ty->is_complex;
}

void type_reset(void) {
  vp = NULL;
  cx_types[0] = cx_types[1] = cx_types[2] = NULL;
#ifdef SLIMCC_LIBRARY
#define X(name, ...) name##_obj = (Type){__VA_ARGS__}, name = &name##_obj;
  BUILTIN_TYPES
#undef X
#endif
}

Type *new_type(TypeKind kind, int64_t size, int32_t align) {
  Type *ty = arena_calloc(&cc1_arena, sizeof(Type));
  ty->kind = kind;
  ty->size = size;
  ty->align = align;
  return ty;
}

Type *new_bitint(int64_t width, Token *tok) {
  if (width < 1 || width > 65535)
    error_tok(tok, "unsupported _BitInt bit width");

  int sz, align;

  if (width <= 8)
    sz = align = 1;
  else if (width <= 16)
    sz = align = 2;
  else if (width <= 32)
    sz = align = 4;
  else if (width <= 64)
    sz = align = 8;
  else
    sz = align_to(width, 128) / 8, align = 16; // AArch64: 16 バイト単位、境界 16（Pi 5 の GCC 14 で確認）

  Type *ty = new_type(TY_BITINT, sz, align);
  ty->bit_cnt = width;
  return ty;
}

Type *copy_type(Type *ty) {
  Type *ret = arena_malloc(&cc1_arena, sizeof(Type));
  *ret = *ty;
  return ret;
}

static Type *copy_array_ty(Type *elem_ty, Type *ty) {
  if (!is_array(ty))
    return elem_ty;

  Type *ret = copy_type(ty);
  ret->base = copy_array_ty(elem_ty, ty->base);
  return ret;
}

Type *get_elem(Type *ty) {
  while (is_array(ty))
    ty = ty->base;
  return ty;
}

bool is_const_var(Obj *var) {
  return get_elem(var->ty)->qual & Q_CONST;
}

Type *unqual(Type *ty) {
  return ty->origin ? ty->origin : ty;
}

Type *tyof_unqual(Type *ty) {
  if (!is_array(ty))
    return unqual(ty);

  Type *elem_ty = get_elem(ty);
  if ((elem_ty->qual | Q_ATOMIC) == Q_ATOMIC) {
    bool has_alt_align = false;
    for (Type *t = ty; is_array(t); t = t->base)
      if ((has_alt_align = t->align != elem_ty->align))
        break;
    if (!has_alt_align)
      return ty;
  }

  if (elem_ty->origin) {
    if (elem_ty->qual & Q_ATOMIC)
      elem_ty = add_qual(Q_ATOMIC, elem_ty->origin, NULL);
    else
      elem_ty = elem_ty->origin;
  }

  ty = copy_array_ty(elem_ty, ty);
  for (Type *t = ty; is_array(t); t = t->base)
    t->align = elem_ty->align;
  return ty;
}

Type *new_derived_type(Type *newty, QualMask qual, Type *ty) {
  if (is_array(ty))
    return copy_array_ty(new_derived_type(NULL, qual, get_elem(ty)), ty);

  int align = ty->align;
  ty = unqual(ty);

  if (!newty)
    newty = arena_malloc(&cc1_arena, sizeof(Type));
  *newty = *ty;
  newty->origin = ty;
  newty->qual = qual;
  newty->align = align;
  return newty;
}

Type *aligned_type(int align, Type *ty) {
  if (is_array(ty)) {
    Type *ret = copy_type(ty);
    ret->align = align;
    return ret;
  }

  Type *ret = new_derived_type(NULL, ty->qual, ty);
  ret->align = align;

  if (ty->size < 0) {
    ret->decl_next = ty->decl_next;
    ty->decl_next = ret;
  }
  return ret;
}

static Type *add_qual2(QualMask msk, Type *ty, Token *tok) {
  if (msk == (msk & ty->qual))
    return ty;
  if (tok && chk_qual_type(msk, ty))
    error_tok(tok, "invalid qualifier for type");

  return new_derived_type(NULL, msk | ty->qual, ty);
}

Type *add_qual(QualMask msk, Type *ty, Token *tok) {
  if (!msk)
    return ty;

  if (is_array(ty))
    return copy_array_ty(add_qual2(msk, get_elem(ty), tok), ty);

  Type *ret = add_qual2(msk, ty, tok);
  if (ty->size < 0) {
    ret->decl_next = ty->decl_next;
    ty->decl_next = ret;
  }
  return ret;
}

bool chk_qual_type(QualMask qual, Type *ty) {
  if (ty->kind == TY_AUTO)
    return false;
  if (qual & Q_RESTRICT)
    if (ty->kind != TY_PTR || ty->base->kind == TY_FUNC || ty->base->kind == TY_FUNC_INCMP)
      return true;
  if (qual & Q_ATOMIC)
    if (is_decay_ty(ty))
      return true;
  return false;
}

bool mem_iter(Member **mem) {
  Member *m = *mem;
  while (m && m->is_bitfield && !m->name)
    m = m->next;
  *mem = m;
  return m;
}

bool vmty_iter(Type **ty) {
  Type *t = *ty;
  if (t->base)
    t = t->base;
  else if (t->kind == TY_FUNC)
    t = t->return_ty;
  else
    t = NULL;
  *ty = t;
  return t;
}

bool is_pow_of_two(uint64_t val) {
  return !(val & (val - 1));
}

int next_pow_of_two(int val) {
  if (val > 32)
    return 64;
  if (val > 16)
    return 32;
  if (val > 8)
    return 16;
  return 8;
}

int64_t bit_size(Type *ty) {
  switch (ty->kind) {
  case TY_BOOL:   return 1;
  case TY_BITINT: return ty->bit_cnt;
  }
  return ty->size * 8;
}

int64_t bitint_buffer_size(Type *ty) {
  return MAX(ty->size, 8);
}

int32_t bitfield_footprint(Member *mem) {
  return align_to(mem->bit_width + mem->bit_offset, 8) / 8;
}

bool is_integer(Type *ty) {
  TypeKind k = ty->kind;
  return k == TY_BOOL ||
         k == TY_PCHAR ||
         k == TY_CHAR ||
         k == TY_SHORT ||
         k == TY_INT ||
         k == TY_LONG ||
         k == TY_LONGLONG;
}

bool is_int_class(Type *ty) {
  return is_integer(ty) || ty->kind == TY_BITINT;
}

bool is_flonum(Type *ty) {
  return ty->kind == TY_FLOAT || ty->kind == TY_DOUBLE || ty->kind == TY_LDOUBLE;
}

bool is_numeric(Type *ty) {
  return is_int_class(ty) || is_flonum(ty);
}

bool is_array(Type *ty) {
  return ty->kind == TY_ARRAY || ty->kind == TY_VLA;
}

bool is_decay_ty(Type *ty) {
  return is_array(ty) || ty->kind == TY_FUNC;
}

bool is_bitfield(Node *node) {
  return node->kind == ND_MEMBER && node->m.member->is_bitfield;
}

bool is_ptr(Type *ty) {
  return ty->kind == TY_PTR || ty->kind == TY_NULLPTR;
}

bool is_bitfield2(Node *node, int *width) {
  switch (node->kind) {
  case ND_ASSIGN:
  case ND_ARITH_ASSIGN:
  case ND_POST_INCDEC:  return is_bitfield2(node->m.lhs, width);
  case ND_CHAIN:
  case ND_COMMA:        return is_bitfield2(node->m.rhs, width);
  case ND_STMT_EXPR:    return is_bitfield2(node->blk.result->m.lhs, width);
  case ND_MEMBER:
    if (node->m.member->is_bitfield) {
      *width = node->m.member->bit_width;
      return true;
    }
  }
  return false;
}

Type *pointer_to(Type *base) {
  if (base == ty_void) {
    if (!vp) {
      vp = new_type(TY_PTR, 8, 8);
      vp->base = base;
      vp->is_unsigned = true;
    }
    return vp;
  }
  Type *ty = new_type(TY_PTR, 8, 8);
  ty->base = base;
  ty->is_unsigned = true;
  return ty;
}

Type *ptr_decay(Type *ty) {
  if (is_array(ty))
    return pointer_to(ty->base);
  if (ty->kind == TY_FUNC)
    return pointer_to(ty);
  return ty;
}

void ptr_convert(Node **node) {
  add_type(*node);
  Type *orig = (*node)->ty;
  Type *ty = ptr_decay(orig);
  if (ty != orig)
    *node = new_cast(*node, ty);
}

void unqual_rtn_ty(Type *ty, Token *tok) {
  Type *return_ty = ty->return_ty;

  if (is_decay_ty(return_ty))
    error_tok(tok, "invalid function return type");

  if (return_ty->qual) {
    if (return_ty->origin->align != return_ty->align)
      ty->return_ty = aligned_type(return_ty->align, return_ty->origin);
    else
      ty->return_ty = return_ty->origin;
  }
}

Type *func_type(TypeKind kind, Type *return_ty) {
  Type *ty = new_type(kind, 1, 1);
  ty->return_ty = return_ty;
  return ty;
}

Type *get_func_ty(Node *node) {
  add_type(node);
  Type *ty = node->ty;
  if (ty->kind == TY_FUNC)
    return ty;
  if (ty->kind == TY_PTR && ty->base->kind == TY_FUNC)
    return ty->base;
  error_tok(node->tok, "not a function");
}

Type *array_type(Type *base) {
  Type *ty = arena_calloc(&cc1_arena, sizeof(Type));
  ty->base = base;
  return ty;
}

void array_setty(Type *ty, Type *base, int64_t len) {
  ty->kind = TY_ARRAY;
  ty->size = base->size * len;
  ty->align = base->align;
  ty->array_len = len;
}

Type *array_of(Type *base, int64_t len) {
  Type *ty = array_type(base);
  array_setty(ty, base, len);
  return ty;
}

void vla_setty(Type *ty, Node *len, int64_t arr_len) {
  ty->kind = TY_VLA;
  if (len) {
    add_type(len);
    cast_if_not(ty_size_t, &len);
    ty->vla_len_expr = len;
  } else {
    ty->array_len = arr_len;
  }
}

Type *vla_of(Type *base, Node *len, int64_t arr_len) {
  Type *ty = array_type(base);
  vla_setty(ty, len, arr_len);
  return ty;
}
