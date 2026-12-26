// N88-BASIC 風の BASIC（/usr/bin/basic）。中で共有する宣言
//
//   token.c  行を字句に切る（キーワードの表、LIST に出す形への書き直し）
//   prog.c   プログラムの行（足す・消す・LIST・RENUM・LOAD・SAVE）
//   value.c  値と文字列、数の表示と読み取り
//   var.c    変数と配列
//   expr.c   式
//   func.c   組み込みの関数
//   exec.c   文を動かす（流れを変える文と、文の振り分け）
//   stmt.c   ほかの文（DIM・READ・DEF FN など）
//   io.c     PRINT・INPUT・ファイル、using.c  PRINT USING
//   term.c   画面・GPIO、keys.c  キー（打ったキーと、今押しているキー）とマウス、edit.c  行の編集（シェルと同じもの）
//   play.c   PLAY（曲の文字列を、端末が鳴らす音に）
//   gfx.c    絵を描く（LINE・CIRCLE・PAINT など。点の配列 vram に）
//   gshow.c  絵を端末に出す（Sixel か点字）。そのために、画面にどの文字があるかも覚えておく
//   native.c 長く動くプログラムを C に直して、コンパイルして動かす。comp.c が文を、cexpr.c が式を C にする
//   main.c   Ok の画面と、直接打った行
//
// 行は読んだときに字句（Tok）の並びにし、動かすときは字句をそのままたどる。変数の名前は字句にする時点で
// Name へのポインタになっているので、動かす間に名前を探さない。
#pragma once
#define _GNU_SOURCE
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- 値 ----

enum { VT_INT, VT_SNG, VT_DBL, VT_STR, VT_DEFAULT };    // VT_DEFAULT: 型の印のない変数（DEFINT などで決まる）

// 文字列。中身は UTF-8 で、LEN・MID$ などは文字の数で数える
typedef struct {
    int refs;
    int len;        // バイト数
    int chars;      // 文字の数（len と同じなら ASCII だけ）
    char s[];       // 終わりに '\0' を付けてある
} Str;

typedef struct {
    int type;               // VT_INT〜VT_STR
    union { double d; Str *s; };    // 数はどの型も double で持ち、型に合わせて丸めておく
} Value;

// ---- 変数 ----

typedef struct {
    int nd, dim[8];         // dim は要素の数（上端 - 下端 + 1）
    int total;
    union { double *d; Str **s; };
} Array;

typedef struct Line Line;
typedef struct Tok Tok;
typedef struct Name Name;
typedef struct { Name *n; int type; } Param;
typedef struct { int np; Param p[8]; Line *line; Tok *body; } Func;

struct Name {
    Name *next;
    union { double d; Str *s; } v[4];       // 型ごとに別の変数（A% と A$ は別のもの）
    Array *arr[4];
    Func *fn[4];
    char s[];
};

// ---- 字句とプログラム ----

struct Tok {
    uint16_t op;            // T_* か、記号の文字
    uint8_t type;           // T_NUM・T_VAR・T_FN の型
    uint16_t pos;           // 行の文字列の中の位置（RENUM が使う）
    uint16_t entry;         // C に直したプログラムへ、ここから入れる番号（0 は入れない。native.c）
    union { double d; Str *s; Name *n; };
};

struct Line {
    int no;                 // 直接打った行は -1
    int idx;                // lines[] の中の番号
    int ntok;
    char *text;             // LIST に出す形（番号は含まない）
    Tok *tok;
};

