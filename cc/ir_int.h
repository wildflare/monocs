// 中間表現（SSA）を使うコード生成（ir_*.c）の中だけの宣言
//
// 関数ごとに AST を基本ブロックの並び（制御フローグラフ）と SSA 形式の命令にし、
// 線形走査でレジスタを割り当てて AArch64 の命令を出す（ir_emit*.c）。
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
// ターゲット: AArch64 のことは ir_a64.h（レジスタの組・呼び出し規約・即値）と ir_emit*.c（命令を出す）、
// 命令の並べ替えは sched_*.c（Cortex-A53）。ほかの ir_*.c に残っている AArch64 の前提（w レジスタの印 low32・番地の形・
// csel・ccmp・tbz を前提にした変形など）は docs/slimcc-codegen.md の「ターゲットに依存するところ」。
//
// フレーム（x29 から下）: [x29 - 8k] 退避したレジスタ、その下にメモリに置く局所変数、逃がした値
//
// 作る:      ir_gen.c（全体の流れ）、ir_core.c（ブロックと命令）、ir_ssa.c（SSA と局所変数）、ir_mem.c（番地・読み書き）、
//            ir_arith.c（変換と演算）、ir_call.c（呼び出し・インライン展開）、ir_expr.c（式・条件）、ir_stmt.c（文）、
//            ir_vec*.c（ループのベクトル化）、ir_switch.c、ir_loop.c（ループの反転・展開・memset と memcpy）、ir_unroll_full.c（小さなループを全部開く）、ir_asm.c（インラインアセンブリ）
// 最適化:    ir_simplify.c（簡約）、ir_div.c（定数の割り算）、ir_cse.c（支配木・共通の式）、ir_width.c（32 ビットの値・番地の形）、
//            ir_loadelim.c（読み出しの除去）、ir_mem2reg.c、ir_literal.c（構造体の複合リテラル）、ir_ifcvt.c（csel・ccmp）、ir_rotate.c（while (*p) の反転）、ir_strength.c、ir_licm.c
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

// 命令の並べ替え（sched_*.c）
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
  IR_MULH,              // a * b（64 ビット）の上位 64 ビット（sign なら符号つき。定数の割り算 ir_div_const）
  IR_ROR,               // a を定数 b だけ右に回す（wform なら 32 ビット）
  IR_MADD, IR_MSUB,     // c + a*b、c - a*b（ir_fold_madd。size が 4 なら w レジスタの命令）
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
  IR_X1,                // 直前の IR_CALL の後の x1（16 バイトの構造体の戻り値の 2 語目。2026-11-21）。fp なら v[imm]（HFA）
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
  IR_VLD,               // [a] から、size バイトの要素が imm 個（2〜4）ずつ並んだものを、順ごとのベクトルに分けて読む（ld2〜ld4）。
                        // 値は 0 番目。ほかは、すぐ後ろの IR_VGET（a がこれ、imm が番号）
  IR_VGET,
  IR_VST,               // args の nargs 個のベクトルを、要素ごとに並べて [a] に書く（st2〜st4）
  IR_VEC,               // ベクトルの計算（imm は IrVecOp、size は要素の大きさ。fp で fsz 16 の値。ir_vec.c。2026-12-23）
} IrOp;

// IR_VEC の計算。size がレーンの幅（バイト）
typedef enum {
  VO_DUP,                         // a（スカラー）をすべての要素に
  VO_ADD, VO_SUB, VO_MUL, VO_AND, VO_OR, VO_XOR,
  VO_MLA, VO_MLS,                 // c + a*b、c - a*b
  VO_NEG, VO_NOT,
  VO_FADD, VO_FSUB, VO_FMUL,
  VO_FMLA, VO_FMLS,               // c + a*b、c - a*b（丸めは 1 回）
  VO_FNEG,
  VO_SMAX, VO_SMIN, VO_UMAX, VO_UMIN,
  VO_SCVTF, VO_UCVTF, VO_FCVTZS, VO_FCVTZU,   // 32 ビットの整数と float の変換
  VO_UXTL, VO_SXTL, VO_UXTL2, VO_SXTL2,       // a の下・上の半分のレーンを、倍の幅（size）に広げる
  VO_XTN, VO_XTN_HI,              // a・b の並びのレーンの、下・上の半分（size の幅。uzp1・uzp2）
  VO_SHRN, VO_SHRN2,              // a を shift だけ右にずらして半分の幅（size）に: 下の半分、上の半分（下は c のまま）
  VO_USHR, VO_SSHR, VO_SHL,       // shift だけずらす
  VO_UHADD, VO_URHADD,            // (a + b) >> 1、(a + b + 1) >> 1
  VO_UADDLP, VO_SADDLP,           // 隣どうしを足して倍の幅（size）に
  VO_UADALP, VO_SADALP,           // それを c に足す
  VO_CMEQ, VO_CMGT, VO_CMGE, VO_CMHI, VO_CMHS, VO_FCMEQ, VO_FCMGT, VO_FCMGE,  // 成り立つレーンは全部 1、ほかは 0
  VO_BSL,                         // c のビットが 1 なら a、0 なら b
  VO_ZERO,
  VO_PAIR,                        // 64 ビットの整数 a・b を並べる
  VO_ADDV, VO_SMAXV, VO_SMINV, VO_UMAXV, VO_UMINV,  // 要素をまとめて 1 つに（値は整数のレジスタ）
} IrVecOp;

