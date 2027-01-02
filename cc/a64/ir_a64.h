// 中間表現のコード生成の、AArch64 のターゲットの記述（小さな関数。ir_int.h が読む。表と大きい関数は ir_a64.c）
//
// ここにあるもの: 値に割り当てるレジスタの組と順、呼び出し規約（AAPCS64）で決まったレジスタで受け渡す値、
// 命令に埋め込める即値、レジスタなしで使える定数。命令を出すところは ir_emit*.c、命令の並べ替えの
// Cortex-A53 の模型は sched_*.c。中間表現を作る・最適化する部分に残っている AArch64 の前提は、
// docs/slimcc-codegen.md の「ターゲットに依存するところ」にまとめてある（別の CPU を足すときの手がかり）。
//
// レジスタ（値のレジスタの番号）
//   x9〜x15    値（関数の呼び出しをまたがないもの）
//   x19〜x28   値（呼び出しをまたぐもの、またがないもの）。使ったものは入口で退避する（ir_save_regs）
//   x0〜x7     引数・戻り値。x0〜x7 を作業用に使う命令のない関数では値にも（ir_low_ok。呼び出しをまたがないもの）。
//              x0 は番号 0 が「なし」なので IR_X0（63）で表し、出力のときに 0 にする（ir_phys）
//   x16, x17   作業用（スタックに逃がした値の出し入れ、アドレス計算、並列の写しの輪を切る）
//   x8         構造体の戻り値の領域・割り算の余りの作業用
//   x29, x30   フレームポインタ、リンクレジスタ
//   浮動小数点は 32 + 番号（v16〜v29 は呼び出し元保存、v8〜v15 は呼び出し先保存（下位 64 ビット）、
//   v0〜v7 は引数・戻り値、v30・v31 は作業用）

#pragma once

// 命令の並べ替え（sched_*.c）
#define SCH_FIXED_BEGIN "\x01"
#define SCH_FIXED_END "\x02"
#define SCH_FREE_LABEL "\x03"   // 次の行のラベルはどこからも飛んでこない（区切りにしない）

// この CPU の命令でできること。中間表現の最適化（cc/ir_*.c）は、CPU を直接は見ずにここを見る。0 にすると、その
// 最適化をしないだけ（CFLAGS で -DIR_HAS_SELECT=0 などとして、正しく動くことを確かめられる）
#ifndef IR_HAS_SELECT
#define IR_HAS_SELECT 1       // 条件で値を選ぶ命令（csel。ir_ifcvt.c）
#endif
#ifndef IR_HAS_CCMP
#define IR_HAS_CCMP 1         // 比べを続ける命令（ccmp。ir_ifcvt.c）
#endif
#ifndef IR_HAS_FMA
#define IR_HAS_FMA 1          // 小数の積和（fmadd。ir_arith.c）
#endif
#ifndef IR_HAS_VEC
#define IR_HAS_VEC 1          // 16 バイトのベクトル（NEON。ir_vec*.c）
#endif
#ifndef IR_HAS_INDEX
#define IR_HAS_INDEX 1        // [番地 + 添字 << k] の読み書き（ir_width.c）
#endif

// size バイトの読み書きの命令に、ofs をそのまま書けるか（ldr の 0〜4095 倍と、ldur の -256〜255）
static inline bool ir_addr_ofs_ok(int64_t ofs, int size) { return ofs >= -256 && ofs < 4096 * size; }

// どの大きさの読み書きにも書けるか
static inline bool ir_addr_ofs_any(int64_t ofs) { return ofs >= -256 && ofs <= 255; }

// 足し算・引き算の即値の大きさの上限
#define IR_ADD_IMM_MAX 4096

// レジスタなしで使える定数（AArch64 では 0 = xzr・wzr）
static inline bool ir_target_free_const(IrInst *v) { return v->op == IR_CONST && v->imm == 0; }

