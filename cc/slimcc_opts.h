// オプション（options.c・main_opts.c）と、ドライバ（main.c）の関数。slimcc.h が読む（単独では使わない）
#pragma once

//
// main.c
//

typedef enum { STD_C89, STD_C94, STD_C99, STD_C11, STD_C17, STD_C23, STD_C2Y } StdVer;

// options.c
void set_std(bool is_iso, const char *arg);
int append_system_paths(StringArray *incl, StringArray *sys);

NORETURN void cleanup_exit(int status);
bool file_exists(const char *path);
bool in_sysincl_path(int idx);
bool ignore_missing_dep(const char *path, const char *filename, Token *tok);
void add_dep_file(const char *path, bool is_sys);
char *find_dir_w_file(const char *pattern);
void add_include_path(StringArray *arr, const char *s);

void run_assembler_gnustyle(StringArray *as_args, const char *input, const char *output);
void run_linker_gnustyle(StringArray *paths, StringArray *inputs, const char *output,
                         const char *ldso_path, const char *libpath,
                         const char *gcclibpath);

extern TLS char *argv0;
extern TLS StringArray include_paths;
extern TLS StringArray iquote_paths;
extern TLS StringArray display_files;
extern TLS bool opt_E;
extern TLS bool opt_dM;
extern TLS bool opt_P;
extern TLS int opt_fpic;
extern TLS int opt_fpie;
extern TLS bool opt_femulated_tls;
extern TLS int opt_fn_align;
extern TLS bool opt_use_plt;
extern TLS bool opt_fcommon;
extern TLS bool opt_optimize;
extern TLS bool opt_reuse_stack;
extern TLS bool opt_g;
extern TLS bool opt_func_sections;
extern TLS bool opt_openmp;
extern TLS int opt_fp_contract;
extern TLS bool opt_data_sections;
extern TLS bool opt_werror;
extern TLS const char *opt_visibility;
extern TLS bool opt_cc1_asm_pp;
extern TLS StdVer opt_std;
extern TLS bool is_iso_std;
extern TLS bool opt_fdefer_ts;
extern TLS bool opt_ir; // 中間表現（SSA）を使うコード生成（ir_*.c）。既定で真、-fno-slimcc-ir で偽
extern TLS bool opt_strict_aliasing; // 型による別名の判定（ir_*.c）。既定で真、-fno-strict-aliasing で偽
extern TLS bool opt_unroll; // ループの展開（ir_*.c）。既定で真、-fno-unroll-loops で偽
extern TLS bool opt_vectorize; // ループのベクトル化（ir_vec.c）。既定で真、-fno-tree-vectorize で偽
// -fopt-info（ir_report.c）: 何を知らせるか
enum { OI_OPTIMIZED = 1, OI_MISSED = 2, OI_VEC = 4, OI_LOOP = 8, OI_INLINE = 16 };
extern TLS int opt_info;
int slimcc_parse_opt_info(const char *arg);
extern TLS bool opt_fixits; // -fdiagnostics-parseable-fixits: 誤りの直し方を、プログラムが読める形でも出す（tok_diag.c）
extern TLS bool opt_sched; // 命令の並べ替え（sched_*.c）。既定で真、-fno-schedule-insns2 で偽
extern TLS bool opt_short_enums;
extern TLS bool opt_gnu_keywords;
extern TLS bool opt_gnu89_inline;
extern TLS bool opt_ms_anon_struct;
extern TLS bool opt_disable_visibility;
extern TLS bool opt_fake_always_inline;

extern TLS bool opt_pie;
extern TLS bool opt_nopie;
extern TLS bool opt_pthread;
extern TLS bool opt_r;
extern TLS bool opt_rdynamic;
extern TLS bool opt_static;
extern TLS bool opt_static_pie;
extern TLS bool opt_static_libgcc;
extern TLS bool opt_shared;
extern TLS bool opt_s;
extern TLS bool opt_nostartfiles;
extern TLS bool opt_nodefaultlibs;
extern TLS bool opt_nolibc;
extern TLS const char *default_ld;
extern TLS const char *default_as;
extern TLS const char *dumpmachine_str;
