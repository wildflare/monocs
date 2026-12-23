// 命令の並べ替え: 命令の表と、1 行の読み解き

#include "ir_int.h"

// 命令の並べ替え（-fschedule-insns2。既定で使う。-fno-schedule-insns2 でしない。2026-11-15）
//
// 中間表現から出した関数のうち、ループの中のブロックのアセンブリ（レジスタを割り当てた後の文字列。
// ir_emit_fn が渡す。ir_hot_blocks）を、基本ブロックの中で Cortex-A53（Zero 2 W）に合わせて並べ替える。A53 は命令を順にしか実行せず
// （1 サイクルに 2 つまで）、結果がまだできていない値を使う命令が来ると、そこで後ろも全部止まる。
// そこで、結果が遅い命令（ロード・掛け算・浮動小数点）を前へ、その結果を使う命令を後ろへ動かし、
// 間にほかの仕事を入れる。
//
// 遅延と同時に出せる組は、実機で測った値（tools/perf/a53lat.c。ARM は A53 の表を公開していない）:
// - 出す数: 1 サイクルに 2 つ。ロード・ストアは 1 つ（ldp・q レジスタの読み出しは 2 サイクル）、掛け算は
//   w が毎サイクル・x が 2 サイクルに 1 つ、割り算は終わるまで次を受けない。浮動小数点の足し算・
//   掛け算は 2 つ、積和は 1 つ（両方を使う）、割り算・平方根は終わるまで次を受けない。
// - 結果: ふつうの演算 1、ロード 2（浮動小数点のレジスタへは 3、ldp は 3）、掛け算 w 2・x 3、
//   umulh・smulh 5、割り算 w 11・x 19（値が大きいとき。小さいと 3）、浮動小数点 4（fmov 1）、積和 8、
//   scvtf 5、fcvtzs 2、fdiv・fsqrt d 22・s 13。
// - 受け取る側: ロード・ストアの番地、ずらす・取り出す命令（lsl・ubfx・sxtw などの即値の形）の入力、
//   add などのずらす・広げる側の入力、掛け算・割り算の入力は 1 サイクル早く要る（+1）。ストアの値・
//   浮動小数点から整数への fmov は 1 遅くてよい（-1）。積和の足す側は 4 遅くてよい。
// - ベクトル（16 バイト。2026-12-23 に実機で）: どの計算も浮動小数点の口を 2 つとも使う（1 サイクルに 1 つ）。結果は
//   スカラーと同じで、fadd・fmul 4、fmla・fmls 8（足す側は 4）、整数の足し算・neg・dup 2、掛け算・mla 4（足す側は 1）、
//   ビットの演算・mov 1。ldr q は 2 サイクルに 1 つ、str q は毎サイクル。
//
// 区切り（動かさない。その前の命令はすべて前に、後の命令はすべて後に残る）: ラベル、ディレクティブ、
// 分岐・呼び出し・ret、表にない命令（dmb・ldar・mrs など）、sp・x29・x30 を書く命令
// （割り込みが同じスタックを使うので、sp より下への読み書きを sp を動かす命令の向こうへ出さない）、
// インラインアセンブリと volatile・アトミックの読み書き（ir_emit_inst が SCH_FIXED_BEGIN・END の行で囲む）。
// メモリ: ロードどうしは入れ替える。ストアとは、同じ土台のレジスタ（間で書き換えていない）・即値の
// オフセットで範囲が重ならないとわかるときだけ入れ替える。
// 並べ替えた順が（同じ模型で数えて）元の順より速くならなければ、元の順のまま出す。2 命令までの並びは
// 読み解かない（並べ替えても速くならない）。出力は入力の行の並べ替えだけで、行の中身は変えない。
//
// 効果（実機、2026-11-15）: nbody（浮動小数点）5.66 → 4.98 秒。整数・分岐の多いもの（primes・strhash・
// primes_mc）は変わらない（ブロックが小さく、動かせる命令がほとんどない）。コンパイルの時間は 2〜3% 増える
// （ループの外にもかけると 10〜12%）。
TLS bool opt_sched = true;  // slimcc.h