// 値にレジスタが要るか（使われない値、条件分岐とまとめた比較、即値として埋め込んだ定数、レジスタなしで使える
// 定数（ir_target_free_const）は要らない）
static inline bool ir_needs_reg(IrInst *v) {
  return v && v->uses > 0 && !ir_fused[v->id] && !ir_target_free_const(v);
}

// 引数のレジスタ x0〜x7 か（値のレジスタの番号で）
static inline bool ir_is_low_reg(int r) { return (r >= 1 && r <= 7) || r == IR_X0; }

// 引数の番号 k（0〜7）の値のレジスタの番号
static inline int ir_low_reg(int k) { return k ? k : IR_X0; }

static inline bool ir_is_callee_reg(int r) {
  return (r >= 19 && r <= 28) || (r >= 40 && r <= 47);
}

// 呼び出し in の k 番目の引数が、使う所で作る整数の定数か（0 は xzr のまま）
static inline bool ir_arg_const(IrInst *in, int k) {
  IrInst *a = in->args[k];
  return a->op == IR_CONST && !a->fp && a->imm != 0 && !(in->argtys && in->argtys[k]);
}

static inline void ir_rec_push(const char *s, int len, int kind) {
  ir_rec_reserve();
  ir_recs[ir_nrecs++] = (IrRec){len ? ir_rec_store(s, len) : "", len, kind, .file = (uint16_t)ir_rec_file,
                                .line = (uint32_t)ir_rec_line};
}

static inline bool ir_nsw_w(IrInst *in) {
  if (!in->nsw)
    return false;
  return in->low32 || in->op == IR_SDIV || in->op == IR_SREM || (in->a && in->a->low32) ||
         (in->b && in->b->low32);
}

// --- 型付きの記録（段階 1b。2026-11-16） ---
// 中間表現の出力は、命令の名前とオペランド（レジスタ・即値・番地・記号）の記録を作る。文字列にするのは
// 書き出すとき（ao_print・ir_rec_print）だけで、今までの Printftn と 1 文字も違わない文字列になる。
static inline AOp aR(char c, int r) { return (AOp){.kind = AO_REG, .c = c, .r = (uint8_t)r}; }

static inline AOp aX(int r) { return aR('x', r); }

static inline AOp aSP(void) { return aR('x', 32); }

static inline AOp aXZR(void) { return aR('x', 31); }

static inline AOp aI(int64_t v) { return (AOp){.kind = AO_IMM, .imm = v}; }

static inline AOp aFZero(void) { return (AOp){.kind = AO_FZERO}; }

static inline AOp aShift(const char *name, int n) { return (AOp){.kind = AO_SHIFT, .s = name, .sh = (uint8_t)n}; }

static inline AOp aCond(int c) { return (AOp){.kind = AO_COND, .imm = c}; }

static inline AOp aSym(const char *name, int mode) { return (AOp){.kind = AO_SYM, .s = name, .mode = (uint8_t)mode}; }

static inline AOp aMem(AOp base, int64_t off) { return (AOp){.kind = AO_MEM, .mode = AOM_OFF, .r = base.r, .imm = off}; }

static inline AOp aMem0(AOp base, int64_t off) { return (AOp){.kind = AO_MEM, .mode = AOM_OFF0, .r = base.r, .imm = off}; }

static inline AOp aMemIdx(AOp base, AOp idx, int sh) {
  return (AOp){.kind = AO_MEM, .mode = sh ? AOM_IDXLSL : AOM_IDX, .r = base.r, .idx = idx.r, .sh = (uint8_t)sh};
}

// [base, w添字, sxtw #sh]
static inline AOp aMemIdxSx(AOp base, AOp idx, int sh) {
  return (AOp){.kind = AO_MEM, .mode = AOM_IDXSX, .r = base.r, .idx = idx.r, .sh = (uint8_t)sh};
}

static inline AOp aMemPre(AOp base, int64_t off) { return (AOp){.kind = AO_MEM, .mode = AOM_PRE, .r = base.r, .imm = off}; }

static inline AOp aMemPost(AOp base, int64_t off) { return (AOp){.kind = AO_MEM, .mode = AOM_POST, .r = base.r, .imm = off}; }

