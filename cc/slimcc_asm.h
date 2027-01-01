// コード生成（gen_*.c・ir_*.c）の入口と、内蔵アセンブラ（asm_*.c）。slimcc.h が読む（単独では使わない）
#pragma once

//
// codegen.c
//

int codegen(Obj *prog, FILE *out);
void codegen_reset(void);
void prepare_funcall(Node *node, Scope *scope);
void prepare_inline_asm(Node *node);
int64_t align_to(int64_t n, int64_t align);
bool va_arg_need_copy(Type *ty);
bool bitint_rtn_need_copy(size_t width);
void job_start(bool one);
extern TLS bool job_grouped;
void job_push(Obj *fn);
void job_note_call(Obj *caller, Node *callee, bool in_loop);
void job_end_decl(void);
bool job_pending(void);
void job_flush(void);
void job_finish(void);
void job_drop_helper(void);     // 手伝いの途中で落ちたコアが、次に使う前に
void gen_par_check(void);

//
// asm_*.c（内蔵アセンブラ。コード生成が出力する GNU as 形式のアセンブリを機械語にする）
//

// ELF の定数（asm_*.c と、ELF を書き出す側で使う。<elf.h> のない環境でもビルドできるように定義する）
#define ASM_SHT_PROGBITS 1
#define ASM_SHT_NOTE 7
#define ASM_SHT_NOBITS 8
#define ASM_SHT_INIT_ARRAY 14
#define ASM_SHT_FINI_ARRAY 15
#define ASM_SHT_PREINIT_ARRAY 16
#define ASM_SHF_WRITE 0x1
#define ASM_SHF_ALLOC 0x2
#define ASM_SHF_EXECINSTR 0x4
#define ASM_SHF_MERGE 0x10
#define ASM_SHF_STRINGS 0x20
#define ASM_SHF_GROUP 0x200
#define ASM_SHF_TLS 0x400
#define ASM_STB_LOCAL 0
#define ASM_STB_GLOBAL 1
#define ASM_STB_WEAK 2
#define ASM_STT_NOTYPE 0
#define ASM_STT_OBJECT 1
#define ASM_STT_FUNC 2
#define ASM_STT_TLS 6
#define ASM_STV_INTERNAL 1
#define ASM_STV_HIDDEN 2
#define ASM_STV_PROTECTED 3

typedef struct AsmSection AsmSection;

// 行の表（opt_line_info のとき。セクションの中の位置 offset から、次の項目の手前までが、ファイル file の line 行。
// 2026-12-03。落ちたときに「ファイル:行」を出す。Monocs の os/slimcc/run.c）
typedef struct {
  uint32_t offset;
  uint32_t file;    // AsmObj の lfiles の番号
  uint32_t line;
} AsmLine;

typedef struct {
  int64_t offset;
  int type;        // R_AARCH64_*
  const char *sym; // シンボル名。セクションの中の位置を指すときは、セクション名
  bool is_section; // sym がセクション名
  int64_t addend;
} AsmReloc;

struct AsmSection {
  char *name;
  uint32_t type;
  uint64_t flags;
  int64_t align;
  uint8_t *data;   // SHT_NOBITS では NULL
  int64_t size;
  int64_t cap;
  AsmReloc *rels;
  int32_t nrel;
  int32_t caprel;
  int32_t index;
  AsmLine *lines;
  int32_t nline;
  int32_t capline;
};

typedef struct {
  char *name;
  AsmSection *sect; // 未定義なら NULL
  int64_t value;
  int64_t size;
  uint8_t bind;
  uint8_t type;
  uint8_t vis;
  bool variant_pcs; // .variant_pcs（st_other の STO_AARCH64_VARIANT_PCS）
  bool bind_set;    // .globl/.weak/.local で指定された
  bool defined;
  bool is_common;
  bool referenced;
  int64_t common_align;
  char *equ;        // .set で別のシンボルと同じにしたとき、その名前
  bool rel_named;   // 名前で参照するリロケーションがある（resolve_fixups が付ける。asm_write_elf の .L。2026-11-27）
} AsmSymbol;

typedef struct {
  AsmSection **sects;
  int32_t nsect;
  int32_t capsect;
  AsmSymbol **syms;
  int32_t nsym;
  int32_t capsym;
  char **strs;      // asm_obj_load が作った、リロケーションの名前（セクション・シンボルの名前でないもの）
  int32_t nstr;
  bool named_marked; // resolve_fixups が rel_named を付けた（付けていない（asm_obj_load で読んだ）なら名前の表で決める）
  char **lfiles;    // 行の表のファイルの名前
  int32_t nlfile;
} AsmObj;

AsmObj *asm_assemble(const char *text, const char *filename);
void asm_release(void);
void asm_abort(void); // 誤りで asm_assemble の途中から抜けたとき、作りかけのものを捨てる
void asm_set_line_files(char **files, int n);   // 次の asm_assemble の行の表のファイルの名前（持ち主が移る）
void asm_dump(AsmObj *obj, FILE *out);
void asm_write_elf(AsmObj *obj, FILE *out);
void asm_free(AsmObj *obj);
// コンパイルした結果をファイルに書く・読む（Monocs のコンパイルのキャッシュ。形式は asm_save.c）
bool asm_obj_save(AsmObj *obj, FILE *out);
AsmObj *asm_obj_load(FILE *in);
AsmObj *asm_obj_load_mem(const void *p, size_t n);  // メモリの上の [p, p + n) から（asm_obj_load と同じ形）