enum {
  SCH_SP = 31,              // レジスタの番号: 0〜30 x・w、31 sp、32〜63 v（b・h・s・d・q）、64 フラグ
  SCH_FLAGS = 64,
  SCH_ZERO = -2,            // xzr・wzr
};

static inline void sch_add(SchSet *s, int r) {
  if (r >= 0)
    s->w[r >> 6] |= 1ULL << (r & 63);
}

// いちばん下の 1 のビットの位置（m は 0 でない。slimcc には __builtin_ctzll がない）
int sch_ctz(uint64_t m) {
  int n = 0;
  while (!(m & 0xff))
    m >>= 8, n += 8;
  while (!(m & 1))
    m >>= 1, n++;
  return n;
}

// 命令の種類
enum {
  SC_ALU,     // 書く先 + 読む
  SC_ALUSH,   // ずらす・取り出す（即値の形なら入力が早く要る）
  SC_MOVK,    // 書く先も読む
  SC_BFI,     // 書く先も読む・入力が早く要る
  SC_CMP,     // 書く先なし、フラグを書く
  SC_MUL,
  SC_MULH,
  SC_DIV,
  SC_LOAD,
  SC_STORE,
  SC_FP,
  SC_FMOV,
  SC_FMA,
  SC_FDIV,
  SC_SCVTF,
  SC_FCVTZ,
  SC_VMLA,    // ベクトルの積和（書く先が足す側）
  SC_VEC,     // ベクトルだけの命令
  SC_TERM,    // 分岐・呼び出し（区切り）
};
enum {
  SF_DEFF = 1,  // フラグを書く
  SF_USEF = 2,  // フラグを読む
  SF_PAIR = 4,  // 2 つのレジスタ（ldp・stp）
};
typedef struct {
  const char *name;
  int8_t cls;
  int8_t size;   // ロード・ストアの大きさ（0: レジスタで決まる）
  int8_t flags;
  int8_t lat;
} SchOp;