enum {
    T_EOL = 0,              // 行の終わり。ほかは記号の文字（33〜126）とぶつからない番号
    T_NUM = 128, T_STR, T_VAR, T_FN, T_LE, T_GE, T_NE,
    // 文
    K_AUTO, K_BEEP, K_CHDIR, K_CIRCLE, K_CLEAR, K_CLOSE, K_CLS, K_COLOR, K_CONSOLE, K_CONT, K_DATA, K_DEF, K_DEFDBL, K_DEFINT,
    K_DEFSNG, K_DEFSTR, K_DELETE, K_DIM, K_EDIT, K_ELSE, K_END, K_ERASE, K_ERROR, K_FILES, K_FOR, K_GET, K_GOSUB, K_GOTO,
    K_IF, K_INPUT, K_KILL, K_LET, K_LINE, K_LIST, K_LOAD, K_LOCATE, K_MERGE, K_NAME, K_NEW, K_NEXT, K_ON, K_OPEN,
    K_OPTION, K_PAINT, K_PLAY, K_PRESET, K_PRINT, K_PSET, K_PUT, K_RANDOMIZE, K_READ, K_REM, K_RENUM, K_RESTORE, K_RESUME, K_RETURN, K_RUN, K_SAVE, K_SCREEN,
    K_SHELL, K_SLEEP, K_STOP, K_SWAP, K_SYSTEM, K_TROFF, K_TRON, K_WEND, K_WHILE, K_WIDTH, K_WRITE,
    // 文の中の語
    K_AS, K_STEP, K_THEN, K_TO, K_USING,
    // 演算
    K_AND, K_EQV, K_IMP, K_MOD, K_NOT, K_OR, K_XOR,
    // 関数（F_FIRST から後ろ）
    F_ABS, F_ASC, F_ATN, F_CDBL, F_CHR, F_CINT, F_COS, F_CSNG, F_CSRLIN, F_DATE, F_EOF, F_ERL, F_ERR, F_EXP, F_FIX,
    F_FRE, F_GHEIGHT, F_GPIO, F_GWIDTH, F_HEX, F_INKEY, F_INPUT, F_INSTR, F_INT, F_KEY, F_LEFT, F_LEN, F_LOF, F_LOG, F_MID, F_MOUSE, F_OCT, F_POINT, F_POS, F_RIGHT,
    F_RND, F_SGN, F_SIN, F_SPACE, F_SPC, F_SQR, F_STR, F_STRING, F_TAB, F_TAN, F_TIME, F_TIMER, F_VAL,
    T_LAST,
};
#define F_FIRST F_ABS

// ---- エラー ----

enum {
    E_NEXT = 1, E_SYNTAX, E_RETURN, E_DATA, E_ILLEGAL, E_OVERFLOW, E_MEMORY, E_LINE, E_SUBSCRIPT, E_DUPLICATE, E_DIV0,
    E_DIRECT, E_TYPE, E_CONT = 17, E_FN, E_NORESUME, E_RESUME, E_MISSING = 22, E_LINEBUF, E_FOR = 26, E_WHILE = 29,
    E_WEND, E_FILENO = 52, E_NOFILE, E_OPENED, E_PASTEND, E_FILENAME, E_DIRECTFILE, E_NOTOPEN = 60, E_IO = 64,
};
#define JMP_BREAK 1000      // Ctrl-C・STOP
#define JMP_TOP   1001      // Ok に戻る（END・NEW など）
[[noreturn]] void err(int code);
const char *err_text(int code);

// ---- 動いているところ ----

extern Line *cur_line;      // 今の行
extern Tok *ip;             // 今の字句
extern jmp_buf top_jmp;
extern int err_code, err_line;
extern volatile int break_flag;
extern bool tracing;

// FOR・WHILE・GOSUB の積み重ね（native.c のコードも同じものを使う）
typedef struct { Line *line; Tok *ip; } Pos;
typedef struct {
    double *var;
    double limit, step;
    int type, ilimit;               // ilimit は、整数の変数がこれを越えたら終わり（limit を整数にしたもの）
    Line *line;
    Tok *ip;                        // 繰り返しの中の頭
} For;
typedef struct { Pos at; int nfor, nwhile; } Gosub;
#define FOR_MAX   256
#define GOSUB_MAX 10000
extern For for_stack[FOR_MAX + 1];
#define fors (for_stack + 1)        // 空のときに 1 つ前を見てもよいように
extern Pos while_stack[FOR_MAX + 1];
#define whiles (while_stack + 1)
extern Gosub *gosubs;
extern int nfor, nwhile, ngosub, gosub_cap;
extern Tok *stmt_ip;                // 今の文の頭
int for_begin(For f);               // 積む。1 回もしないなら 1、積めなければ 2
bool find_loop_end(Pos *p, int open, int close);    // p から後ろで、組になる NEXT・WEND の次
void exec_simple(void);             // ip から、流れを変えない文を 1 つ

