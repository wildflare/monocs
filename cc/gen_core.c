// コード生成: 出力、後埋め、シンボル、即値とアドレスの命令

#include "ir_int.h"

#define RESERVE_WIDTH 240

TLS FILE *output_file;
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
TLS Obj *codegen_fn;
TLS bool reg_analysis;
TLS bool reg_disable;  // この関数では割り当てない（setjmp を呼ぶなど）
TLS int loop_depth;
TLS const char *lvar_ptr;
TLS int va_gr_top_ofs; // 可変長引数: 汎用レジスタの保存領域の終わり（lvar_ptr からの位置）
TLS int va_vr_top_ofs; // 可変長引数: SIMD レジスタの保存領域の終わり
TLS int va_gp_named;
TLS int va_fp_named;
TLS int va_stack_ofs;  // 可変長引数: スタックの最初の可変長引数（x29 からの位置）
TLS int vla_base_ofs;
TLS int rtn_ptr_ofs;
TLS int lvar_stk_sz;
TLS int peak_stk_usage;
TLS int tmpbuf_sz;
TLS int64_t rtn_label;
TLS HashMap *ext_refs;
TLS bool *debug_file_used;
TLS int *debug_file_id;
TLS StringArray debug_files;
TLS SlotStack tmp_stack;

struct AsmContext {
  int dummy;
};

// レジスタ割り当ての下見（reg_analysis）では出力を捨てるので、文字列を作らない。
// 引数に副作用のある呼び出し（pop_inreg など）があるので、引数は必ず評価する
// 出力の 1 回分を作ってまとめて書く（picolibc の vfprintf は 1 文字ずつ書くので、実機では時間の 1 割を
// 使っていた。2026-11-15）。書式が slimcc_vformat の外か、長すぎるときは vfprintf
int emit_out(const char *fmt, ...) {
  if (reg_analysis)
    return 0;
  va_list ap, ap2;
  va_start(ap, fmt);
  va_copy(ap2, ap);
  char buf[2048];
  bool ok;
  int r = slimcc_vformat(buf, sizeof(buf), fmt, ap, &ok);
  if (ir_rec_on) {
    // 中間表現の関数の出力は記録にためる（ir_emit_fn.c の ir_emit_fn）
    if (!ok || r >= (int)sizeof(buf)) {
      va_list ap3;
      va_copy(ap3, ap2);
      r = vsnprintf(NULL, 0, fmt, ap2);
      char *big = malloc(r + 1);
      vsnprintf(big, r + 1, fmt, ap3);
      va_end(ap3);
      ir_rec_text(big, r);
      free(big);
    } else {
      ir_rec_text(buf, r);
    }
  } else if (ok && r < (int)sizeof(buf)) {
    fwrite(buf, 1, r, output_file);
  } else {
    r = vfprintf(output_file, fmt, ap2);
  }
  va_end(ap2);
  va_end(ap);
  return r;
}

//
// 出力の後埋め
//
// 一時スタックへの退避（レジスタかフレームか）や、フレームの大きさは後で決まるので、
// 空行を予約しておき、決まった時点で書き込む。
long resrvln(void) {
  long loc = ftell(output_file) + 1;
  fprintf(output_file, "\t%*s\n", RESERVE_WIDTH, "");
  return loc;
}

FMTCHK(1, 3)
void insrtln(const char *fmt, long loc, ...) {
  char buf[RESERVE_WIDTH + 64];
  va_list ap;
  va_start(ap, loc);
  int len = vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (len > RESERVE_WIDTH)
    internal_error();

  long cur_loc = ftell(output_file);
  fseek(output_file, loc, SEEK_SET);
  fputs(buf, output_file);
  fseek(output_file, cur_loc, SEEK_SET);
}

// 出力を一時的に文字列に取り込む（予約した行に書き込む命令列を、通常の関数で作るため）
// メモリの中の文字列に書くストリーム。メモリが足りず書ききれなかったら誤りにする（確かめないと、欠けた機械語になる。2027-01-01）
static void text_lost(void) {
#ifdef SLIMCC_LIBRARY
  slimcc_out_of_memory();
#endif
  error("out of memory");
}

