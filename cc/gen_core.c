// コード生成: 出力、後埋め、シンボル

#include "ir_int.h"

#define RESERVE_WIDTH 240

TLS FILE *output_file;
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
    if (var->is_static_lvar)
      var->is_live = true;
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
