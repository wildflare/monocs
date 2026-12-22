// 中間表現（SSA）を使うコード生成（ir_*.c）の中だけの宣言
//
// 関数ごとに AST を基本ブロックの並び（制御フローグラフ）と SSA 形式の命令にし、
// 線形走査でレジスタを割り当てて AArch64 の命令を出す（ir_a64_emit.inc）。
// 扱えない機能（long double、可変長引数の関数、スタックで渡す引数、計算型の goto、asm goto など）を
// 含む関数は、ir_gen_fn が false を返し、今までのコード生成（gen_fn_code）が出力する。
// 既定で使う（-fno-slimcc-ir で使わない）。扱えない理由は、環境変数 SLIMCC_IR_WHY を設定すると表示する。
//
// 出典: Braun et al., "Simple and Efficient Construction of Static Single Assignment Form"（CC 2013）、
//       Poletto and Sarkar, "Linear Scan Register Allocation"（TOPLAS 1999）、AAPCS64
//
// 値の表し方: 整数とポインタの値は、すべて 64 ビットのレジスタに、C の型に合わせて符号拡張・
// ゼロ拡張した形で持つ（_Bool は 0 か 1）。演算の結果は、型の幅に合わせて拡張し直す。
// こうすると、割り算・シフト・比較を 64 ビットの命令で正しく行える。
//
// ターゲット: AArch64 のことは ir_a64.inc（レジスタの組・呼び出し規約・即値）と ir_a64_emit.inc（命令を出す）、
// 命令の並べ替えは sched.inc（Cortex-A53）。このファイルに残っている AArch64 の前提（w レジスタの印 low32・番地の形・
// csel・ccmp・tbz を前提にした変形など）は docs/slimcc-codegen.md の「ターゲットに依存するところ」。
//
// フレーム（x29 から下）: [x29 - 8k] 退避したレジスタ、その下にメモリに置く局所変数、逃がした値
//
// 作る:      ir_gen.c（全体の流れ）、ir_core.c（ブロックと命令）、ir_ssa.c（SSA と局所変数）、ir_mem.c（番地・読み書き）、
//            ir_arith.c（変換と演算）、ir_call.c（呼び出し・インライン展開）、ir_expr.c（式・条件）、ir_stmt.c（文）、
//            ir_switch.c、ir_loop.c（ループの反転・展開・memset と memcpy）、ir_asm.c（インラインアセンブリ）
// 最適化:    ir_simplify.c（簡約）、ir_cse.c（支配木・共通の式）、ir_width.c（32 ビットの値・番地の形）、
//            ir_loadelim.c（読み出しの除去）、ir_mem2reg.c、ir_ifcvt.c（csel・ccmp）、ir_strength.c、ir_licm.c
// 割り当て:  ir_outssa.c（SSA を抜ける）、ir_live.c（生存区間）、ir_regalloc.c（線形走査）、ir_a64.c（レジスタの組と規約）
// 出力:      ir_rec.c（命令の記録）、ir_aop.c（オペランド）、ir_emit.c（補助）、ir_emit_inst.c（命令ごと）、
//            ir_fuse.c（まとめる印）、ir_emit_fn.c（フレーム）、sched_*.c（命令の並べ替え）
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

#include "gen_int.h"
#include <setjmp.h>

// 命令の並べ替え（sched.inc。codegen.c の終わりで取り込む）
#define SCH_FIXED_BEGIN "\x01"
#define SCH_FIXED_END "\x02"
#define SCH_FREE_LABEL "\x03"   // 次の行のラベルはどこからも飛んでこない（区切りにしない）

typedef struct IrInst IrInst;

typedef struct IrBlock IrBlock;