// 名前の順（strcmp）。sch_lookup が二分探索する
static const SchOp sch_ops[] = {
  {"adc", SC_ALU, 0, SF_USEF, 1},
  {"adcs", SC_ALU, 0, SF_USEF | SF_DEFF, 1},
  {"add", SC_ALU, 0, 0, 1},
  {"adds", SC_ALU, 0, SF_DEFF, 1},
  {"adr", SC_ALU, 0, 0, 1},
  {"adrp", SC_ALU, 0, 0, 1},
  {"and", SC_ALU, 0, 0, 1},
  {"ands", SC_ALU, 0, SF_DEFF, 1},
  {"asr", SC_ALUSH, 0, 0, 1},
  {"b", SC_TERM, 0, 0, 0},
  {"bfi", SC_BFI, 0, 0, 1},
  {"bfxil", SC_BFI, 0, 0, 1},
  {"bic", SC_ALU, 0, 0, 1},
  {"bics", SC_ALU, 0, SF_DEFF, 1},
  {"bl", SC_TERM, 0, 0, 0},
  {"blr", SC_TERM, 0, 0, 0},
  {"br", SC_TERM, 0, 0, 0},
  {"bsl", SC_VMLA, 0, 0, 2},
  {"cbnz", SC_TERM, 0, 0, 0},
  {"cbz", SC_TERM, 0, 0, 0},
  {"ccmn", SC_CMP, 0, SF_USEF | SF_DEFF, 1},
  {"ccmp", SC_CMP, 0, SF_USEF | SF_DEFF, 1},
  {"cinc", SC_ALU, 0, SF_USEF, 1},
  {"cinv", SC_ALU, 0, SF_USEF, 1},
  {"clz", SC_ALU, 0, 0, 1},
  {"cmeq", SC_VEC, 0, 0, 2},
  {"cmge", SC_VEC, 0, 0, 2},
  {"cmgt", SC_VEC, 0, 0, 2},
  {"cmhi", SC_VEC, 0, 0, 2},
  {"cmhs", SC_VEC, 0, 0, 2},
  {"cmn", SC_CMP, 0, SF_DEFF, 1},
  {"cmp", SC_CMP, 0, SF_DEFF, 1},
  {"cneg", SC_ALU, 0, SF_USEF, 1},
  {"csel", SC_ALU, 0, SF_USEF, 1},
  {"cset", SC_ALU, 0, SF_USEF, 1},
  {"csetm", SC_ALU, 0, SF_USEF, 1},
  {"csinc", SC_ALU, 0, SF_USEF, 1},
  {"csinv", SC_ALU, 0, SF_USEF, 1},
  {"csneg", SC_ALU, 0, SF_USEF, 1},
  {"dup", SC_VEC, 0, 0, 2},
  {"eon", SC_ALU, 0, 0, 1},
  {"eor", SC_ALU, 0, 0, 1},
  {"extr", SC_BFI, 0, 0, 1},
  {"fabs", SC_FP, 0, 0, 4},
  {"fadd", SC_FP, 0, 0, 4},
  {"fcmeq", SC_VEC, 0, 0, 2},
  {"fcmge", SC_VEC, 0, 0, 2},
  {"fcmgt", SC_VEC, 0, 0, 2},
  {"fcmp", SC_CMP, 0, SF_DEFF, 1},
  {"fcmpe", SC_CMP, 0, SF_DEFF, 1},
  {"fcvt", SC_FP, 0, 0, 4},
  {"fcvtzs", SC_FCVTZ, 0, 0, 2},
  {"fcvtzu", SC_FCVTZ, 0, 0, 2},
  {"fdiv", SC_FDIV, 0, 0, 22},
  {"fmadd", SC_FMA, 0, 0, 8},
  {"fmax", SC_FP, 0, 0, 4},
  {"fmaxnm", SC_FP, 0, 0, 4},
  {"fmin", SC_FP, 0, 0, 4},
  {"fminnm", SC_FP, 0, 0, 4},
  {"fmla", SC_VMLA, 0, 0, 8},
  {"fmls", SC_VMLA, 0, 0, 8},
  {"fmov", SC_FMOV, 0, 0, 1},
  {"fmsub", SC_FMA, 0, 0, 8},
  {"fmul", SC_FP, 0, 0, 4},
  {"fneg", SC_FP, 0, 0, 4},
  {"fnmadd", SC_FMA, 0, 0, 8},
  {"fnmsub", SC_FMA, 0, 0, 8},
  {"fnmul", SC_FP, 0, 0, 4},
  {"fsqrt", SC_FDIV, 0, 0, 22},
  {"fsub", SC_FP, 0, 0, 4},
  {"ldp", SC_LOAD, 0, SF_PAIR, 3},
  {"ldpsw", SC_LOAD, 4, SF_PAIR, 3},
  {"ldr", SC_LOAD, 0, 0, 2},
  {"ldrb", SC_LOAD, 1, 0, 2},
  {"ldrh", SC_LOAD, 2, 0, 2},
  {"ldrsb", SC_LOAD, 1, 0, 2},
  {"ldrsh", SC_LOAD, 2, 0, 2},
  {"ldrsw", SC_LOAD, 4, 0, 2},
  {"ldur", SC_LOAD, 0, 0, 2},
  {"ldurb", SC_LOAD, 1, 0, 2},
  {"ldurh", SC_LOAD, 2, 0, 2},
  {"ldursb", SC_LOAD, 1, 0, 2},
  {"ldursh", SC_LOAD, 2, 0, 2},
  {"ldursw", SC_LOAD, 4, 0, 2},
  {"lsl", SC_ALUSH, 0, 0, 1},
  {"lsr", SC_ALUSH, 0, 0, 1},
  {"madd", SC_MUL, 0, 0, 2},
  {"mla", SC_VMLA, 0, 0, 4},
  {"mls", SC_VMLA, 0, 0, 4},
  {"mneg", SC_MUL, 0, 0, 2},
  {"mov", SC_ALU, 0, 0, 1},
  {"movk", SC_MOVK, 0, 0, 1},
  {"movn", SC_ALU, 0, 0, 1},
  {"movz", SC_ALU, 0, 0, 1},
  {"msub", SC_MUL, 0, 0, 2},
  {"mul", SC_MUL, 0, 0, 2},
  {"mvn", SC_ALU, 0, 0, 1},
  {"neg", SC_ALU, 0, 0, 1},
  {"negs", SC_ALU, 0, SF_DEFF, 1},
  {"orn", SC_ALU, 0, 0, 1},
  {"orr", SC_ALU, 0, 0, 1},
  {"rbit", SC_ALU, 0, 0, 1},
  {"ret", SC_TERM, 0, 0, 0},
  {"rev", SC_ALU, 0, 0, 1},
  {"rev16", SC_ALU, 0, 0, 1},
  {"rev32", SC_ALU, 0, 0, 1},
  {"ror", SC_ALUSH, 0, 0, 1},
  {"sadalp", SC_VMLA, 0, 0, 4},
  {"saddlp", SC_VEC, 0, 0, 2},
  {"sbc", SC_ALU, 0, SF_USEF, 1},
  {"sbcs", SC_ALU, 0, SF_USEF | SF_DEFF, 1},
  {"sbfiz", SC_ALUSH, 0, 0, 1},
  {"sbfx", SC_ALUSH, 0, 0, 1},
  {"scvtf", SC_SCVTF, 0, 0, 5},
  {"sdiv", SC_DIV, 0, 0, 11},
  {"shl", SC_VEC, 0, 0, 2},
  {"shrn", SC_VEC, 0, 0, 3},
  {"shrn2", SC_VMLA, 0, 0, 4},
  {"smaddl", SC_MUL, 0, 0, 2},
  {"smax", SC_VEC, 0, 0, 2},
  {"smin", SC_VEC, 0, 0, 2},
  {"smsubl", SC_MUL, 0, 0, 2},
  {"smulh", SC_MULH, 0, 0, 5},
  {"smull", SC_MUL, 0, 0, 2},
  {"sshll", SC_VEC, 0, 0, 2},
  {"sshll2", SC_VEC, 0, 0, 2},
  {"sshr", SC_VEC, 0, 0, 2},
  {"stp", SC_STORE, 0, SF_PAIR, 0},
  {"str", SC_STORE, 0, 0, 0},
  {"strb", SC_STORE, 1, 0, 0},
  {"strh", SC_STORE, 2, 0, 0},
  {"stur", SC_STORE, 0, 0, 0},
  {"sturb", SC_STORE, 1, 0, 0},
  {"sturh", SC_STORE, 2, 0, 0},
  {"sub", SC_ALU, 0, 0, 1},
  {"subs", SC_ALU, 0, SF_DEFF, 1},
  {"sxtb", SC_ALUSH, 0, 0, 1},
  {"sxth", SC_ALUSH, 0, 0, 1},
  {"sxtw", SC_ALUSH, 0, 0, 1},
  {"tbnz", SC_TERM, 0, 0, 0},
  {"tbz", SC_TERM, 0, 0, 0},
  {"tst", SC_CMP, 0, SF_DEFF, 1},
  {"uadalp", SC_VMLA, 0, 0, 4},
  {"uaddlp", SC_VEC, 0, 0, 2},
  {"ubfiz", SC_ALUSH, 0, 0, 1},
  {"ubfx", SC_ALUSH, 0, 0, 1},
  {"ucvtf", SC_SCVTF, 0, 0, 5},
  {"udiv", SC_DIV, 0, 0, 11},
  {"uhadd", SC_VEC, 0, 0, 2},
  {"umaddl", SC_MUL, 0, 0, 2},
  {"umax", SC_VEC, 0, 0, 2},
  {"umin", SC_VEC, 0, 0, 2},
  {"umsubl", SC_MUL, 0, 0, 2},
  {"umulh", SC_MULH, 0, 0, 5},
  {"umull", SC_MUL, 0, 0, 2},
  {"urhadd", SC_VEC, 0, 0, 2},
  {"ushll", SC_VEC, 0, 0, 2},
  {"ushll2", SC_VEC, 0, 0, 2},
  {"ushr", SC_VEC, 0, 0, 2},
  {"uxtb", SC_ALUSH, 0, 0, 1},
  {"uxth", SC_ALUSH, 0, 0, 1},
  {"uzp1", SC_VEC, 0, 0, 2},
  {"uzp2", SC_VEC, 0, 0, 2},
};