#define VEC_FSZ 16    // ベクトルの値の fsz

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
  union {
    uint8_t shift;  // LOAD・STORE（上）
    uint8_t wide;   // MUL・MADD・MSUB: 入力が 32 ビットに収まるので w から読む（1 umull・umaddl・umsubl、2 smull など。ir_mark_low32）
  };
  uint8_t fsz;
  bool sign;
  bool vol;         // volatile なメモリの読み書き
  bool acq;         // _Atomic の変数の読み出し（ldar。vol も立てる。アドレッシングモードに畳み込まない）
  // 浮動小数点の値（fsz は 4 か 8。16 はベクトル）。LOAD・STORE・CALL・PARAM・PHI・COPY・UNDEF にも付く
  bool fp;
  // 32 ビットの整数演算: wform なら w レジスタの命令で計算する（結果はゼロ拡張）。
  // nsw なら符号つきのあふれがない（C では未定義動作）ので、結果は符号拡張した 32 ビットの値のまま
  bool wform;
  bool nsw;
  // 入力を w レジスタで読んでよい（CMP・BOOL・CBR・SELECT の条件・SAR）。ir_mark_low32 が決める。後の段（積和・ずらした
  // 入力をまとめる ir_fold_shifted）は入力を付け替えるので、出すときに ir_fits で判定し直してはいけない（2026-12-23）
  bool w32;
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
  // MUL では mreg: 定数を、ずらす命令と足し算に分けず、レジスタに置く（ir_mark_muladd。後で madd・msub にまとめる。2026-12-23）
  union {
    bool rbool;
    bool mreg;
    bool bnot;      // AND・OR・XOR の b を反転してから使う（bic・orn・eon。ir_fold_not。2026-12-23）
  };
  // ADD・SUB・AND・OR・XOR の b を、ずらしてから使う（ir_fold_shifted。2026-12-18）: 上の 2 ビットがずらし方
  // （0 は ror（量が 0 なら、ずらさない）、1 lsl、2 lsr、3 asr）、下の 6 ビットがずらす量。add x, a, b, lsl #k の形（x の形だけ）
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
  bool full;        // 全部開く（ir_unroll_full.c）: 本体の中のループも、全部開けるならよい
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
  const IrRec *rec;         // この行の記録（ir_*.c。かけらを作るとき sch_put_rec が集める）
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
extern TLS bool ir_contract_early;
extern TLS bool ir_has_ld4;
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
extern TLS bool ir_has_div;    // この関数に割り算・余りがある（ir_div_const）
extern TLS int ir_div_extra;   // ir_div_const で増えた命令の数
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
uint64_t ir_fp_recip(uint64_t bits, int size);
void ir_fuse_fma(void);
bool ir_fp_contract_match(Node *node, IrOp *op, Node *n[3]);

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
bool ir_loop_step(Node *inc, Obj **var, int64_t *step);
bool ir_unroll_ok(Node *node, IrUnroll *u);
bool ir_unroll_div(Node *node, bool first);
bool ir_loop_idiom(Node *node);
bool ir_unroll_body_ok(Node *n, IrUnroll *u, int *count);
void ir_unroll_copy(Node *node, IrBlock *brk, IrBlock *next);
// ir_unroll_full.c
bool ir_full_ok(Node *node, int *trips, int *size);
bool ir_unroll_full(Node *node);
// ir_loop.c の続き
void ir_unroll_for(Node *node, IrUnroll *u);

// ir_vec.c
bool ir_vectorize(Node *node);

// ir_simplify.c
extern TLS IrBlock **ir_rpo;
extern TLS int ir_nrpo;
void ir_remove(IrInst *in);
void ir_cleanup(void);
bool ir_merge_blocks(void);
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
bool ir_cse_fp(void);
bool ir_is_pure(IrInst *in);
void ir_dce(void);

// ir_width.c
void ir_mark_low32(void);
void ir_fold_addresses(void);
void ir_remove_edge(IrBlock *pred, IrBlock *bb);
bool ir_fold_branches(void);

// ir_loadelim.c
bool ir_may_alias(IrInst *x, IrInst *y);
bool ir_nonneg(IrInst *v);
void ir_load_elim(void);
void ir_mark_sqrt(void);
void ir_div_const(void);
bool ir_match_ror(IrInst *in);
uint64_t ir_fingerprint(void);

// ir_mem2reg.c
bool ir_mem2reg(void);

// ir_rotate.c
bool ir_rotate_mem_loops(void);

// ir_literal.c
bool ir_sink_literals(void);

// ir_ifcvt.c
bool ir_if_convert(void);
bool ir_load_pre(void);
bool ir_ccmp_chain(void);

// ir_licm.c
void ir_licm(void);

// ir_strength.c
void ir_strength_reduce(IrLoopInfo *L, IrBlock *pre);

// ir_outssa.c
void ir_out_of_ssa(void);
void ir_hoist_edge_copies(void);
void ir_place_edge_copies(void);
void ir_drop_empty_blocks(void);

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
// ir_fpfix.c
void ir_keep_fp_args(void);
bool *ir_hot_blocks(void);

// ir_presched.c
void ir_presched(void);
bool ir_fp_block(IrBlock *bb);
void ir_hoist_joins(void);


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
extern TLS bool ir_rec_on;  // emit_out が記録に足す（gen_core.c）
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
void ir_pair_stores(void);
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
extern TLS int ir_small_frame;     // 小さなフレームの大きさ（x29・x30 の 16 バイトも含む。0 なら x29 が頭の形）
int64_t ir_fofs(int64_t ofs);      // フレームの場所の番号 → 今の x29 からの位置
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
void ir_mark_muladd(void);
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

#include "ir_inline.h"
#include "ir_a64.h"