typedef enum {
  IR_CONST,   // imm
  IR_UNDEF,   // 未定義（初期化していない変数）。0 として扱う
  IR_PARAM,   // 引数（imm 番目のレジスタ）
  IR_PHI,     // args[i] は preds[i] から来たときの値
  IR_COPY,    // a（SSA を抜けるときのコピー）
  IR_ADD, IR_SUB, IR_MUL, IR_SDIV, IR_UDIV, IR_SREM, IR_UREM,
  IR_AND, IR_OR, IR_XOR, IR_SHL, IR_SHR, IR_SAR,
  IR_NEG, IR_NOT,       // -a、~a
  IR_BSWAP,             // バイトの並びの入れ替え（size 2・4・8。上位は 0）
  IR_EXT,               // a を size バイトに切り詰め、sign なら符号拡張（size 8 は何もしない）
  IR_BOOL,              // a != 0
  IR_CMP,               // cond（CC_*）で a と b を比べた 0/1
  IR_LADDR,             // メモリに置いた局所変数のアドレス（slot）
  IR_GADDR,             // 大域変数・関数のアドレス（sym）
  IR_TP,                // スレッドポインタ（mrs tpidr_el0。関数の中では変わらない）
  IR_TLSADDR,           // TLS の変数のアドレス（sym）: a（IR_TP）+ 変数のオフセット（local-exec・initial-exec）
  IR_LOAD,              // [a] から size バイト（sign なら符号拡張）
  IR_STORE,             // [a] に b を size バイト
  IR_CALL,              // sym（直接）または a（関数ポインタ）を args で呼ぶ。値は戻り値（size・sign で拡張）
  IR_RET,               // a を戻り値にして返る（a がなければ値なし）
  IR_BR,                // succ[0] へ
  IR_CBR,               // a が 0 でなければ succ[0]、0 なら succ[1]
  IR_UNREACH,           // ここには来ない（noreturn の関数の呼び出しの後、unreachable()）
  // 浮動小数点（fp が立った値。fsz は 4（float）か 8（double））
  IR_FCONST,            // imm（ビット列）
  IR_FADD, IR_FSUB, IR_FMUL, IR_FDIV,
  IR_FMADD, IR_FMSUB, IR_FNMSUB, // 積和演算: c + a*b、c - a*b、a*b - c（丸めは 1 回。-ffp-contract）
  IR_FNEG, IR_FABS,
  IR_FSQRT,             // sym の sqrt・sqrtf の代わり。結果が NaN なら sym を呼ぶ（errno のため）ので、呼び出しと同じに扱う
  IR_FCMP,              // cond（CC_EQ、CC_NE、CC_FLT〜CC_FGE）で比べた 0/1（整数）
  IR_I2F,               // 整数 a を浮動小数点に（sign なら符号つき）
  IR_F2I,               // 浮動小数点 a を 64 ビットの整数に（sign なら符号つき。0 の方へ切り捨て）
  IR_F2F,               // 浮動小数点の幅を変える
  IR_MEMZERO,           // [a] から imm バイトを 0 にする（初期化子）
  IR_MEMCPY,            // [a] に [b] から imm バイトをコピーする（構造体の代入など）
  IR_PARAM_STRUCT,      // レジスタで渡された構造体の引数（ty。imm 番目から）を [x29 + rtn_slot] に書く
  IR_ASM,               // インラインアセンブリ（asm_node）。args を argregs（x0〜x7、32 + v0〜v7）に置いてから本文
  IR_ASMOUT,            // 直前の IR_ASM の出力（imm 番のレジスタ）を受け取る
  // アトミック操作（__atomic_compare_exchange・__atomic_exchange など。ldaxr・stlxr のループ。x0〜x5 を使う）
  IR_CAS,               // [a] が [b] と等しければ c を書いて 1、違えば [a] を [b] に書いて 0（size バイト）
  IR_XCHG,              // [a] に b を書き、前の値を返す（size・sign で拡張）
  IR_ALLOCA,            // __builtin_alloca(a): sp を a バイト（16 にそろえる）下げ、その番地。関数から戻るまで残る
  IR_X1,                // 直前の IR_CALL の後の x1（16 バイトの構造体の戻り値の 2 語目。2026-11-21）
  // 計算型の goto（GNU の &&label・goto *p。2026-11-21）。goto *p はすべて 1 つの振り分けのブロック（ir_dispatch）に
  // 集め、そこで IR_INDBR する。後続は、番地を取れるラベルごとの小さなブロック（jmp_id の .L.jmp.N を出し、
  // ラベルのブロックへ飛ぶだけ）。後続の多いブロックから合流のあるブロックへの辺ができないので、SSA を抜けるとき
  // の辺の分け方などは今までのまま（GCC も goto *p を 1 か所に集める）
  IR_INDBR,             // a の番地へ飛ぶ（br。後続は bb->succ のすべて）
  // 表引きの switch（2026-11-27）: a（0〜nswtab - 1。範囲は前の比べで確かめてある）番目の行き先
  // bb->succ[swtab[a]] へ飛ぶ。後続は行き先ごとの入口のブロック（前任が 1 つ。IR_INDBR と同じく、SSA を抜けるとき
  // に辺を分けなくてよい）
  IR_SWTAB,
  IR_LABELADDR,         // ラベルの番地（adr。imm は .L.jmp の番号）
  IR_SELECT,            // a が 0 でなければ b、0 なら c（整数。csel。分岐をなくす if 変換 ir_if_convert。2026-11-26）,
} IrOp;

// 浮動小数点の比較（fcmp）: NaN（順序なし）では <・<=・>・>=・== が偽、!= が真。
// < は mi（否定は pl）、<= は ls（否定は hi）、> は gt（否定は le）、>= は ge（否定は lt）で、否定は NaN で真になる
enum { CC_EQ, CC_NE, CC_LT, CC_LE, CC_GT, CC_GE, CC_LO, CC_LS, CC_HI, CC_HS,
       CC_FLT, CC_FLE, CC_FGT, CC_FGE, CC_PL,
       CC_NUM };

