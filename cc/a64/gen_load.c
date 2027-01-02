// コード生成: 値の読み込みと書き込み、ビットフィールド

#include "../gen_int.h"

//
// 値の読み込み
//

static void load_fval2(Type *ty, FPVal *fval) {
  switch (ty->kind) {
  case TY_FLOAT:
    if (fval->chunk32[0] == 0) {
      Printstn("movi v0.2d, #0");
      return;
    }
    mov_imm("w16", fval->chunk32[0]);
    Printstn("fmov s0, w16");
    return;
  case TY_DOUBLE:
    if (fval->chunk[0] == 0) {
      Printstn("movi v0.2d, #0");
      return;
    }
    mov_imm("x16", fval->chunk[0]);
    Printstn("fmov d0, x16");
    return;
  case TY_LDOUBLE:
    if (fval->chunk[0] == 0 && fval->chunk[1] == 0) {
      Printstn("movi v0.2d, #0");
      return;
    }
    mov_imm("x16", fval->chunk[0]);
    mov_imm("x17", fval->chunk[1]);
    Printstn("fmov d0, x16");
    Printstn("mov v0.d[1], x17");
    return;
  }
  internal_error();
}

void load_fval(Node *node) {
  FPVal fval = {0};
  eval_fp(node, &fval);
  load_fval2(node->ty, &fval);
}

void load_bitint_val(Type *ty, BitBuf *buf) {
  tmpbuf(ty->size);
  int32_t cnt = (ty->bit_cnt + 63) / 64;
  for (int32_t i = 0; i < cnt; i++) {
    mov_imm("x16", (&buf->as64)[i]);
    Printftn("str x16, [x20, #%d]", i * 8);
  }
}

// [base + ofs] の値を読み込む（整数は x0/w0、浮動小数点は v0、_BitInt は BUF）
void load_s(Type *ty, int64_t ofs, const char *base) {
  char buf[STRBUF_SZ];
  switch (ty->kind) {
  case TY_FLOAT:
  case TY_DOUBLE:
  case TY_LDOUBLE:
    Printftn("ldr %s, %s", freg(0, ty->size), mem_op(buf, ofs, base, ty->size, "x17"));
    return;
  case TY_BITINT:
    tmpbuf(ty->size);
    add_imm("x2", base, ofs);
    gen_mem_copy("x2", "x20", ty->size);
    return;
  case TY_ARRAY:
  case TY_STRUCT:
  case TY_UNION:
  case TY_FUNC:
  case TY_VLA:
    return;
  }
  Printftn("%s %s, %s", ld_ins(ty->size, ty->is_unsigned), gp_of("x0", ty->size),
           mem_op(buf, ofs, base, ty->size, "x17"));
}

// [base + ofs] に値を書く
void store_s(Type *ty, int64_t ofs, const char *base) {
  char buf[STRBUF_SZ];
  switch (ty->kind) {
  case TY_ARRAY:
  case TY_STRUCT:
  case TY_UNION: {
    const char *dst = base;
    if (ofs) {
      add_imm("x2", base, ofs);
      dst = "x2";
    }
    gen_mem_copy("x0", dst, write_size(ty));
    return;
  }
  case TY_FLOAT:
  case TY_DOUBLE:
  case TY_LDOUBLE:
    Printftn("str %s, %s", freg(0, ty->size), mem_op(buf, ofs, base, ty->size, "x17"));
    return;
  case TY_BITINT: {
    tmpbuf(ty->size);
    const char *dst = base;
    if (ofs) {
      add_imm("x2", base, ofs);
      dst = "x2";
    }
    gen_mem_copy("x20", dst, ty->size);
    return;
  }
  }
  Printftn("%s %s, %s", st_ins(ty->size), gp_of("x0", ty->size),
           mem_op(buf, ofs, base, ty->size, "x17"));
}