static inline AOp aMemGot(AOp base, const char *sym) {
  return (AOp){.kind = AO_MEM, .mode = AOM_GOTLO, .r = base.r, .s = sym};
}

// [base, :lo12:sym+off]
static inline AOp aMemLo12(AOp base, const char *sym, int64_t off) {
  return (AOp){.kind = AO_MEM, .mode = AOM_LO12, .r = base.r, .s = sym, .imm = off};
}

// ラベルなど（記録の文字列に写す）
static inline AOp aText(const char *s) { return (AOp){.kind = AO_TEXT, .s = ir_rec_store(s, (int)strlen(s))}; }

// 浮動小数点のレジスタ（fsz 4 は s、8 は d）
static inline AOp aF(int n, int fsz) { return aR(fsz == 4 ? 's' : fsz == 8 ? 'd' : 'q', n); }

// x のレジスタを w に
static inline AOp aWof(AOp r) {
  r.c = 'w';
  return r;
}

static inline bool ao_same(AOp a, AOp b) { return a.kind == AO_REG && b.kind == AO_REG && a.c == b.c && a.r == b.r; }

static inline AOp ir_memop(int64_t ofs, AOp base, int sz, AOp scratch) {
  if ((ofs >= -256 && ofs <= 255) || (ofs >= 0 && ofs % sz == 0 && ofs / sz <= 4095))
    return aMem(base, ofs);
  ir_add_imm(scratch, base, ofs);
  return aMem(scratch, 0);
}

// 中間表現の値のレジスタ（型付き。ir_src・ir_dst などと同じ命令を出す）
// 値のレジスタの番号 → 本当の番号（IR_X0 は x0）
static inline int ir_phys(int r) { return r == IR_X0 ? 0 : r; }

static inline AOp ir_dstA(IrInst *v) { return v->reg ? aX(ir_phys(v->reg)) : aX(16); }

static inline void ir_finish_dstA(IrInst *v) {
  if (v->reg || !v->spill)
    return;
  E2("str", aX(16), ir_fmem(v->spill, 8, aX(17)));
}

static inline AOp ir_fdstA(IrInst *v) { return v->reg ? aF(v->reg - 32, v->fsz) : aF(30, v->fsz); }

static inline void ir_finish_fdstA(IrInst *v) {
  if (v->reg || !v->spill)
    return;
  E2("str", aF(30, v->fsz), ir_fmem(v->spill, v->fsz, aX(16)));
}

static inline AOp ir_labelA(IrBlock *bb) {
  char buf[STRBUF_SZ];
  int n = ir_label(buf, bb);
  return (AOp){.kind = AO_TEXT, .s = ir_rec_store(buf, n)};
}

// ずらした入力（2026-12-18）: ADD・SUB・AND・OR・XOR の入力が、定数の量だけずらす命令（同じブロックの、ほかで
// 使われないもの）なら、add x, a, b, lsl #k のように 1 命令にまとめる（GCC と同じ）。使う命令が x の形なら、ずらす
// 命令も x の形（w レジスタの命令・sxtw を出さない）のときだけ。使う命令が w の形なら、lsl（下位 32 ビットは x でずら
// しても w でずらしても同じ）か、w の形でずらす lsr・asr（32 未満）。まとめても使う命令の形（w か x）が変わらないとき
// だけ。ir_mark_low32 の後（下位 32 ビットの印はまとめる前の形で付けた）、SSA を抜ける前に
static inline bool ir_shift_x_form(IrInst *s) {
  return !s->wform && !ir_nsw_w(s) && !(s->op == IR_SAR && s->low32 && s->w32);
}

static inline void sch_trim(const char **s, int *n) {
  while (*n > 0 && (**s == ' ' || **s == '\t'))
    (*s)++, (*n)--;
  while (*n > 0 && ((*s)[*n - 1] == ' ' || (*s)[*n - 1] == '\t'))
    (*n)--;
}