// 命令。欄はよく読む順に並べる（2026-12-11）: 最初の 64 バイト（キャッシュライン 1 本）はどの段も読む欄、次の 64 バイトは
// 多くの段が読む欄、その次はレジスタの割り当て、残りは限られた段だけが読む欄。各段は関数の命令を何回もたどるので、
// たどるたびに触るキャッシュラインを減らす（命令は 1 つ約 300 バイト。並べ方は出力に関係しない）
struct IrInst {
  // ---- どの段も読む
  IrOp op;
  int id;           // 値の番号（仮想レジスタ）
  IrInst *a, *b;
  // LOAD・STORE のアドレス: [a + c << shift + imm]（c がなければ [a + imm]）。fp_base なら a の代わりに x29
  IrInst *c;
  IrInst *next, *prev;
  IrInst **args;
  int nargs;
  int uses;
  // ---- 多くの段が読む
  int64_t imm;
  IrInst *repl;     // 置き換えた先（自明な phi、最適化で同じ値になったもの）
  IrBlock *bb;
  Obj *sym;
  int size;         // EXT・LOAD・STORE・CALL の幅（バイト）
  int cond;
  int visit;        // 走査の印
  int fits_key;     // ir_fits で調べている途中の幅と符号
  // CMP の c があれば ccmp（ir_ccmp_chain）: c（すぐ前の比較）の後、条件 ccond が成り立つときだけ a と b を比べ、
  // 成り立たなければ自分の条件 cond が偽になるフラグにする
  int ccond;
  uint8_t shift;
  uint8_t fsz;
  bool sign;
  bool vol;         // volatile なメモリの読み書き
  bool acq;         // _Atomic の変数の読み出し（ldar。vol も立てる。アドレッシングモードに畳み込まない）
  // 浮動小数点の値（fsz は 4 か 8）。LOAD・STORE・CALL・PARAM・PHI・COPY・UNDEF にも付く
  bool fp;
  // 32 ビットの整数演算: wform なら w レジスタの命令で計算する（結果はゼロ拡張）。
  // nsw なら符号つきのあふれがない（C では未定義動作）ので、結果は符号拡張した 32 ビットの値のまま
  bool wform;
  bool nsw;
  // 下位 32 ビットだけが使われる（ir_mark_low32）。low32 の nsw の演算は w レジスタの命令で計算し、
  // 符号拡張しない（上位 32 ビットは 0 になりうる。使う側は下位 32 ビットだけを読む）
  bool low32;
  bool fp_base;
  // LOAD・STORE の型の組（ir_tbaa。0 は何とでも重なりうる）。組の違う読み書きは重ならない（C の型の規則。
  // -fno-strict-aliasing ではいつも 0）
  uint8_t tbaa;
  // ---- レジスタ割り当て
  int reg;          // 割り当てたレジスタ（0 はなし）
  int spill;        // 逃がした先（x29 からの負のオフセット。0 はなし）
  int pos;          // 線形化した命令の位置
  int start, end;   // 生存区間
  int rcur;         // ir_linear_scan: 終わった区間の数（調べる位置は進む一方なので、前の区間は飛ばす）
  int nrng, caprng;
  int *rng;         // 生存区間の並び（半開区間 [rng[2i], rng[2i+1])、昇順）
  IrInst *hint;     // 同じレジスタにしたい値（コピーの相手）
  // ---- 限られた段だけが読む
  int capargs;
  // LOAD・STORE が構造体のメンバーの読み書きなら、その構造体の型とメンバーの位置（ir_may_alias で、
  // 同じ構造体の重ならない別のメンバーは重ならないとみなす。C の型の規則による。共用体には付けない）
  int mem_off;
  int nswtab;
  int stkargs;      // CALL: スタックで渡す引数の量（16 の倍数。呼ぶ直前に sp を下げ、戻ったら上げる）
  int rtn_slot;     // CALL: 構造体の戻り値の一時領域（x29 からのオフセット。0 はなし）
  // ソースの位置（opt_line_info のとき。作ったときの ir_line_cur。2026-12-03）
  int line;
  int file;
  bool cross_call;  // 生存区間が関数呼び出しをまたぐ
  // FSQRT の引数が負にならない（二乗の和など。ir_mark_sqrt）: errno のために sqrt を呼ぶことがないので、
  // 確かめずに fsqrt だけにし、呼び出しとしても扱わない
  bool sqrt_nonneg;
  // CALL の戻り値が _Bool（0 か 1。AAPCS64 で下位 8 ビットに入る）。すぐ後の分岐だけに使うなら tbz w0, #0（2026-11-27）
  bool rbool;
  // ADD・SUB・AND・OR・XOR の b を、ずらしてから使う（ir_fold_shifted。2026-12-18）: 上の 2 ビットがずらし方
  // （0 はなし、1 lsl、2 lsr、3 asr）、下の 6 ビットがずらす量。add x, a, b, lsl #k の形（x の形だけ）
  uint8_t bshift;
  Type *mem_struct;
  int *swtab;       // IR_SWTAB: 値 → 後続の番号
  int *argregs;     // CALL の引数を置くレジスタの番号（x か v）。負ならスタック: -1 - そのオフセット（sp から）
  Type **argtys;    // CALL の引数の型（構造体はアドレスを値にして、レジスタに読み込んで渡す）
  Type *ty;         // 構造体の戻り値（CALL・RET）、構造体の引数（PARAM_STRUCT）
  Node *asm_node;   // IR_ASM の ND_ASM
};

typedef struct {
  Obj *var;
  IrInst *val;
} IrDef;

// ブロック。最初の 64 バイトによく読む欄（IrInst と同じ考え。2026-12-11）
struct IrBlock {
  IrInst *first, *last;
  IrBlock **preds;
  IrBlock **succ;   // ふつうは succ_buf（IR_INDBR だけ多い）
  IrBlock *idom;    // 直接の支配ブロック
  int id;
  int npreds;
  int nsucc;
  int rpo;          // 逆後順の番号
  int start, end;   // 線形化した命令の位置の範囲
  // ----
  bool reachable;
  bool sealed;
  int order;        // 線形化の順
  IrBlock *succ_buf[2];
  uint64_t *live_in, *live_out;
  int cappreds, capsucc;
  int64_t jmp_id;   // .L.jmp.N（番地を取れるラベルの入口のブロック。0 はなし）
  IrDef *defs;      // このブロックでの変数の最新の値
  int ndefs, capdefs;
  IrDef *incomplete; // 封じる前に作った phi（var の値を待っている）
  int nincomplete, capincomplete;
};

typedef struct {
  Node *node;       // ループ・switch の節点（break・continue の parent_loop）
  IrBlock *brk, *cont;
} IrLoop;

typedef struct {
  Obj *var;
  int ofs;          // x29 からのオフセット（負）
} IrSlot;

// ポインタの集合（開番地法）
typedef struct {
  void **keys;
  int cap, n;
} IrSet;

typedef struct {
  Node *label;      // ND_LABEL、ND_CASE、ND_DEFAULT の節点
  IrBlock *bb;
  bool defined;     // ND_LABEL の文を通った
} IrLabel;

// インライン展開の文脈（return の行き先と結果の変数、ラベルの範囲）
typedef struct {
  Obj *fn;
  IrBlock *exit;
  Obj *result;
  int label_base;
  int rtn_ofs;      // 構造体の戻り値の場所（呼び出しの rtn_buf の slot。2026-11-21）
} IrInline;

#define IR_INLINE_DEPTH 4
#define IR_INLINE_SIZE_ALWAYS 150 // always_inline の関数

// 扱えない（関数全体を今までのコード生成に任せる）。SLIMCC_IR_WHY を設定すると、理由の行を表示する
#define ir_unsupported() (ir_bail_line = __LINE__, longjmp(ir_bail, 1))