//
// ビットフィールド
//
void gen_bitfield_load(Node *node) {
  Member *mem = node->m.member;
  bool is_unsigned = mem->ty->is_unsigned;

  if (mem->ty->kind == TY_BITINT) {
    tmpbuf(mem->ty->size);
    Printstn("mov x1, x0");
    mov_imm("w0", mem->ty->bit_cnt);
    Printstn("mov x2, x20");
    mov_imm("w3", mem->bit_width);
    mov_imm("w4", mem->bit_offset);
    mov_imm("w5", is_unsigned);
    gen_bitint_builtin_call2("__slimcc_bitint_bitfield_load");
    // 戻り値は src。ND_POST_INCDEC が x2 にアドレスを持っているので戻す
    Printstn("mov x2, x0");
    return;
  }

  if (mem->is_aligned_bitfield) {
    int p2bits = next_pow_of_two(mem->bit_offset + mem->bit_width);
    int sz = p2bits / 8;
    if (mem->bit_width == p2bits) {
      Printftn("%s %s, [x0]", ld_ins(sz, is_unsigned), gp_of("x0", sz));
      return;
    }
    Printftn("%s %s, [x0]", ld_ins(sz, true), gp_of("x0", sz));
    Printftn("%s x0, x0, #%d, #%d", is_unsigned ? "ubfx" : "sbfx", mem->bit_offset,
             mem->bit_width);
    return;
  }

  // 境界に揃っていない（packed など）: 1 バイトずつ読んで組み立てる
  Printstn("mov x2, x0");
  int pofs = bitfield_footprint(mem) - 1;
  for (int start = pofs; pofs >= !!mem->bit_offset; pofs--) {
    if (pofs == start) {
      Printftn("ldrb w0, [x2, #%d]", pofs);
      continue;
    }
    Printftn("ldrb w16, [x2, #%d]", pofs);
    Printstn("orr x0, x16, x0, lsl #8");
  }
  if (mem->bit_offset) {
    Printstn("ldrb w16, [x2]");
    Printftn("lsr w16, w16, #%d", mem->bit_offset);
    Printftn("orr x0, x16, x0, lsl #%d", 8 - mem->bit_offset);
  }
  if (mem->bit_width < 64) {
    int shft = 64 - mem->bit_width;
    Printftn("lsl x0, x0, #%d", shft);
    Printftn("%s x0, x0, #%d", is_unsigned ? "lsr" : "asr", shft);
  }
}

void gen_bitfield_store(Node *node, bool is_void) {
  Member *mem = node->m.member;
  bool is_unsigned = mem->ty->is_unsigned;

  if (mem->ty->kind == TY_BITINT) {
    tmpbuf(mem->ty->size);
    gen_pop("x2");
    mov_imm("w0", mem->ty->bit_cnt);
    Printstn("mov x1, x20");
    mov_imm("w3", mem->bit_width);
    mov_imm("w4", mem->bit_offset);
    gen_bitint_builtin_call2("__slimcc_bitint_bitfield_save");
    if (!is_void) {
      mov_imm("w0", mem->bit_width);
      Printstn("mov x1, x20");
      mov_imm("w2", mem->ty->bit_cnt);
      mov_imm("w3", is_unsigned);
      gen_bitint_builtin_call2("__slimcc_bitint_sign_ext");
    }
    return;
  }

  const char *ptr = pop_inreg("x1");

  if (mem->is_aligned_bitfield) {
    int p2bits = next_pow_of_two(mem->bit_offset + mem->bit_width);
    int sz = p2bits / 8;
    if (mem->bit_width == p2bits) {
      Printftn("%s %s, [%s]", st_ins(sz), gp_of("x0", sz), ptr);
    } else {
      Printftn("%s %s, [%s]", ld_ins(sz, true), gp_of("x16", sz), ptr);
      Printftn("bfi x16, x0, #%d, #%d", mem->bit_offset, mem->bit_width);
      Printftn("%s %s, [%s]", st_ins(sz), gp_of("x16", sz), ptr);
    }
  } else {
    // 境界に揃っていない: 1 バイトずつ書く
    int rem = mem->bit_offset + mem->bit_width;
    int pofs = 0;
    if (mem->bit_offset) {
      Printftn("ldrb w16, [%s]", ptr);
      Printftn("and w16, w16, #%d", (1 << mem->bit_offset) - 1);
      Printftn("lsl w17, w0, #%d", mem->bit_offset);
      Printstn("and w17, w17, #0xff");
      Printstn("orr w16, w16, w17");
      Printftn("strb w16, [%s]", ptr);
      Printftn("lsr x3, x0, #%d", 8 - mem->bit_offset);
      pofs++;
      rem -= 8;
    } else {
      Printstn("mov x3, x0");
    }
    for (int start = rem; rem > 0; rem -= 8, pofs++) {
      if (rem != start)
        Printstn("lsr x3, x3, #8");
      if (rem >= 8) {
        Printftn("strb w3, [%s, #%d]", ptr, pofs);
        continue;
      }
      Printftn("ldrb w16, [%s, #%d]", ptr, pofs);
      Printftn("and w16, w16, #%d", ~((1 << rem) - 1) & 0xFF);
      Printftn("and w17, w3, #%d", (1 << rem) - 1);
      Printstn("orr w16, w16, w17");
      Printftn("strb w16, [%s, #%d]", ptr, pofs);
      break;
    }
  }

  if (!is_void && mem->bit_width < 64) {
    int shft = 64 - mem->bit_width;
    Printftn("lsl x0, x0, #%d", shft);
    Printftn("%s x0, x0, #%d", is_unsigned ? "lsr" : "asr", shft);
  }
}