bool run_line(Line *l);             // 直接打った行を動かす（RUN もここから）。エラーで止まれば false
void reset_run(bool clear_vars);    // FOR・GOSUB などの積み重ねを空に（変数も消すか）
void restore_data(int line_no);     // READ の位置（-1 で頭から）
void read_data(void);
void poll_events(void);             // Ctrl-C を調べ、たまった表示を出す（文を動かすたびにときどき呼ぶ）
Tok *skip_stmt(Tok *t);             // 文の終わり（: か行の終わり）まで
[[noreturn]] void stop_to_top(void);
bool exec_other(int op);            // stmt.c。知らない文なら false
void run_program(int line_no);      // line_no から（-1 で頭から）。字句の位置を移すだけ

static inline bool at_end(void) { return ip->op == T_EOL || ip->op == ':' || ip->op == K_ELSE || ip->op == K_REM; }
static inline bool accept(int op) { return ip->op == op ? (ip++, true) : false; }
static inline void expect(int op) { if (!accept(op)) err(E_SYNTAX); }

// ---- プログラム ----

extern Line **lines;
extern int nlines;
Line *make_line(int no, const char *src);           // token.c。src を字句にする
void free_line(Line *l);
int find_line(int no);                              // no 以上の最初の行の番号
Line *need_line(int no);                            // なければ Undefined line number
void enter_line(int no, const char *src);           // 足す・置き換える（src が空なら消す）
void delete_lines(int from, int to);
void renum(int new_no, int old_no, int step);
void load_program(const char *name, bool merge);
void save_program(const char *name);
void new_program(void);

// ---- C に直して動かす（native.c） ----

void native_tick(void);                             // 動かし続けている。長くなったらコンパイルする
void native_start(void);                            // プログラムを始める
void native_drop(void);                             // プログラムが変わる（コードを捨てる）
void native_run(void);                              // ip->entry から動かす。戻ったら、ip の文はインタプリタで動かす

// ---- 値・文字列 ----

Str *str_new(const char *s, int len);               // 文の終わりに捨てる一時の文字列
Str *str_alloc(int len);                            // 中身は呼んだ側が書き、str_done を呼ぶ
Str *str_done(Str *s);
#define STATIC_REF (1 << 30)                        // 字句が持っている印
Str *str_static(const char *s, int len);            // 字句の中の文字列（free_line が捨てる）
void str_later(Str *s);                             // 参照を 1 つ、文の終わりに外す
void str_sweep(void);                               // 一時の文字列を捨てる（文ごと）
extern int ntemps;
int str_offset(const Str *s, int nchar);            // 頭から nchar 文字目のバイトの位置
int utf8_len(unsigned char c);
int utf8_decode(const char *s, int *len);
int utf8_encode(char *out, int c);
double fit(int type, double d);                     // 型に合わせて丸める。入らなければ Overflow
int to_int16(double d);
int fmt_number(char *out, const Value *v);          // PRINT の形（頭の空白は含む、後ろの空白は含まない）
double parse_number(const char *s, const char **end, int *type);    // 数でなければ *end = s
Value num(double d, int type);
Value str(Str *s);

// ---- 変数 ----

Name *find_name(const char *s, int len);
void clear_vars(void);
void set_deftype(int from, int to, int type);
extern uint8_t deftype[26];
extern int option_base;
static inline int var_type(const Name *n, int type) { return type == VT_DEFAULT ? deftype[n->s[0] - 'A'] : type; }
typedef struct { int type; union { double *d; Str **s; }; } Ref;
Ref parse_ref(void);                                // 変数か配列の要素の場所
void store(Ref r, Value v);                         // 型を合わせて入れる
void dim_array(Name *n, int type, int nd, const int *upper);
void erase_array(Name *n, int type);
void set_option_base(int base);

// ---- 式 ----

enum { OP_IMP = 1, OP_EQV, OP_XOR, OP_OR, OP_AND, OP_NOT, OP_REL, OP_ADD, OP_MOD, OP_IDIV, OP_MUL, OP_NEG, OP_POW };
extern const uint8_t op_prec[T_LAST];               // 演算の強さ（演算でなければ 0）
extern Str str_empty;
int str_compare(const Str *a, const Str *b);
Str *str_cat(const Str *a, const Str *b);
Value expr(void);
double expr_num(void);
int expr_int(void);                                 // 整数に丸める（-32768〜32767）
int expr_range(int lo, int hi);                     // 範囲の外なら Illegal function call
Str *expr_str(void);
Value call_builtin(int op);                         // func.c。字句は関数の名前の次から
Value builtin(int op, const Value *a, int n);       // 引数の値がそろっている形
void func_arity(int op, int *min, int *max);        // 引数の数
double rnd(double d);
Value call_fn(Name *n, int type);                   // stmt.c
void seed_random(double d);