// ループの展開（2 回分。2026-11-15）: for (...; V op E; V += s) の形（V は SSA の符号つきの整数、
// s は 0 でない定数、op は s > 0 なら < か <=（E op V なら > か >=）、s < 0 なら逆）で、本体が V・E を
// 書き換えず、2 か所に出してよい小さなもののとき。
//   前: V op E でなければ抜ける → 次の分（V + s）op E なら本体・V += s・本体・V += s を回し、
//   回すたびに後ろで（V + s）op E を調べる。成り立たなくなったら、V op E なら本体を 1 回して抜ける。
// 符号つきなので V + s があふれるのは元のプログラムでも未定義動作。それ以外では（V + s）op E が
// 成り立てば V op E も成り立つ（s と op の向きが同じ）ので、本体を実行する回数は元と同じ。
// 符号なしはあふれが決まっている（回り込む）ので展開しない。
typedef struct {
  Obj *var;       // V
  Obj *bound;     // E が変数ならその変数（定数なら NULL）
  int64_t step;   // s
} IrUnroll;

typedef struct {
  IrBlock *head;
  bool *in;        // ブロックの番号 → ループの中か
  int size;
} IrLoopInfo;

#define IR_SET_WORDS(n) (((n) + 63) / 64)

// x0〜x7 を作業用に使う命令のない関数では、x0〜x7 も使う（ir_low_ok）。x0 は番号 0 が「なし」なので、
// 値のレジスタの番号では IR_X0（63）で表し、出力のときに 0 にする（ir_phys。2026-11-27）
#define IR_X0 63
#define AO_NONE ((AOp){0})
#define E1(mn, a) ir_insn(mn, 1, a, AO_NONE, AO_NONE, AO_NONE)
#define E2(mn, a, b) ir_insn(mn, 2, a, b, AO_NONE, AO_NONE)
#define E3(mn, a, b, c) ir_insn(mn, 3, a, b, c, AO_NONE)
#define E4(mn, a, b, c, d) ir_insn(mn, 4, a, b, c, d)

typedef struct {
  uint64_t w[2];
} SchSet;

enum {
  SP_ALU, SP_LS, SP_MUL, SP_DIV, SP_FP, SP_FMA, SP_FDIV,
};

typedef struct {
  const char *text;
  int len;
  const IrRec *rec;         // この行の記録（ir.inc。かけらを作るとき sch_put_rec が集める）
  SchSet defs, uses;
  SchSet early, late, acc;  // 受け取る側の読む時期（+1、-1、-4）
  int8_t lat;               // 結果ができるまで
  int8_t pipe;
  int8_t occ;               // そのユニットを使うサイクル数
  int8_t mem;               // 0、1 ロード、2 ストア
  bool fixed;               // 区切り（動かさない）
  bool known;               // 番地が「土台 + 即値」でわかる
  int8_t base;
  int16_t basever;          // 土台を最後に書いた命令（-1: この並びの前）
  int64_t off;
  int size;
} SchIns;

// ir_core.c
extern const int cc_inverse[CC_NUM];
extern TLS jmp_buf ir_bail;
extern TLS IrBlock **ir_blocks;
extern TLS int ir_nblocks, ir_capblocks;
extern TLS IrBlock *ir_cur;
extern TLS int ir_nvals;
extern TLS IrLoop *ir_loops;
extern TLS int ir_nloops, ir_caploops;
extern TLS bool ir_has_labelval;  // &&label か goto *p がある
extern TLS IrBlock *ir_dispatch;  // goto *p を集める振り分けのブロック
extern TLS Node **ir_lbl_lists;  // ブロックの local_labels（番号を付ける）
extern TLS int ir_nlbl_lists, ir_caplbl_lists;
extern TLS int64_t ir_lbl_lo, ir_lbl_hi;  // この関数で付けた .L.jmp の番号の範囲
extern TLS IrLabel *ir_labels;
extern TLS int ir_nlabels, ir_caplabels;
extern TLS IrSlot *ir_slots;
extern TLS int ir_nslots, ir_capslots;
extern TLS int ir_frame;  // 局所変数と逃がした値に使った量（x29 から下）
extern TLS bool ir_has_alloca;  // __builtin_alloca を使う（インライン展開しない）
extern TLS bool ir_stk_params;  // スタックで渡された引数がある（フレームを省かない。[x29 + 16] から読む）
extern TLS IrSet ir_ssa_vars;  // SSA にする変数
extern TLS Obj *ir_fn;
extern TLS IrInst *ir_null_val;  // ND_NULL_EXPR の値（複合代入の左辺の今の値）
extern TLS IrInst *ir_rtn_ptr;  // 大きな構造体を返す関数: 呼び出し元が x8 で渡した領域
extern TLS bool ir_has_asm;
extern TLS IrInline ir_inlines[IR_INLINE_DEPTH];
extern TLS int ir_ninlines;
extern TLS Obj **ir_inlined;  // この関数に展開した関数（出力から参照する）
extern TLS int ir_ninlined, ir_capinlined;
extern TLS int ir_bail_line;
extern TLS int *ir_dup_rng;  // [始め, 終わり) の値の番号の組
extern TLS int ir_ndup, ir_capdup;
extern TLS IrRec *ir_recs_keep;
extern TLS int ir_capkeep;
extern TLS const IrRec **frag_order_keep;
extern TLS int capfrag_keep;
extern TLS const char *ir_cur_fn;
extern TLS bool ir_repl_pending;
extern TLS bool ir_sr_changed;  // ir_strength_reduce が置き換えた
extern TLS int ir_line_cur, ir_file_cur;
bool ir_set_has(IrSet *s, void *p);
void ir_set_add(IrSet *s, void *p);
void ir_pool_forget(void);
void *ir_alloc_nz(size_t sz);
void *ir_grow(void *p, int *cap, int need, size_t elem);
void ir_free_all(void);
IrBlock *ir_new_block(void);
IrInst *ir_new(IrOp op);
void ir_append(IrBlock *bb, IrInst *in);
void ir_prepend(IrBlock *bb, IrInst *in);
void ir_insert_before(IrInst *pos, IrInst *in);
IrInst *ir_emit(IrInst *in);
void ir_jump(IrBlock *to);
void ir_branch(IrInst *cond, IrBlock *t, IrBlock *f);
IrInst *ir_ext(IrInst *a, int size, bool sign);

