// コード生成の、AArch64 のための宣言（gen_int.h の終わりが読む）
#pragma once

// gen_reg.c
extern const char *const xreg[];
extern const char *const wreg[];
extern const char x29[];      // フレームポインタ
extern const char sp_reg[];   // スタックポインタ
const char *w_of(const char *x);
void mov_imm(const char *reg, int64_t v);
void add_imm(const char *dst, const char *src, int64_t val);
const char *mem_op(char *buf, int64_t ofs, const char *base, int sz, const char *scratch);
void cmp_imm(const char *reg, int64_t val);
const char *ld_ins(int sz, bool is_unsigned);
const char *st_ins(int sz);
const char *freg(int n, int sz);
void peep_redunt_jmp(char *p);

// 型の大きさに合わせたレジスタ名（4 バイト以下は w）
static inline const char *gp_of(const char *x, int sz) {
  return sz <= 4 ? w_of(x) : x;
}

static inline void gen_libcall(const char *fn) {
  Printftn("bl %s", fn);
  clobber_all_regs();
}

static inline void load_val(Type *ty, int64_t val) {
  mov_imm(ty->size == 8 ? "x0" : "w0", val);
}

// return: [x0] にある構造体を、呼び出し元が x8 で渡した領域にコピーする
static inline void copy_struct_mem(void) {
  Type *ty = codegen_fn->ty->return_ty;
  char buf[STRBUF_SZ];
  Printftn("ldr x2, %s", mem_op(buf, -rtn_ptr_ofs, lvar_ptr, 8, "x17"));
  gen_mem_copy("x0", "x2", ty->size);
  Printstn("mov x0, x2");
}