FILE *text_open(char **buf, size_t *len) {
  FILE *f = open_memstream(buf, len);
  if (!f)
    text_lost();
  return f;
}

// 先に f を忘れて（output_file を戻して）から呼ぶ。誤りなら戻らない
void text_close(FILE *f) {
  bool lost = ferror(f);
  lost |= fclose(f) != 0;
  if (lost)
    text_lost();
}

TLS static FILE *capture_saved;
TLS static char *capture_buf;
TLS static size_t capture_len;

void capture_begin(void) {
  FILE *f = text_open(&capture_buf, &capture_len);
  capture_saved = output_file;
  output_file = f;
}

// 取り込みの途中なら、捨てて戻す
void capture_abort(void) {
  if (!capture_saved)
    return;
  fclose(output_file);
  free(capture_buf);
  output_file = capture_saved;
  capture_saved = NULL;
}

// 取り込んだ命令列を 1 行（"; " 区切り）にして返す。呼び出し側で free する
static char *capture_end(void) {
  FILE *f = output_file;
  output_file = capture_saved;
  capture_saved = NULL;
  text_close(f);

  char *s = capture_buf;
  char *w = s;
  bool first = true;
  for (char *p = s; *p;) {
    if (*p == '\t' || *p == '\n') {
      p++;
      continue;
    }
    if (!first) {
      *w++ = ';';
      *w++ = ' ';
    }
    first = false;
    while (*p && *p != '\n')
      *w++ = *p++;
  }
  *w = '\0';
  return s;
}

void insert_captured(long loc) {
  char *s = capture_end();
  insrtln("%s", loc, s);
  free(s);
}

//
// シンボル
//
void push_ref(Obj *var) {
  HashEntry *ent = hashmap_get_or_insert(ext_refs, var->name, strlen(var->name));
  if (ent->val)
    return;
  ent->val = (void *)1;

  FuncObj *fn = codegen_fn->output;
  if (fn->ref_cnt == fn->ref_capacity)
    GrowArr(fn->refs, &fn->ref_capacity);

  fn->refs[fn->ref_cnt++] = var;
}

const char *gen_symbol(Obj *var) {
  if (codegen_fn && codegen_fn != var) {
    if (var->is_static_lvar) {
      if (!var->is_live)    // 展開した関数のものは、その関数を出したときに印が付いている（構文木に書かない）
        var->is_live = true;
    }
    else if (!var->is_definition ||
             var->is_static ||
             (var->is_always_inline && opt_fake_always_inline))
      push_ref(var);
  }
  return var->asm_name ? var->asm_name : var->name;
}

// ラベルの番号（codegen_reset で 1 から数え直す）
TLS int64_t label_count = 1;

// GOT を通さず、PC 相対（adrp）で直接参照してよいか
bool use_direct(Obj *var) {
  if (var->is_static || !(opt_fpie || opt_fpic))
    return true;

  if (opt_fpie) {
    if (var->ty->kind == TY_FUNC)
      return var->is_definition && var->export_fn;
    // x86-64 と違い、AArch64 の GNU ld は PIE で外部の変数への adrp（コピー再配置）を
    // 解決できないので、この翻訳単位で定義していない変数は GOT を通す
    return var->is_definition;
  }
  const char *vis = var->visibility ? var->visibility : opt_visibility;
  if (vis && (!strcmp(vis, "hidden"))) {
    if (var->ty->kind == TY_FUNC)
      return var->is_definition && var->export_fn;
    return var->is_definition || (!var->is_weak && var->visibility);
  }
  return false;
}

// Round up `n` to the nearest multiple of `align`. For instance,
// align_to(5, 8) returns 8 and align_to(11, 8) returns 16.
int64_t align_to(int64_t n, int64_t align) {
  if (!align)
    internal_error();
  return (n + align - 1) / align * align;
}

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
