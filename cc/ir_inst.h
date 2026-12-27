// 中間表現の命令とブロックの形（ir_int.h が読む。単独では使わない）
#pragma once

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
  IR_RBIT, IR_CLZ,      // ビットの並びの入れ替え・上から続く 0 の数（size は入力の幅 4・8。上位は 0）
  IR_EXT,               // a を size バイトに切り詰め、sign なら符号拡張（size 8 は何もしない）
  IR_BOOL,              // a != 0
  IR_CMP,               // cond（CC_*）で a と b を比べた 0/1
  IR_LADDR,             // メモリに置いた局所変数のアドレス（slot）
  IR_GADDR,             // 大域変数・関数のアドレス（sym）。page なら sym + imm のページだけ（adrp。ir_fold_lo12）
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
  IR_FRND,              // 整数の値に丸める（imm は FR_*。ceil・floor など。2026-12-28）
  IR_FSQRT,             // sym の sqrt・sqrtf の代わり。結果が NaN なら sym を呼ぶ（errno のため）ので、呼び出しと同じに扱う
  IR_FCMP,              // cond（CC_EQ、CC_NE、CC_FLT〜CC_FGE）で比べた 0/1（整数）
  IR_I2F,               // 整数 a を浮動小数点に（sign なら符号つき）。imm が n なら、2^n で割って（scvtf d, x, #n）
  IR_F2I,               // 浮動小数点 a を 64 ビットの整数に（sign なら符号つき）。丸めの向きは cond（FR_TRUNC〜FR_ROUND）、
                        // imm が n なら、2^n を掛けてから 0 の方へ切り捨て（fcvtzs x, d, #n）
  IR_F2B,               // 浮動小数点 a のビットの並びを整数に（size は 4・8。4 ならゼロ拡張）
  IR_B2F,               // 整数 a のビットの並びを浮動小数点に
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

// IR_FRND の丸め方。FR_ROUND までは IR_F2I の cond にも使う
enum { FR_TRUNC, FR_CEIL, FR_FLOOR, FR_ROUND, FR_RINT, FR_NEARBY, FR_EVEN };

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
  // LOAD・STORE では、添字 c は下位 32 ビットだけが決まっていて、sxtw で広げながら読む（ir_index_sxtw）。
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
  // GADDR では page（上のとおり）。LOAD・STORE では、a がその GADDR で、番地は [a, :lo12:sym + imm]
  union {
    bool sqrt_nonneg;
    bool page;
    bool copy_kept; // EXT: ir_drop_ext32 の印
    bool flags;     // ADD・SUB: フラグも作る（adds・subs）。CMP: フラグはすぐ前のそれが作るので、比べない（ir_fold_subs）
  };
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
  union {
    Node *asm_node; // IR_ASM の ND_ASM
    Type *base_ty;  // LOAD・STORE の左辺値の、いちばん外の構造体（p->a[i].x なら *p の型。ir_tag_member。2026-12-28）
  };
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
