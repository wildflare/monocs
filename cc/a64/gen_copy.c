// コード生成: メモリのコピーとゼロクリア、レジスタの部分的な読み書き

#include "../gen_int.h"

//
// メモリのコピーとゼロクリア
//

// [src, src + sz) を [dst, ...) にコピーする。x16（データ）と x17（大きいときの添字）を使う。
// src・dst は x16、x17 以外のレジスタ
void gen_mem_copy(const char *src, const char *dst, int64_t sz) {
  if (sz <= 256) {
    for (int64_t i = 0; i < sz;) {
      int64_t rem = sz - i;
      int p2 = rem >= 8 ? 8 : rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
      const char *r = p2 == 8 ? "x16" : "w16";
      Printftn("%s %s, [%s, #%" PRIi64 "]", ld_ins(p2, true), r, src, i);
      Printftn("%s %s, [%s, #%" PRIi64 "]", st_ins(p2), r, dst, i);
      i += p2;
    }
    return;
  }
  int64_t c = count();
  int64_t n8 = sz / 8 * 8;
  mov_imm("x17", n8);
  Printfsn(".L.copy.%" PRIi64 ":", c);
  Printstn("sub x17, x17, #8");
  Printftn("ldr x16, [%s, x17]", src);
  Printftn("str x16, [%s, x17]", dst);
  Printftn("cbnz x17, .L.copy.%" PRIi64, c);
  if (n8 == sz)
    return;
  mov_imm("x17", n8);
  for (int64_t i = n8; i < sz;) {
    int64_t rem = sz - i;
    int p2 = rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
    Printftn("%s w16, [%s, x17]", ld_ins(p2, true), src);
    Printftn("%s w16, [%s, x17]", st_ins(p2), dst);
    i += p2;
    if (i < sz)
      Printftn("add x17, x17, #%d", p2);
  }
}

// [dst, dst + sz) をゼロにする。x17 を使う。dst は x16、x17 以外
void gen_mem_zero(const char *dst, int64_t sz) {
  if (sz <= 0)
    return;
  if (sz <= 256) {
    for (int64_t i = 0; i < sz;) {
      int64_t rem = sz - i;
      int p2 = rem >= 8 ? 8 : rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
      Printftn("%s %s, [%s, #%" PRIi64 "]", st_ins(p2), p2 == 8 ? "xzr" : "wzr", dst, i);
      i += p2;
    }
    return;
  }
  int64_t c = count();
  int64_t n8 = sz / 8 * 8;
  mov_imm("x17", n8);
  Printfsn(".L.zero.%" PRIi64 ":", c);
  Printstn("sub x17, x17, #8");
  Printftn("str xzr, [%s, x17]", dst);
  Printftn("cbnz x17, .L.zero.%" PRIi64, c);
  if (n8 == sz)
    return;
  mov_imm("x17", n8);
  for (int64_t i = n8; i < sz;) {
    int64_t rem = sz - i;
    int p2 = rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
    Printftn("%s wzr, [%s, x17]", st_ins(p2), dst);
    i += p2;
    if (i < sz)
      Printftn("add x17, x17, #%d", p2);
  }
}

// [base + ofs] から sz バイト（1〜8）をちょうど読み、reg（x）に入れる。x17 を使う
void load_gp_exact(const char *reg, const char *base, int64_t ofs, int sz) {
  char buf[STRBUF_SZ];
  if (sz == 8 || sz == 4 || sz == 2 || sz == 1) {
    Printftn("%s %s, %s", ld_ins(sz, true), sz == 8 ? reg : w_of(reg),
             mem_op(buf, ofs, base, sz, "x17"));
    return;
  }
  // 3、5、6、7 バイト: 下位から 4・2・1 バイトずつ読んで組み立てる
  int pos = 0;
  while (pos < sz) {
    int rem = sz - pos;
    int p2 = rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
    const char *dst = pos == 0 ? reg : "x17";
    Printftn("%s %s, [%s, #%" PRIi64 "]", ld_ins(p2, true), w_of(dst), base, ofs + pos);
    if (pos)
      Printftn("orr %s, %s, x17, lsl #%d", reg, reg, pos * 8);
    pos += p2;
  }
}

// reg（x）の下位 sz バイト（1〜8）を [base + ofs] に書く。x17 を使う
void store_gp_exact(const char *reg, const char *base, int64_t ofs, int sz) {
  char buf[STRBUF_SZ];
  if (sz == 8 || sz == 4 || sz == 2 || sz == 1) {
    Printftn("%s %s, %s", st_ins(sz), sz == 8 ? reg : w_of(reg),
             mem_op(buf, ofs, base, sz, "x17"));
    return;
  }
  int pos = 0;
  while (pos < sz) {
    int rem = sz - pos;
    int p2 = rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
    if (pos == 0) {
      Printftn("%s %s, [%s, #%" PRIi64 "]", st_ins(p2), w_of(reg), base, ofs);
    } else {
      Printftn("lsr x17, %s, #%d", reg, pos * 8);
      Printftn("%s w17, [%s, #%" PRIi64 "]", st_ins(p2), base, ofs + pos);
    }
    pos += p2;
  }
}