static const SchOp *sch_lookup(const char *s, int n) {
  int lo = 0, hi = (int)(sizeof(sch_ops) / sizeof(sch_ops[0])) - 1;
  while (lo <= hi) {
    int mid = (lo + hi) / 2;
    const char *m = sch_ops[mid].name;
    int c = strncmp(m, s, n);
    if (c == 0)
      c = m[n] ? 1 : 0;
    if (c == 0)
      return &sch_ops[mid];
    if (c < 0)
      lo = mid + 1;
    else
      hi = mid - 1;
  }
  return NULL;
}

// オペランド
enum { SO_REG, SO_IMM, SO_MEM, SO_EXT, SO_OTHER };
typedef struct {
  int8_t kind;
  int8_t reg;       // SO_REG: 番号（SCH_ZERO もある）。SO_MEM: 土台
  char rc;          // SO_REG: x w sp v（b h s d q。並びの付いたもの v0.4s は v）
  int8_t index;     // SO_MEM: 添字のレジスタ（-1 なし）
  bool wb;          // SO_MEM: 前置の書き戻し（!）
  bool known;       // SO_MEM: オフセットが即値
  bool shifted;     // SO_REG: 後ろにずらす・広げる指定が続く
  int64_t off;
} SchOpnd;

// レジスタの名前なら番号（xzr・wzr は SCH_ZERO）、ほかは -1
static int sch_reg(const char *s, int n, char *rc) {
  if (n < 2 || n > 3)
    return -1;
  char c = s[0];
  char d1 = s[1];
  if (d1 >= '0' && d1 <= '9') {
    int num = d1 - '0';
    if (n == 3) {
      if (s[2] < '0' || s[2] > '9')
        return -1;
      num = num * 10 + (s[2] - '0');
    }
    switch (c) {
    case 'x': case 'w':
      if (num > 30)
        return -1;
      *rc = c;
      return num;
    case 'b': case 'h': case 's': case 'd': case 'q':
      if (num > 31)
        return -1;
      *rc = c;
      return 32 + num;
    }
    return -1;
  }
  if (n == 2 && c == 's' && d1 == 'p') {
    *rc = 'x';
    return SCH_SP;
  }
  if (n == 3 && c == 'w' && d1 == 's' && s[2] == 'p') {
    *rc = 'w';
    return SCH_SP;
  }
  if (n == 3 && (c == 'x' || c == 'w') && d1 == 'z' && s[2] == 'r') {
    *rc = c;
    return SCH_ZERO;
  }
  return -1;
}