// ir_ssa.c
extern TLS int64_t ir_slot_gen;
extern TLS bool ir_has_fsqrt;  // この関数で IR_FSQRT を作った（ir_mark_sqrt）
void ir_write_var(Obj *var, IrBlock *bb, IrInst *val);
IrInst *ir_read_var(Obj *var, IrBlock *bb);
void ir_seal(IrBlock *bb);
IrInst *ir_normalize(IrInst *v, Type *ty);
void ir_slot_at(Obj *var, int ofs);
int ir_slot(Obj *var);
void ir_scan_addr(Node *node, IrSet *pinned);
void ir_collect_vars(Scope *sc, IrSet *pinned);

// ir_mem.c
IrInst *ir_addr(Node *node);
IrInst *ir_load(IrInst *addr, Type *ty);
IrInst *ir_store(IrInst *addr, IrInst *val, Type *ty);
IrInst *ir_tag_member(IrInst *mem, Node *lv);
IrInst *ir_bitfield_load(Node *node, IrInst *addr);
IrInst *ir_bitfield_store(Node *node, IrInst *addr, IrInst *val);
IrInst *ir_read_lvalue(Node *lv, IrInst **addr);
void ir_write_lvalue(Node *lv, IrInst *addr, IrInst *val);

// ir_arith.c
IrInst *ir_cast(IrInst *v, Type *from, Type *to);
IrInst *ir_binary(NodeKind kind, IrInst *l, IrInst *r, Type *opty, Type *resty);
bool ir_is_binary(NodeKind k);
IrInst *ir_update(NodeKind kind, Type *ty, Node *rhs, IrInst *cur);
IrInst *ir_fp_contract(Node *node);

// ir_call.c
IrInst *ir_funcall(Node *node);
IrInst *ir_cond_value(Node *node);
IrInst *ir_va_arg(Node *node);
bool ir_ckd_ok(Node *node);
IrInst *ir_ckd_arith(Node *node);

// ir_expr.c
IrInst *ir_expr(Node *node);
void ir_cond(Node *node, IrBlock *t, IrBlock *f);

// ir_stmt.c
void ir_add_succ(IrBlock *bb, IrBlock *s);
void ir_finish_dispatch(void);
IrBlock *ir_label_block(Node *label);
void ir_stmt(Node *node);

// ir_asm.c
void ir_asm(Node *node);

// ir_switch.c
void ir_switch(Node *node);

// ir_loop.c
bool ir_dup_ok(Node *n, int *count);
bool ir_unroll_ok(Node *node, IrUnroll *u);
bool ir_loop_idiom(Node *node);
void ir_unroll_for(Node *node, IrUnroll *u);

// ir_simplify.c
extern TLS IrBlock **ir_rpo;
extern TLS int ir_nrpo;
void ir_remove(IrInst *in);
void ir_cleanup(void);
void ir_count_uses(void);
bool ir_fits(IrInst *v, int bits, bool sign);
int ir_log2(int64_t v);
void ir_fixup(void);
void ir_simplify_all(void);

// ir_cse.c
void ir_dominators(void);
bool ir_dominates(IrBlock *a, IrBlock *b);
bool ir_cse_candidate(IrInst *in);
void ir_cse(void);
bool ir_is_pure(IrInst *in);
void ir_dce(void);

// ir_width.c
bool ir_sar_w_ok(IrInst *in);
void ir_mark_low32(void);
void ir_fold_addresses(void);
void ir_remove_edge(IrBlock *pred, IrBlock *bb);
bool ir_fold_branches(void);

// ir_loadelim.c
bool ir_may_alias(IrInst *x, IrInst *y);
void ir_load_elim(void);
void ir_mark_sqrt(void);
uint64_t ir_fingerprint(void);

// ir_mem2reg.c
bool ir_mem2reg(void);

// ir_ifcvt.c
bool ir_if_convert(void);
bool ir_ccmp_chain(void);

// ir_licm.c
void ir_licm(void);

// ir_strength.c
void ir_strength_reduce(IrLoopInfo *L, IrBlock *pre);

// ir_outssa.c
void ir_out_of_ssa(void);
void ir_hoist_edge_copies(void);

// ir_live.c
extern TLS IrInst **ir_vals;  // 番号 → 値
extern TLS IrBlock **ir_order;
extern TLS int ir_norder;
extern TLS bool *ir_fused;  // 番号 → 条件分岐とまとめた比較
extern TLS int *ir_live_ids;
extern TLS int ir_nlive;
void ir_liveness(void);
void ir_intervals(void);
bool ir_covers(IrInst *v, int pos);
int ir_next_intersection(IrInst *v, IrInst *cur);

// ir_regalloc.c
void ir_linear_scan(void);
bool *ir_hot_blocks(void);

// ir_gen.c
bool ir_gen_fn(Obj *fn);

// ir_a64.c
extern TLS bool ir_reg_used[64];
uint8_t *ir_fixed_hints(void);
bool ir_low_ok(bool *no67);
int ir_mul_shape(int64_t c, int *k, int *m, bool *dummy);
bool ir_imm_operand(IrInst *user, IrInst *v);
int ir_select_cset(IrInst *in);

