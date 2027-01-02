// コード生成（AArch64）: レジスタの名前、即値とアドレスの命令、むだな分岐の除去

#include "../ir_int.h"

const char *const xreg[] = {
  "x0",  "x1",  "x2",  "x3",  "x4",  "x5",  "x6",  "x7",  "x8",  "x9",  "x10",
  "x11", "x12", "x13", "x14", "x15", "x16", "x17", "x18", "x19", "x20", "x21",
  "x22", "x23", "x24", "x25", "x26", "x27", "x28", "x29", "x30",
};
const char *const wreg[] = {
  "w0",  "w1",  "w2",  "w3",  "w4",  "w5",  "w6",  "w7",  "w8",  "w9",  "w10",
  "w11", "w12", "w13", "w14", "w15", "w16", "w17", "w18", "w19", "w20", "w21",
  "w22", "w23", "w24", "w25", "w26", "w27", "w28", "w29", "w30",
};
const char x29[] = "x29";
const char sp_reg[] = "sp";

static int reg_no(const char *r) {
  for (int i = 0; i <= 30; i++)
    if (!strcmp(r, xreg[i]) || !strcmp(r, wreg[i]))
      return i;
  internal_error();
}

const char *w_of(const char *x) {
  return wreg[reg_no(x)];
}

//
// 即値とアドレス
//

// reg に即値を入れる（movz/movn/movk）。reg は x か w のレジスタ名
void mov_imm(const char *reg, int64_t v) {
  bool is64 = reg[0] == 'x';
  uint64_t val = is64 ? (uint64_t)v : (uint32_t)v;
  int n = is64 ? 4 : 2;

  int zero = 0, ones = 0;
  for (int i = 0; i < n; i++) {
    uint16_t c = val >> (16 * i);
    zero += (c == 0);
    ones += (c == 0xFFFF);
  }

  bool first = true;
  if (ones > zero) {
    for (int i = 0; i < n; i++) {
      uint16_t c = val >> (16 * i);
      if (c == 0xFFFF)
        continue;
      if (first)
        Printftn("movn %s, #%u, lsl #%d", reg, (uint16_t)~c, 16 * i);
      else
        Printftn("movk %s, #%u, lsl #%d", reg, c, 16 * i);
      first = false;
    }
    if (first)
      Printftn("movn %s, #0", reg);
    return;
  }
  for (int i = 0; i < n; i++) {
    uint16_t c = val >> (16 * i);
    if (c == 0)
      continue;
    if (first)
      Printftn("movz %s, #%u, lsl #%d", reg, c, 16 * i);
    else
      Printftn("movk %s, #%u, lsl #%d", reg, c, 16 * i);
    first = false;
  }
  if (first)
    Printftn("movz %s, #0", reg);
}

// dst = src + val（64 ビット）。dst・src は sp でもよい。必要なら x16 か x17 を使う
void add_imm(const char *dst, const char *src, int64_t val) {
  if (val == 0) {
    if (strcmp(dst, src))
      Printftn("mov %s, %s", dst, src);
    return;
  }
  const char *op = val < 0 ? "sub" : "add";
  uint64_t a = val < 0 ? -(uint64_t)val : (uint64_t)val;

  if (a < 4096) {
    Printftn("%s %s, %s, #%" PRIu64, op, dst, src, a);
    return;
  }
  if (a < (1 << 24)) {
    Printftn("%s %s, %s, #%" PRIu64 ", lsl #12", op, dst, src, a >> 12);
    if (a & 0xFFF)
      Printftn("%s %s, %s, #%" PRIu64, op, dst, dst, a & 0xFFF);
    return;
  }
  const char *tmp = strcmp(src, "x16") ? "x16" : "x17";
  mov_imm(tmp, a);
  Printftn("%s %s, %s, %s", op, dst, src, tmp);
}

// [base + ofs] のメモリオペランドを buf に作る。sz はアクセスの大きさ。
// 即値で表せないときは scratch にアドレスを計算する
const char *mem_op(char *buf, int64_t ofs, const char *base, int sz,
                          const char *scratch) {
  if ((ofs >= -256 && ofs <= 255) ||
      (ofs >= 0 && ofs % sz == 0 && ofs / sz <= 4095)) {
    if (ofs)
      snprintf(buf, STRBUF_SZ, "[%s, #%" PRIi64 "]", base, ofs);
    else
      snprintf(buf, STRBUF_SZ, "[%s]", base);
    return buf;
  }
  add_imm(scratch, base, ofs);
  snprintf(buf, STRBUF_SZ, "[%s]", scratch);
  return buf;
}

// reg と即値を比べる（cmp/cmn）
void cmp_imm(const char *reg, int64_t val) {
  bool is64 = reg[0] == 'x';
  if (!is64)
    val = (int32_t)val;
  if (val >= 0 && val < 4096) {
    Printftn("cmp %s, #%" PRIi64, reg, val);
    return;
  }
  if (val < 0 && val > -4096) {
    Printftn("cmn %s, #%" PRIi64, reg, -val);
    return;
  }
  const char *tmp = is64 ? "x16" : "w16";
  mov_imm(tmp, val);
  Printftn("cmp %s, %s", reg, tmp);
}

// ld/st の命令名（整数）
const char *ld_ins(int sz, bool is_unsigned) {
  switch (sz) {
  case 1: return is_unsigned ? "ldrb" : "ldrsb";
  case 2: return is_unsigned ? "ldrh" : "ldrsh";
  case 4:
  case 8: return "ldr";
  }
  internal_error();
}

const char *st_ins(int sz) {
  switch (sz) {
  case 1: return "strb";
  case 2: return "strh";
  case 4:
  case 8: return "str";
  }
  internal_error();
}

// 浮動小数点レジスタの名前（大きさ 4: s、8: d、16: q）
const char *freg(int n, int sz) {
  TLS static char names[3][32][4];
  TLS static bool init;
  if (!init) {
    for (int i = 0; i < 32; i++) {
      snprintf(names[0][i], 4, "s%d", i);
      snprintf(names[1][i], 4, "d%d", i);
      snprintf(names[2][i], 4, "q%d", i);
    }
    init = true;
  }
  return names[sz == 4 ? 0 : sz == 8 ? 1 : 2][n];
}

// すぐ次のラベルへの分岐を空白にする
void peep_redunt_jmp(char *p) {
  while ((p = strstr(p, "\n\tb "))) {
    char *write_p = p;
    char *name_p = p + 4;
    p = strchr(name_p, '\n');
    size_t write_len = p - write_p;
    size_t name_len = p - name_p;

    while (*p == '\n') {
      char *name_p2 = p + 1;
      size_t ins_len = strcspn(name_p2, ":;#\n");
      if (name_p2[ins_len] != ':')
        break;
      p = name_p2 + ins_len + 1;
      if (ins_len == name_len && !memcmp(name_p2, name_p, name_len)) {
        memset(write_p, ' ', write_len);
        break;
      }
    }
  }
}