// 即値（#…）の値。数でなければ false
static bool sch_imm(const char *s, int n, int64_t *v) {
  if (n < 2 || s[0] != '#')
    return false;
  char buf[32];
  if (n - 1 >= (int)sizeof(buf))
    return false;
  memcpy(buf, s + 1, n - 1);
  buf[n - 1] = '\0';
  char *end;
  *v = strtoll(buf, &end, 0);
  return *end == '\0';
}

static bool sch_mem(const char *s, int n, SchOpnd *o) {
  // [base] [base, #imm] [base, xi] [base, xi, lsl #k] [base, wi, sxtw #k] [base, :lo12:sym]、後ろに ! も
  o->kind = SO_MEM;
  o->index = -1;
  o->wb = false;
  o->known = true;
  o->off = 0;
  if (n > 0 && s[n - 1] == '!') {
    o->wb = true;
    n--;
  }
  if (n < 2 || s[0] != '[' || s[n - 1] != ']')
    return false;
  s++, n -= 2;
  int k = 0;
  while (n > 0) {
    int m = 0;
    while (m < n && s[m] != ',')
      m++;
    const char *p = s;
    int pn = m;
    sch_trim(&p, &pn);
    char rc;
    if (k == 0) {
      int r = sch_reg(p, pn, &rc);
      if (r < 0 || rc == 'w')
        return false;
      o->reg = (int8_t)r;
    } else if (k == 1) {
      int64_t v;
      if (sch_imm(p, pn, &v)) {
        o->off = v;
      } else {
        int r = sch_reg(p, pn, &rc);
        o->known = false;
        if (r >= 0 && r < 32)
          o->index = (int8_t)r;
        else if (r == SCH_ZERO)
          ;
        else if (pn > 0 && p[0] == ':')
          ;  // :lo12:sym など
        else
          return false;
      }
    }
    // k >= 2 は添字のずらし方（lsl #3・sxtw など）
    k++;
    s += m;
    n -= m;
    if (n > 0)
      s++, n--;
  }
  return k >= 1;
}