// ir_rec.c
extern TLS int64_t ir_label_base;
extern TLS IrRec *ir_recs;
extern TLS int ir_nrecs, ir_caprecs;
extern TLS bool ir_rec_on;  // emit_out が記録に足す（codegen.c）
extern TLS char *ir_rtext, *ir_rtext_end;
extern TLS char *ir_rpart;  // 改行で終わっていない行の続き
extern TLS int ir_rpart_len, ir_rpart_cap;
extern TLS int ir_rec_line, ir_rec_file;
extern TLS char *ir_side_buf;
extern TLS int ir_ntbz;  // この関数で出した tbz・tbnz の数
char *ir_rec_store(const char *s, int len);
void ir_rec_reserve(void);
void ir_rec_text(const char *s, size_t n);
void ir_rec_take_side(void);
void ir_relax_tbz(void);
void ir_rec_write(FILE *out);

// ir_aop.c
const char *ao_name(AOp o);
int ao_putd(char *b, int64_t v);
int ao_print(char *b, const AOp *o);
int ir_rec_print(char *b, const IrRec *r);

// ir_emit.c
extern TLS AOp ir_fbase;  // 土台（ir_fbase_on のとき）
extern TLS bool ir_fbase_on;
extern TLS int64_t ir_fbase_frame;  // 土台は x29 - これ
extern TLS int64_t ir_sp_adj;  // 土台が sp のとき、今 sp を下げている量
extern TLS bool ir_sched_on;  // ir_emit_fn が出力を取り込んでいる
void ir_insn(const char *mn, int nop, AOp a, AOp b, AOp c, AOp d);
void ir_mov_imm(AOp reg, int64_t v);
void ir_add_imm(AOp dst, AOp src, int64_t val);
AOp ir_fmem(int64_t ofs, int sz, AOp scratch);
void ir_e_symaddr(AOp reg, Obj *var);
void ir_call_sym(Obj *fn);
AOp ir_srcA(IrInst *v, AOp scratch);
AOp ir_base_srcA(IrInst *v, AOp scratch);
void ir_par_move(int n, const int *dst, IrInst *const *src, const bool *imm);
AOp ir_fsrcA(IrInst *v, int scratch);
void ir_emit_extA(AOp d, AOp s, int size, bool sign);
int ir_label(char *buf, IrBlock *bb);
void ir_emit_inst(IrInst *in, IrBlock *bb, IrBlock *next_bb);
IrBlock *ir_fallthrough(int i);
bool ir_emits_nothing(IrInst *in);
IrBlock *ir_thread(IrBlock *b);

// ir_emit_call.c
void ir_emit_call(IrInst *in);
void ir_emit_alloca(IrInst *in);
void ir_emit_memzero(IrInst *in);
void ir_emit_cas(IrInst *in);
void ir_emit_xchg(IrInst *in);
void ir_emit_memcpy(IrInst *in);
void ir_emit_asm(IrInst *in);
void ir_emit_asmout(IrInst *in);
void ir_emit_param_struct(IrInst *in);
void ir_emit_ret(IrInst *in);

// ir_emit_inst.c
void ir_emit_inst1(IrInst *in, IrBlock *bb, IrBlock *next_bb);

// ir_fuse.c
int ir_tbz_bit(IrInst *c);
void ir_fold_shifted(void);
void ir_mark_fused(void);

// ir_emit_fn.c
void ir_rec_abort(void);
void ir_emit_fn(Obj *fn);

// sched_ops.c
int sch_ctz(uint64_t m);
void sch_parse(SchIns *in, const char *line, int len);

// sched_model.c
extern TLS void (*sch_rec)(const IrRec *r);
void sch_lines(const IrRec *recs, int nrec, FILE *out);

static inline void *ir_alloc(size_t sz) {
  void *p = ir_alloc_nz(sz);
  memset(p, 0, sz);
  return p;
}

static inline void ir_dup_range(int from, int to) {
  if (from >= to)
    return;
  ir_dup_rng = ir_grow(ir_dup_rng, &ir_capdup, ir_ndup + 2, sizeof(int));
  ir_dup_rng[ir_ndup++] = from;
  ir_dup_rng[ir_ndup++] = to;
}

static inline bool ir_is_dup(int id) {
  for (int i = 0; i < ir_ndup; i += 2)
    if (id >= ir_dup_rng[i] && id < ir_dup_rng[i + 1])
      return true;
  return false;
}

static inline IrInst *ir_resolve(IrInst *v) {
  while (v && v->repl)
    v = v->repl;
  return v;
}

static inline void ir_set_loc(Node *node) {
  if (opt_line_info && node->tok && node->tok->display_line_no) {
    ir_line_cur = node->tok->display_line_no;
    ir_file_cur = node->tok->display_file_no;
  }
}

static inline bool ir_is_term(IrInst *in) {
  return in && (in->op == IR_BR || in->op == IR_CBR || in->op == IR_RET || in->op == IR_UNREACH ||
                in->op == IR_INDBR || in->op == IR_SWTAB);
}

static inline void ir_add_pred(IrBlock *bb, IrBlock *pred) {
  bb->preds = ir_grow(bb->preds, &bb->cappreds, bb->npreds + 1, sizeof(IrBlock *));
  bb->preds[bb->npreds++] = pred;
}

static inline IrInst *ir_const(int64_t v) {
  IrInst *in = ir_new(IR_CONST);
  in->imm = v;
  return ir_emit(in);
}

static inline IrInst *ir_bin(IrOp op, IrInst *a, IrInst *b) {
  IrInst *in = ir_new(op);
  in->a = a;
  in->b = b;
  return ir_emit(in);
}

static inline IrInst *ir_un(IrOp op, IrInst *a) {
  IrInst *in = ir_new(op);
  in->a = a;
  return ir_emit(in);
}

static inline void ir_add_arg(IrInst *in, IrInst *v) {
  in->args = ir_grow(in->args, &in->capargs, in->nargs + 1, sizeof(IrInst *));
  in->args[in->nargs++] = v;
}

