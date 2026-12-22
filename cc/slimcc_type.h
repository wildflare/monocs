// 型（type*.c）と _BitInt の定数の計算（bitint.c）。slimcc.h が読む（単独では使わない）
#pragma once

//
// bitint.c
//

int32_t eval_bitint_first_set(int32_t bits, BitBuf *op);
bool eval_bitint_to_bool(int32_t bits, BitBuf *op);
void eval_bitint_sign_ext(int32_t bits, BitBuf *op, int32_t bits2, bool is_unsigned);
void eval_bitint_neg(int32_t bits, BitBuf *op);
void eval_bitint_bitnot(int32_t bits, BitBuf *op);
void eval_bitint_bitand(int32_t bits, BitBuf *lh, BitBuf *rh);
void eval_bitint_bitor(int32_t bits, BitBuf *lh, BitBuf *rh);
void eval_bitint_bitxor(int32_t bits, BitBuf *lh, BitBuf *rh);
void eval_bitint_shl(int32_t bits, BitBuf *src, BitBuf *dst, int32_t amount);
void eval_bitint_shr(int32_t bits, BitBuf *src, BitBuf *dst, int32_t amount,
                     bool is_unsigned);
void *eval_bitint_bitfield_load(int32_t bits, BitBuf *src, BitBuf *dst, int32_t width,
                                int32_t ofs, bool is_unsigned);
void eval_bitint_bitfield_save(int32_t bits, BitBuf *src, BitBuf *dst, int32_t width,
                               int32_t ofs);
void eval_bitint_add(int32_t bits, BitBuf *lh, BitBuf *rh);
void eval_bitint_sub(int32_t bits, BitBuf *lh, BitBuf *rh);
void eval_bitint_mul(int32_t bits, BitBuf *lh, BitBuf *rh);
void eval_bitint_div(int32_t bits, BitBuf *lh, BitBuf *rh, bool is_unsigned, bool is_div);
int eval_bitint_cmp(int32_t bits, BitBuf *lh, BitBuf *rh, bool is_unsigned);

//
// type.c
//

typedef enum {
  ETY_I8 = 0,
  ETY_U8,
  ETY_I16,
  ETY_U16,
  ETY_I32,
  ETY_U32,
  ETY_I64,
  ETY_U64,
} EnumType;

struct EnumVal {
  EnumVal *next;
  Token *name;
  int64_t val;
  Type *ty;
};

union FPVal {
  uint64_t chunk[2];
  uint32_t chunk32[4];
  long_double_t ld;
  double d;
  float f;
};

typedef enum {
  TY_VOID,
  TY_BOOL,
  TY_PCHAR,
  TY_CHAR,
  TY_SHORT,
  TY_INT,
  TY_LONG,
  TY_LONGLONG,
  TY_FLOAT,
  TY_DOUBLE,
  TY_LDOUBLE,
  TY_ENUM_INCMP,
  TY_PTR,
  TY_NULLPTR,
  TY_FUNC,
  TY_FUNC_INCMP,
  TY_ARRAY,
  TY_ARRAY_INCMP,
  TY_VLA, // variable-length array
  TY_STRUCT,
  TY_UNION,
  TY_BITINT,
  TY_AUTO,
  TY_ASM,
} TypeKind;

typedef enum {
  Q_NONE = 0,
  Q_CONST = 1,
  Q_VOLATILE = 1 << 1,
  Q_ATOMIC = 1 << 2,
  Q_RESTRICT = 1 << 3,
} QualMask;

struct Type {
  TypeKind kind;
  int64_t size;
  int32_t align;
  bool is_unsigned;
  bool is_enum;
  bool is_int_enum;
  bool is_fixed_enum;
  bool is_complex;   // _Complex（members->ty が要素の型。中は実部・虚部の 2 つのメンバーの構造体。cc/parse_complex.c）
  QualMask qual;
  Type *origin;
  Type *decl_next; // forward declarations
  Token *tag;
  EnumVal *enums;

  // Pointer-to or array-of type.
  Type *base;

  // _BitInt
  int64_t bit_cnt;

  // Array
  int64_t array_len;

  // Variable-length array
  Node *vla_len_expr;
  Obj *vla_len_val;