static bool sch_is_ext(const char *p, int pn) {
  static const char *names[] = {"lsl", "lsr", "asr", "ror", "sxtw", "uxtw", "sxtx", "uxtx",
                                "sxtb", "uxtb", "sxth", "uxth", "msl"};
  for (int i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++) {
    int l = (int)strlen(names[i]);
    if (pn >= l && !strncmp(p, names[i], l) && (pn == l || p[l] == ' '))
      return true;
  }
  return false;
}

// 分岐・呼び出し・ret。区切りのまま、読むレジスタだけ調べる（直前の命令の結果を待つ分を、並べ替えで先に済ませるため）
static void sch_parse_term(SchIns *in, const SchOp *op, const char *s, int mn, int n) {
  in->lat = 0;
  if (op->flags & SF_USEF)
    sch_add(&in->uses, SCH_FLAGS);
  if (!strncmp(s, "cb", 2) || !strncmp(s, "tb", 2)) {
    const char *p = s + mn;
    int pn = 0;
    while (p[pn] && p[pn] != ',' && p + pn < s + n)
      pn++;
    sch_trim(&p, &pn);
    char rc;
    sch_add(&in->uses, sch_reg(p, pn, &rc));
  } else if (!(op->flags & SF_USEF)) {
    in->uses.w[0] = ~0ULL;  // 呼び出し・ret・間接分岐: すべてを読む
    in->uses.w[1] = 1;
  }
}

// オペランド 1 つ（ops[i]）を読む。模型にのらなければ false
static bool sch_parse_operand(SchOpnd *ops, int i, const char *q, int qn) {
  SchOpnd *o = &ops[i];
  memset(o, 0, sizeof(*o));
  char rc = 0;
  int r;
  if (q[0] == '[')
    return sch_mem(q, qn, o);
  if (q[0] == '#') {
    o->kind = SO_IMM;
    if (!sch_imm(q, qn, &o->off))
      o->kind = SO_OTHER;
  } else if ((r = sch_reg(q, qn, &rc)) != -1) {
    o->kind = SO_REG;
    o->reg = (int8_t)r;
    o->rc = rc;
  } else if (sch_is_ext(q, qn)) {
    o->kind = SO_EXT;
    if (i >= 1 && ops[i - 1].kind == SO_REG)
      ops[i - 1].shifted = true;
  } else if (q[0] == 'v' && qn > 3 && memchr(q, '.', qn)) {
    int num = 0, k = 1;     // v16.4s・v0.s[0]
    for (; k < qn && q[k] >= '0' && q[k] <= '9'; k++)
      num = num * 10 + (q[k] - '0');
    if (k == 1 || q[k] != '.' || num > 31)
      return false;
    o->kind = SO_REG;
    o->reg = (int8_t)(32 + num);
    o->rc = 'v';
  } else {
    o->kind = SO_OTHER;  // ラベル・条件・:lo12:sym など
  }
  return true;
}

// オペランドを分ける（[ ] の中の , では分けない）。返すのは数。模型にのらなければ -1
static int sch_parse_operands(SchOpnd ops[8], const char *p, int pn) {
  int nops = 0;
  while (pn > 0) {
    int depth = 0, m = 0;
    while (m < pn && (depth || p[m] != ',')) {
      if (p[m] == '[')
        depth++;
      else if (p[m] == ']')
        depth--;
      m++;
    }
    const char *q = p;
    int qn = m;
    sch_trim(&q, &qn);
    if (nops == 8 || qn == 0 || !sch_parse_operand(ops, nops, q, qn))
      return -1;
    nops++;
    p += m;
    pn -= m;
    if (pn > 0)
      p++, pn--;
  }
  return nops;
}

static int sch_reg_size(char rc) {
  switch (rc) {
  case 'b': return 1;
  case 'h': return 2;
  case 'w':
  case 's': return 4;
  case 'x':
  case 'd': return 8;
  default:  return 16;
  }
}