// _Atomic の整数・ポインタも値として扱う（読み出しは ldar。書き込みは構文解析で ND_EXCH・ND_CAS になる。
// 変数は SSA にしない: ir_collect_vars）
static inline bool ir_scalar_ty(Type *ty) {
  if (ty->kind == TY_PTR || ty->kind == TY_NULLPTR)    // nullptr_t（C23）は値が 0 のポインタ
    return true;
  return is_integer(ty) && ty->kind != TY_BITINT && ty->size <= 8;
}

static inline bool ir_fp_ty(Type *ty) {
  return ty && (ty->kind == TY_FLOAT || ty->kind == TY_DOUBLE) && !(ty->qual & Q_ATOMIC);
}

// 中間表現の値として扱える型（整数・ポインタ、float・double）
static inline bool ir_value_ty(Type *ty) {
  return ir_scalar_ty(ty) || ir_fp_ty(ty);
}

static inline void ir_set_class(IrInst *in, Type *ty) {
  if (ir_fp_ty(ty)) {
    in->fp = true;
    in->fsz = ty->size;
  }
}

static inline bool ir_aggregate_ty(Type *ty) {
  return ty->kind == TY_ARRAY || ty->kind == TY_STRUCT || ty->kind == TY_UNION || ty->kind == TY_FUNC;
}

static inline bool ir_is_signed(Type *ty) {
  return ty->kind != TY_PTR && ty->kind != TY_BOOL && !ty->is_unsigned;
}

static inline bool ir_is_ssa_var(Obj *var) {
  return ir_set_has(&ir_ssa_vars, var);
}

static inline bool ir_struct_ty(Type *ty) {
  return ty->kind == TY_STRUCT || ty->kind == TY_UNION;
}

static inline void ir_memcpy(IrInst *dst, IrInst *src, int64_t size) {
  IrInst *in = ir_new(IR_MEMCPY);
  in->a = dst;
  in->b = src;
  in->imm = size;
  ir_emit(in);
}

static inline IrInst *ir_laddr(int ofs) {
  IrInst *in = ir_new(IR_LADDR);
  in->imm = ofs;
  return ir_emit(in);
}

// 8 バイトの語に分けて扱う構造体（2026-11-21。SROA）: 大きさが 8 の倍数で 32 バイトまで、境界が 8 以上。
// 代入・0 での初期化・レジスタでの受け渡しを 8 バイトずつの読み書きにし、局所変数を値にできるようにする
// （ir_mem2reg）
static inline bool ir_word_struct(Type *ty) {
  return ty->size > 0 && ty->size % 8 == 0 && ty->size <= 32 && ty->align >= 8;
}

// レジスタ（x）で渡す・返す構造体で、語に分けられるもの（16 バイトまで。HFA でない）
static inline bool ir_word_reg_struct(Type *ty) {
  if (!ir_struct_ty(ty) || !ir_word_struct(ty) || ty->size > 16)
    return false;
  return gen_classify(ty).cls == AC_GP;
}

static inline IrInst *ir_load_word(IrInst *addr, int64_t k) {
  IrInst *v = ir_load(k ? ir_bin(IR_ADD, addr, ir_const(k)) : addr, ty_ulong);
  v->tbaa = 0;
  return v;
}

static inline void ir_store_word(IrInst *addr, int64_t k, IrInst *v) {
  ir_store(k ? ir_bin(IR_ADD, addr, ir_const(k)) : addr, v, ty_ulong)->tbaa = 0;
}

// 8 バイトずつ写す（型の組 0）
static inline void ir_copy_words(IrInst *dst, IrInst *src, int64_t size) {
  for (int64_t k = 0; k < size; k += 8)
    ir_store_word(dst, k, ir_load_word(src, k));
}

// 構造体を写す（インライン展開の引数・戻り値。2026-11-21）。8 バイトの倍数で 32 バイトまでは、8 バイトずつの
// 読み書きにする（IR_MEMCPY は呼び出しと同じ扱いで、知っている中身を捨て・ループの外に出す最適化を止めるため）。
// 型の組は 0（何とでも重なる。構造体の中身はどの型で書かれたかわからない）
static inline void ir_copy_struct(IrInst *dst, IrInst *src, int64_t size) {
  if (size % 8 || size > 32) {
    ir_memcpy(dst, src, size);
    return;
  }
  ir_copy_words(dst, src, size);
}

static inline bool ir_is_ssa_node(Node *node) {
  return node->kind == ND_VAR && node->m.var->kind == OBJ_LOCAL && ir_is_ssa_var(node->m.var);
}

// 境界にそろったビットフィールド（格納単位を読み書きする。今までのコード生成と同じ単位）
static inline bool ir_is_bitfield(Node *node) {
  return node->kind == ND_MEMBER && node->m.member->is_bitfield;
}

static inline IrInst *ir_bitfield_unit_addr(Node *node) {
  IrInst *base = ir_addr(node->m.lhs);
  if (!node->m.member->offset)
    return base;
  return ir_bin(IR_ADD, base, ir_const(node->m.member->offset));
}

static inline IrInst *ir_fconst(uint64_t bits, int fsz) {
  IrInst *in = ir_new(IR_FCONST);
  in->imm = (int64_t)bits;
  in->fp = true;
  in->fsz = fsz;
  return ir_emit(in);
}

static inline IrInst *ir_fcmp(IrInst *a, IrInst *b, int cond) {
  IrInst *in = ir_bin(IR_FCMP, a, b);
  in->cond = cond;
  return in;
}

static inline IrInst *ir_fzero(int fsz) {
  return ir_fconst(0, fsz);
}

static inline void ir_push_loop(Node *node, IrBlock *brk, IrBlock *cont) {
  ir_loops = ir_grow(ir_loops, &ir_caploops, ir_nloops + 1, sizeof(IrLoop));
  ir_loops[ir_nloops++] = (IrLoop){node, brk, cont};
}