  // Struct
  Member *members;
  bool is_flexible;
  bool is_constructing;
  bool has_const_member;

  // Function type
  Scope *scopes;
  Type *return_ty;
  Obj *param_list;
  Node *pre_calc;
  bool is_variadic;
  bool is_oldstyle;
};

// Struct member
struct Member {
  Member *next;
  Type *ty;
  Token *name;
  int64_t offset;
  int idx;
  int alt_align;
  bool is_packed;

  bool is_bitfield;
  bool is_aligned_bitfield;
  int bit_offset;
  int bit_width;
};

extern TLS Type *ty_void;
extern TLS Type *ty_bool;
extern TLS Type *ty_nullptr;

extern TLS Type *ty_pchar;

extern TLS Type *ty_char;
extern TLS Type *ty_short;
extern TLS Type *ty_int;
extern TLS Type *ty_long;
extern TLS Type *ty_llong;

extern TLS Type *ty_uchar;
extern TLS Type *ty_ushort;
extern TLS Type *ty_uint;
extern TLS Type *ty_ulong;
extern TLS Type *ty_ullong;

extern TLS Type *ty_float;
extern TLS Type *ty_double;
extern TLS Type *ty_ldouble;

extern TLS Type *ty_size_t;
extern TLS Type *ty_ptrdiff_t;

extern TLS Type *ty_intmax_t;
extern TLS Type *ty_uintmax_t;
extern TLS Type *ty_eval_int;

extern TLS Type *ty_char16_t;
extern TLS Type *ty_char32_t;
extern TLS Type *ty_wchar_t;

extern TLS Type *enum_ty[8];
extern TLS EnumType ety_of_int;

bool is_pow_of_two(uint64_t val);
bool is_integer(Type *ty);
bool is_int_class(Type *ty);
bool is_flonum(Type *ty);
bool is_numeric(Type *ty);
bool is_array(Type *ty);
bool is_decay_ty(Type *ty);
bool is_bitfield(Node *node);
bool is_redundant_cast(Node *expr, Type *ty);
bool is_compatible(Type *t1, Type *t2);
bool is_compatible2(Type *t1, Type *t2);
bool is_record_compat(Type *t1, Type *t2, bool is_redecl);
bool is_null_ptr_constant(Node *node);
bool is_ptr(Type *ty);
int next_pow_of_two(int val);
int64_t bit_size(Type *ty);
int64_t bitint_buffer_size(Type *ty);
int32_t bitfield_footprint(Member *mem);
void init_ty_lp64(void);
Type *copy_type(Type *ty);
// _Complex（2026-12-11。cc/parse_complex.c）
Type *complex_type(Type *elem, Token *tok);
bool cx_lower(Node *node);              // add_type から: 複素数の演算を実部・虚部の式に書き換えたら true
bool cx_involved(Type *ty);
Type *cx_common_type(Type *t1, Type *t2);
Type *pointer_to(Type *base);
Type *ptr_decay(Type *ty);
void ptr_convert(Node **node);
void unqual_rtn_ty(Type *ty, Token *tok);
Type *func_type(TypeKind kind, Type *return_ty);
Type *get_func_ty(Node *node);
Type *array_type(Type *base);
Type *array_of(Type *base, int64_t size);
Type *vla_of(Type *base, Node *expr, int64_t arr_len);
void array_setty(Type *ty, Type *base, int64_t size);
void vla_setty(Type *ty, Node *size, int64_t arr_len);
Type *new_type(TypeKind kind, int64_t size, int align);
void type_reset(void);
Type *new_bitint(int64_t width, Token *tok);
Type *get_elem(Type *ty);
Type *unqual(Type *ty);
Type *tyof_unqual(Type *ty);
Type *new_derived_type(Type *newty, QualMask qual, Type *ty);
bool chk_qual_type(QualMask qual, Type *ty);
Type *aligned_type(int align, Type *ty);
Type *add_qual(QualMask msk, Type *ty, Token *tok);
bool mem_iter(Member **mem);
bool vmty_iter(Type **ty);
Node *assign_cast(Type *to, Node *expr);

void _add_type(Node *node);
#define add_type(_n) \
  do {               \
    if (!(_n)->ty)   \
      _add_type(_n); \
  } while (0)