// ロード・ストア。模型にのらなければ false
static bool sch_parse_mem(SchIns *in, const SchOp *op, SchOpnd *ops, int nops) {
  int nreg = (op->flags & SF_PAIR) ? 2 : 1;
  if (nops < nreg + 1)
    return false;
  for (int i = 0; i < nreg; i++)
    if (ops[i].kind != SO_REG)
      return false;
  SchOpnd *m = &ops[nreg];
  if (m->kind != SO_MEM)
    return false;
  bool post = nops == nreg + 2;
  if (post ? ops[nreg + 1].kind != SO_IMM : nops != nreg + 1)
    return false;

  bool load = op->cls == SC_LOAD;
  char rc = ops[0].rc;
  in->size = (op->size ? op->size : sch_reg_size(rc)) * nreg;
  for (int i = 0; i < nreg; i++) {
    if (load) {
      sch_add(&in->defs, ops[i].reg);
    } else {
      sch_add(&in->uses, ops[i].reg);
      sch_add(&in->late, ops[i].reg);
    }
  }
  sch_add(&in->uses, m->reg);
  sch_add(&in->early, m->reg);
  if (m->index >= 0) {
    sch_add(&in->uses, m->index);
    sch_add(&in->early, m->index);
  }
  if (m->wb || post)
    sch_add(&in->defs, m->reg);
  in->mem = load ? 1 : 2;
  in->known = m->known && !m->wb && !post;
  in->base = m->reg;
  in->off = m->off;
  in->pipe = SP_LS;
  in->occ = (nreg == 2 || rc == 'q') && load ? 2 : 1;
  if (load && ops[0].reg >= 32 && nreg == 1)
    in->lat = 3;
  return true;
}

// 使う口と時間（op->lat と違うもの）を決める。模型にのらなければ false
static bool sch_set_timing(SchIns *in, const SchOp *op, const SchOpnd *ops, int nops, const char *s) {
  if (nops >= 2 && ops[0].kind == SO_REG && ops[0].rc == 'v') {
    in->pipe = SP_FMA;
    if (op->cls == SC_MUL || op->cls == SC_SCVTF || op->cls == SC_FCVTZ)
      in->lat = 4;
    else if (op->cls == SC_ALU)     // add・sub・neg は 2、and・orr・eor・mvn・mov は 1
      in->lat = s[0] == 'a' ? (s[1] == 'd' ? 2 : 1) : s[0] == 's' || s[0] == 'n' ? 2 : 1;
    return op->cls == SC_MUL || op->cls == SC_SCVTF || op->cls == SC_FCVTZ || op->cls == SC_ALU || op->cls == SC_FP || op->cls == SC_VMLA || op->cls == SC_VEC;
  }
  if (op->cls == SC_VMLA || op->cls == SC_VEC)
    return false;
  if (op->cls == SC_CMP || op->cls == SC_ALU || op->cls == SC_ALUSH)
    return true;
  bool known = nops >= 1 && ops[0].kind == SO_REG;
  bool x = known && ops[0].rc == 'x';
  switch (op->cls) {
  case SC_MUL:
    in->pipe = SP_MUL;
    // smull・umull・smaddl など（入力は w）は x の掛け算より早い
    in->lat = x && ((s[0] != 's' && s[0] != 'u') || s[1] != 'm') ? 3 : 2;
    in->occ = x ? 2 : 1;
    return known;
  case SC_MULH:
    in->pipe = SP_MUL;
    in->occ = 2;
    return known;
  case SC_DIV:
    in->pipe = SP_DIV;
    in->occ = in->lat = x ? 19 : 11;
    return known;
  case SC_FDIV:
    in->pipe = SP_FDIV;
    in->occ = in->lat = known && ops[0].rc == 'd' ? 22 : 13;
    return known;
  case SC_FMA:
    in->pipe = SP_FMA;
    return known;
  case SC_FP:
  case SC_FMOV:
  case SC_SCVTF:
  case SC_FCVTZ:
    in->pipe = SP_FP;
    return known;
  case SC_MOVK:
  case SC_BFI:
    return known;
  }
  return true;
}

