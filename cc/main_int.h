// Linux で動くコマンド slimcc（main*.c）の中だけの宣言
//
//   main.c       入力のファイルごとの流れ、1 つのファイルのコンパイル（cc1）、依存の出力（-M）
//   main_opts.c  コマンドラインのオプション
//   main_fopt.c  -f で始まるオプション
//   main_run.c   ファイルと子のプロセス、アセンブラ
//   main_link.c  リンカ（ld）を呼ぶ
#pragma once

#include "slimcc.h"
#include <glob.h>
#include <libgen.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef enum {
  FILE_NONE = 0,
  FILE_C,
  FILE_ASM,
  FILE_PP_ASM,
  FILE_LDARG,
} FileType;

// オプションを読んでいる間の状態
typedef struct {
  char **argv;
  int i;                     // 今の引数（値を別の引数で取るオプションは進める）
  StringArray *input_args;   // 入力のファイルと、並びの順が大切なもの（-l・-x など）
  int non_input_cnt;         // input_args のうち、入力でないものの数
  const char *opt_B;
  bool nostdinc;
  bool has_gnu_keywords_option;
  StringArray libpaths, isystem, idirafter;
} ArgState;

typedef struct {
  const char *name;
  bool *opt;
  bool val;
} BoolOpt;

#define COUNT(tab) ((int)(sizeof(tab) / sizeof((tab)[0])))

// main_opts.c
bool match_bool(const char *arg, const BoolOpt *tab, int n);
bool match_name(const char *arg, const char *const *tab, int n);
extern StringArray opt_imacros;
extern StringArray opt_include;
extern bool opt_M;
extern bool opt_MM;
extern bool opt_MD;
extern bool opt_MG;
extern bool opt_MP;
extern bool opt_S;
extern bool opt_fsyntax_only;
extern bool opt_dump_internal_as;
extern bool opt_integrated_as;
extern bool opt_c;
extern bool opt_verbose;
extern bool opt_verbose_noop;
extern bool opt_pipe;
extern bool nofork;
extern const char *opt_use_ld;
extern const char *opt_use_as;
extern const char *opt_MF;
extern const char *opt_MT;
extern const char *opt_o;
extern StringArray ld_paths;
extern StringArray as_args;
extern int incl_cnt;
extern bool opt_slimcc_direct;
extern bool cc1_make_obj;
bool startswith(const char *arg, const char **p, const char *str);
FileType parse_opt_x(const char *s);
char *quote_makefile(const char *s);
int parse_args(int argc, char **argv, StringArray *input_args);

// main_fopt.c
bool parse_f_opt(ArgState *st);

// main_run.c
FILE *open_file(const char *path);
char *create_tmpfile(void);
void run_subprocess(const char **argv);
void run_cc1(const char *input, const char *output, bool is_asm_pp);
void run_cc1_as(const char *input, const char *output, bool is_asm_pp);
char *read_whole_file(const char *path);

// main.c
void cc1(const char *input, const char *output, bool is_asm_pp);

static inline void version(void) {
  puts("slimcc version 0.0");
}

static inline void comma_arg(const char *arg, StringArray *arr) {
  arg = strtok(strdup(arg), ",");
  while (arg) {
    strarray_push(arr, arg);
    arg = strtok(NULL, ",");
  }
}

static inline void close_file(FILE *file) {
  if (file == stdout)
    fflush(file);
  else
    fclose(file);
}

// Replace file extension
static inline const char *replace_extn(const char *tmpl, const char *extn) {
  char *filename = basename(strdup(tmpl));
  char *dot = strrchr(filename, '.');
  if (dot)
    *dot = '\0';
  return format("%s%s", filename, extn);
}