// ---- 入出力 ----

typedef struct { FILE *f; int mode, col; } File;    // mode は 'I'・'O'・'A'
extern File screen;
void list_lines(File *f, int from, int to);
File *get_file(int no);
int file_eof(File *f);
void close_files(void);
void put_text(File *f, const char *s, int len);     // 桁を数えながら書く
void put_pad(File *f, int col);                     // col 桁目まで空白
void put_newline(File *f);
void fresh_line(void);                              // 行の途中なら改行
void stmt_print(void), stmt_write(void), stmt_input(void), stmt_line_input(void), stmt_open(void), stmt_close(void);
void print_using(File *f);                          // USING の次から
Str *input_chars(void);                             // INPUT$（字句は ( の次から）

int text_width(const char *s, int len);
void term_init(void);
void term_cooked(void);                             // INKEY$ のための設定を元に戻す
void term_exit(void);
Str *inkey(void);
int read_key_wait(void);                            // 1 バイト待つ。終わりなら -1
int read_line(const char *prompt, char *buf, int size, const char *preset, bool history);   // -1 終わり、-2 Ctrl-C
void stmt_cls(void), stmt_locate(void), stmt_color(void), stmt_gpio(void), stmt_sleep(void);
int read_key(int ms);                               // ms まで待つ。来なければ -1
void unread_key(int c);                             // 後で読むキーとして戻す
int pushed_key(void);                               // 戻したキーを 1 つ。なければ -1
int gpio_value(int pin);
extern bool have_term;
void keys_init(void);
int key_down(int n);                                // KEY(n)。押していれば -1
int mouse_get(int n);                               // MOUSE(n)
void keys_poll(void);
double now_sec(void);
void wait_until(double t);                          // now_sec() が t になるまで。Ctrl-C で止まる
bool show_cell_size(int *w, int *h);                // gshow.c。端末の 1 文字の大きさ（点）。わからなければ false
bool ask_term(const char *query, char last, char *buf, int size);   // gshow.c。端末に聞いて、答えを buf に
void stmt_play(void);
void play_reset(void);                              // オクターブ・速さなどを初めに戻す

// ---- 絵 ----

// 端末の画面は gcols×grows のます目で考える。1 ますが絵の 8×16 点（SCREEN 0・1 は 8×8 点）
#define COLS_MAX 512                                // SCREEN 4 で使う端末の大きさの上限
#define ROWS_MAX 160
extern int gcols, grows;                            // SCREEN 0〜3 は 80×25、4 は端末の大きさ
extern int gwidth, gheight;                         // 絵の広さ（点）。GWIDTH・GHEIGHT
extern uint8_t *vram;                               // 色の番号（0〜7）が gwidth×gheight 個
static inline uint8_t *vrow(int y) { return vram + y * gwidth; }
extern uint8_t palette[8];                          // 番号 → 実際の色
void stmt_pset(bool set), stmt_line(void), stmt_circle(void), stmt_paint(void), stmt_get(void), stmt_put(void);
void stmt_screen(void);
int gfx_point(void);                                // POINT(x,y)
void gfx_clear(void);
extern int gfx_fg, gfx_bg;

void show_dirty(int x0, int y0, int x1, int y1);    // 絵のこの範囲（点の座標、両端を含む）が変わった
void show_dirty_all(void);
void show_erase(void);                              // 端末に出ている絵を全部消す（広さを変える前に）
void show_window(int *w, int *h);                   // 端末の大きさ（文字の数）
void show_flush(bool now);                          // 変わったますを端末に出す（now でなければ 30ms に 1 回まで）
// 文字の画面の写し
void show_text(const char *s, int len);             // カーソルの位置に書く（端末に送る前に呼ぶ）
void show_typed(const char *s, int len);            // もう端末に出ている（打った文字）
void show_move(int x, int y);                       // カーソルを移した（y が -1 なら桁だけ）
void show_clear_text(void);                         // 端末の画面を消した
void show_color(int fg, int bg);                    // -1 は変えない
void show_unknown(void);                            // 画面がどうなっているかわからなくなった（SHELL など）
void cursor_pos(int *x, int *y);
int show_end(void);                                 // 絵を出していたら、その下の行の番号。なければ -1