// i 番目のオペランドを、ふつうより 1 サイクル早く読むか
static bool sch_reads_early(const SchOp *op, const SchOpnd *ops, int nops, int i) {
  if (ops[0].rc == 'v')
    return false;
  switch (op->cls) {
  case SC_MUL:   return i != 3;  // madd・msub の足す側はふつう
  case SC_MULH:
  case SC_DIV:
  case SC_BFI:   return true;
  case SC_ALUSH: return nops < 3 || ops[nops - 1].kind != SO_REG;  // lsl x, y, z（レジスタの量）はふつう
  default:       return ops[i].shifted;
  }
}

// ロード・ストアでない命令の、書くレジスタと読むレジスタ。模型にのらなければ false
static bool sch_parse_regs(SchIns *in, const SchOp *op, const SchOpnd *ops, int nops) {
  if (op->cls == SC_MOVK || op->cls == SC_BFI || op->cls == SC_VMLA)
    sch_add(&in->uses, ops[0].reg);   // 書くレジスタの、残りの部分も読む
  if (op->cls == SC_VMLA)
    sch_add(&in->acc, ops[0].reg);
  int first_src = op->cls == SC_CMP ? 0 : 1;
  for (int i = 0; i < nops; i++) {
    const SchOpnd *o = &ops[i];
    if (o->kind == SO_MEM)
      return false;
    if (o->kind != SO_REG || o->reg == SCH_ZERO)
      continue;
    if (o->reg >= 32 && o->rc != 'b' && o->rc != 'h' && o->rc != 's' && o->rc != 'd' && o->rc != 'q' && o->rc != 'v')
      return false;
    if (i < first_src) {
      sch_add(&in->defs, o->reg);
      continue;
    }
    sch_add(&in->uses, o->reg);
    if (sch_reads_early(op, ops, nops, i))
      sch_add(&in->early, o->reg);
    if (op->cls == SC_FMA && i == 3)
      sch_add(&in->acc, o->reg);
    if (op->cls == SC_FMOV && ops[0].reg < 32)
      sch_add(&in->late, o->reg);   // 浮動小数点から整数へ
  }
  return true;
}

// 1 行を読む。並べ替えの模型にのらないものは fixed
void sch_parse(SchIns *in, const char *line, int len) {
  memset(in, 0, sizeof(*in));
  in->text = line;
  in->len = len;
  in->fixed = true;
  in->base = -1;
  in->basever = -1;

  const char *s = line;
  int n = len;
  sch_trim(&s, &n);
  if (n == 0 || s[0] == '.' || s[n - 1] == ':' || (unsigned char)s[0] < ' ')
    return;
  int mn = 0;
  while (mn < n && s[mn] != ' ' && s[mn] != '\t')
    mn++;
  static const SchOp bcond = {"b.cond", SC_TERM, 0, SF_USEF, 0};
  const SchOp *op = mn >= 2 && s[0] == 'b' && s[1] == '.' ? &bcond : sch_lookup(s, mn);
  if (!op)
    return;  // 表にない命令
  if (op->cls == SC_TERM) {
    sch_parse_term(in, op, s, mn, n);
    return;
  }

  SchOpnd ops[8];
  int nops = sch_parse_operands(ops, s + mn, n - mn);
  if (nops < 0)
    return;
  in->lat = op->lat;
  in->pipe = SP_ALU;
  in->occ = 1;
  if (op->flags & SF_DEFF)
    sch_add(&in->defs, SCH_FLAGS);
  if (op->flags & SF_USEF)
    sch_add(&in->uses, SCH_FLAGS);

  bool ok;
  if (op->cls == SC_LOAD || op->cls == SC_STORE)
    ok = sch_parse_mem(in, op, ops, nops);
  else
    ok = sch_set_timing(in, op, ops, nops, s) && sch_parse_regs(in, op, ops, nops);
  if (!ok)
    return;

  // sp・x29・x30 を書く命令は区切り
  if (sch_has(&in->defs, SCH_SP) || sch_has(&in->defs, 29) || sch_has(&in->defs, 30))
    return;
  in->fixed = false;
}
