// デバッガー（run -d）の中だけの宣言: debug.c・debug_brk.c・debug_line.c・debug_value.c・debug_expr.c・debug_cmd.c
// ほかの部分は debug.h を読む

#pragma once

#include "debug.h"
#include "../../kernel/smp.h"
#include "../../kernel/execmem.h"

#define BRK_STOP    (0xD4200000u | (0x7D0u << 5))   // brk #0x7d0: ブレークポイント

typedef struct {
    uint64_t addr, fn;
    const char *file;
    int line;
} LineStart;

typedef struct {
    int num;
    uint64_t addr;
    char what[128];
    bool enabled, temporary;
    int hits;
} Breakpoint;

enum { K_USER, K_LINE, K_RET, K_ENTRY, K_ANY };
typedef struct {
    uint64_t addr;
    uint8_t kind;
    uint64_t fp;    // K_LINE: このフレームのときだけ。K_RET: 戻った先のフレーム（x29）
} Temp;

enum { M_CONT, M_NEXT, M_STEP, M_FINISH };
struct debug_state {
    bool active, started, in_repl;
    SlimccImage *img;
    const char *path;
    uint64_t lo, hi;            // アプリのコード・データ（BRK を置けるところ）
    int depth;                  // このアプリの app_depth
    LineStart *ls;
    int nls;
    Breakpoint *bps;
    int nbps, capbps, next_num;
    Temp *temps;
    int ntemps, captemps;
    int mode;
    char last_cmd[64];
    int frame_sel;              // up・down で選んだフレーム
    const char *list_file;      // list の続き
    int list_line;
    int nvals;                  // print の $N
    uint64_t last_fn;           // 前に止まった関数（変われば、関数の名前も出す）
    volatile bool intr_req;     // Ctrl-C が押された（次のタイマー割り込みで止める）
    bool killed;                // quit で止めた
};

// 置いた BRK（番地と元の命令）。ほかのコアの BRK でも読むので、変える間はロック
typedef struct {
    uint64_t addr;
    uint32_t orig;      // 元の命令
} Inserted;

typedef struct {
    char *buf;
    size_t len, cap;
} Out;

typedef struct {
    uint64_t pc, fp;
} Frame;

// ---- 式（print）----

typedef struct {
    const char *t;          // 型の形
    const char *st;         // 構造体の表
    uint64_t addr;
    bool lval;
    uint8_t imm[16];
} Val;

typedef struct {
    const char *s;
    const char *err;
} Parser;

enum { R_STAY, R_RUN, R_QUIT };

// ---- debug.c ----
extern struct debug_state dbg;
void dbg_temp_add(uint64_t a, int kind, uint64_t fp);
void dbg_plan_next(uint64_t pc, uint64_t fp, bool step);

// ---- debug_brk.c ----
extern Inserted *dbg_ins;
extern int dbg_nins, dbg_capins;
extern uint32_t (*dbg_slot)[4];     // [コア]。実行できる塊に取る（debug.c の debug_session_begin）
extern uint64_t dbg_slot_pc[SMP_MAX_CORES];
bool dbg_readable(uint64_t a, uint64_t n);
bool dbg_mem_read(uint64_t a, void *buf, uint64_t n);
bool dbg_in_image(uint64_t a);
bool dbg_grow(void *p, int n, int *cap, size_t size);
void dbg_remove_all(void);
void dbg_apply(void);
bool dbg_orig_at(uint64_t a, uint32_t *out);
int64_t dbg_sext(uint64_t v, int bits);
void dbg_run_insn(struct trap_frame *f, uint64_t pc, uint32_t i);
void dbg_step_over(struct trap_frame *f);

// ---- debug_line.c ----
const DbgVar *dbg_global_table(SlimccImage *img, int want, int *n, const char **structs);
uint64_t dbg_fn_of(uint64_t a);
const char *dbg_fn_name(uint64_t a);
bool dbg_line_of(uint64_t a, const char **file, int *line);
void dbg_build_lines(void);
uint64_t dbg_fn_first_line(uint64_t fn);
const char *dbg_base_name(const char *p);
bool dbg_same_file(const char *a, const char *b);
extern char *dbg_src_text;
extern const char *dbg_src_name;
extern int dbg_src_nlines;
extern const char **dbg_src_lines;
bool dbg_load_source(const char *file);
void dbg_print_line(const char *file, int line);

// ---- debug_value.c ----
int64_t dbg_t_size(const char *t, const char *st);
bool dbg_find_member(const char *t, const char *st, const char *name, int64_t *off, const char **mt, int depth);
void dbg_show(Out *o, const char *t, const char *st, uint64_t addr, const uint8_t *imm, int depth);

// ---- debug_expr.c ----
extern size_t dbg_tpool_used;
void dbg_skip_ws(Parser *p);
bool dbg_parse_expr(Parser *p, Val *v);

// ---- debug_cmd.c ----
extern struct trap_frame *dbg_cur_f;
int dbg_frames(Frame *out, int max);
void dbg_print_where(const char *pre, uint64_t pc, bool exact);
int dbg_repl(bool stopped);
