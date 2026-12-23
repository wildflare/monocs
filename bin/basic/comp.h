// BASIC のプログラムを C に直す部分（comp.c・cexpr.c）と、できたものを動かす部分（native.c）の間の宣言
//
// プログラムは、繰り返しの途中でない所で区切った部分（Part）ごとに、C の関数 int prog(int entry) になる（全体を 1 つの
// 関数にすると、長いプログラムのコンパイルが遅い）。よく通る部分だけをコンパイルする。数の変数は C の局所変数に写して
// 使い、関数を出る前と、インタプリタの関数を呼ぶ前に元へ書き戻す（FLUSH）。FOR などの積み重ねは同じものを使う。
//
// 直した C はエラーを出さない。あふれ・0 で割る・配列の外などを見つけたら、変数を変える前に、その文の番号を返して
// 終わる（BAIL）。その文はインタプリタが初めから動かし、エラーならそこで出る。C に直せない文も同じ
//   1. 流れを変えない文（PRINT・LINE など）: 関数の中から、インタプリタの文を呼ぶ（rt_step）
//   2. ほか（ON ERROR・RUN など）:           BAIL。次に印（Tok の entry）のある所に来たら、また prog に入る
// ほかの部分へ飛ぶときは、飛び先の印の番号を負にして返す
#pragma once
#include "basic.h"

// ---- 式の値 ----

typedef enum {
    O_BOOL,     // C の真偽（値は 0 か -1）
    O_INT,      // C の int。値は lo〜hi で、±2^24 まで（float でもぴったり表せるので、整数か単精度かを分けなくてよい）
    O_SNG,      // C の float
    O_DBL,      // C の double
    O_VAL,      // double だが、型は動かすまでわからない（VAL の値）
    O_STR,      // Str *
} Kind;

typedef struct {
    char s[240];        // C の式。何度書いてもよい（計算は一時変数に済ませてある）
    Kind k;
    bool raw;           // 無限大・NaN かもしれない（使う前に確かめる）
    bool nonzero;       // 0 でないとわかっている
    double lo, hi;      // O_INT の範囲
} Opd;

typedef struct { int type; char s[80]; bool local; } Lval;      // 変数か、配列の要素

// ---- 作っている文 ----

extern Tok *cp;                                 // 読んでいる字句
extern int cur_id;                              // 今の文の番号（BAIL が返す）
[[noreturn]] void cannot(void);                 // この文は C に直せない
void out(const char *format, ...);
int new_temp(void);                             // 一時変数 t12 の番号
int last_temp(void);
void need_runtime(void);                        // この文は、エラーを出すかもしれない関数を呼ぶ（変数を書き戻しておく）
extern bool made_string;                        // 一時の文字列を作った（文の終わりに捨てる）
int cvar_type(const Name *n, int type);         // プログラムの中の DEFINT などを当てはめた型
int name_slot(Name *n, int type, bool array, int nd);   // C の変数の番号（v12・a12）
Tok *find_def(Name *n, int type);               // ただ 1 つの DEF FN の字句（名前の次）。なければ cannot
bool c_at_end(void);

static inline bool c_accept(int op) { return cp->op == op ? (cp++, true) : false; }
static inline void c_expect(int op) { if (!c_accept(op)) cannot(); }

// ---- cexpr.c ----

Opd c_expr(void);
Opd c_expr_num(void);
Opd in_range(Opd o, double lo, double hi);      // 整数に丸める。範囲の外なら BAIL
Opd as_int16(Opd o);
Opd checked(Opd o);                             // 無限大・NaN なら BAIL
void c_expr_reset(void);                        // 文の頭で
Opd settle(Opd o);                              // 一時変数に入れる
void to_type(const Opd *o, int type, char *s, int size);    // 変数の型に合わせた C の式
Lval c_lvalue(void);

// ---- comp.c・cflow.c ----

typedef struct { int li, ti; } At;              // 行と字句の番号
extern At at;                                   // 今の文
void jump(At to);                               // そこへ飛ぶ文を出す
At at_tok(const Line *l, const Tok *t);
int place(At p);                                // 文の番号（BAIL や rt_step に渡す）
int entry(At p);                                // インタプリタから入れる所にする
void poll_at(At to);                            // 戻る方向へ飛ぶ前に: ときどき Ctrl-C を調べる
void sweep(void);                               // 一時の文字列を作っていれば捨てる
bool flow_statement(int op);                    // cflow.c。流れを変える文。違えば false
void flow_reset(void);
void set_modified(Name *n, int type);

typedef struct {
    int first, end;                             // 行の番号（end は含まない）
    int slot, slot_end;                         // 使う変数
    char *text;                                 // できた C
    int (*prog)(int entry);                     // コンパイルしたもの
    void *handle;
    int heat;                                   // コンパイルする前に、ここへ来た回数
    bool failed;
} Part;
extern Part *parts;
extern int nparts;
void translate(void);                           // プログラム全体を C に（comp.c）
int part_of(int li);
typedef struct { Line *line; Tok *tok; } Place;
extern Place *places;                           // 文の番号 → 場所
extern Place *entries;                          // 入れる所の番号（1 から）→ 場所
extern int nplaces, nentries;
extern uint8_t cdeftype[26];

// ---- native.c の、直した C が呼ぶ関数 ----

void rt_at(int id);
void rt_step(int id);
void rt_poll(int id);
int rt_for(double *var, int type, double from, double limit, double step, int body);
double rt_num(int op, int n, int types, double a, double b, double c, Str *s, Str *t);
Str *rt_str(int op, int n, int types, double a, double b, double c, Str *s, Str *t);
Str *rt_cat(const Str *a, const Str *b);
int rt_compare(const Str *a, const Str *b);
void rt_set(Str **var, Str *s);
void rt_sweep(void);
void rt_pset(int x, int y, int c);
int rt_point(int x, int y);
[[noreturn]] void rt_error(int id, int code);
int rt_defined(Func **slot, const Tok *body);