static inline void ir_mark_reachable(IrBlock *bb) {
  if (bb->reachable)
    return;
  bb->reachable = true;
  for (int i = 0; i < bb->nsucc; i++)
    ir_mark_reachable(bb->succ[i]);
}

static inline void ir_resolve_operands(IrInst *in) {
  in->a = ir_resolve(in->a);
  in->b = ir_resolve(in->b);
  for (int i = 0; i < in->nargs; i++)
    in->args[i] = ir_resolve(in->args[i]);
}

static inline IrInst *ir_const_before(IrInst *pos, int64_t c) {
  IrInst *k = ir_new(IR_CONST);
  k->imm = c;
  ir_insert_before(pos, k);
  return k;
}

static inline bool ir_same_expr(IrInst *x, IrInst *y) {
  return x->op == y->op && x->a == y->a && x->b == y->b && x->c == y->c && x->imm == y->imm && x->size == y->size &&
         x->sign == y->sign && x->cond == y->cond && x->sym == y->sym && x->fsz == y->fsz &&
         x->wform == y->wform && x->nsw == y->nsw;
}

// 32 ビットの値として比べられるか。w レジスタで比べた結果が x レジスタで比べた結果と同じになるのは:
// 両方が符号拡張した 32 ビット（符号つき・符号なしのどちらの比較でも順序が変わらない）、
// または両方がゼロ拡張した 32 ビットで、等しいかの比較か符号なしの比較のとき
static inline bool ir_cmp_w(IrInst *in) {
  if (ir_fits(in->a, 32, true) && ir_fits(in->b, 32, true))
    return true;
  bool usig = in->cond == CC_EQ || in->cond == CC_NE || in->cond == CC_LO || in->cond == CC_LS ||
              in->cond == CC_HI || in->cond == CC_HS;
  return usig && ir_fits(in->a, 32, false) && ir_fits(in->b, 32, false);
}

static inline bool ir_licm_outside(IrInst *v, bool *in_loop) {
  return !v || !in_loop[v->bb->id];
}

// slimcc-a64: 中間表現のコード生成の、AArch64 のターゲットの記述（ir.inc が取り込む。2026-11-27 に ir.inc から分けた）
//
// ここにあるもの: 値に割り当てるレジスタの組と順、呼び出し規約（AAPCS64）で決まったレジスタで受け渡す値、
// 命令に埋め込める即値、レジスタなしで使える定数。命令を出すところは ir_a64_emit.inc、命令の並べ替えの
// Cortex-A53 の模型は sched.inc。中間表現を作る・最適化する部分に残っている AArch64 の前提は、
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

// レジスタなしで使える定数（AArch64 では 0 = xzr・wzr）
static inline bool ir_target_free_const(IrInst *v) { return v->op == IR_CONST && v->imm == 0; }

// 値にレジスタが要るか（使われない値、条件分岐とまとめた比較、即値として埋め込んだ定数、レジスタなしで使える
// 定数（ir_target_free_const）は要らない）
static inline bool ir_needs_reg(IrInst *v) {
  return v && v->uses > 0 && !ir_fused[v->id] && !ir_target_free_const(v);
}

static inline void ir_dfs_order(IrBlock *bb, bool *seen) {
  seen[bb->id] = true;
  for (int i = bb->nsucc - 1; i >= 0; i--)
    if (!seen[bb->succ[i]->id])
      ir_dfs_order(bb->succ[i], seen);
  ir_order[ir_norder++] = bb; // 帰りがけ順（あとで逆にする）
}

// いちばん下の 1 のビットの位置（m は 0 でない。de Bruijn の数を掛けて表を引く。slimcc には __builtin_ctzll がない）
static inline int ir_ctz(uint64_t m) {
  static const uint8_t tab[64] = {0, 1, 48, 2, 57, 49, 28, 3, 61, 58, 50, 42, 38, 29, 17, 4, 62, 55, 59, 36, 53, 51, 43, 22, 45, 39, 33, 30, 24, 18, 12, 5, 63, 47, 56, 27, 60, 41, 37, 16, 54, 35, 52, 21, 44, 32, 23, 11, 46, 26, 40, 15, 34, 20, 31, 10, 25, 14, 19, 9, 13, 8, 7, 6};
  return tab[((m & -m) * 0x03f79d71b4cb0a89ULL) >> 58];
}

static inline int ir_cmp_start(const void *x, const void *y) {
  IrInst *a = *(IrInst **)x, *b = *(IrInst **)y;
  if (a->start != b->start)
    return a->start < b->start ? -1 : 1;
  return a->id < b->id ? -1 : a->id > b->id;
}

static inline int ir_new_spill(void) {
  ir_frame = align_to(ir_frame + 8, 8);
  return -ir_frame;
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

static inline AOp aMemPre(AOp base, int64_t off) { return (AOp){.kind = AO_MEM, .mode = AOM_PRE, .r = base.r, .imm = off}; }

static inline AOp aMemPost(AOp base, int64_t off) { return (AOp){.kind = AO_MEM, .mode = AOM_POST, .r = base.r, .imm = off}; }

static inline AOp aMemGot(AOp base, const char *sym) {
  return (AOp){.kind = AO_MEM, .mode = AOM_GOTLO, .r = base.r, .s = sym};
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
  return !s->wform && !ir_nsw_w(s) && !(s->op == IR_SAR && s->low32 && ir_sar_w_ok(s));
}

static inline bool sch_has(const SchSet *s, int r) {
  return (s->w[r >> 6] >> (r & 63)) & 1;
}

static inline bool sch_meets(const SchSet *a, const SchSet *b) {
  return (a->w[0] & b->w[0]) || (a->w[1] & b->w[1]);
}

static inline void sch_trim(const char **s, int *n) {
  while (*n > 0 && (**s == ' ' || **s == '\t'))
    (*s)++, (*n)--;
  while (*n > 0 && ((*s)[*n - 1] == ' ' || (*s)[*n - 1] == '\t'))
    (*n)--;
}
