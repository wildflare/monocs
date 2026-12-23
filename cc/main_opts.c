// slimcc のコマンド: コマンドラインのオプション

#include "main_int.h"

StringArray opt_imacros;
StringArray opt_include;
bool opt_M;
bool opt_MM;
bool opt_MD;
bool opt_MG;
bool opt_MP;
bool opt_S;

// 構文解析と型検査までで止め、コードは生成しない（-S と同じ経路で、出力しない）
bool opt_fsyntax_only;

// 内蔵アセンブラの確認用: .s を内蔵アセンブラにかけ、結果を比較用の形式で標準出力に出す
bool opt_dump_internal_as;

// 内蔵アセンブラを使う（-fno-integrated-as で外部の as）。-g のときは外部の as を使う（行番号情報が未対応のため）
bool opt_integrated_as = true;
bool opt_c;
bool opt_verbose;
bool opt_verbose_noop;
bool opt_pipe;
bool nofork;
const char *opt_use_ld;
const char *opt_use_as;
const char *opt_MF;
const char *opt_MT;
const char *opt_o;
StringArray ld_paths;
static StringArray sysincl_paths;
StringArray as_args;
int incl_cnt;

// -c で内蔵アセンブラを使うとき、cc1（子のプロセス）が .o まで作る（中間表現の関数を、文字列を経ずに
// かけらで内蔵アセンブラに渡すため。cc/ir_*.c）。-fno-slimcc-direct で今までどおり（文字列を一時ファイルに）
bool opt_slimcc_direct = true;
bool cc1_make_obj;

#if defined(USE_ASAN)
__attribute__((visibility("default"))) const char *__asan_default_options(void) {
  return "detect_leaks=0:exitcode=2";
}
#endif
#if defined(USE_UBSAN)
__attribute__((visibility("default"))) const char *__ubsan_default_options(void) {
  return "print_stacktrace=1:exitcode=3";
}
#endif

bool startswith(const char *arg, const char **p, const char *str) {
  size_t len = strlen(str);
  if (!strncmp(arg, str, len)) {
    *p = arg + len;
    return true;
  }
  return false;
}

static bool take_arg(char **argv, int *i, const char **arg, const char *opt) {
  if (strcmp(argv[*i], opt))
    return false;
  *i += 1;
  if (argv[*i]) {
    *arg = argv[*i];
    return true;
  }
  fprintf(stderr, "missing argument to %s\n", opt);
  exit(1);
}

static bool take_arg_s(char **argv, int *i, const char **p, const char *str) {
  return take_arg(argv, i, p, str) || startswith(argv[*i], p, str);
}

void add_include_path(StringArray *arr, const char *path) {
  size_t orig_len = strlen(path);
  size_t len = orig_len;

  while (len > 1 && path[len - 1] == '/')
    len--;

  for (int i = 0; i < arr->len; i++) {
    const char *s2 = arr->data[i];
    if (!strncmp(s2, path, len) && s2[len] == '\0')
      return;
  }

  if (len != orig_len)
    path = strndup(path, len);

  strarray_push(arr, path);
}

FileType parse_opt_x(const char *s) {
  if (!strcmp(s, "c"))
    return FILE_C;
  if (!strcmp(s, "assembler"))
    return FILE_ASM;
  if (!strcmp(s, "assembler-with-cpp"))
    return FILE_PP_ASM;
  if (!strcmp(s, "none"))
    return FILE_NONE;
  error("<command line>: unknown argument for -x: %s", s);
}

static void set_std_iso(const char *arg) {
  char *end;
  int val = strtoul(arg, &end, 10);

  if (end != arg) {
    is_iso_std = true;

    switch (val) {
    case 1990:   opt_std = STD_C89; return;
    case 199409: opt_std = STD_C94; return;
    case 1999:   opt_std = STD_C99; return;
    case 2011:   opt_std = STD_C11; return;
    case 2017:
    case 2018:   opt_std = STD_C17; return;
    case 2024:   opt_std = STD_C23; return;
    }
  }
  error("unknown c standard");
}

char *quote_makefile(const char *s) {
  char *buf = calloc(1, strlen(s) * 2 + 1);

  for (int i = 0, j = 0; s[i]; i++) {
    switch (s[i]) {
    case '$':
      buf[j++] = '$';
      buf[j++] = '$';
      break;
    case '#':
      buf[j++] = '\\';
      buf[j++] = '#';
      break;
    case ' ':
    case '\t':
      for (int k = i - 1; k >= 0 && s[k] == '\\'; k--)
        buf[j++] = '\\';
      buf[j++] = '\\';
      buf[j++] = s[i];
      break;
    default: {
      buf[j++] = s[i];
      break;
    }
    }
  }
  return buf;
}

static void build_incl_paths(const char *opt_B, bool opt_nostdinc, StringArray *isystem,
                             StringArray *idirafter) {
  if (opt_B)
    add_include_path(&sysincl_paths, opt_B);

  for (int i = 0; i < isystem->len; i++)
    add_include_path(&sysincl_paths, isystem->data[i]);

  if (!opt_nostdinc)
    platform_stdinc_paths(&sysincl_paths);

  for (int i = 0; i < idirafter->len; i++)
    add_include_path(&sysincl_paths, idirafter->data[i]);

  incl_cnt = append_system_paths(&include_paths, &sysincl_paths);
}

static void build_ld_paths(const char *opt_B, StringArray *paths) {
  if (opt_B)
    strarray_push(&ld_paths, opt_B);

  for (int i = 0; i < paths->len; i++)
    strarray_push(&ld_paths, paths->data[i]);

  platform_search_dirs(&ld_paths);
}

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

// 表の中の name と同じなら、値を書いて true
static bool match_bool(const char *arg, const BoolOpt *tab, int n) {
  for (int i = 0; i < n; i++)
    if (!strcmp(arg, tab[i].name)) {
      *tab[i].opt = tab[i].val;
      return true;
    }
  return false;
}

static bool match_name(const char *arg, const char *const *tab, int n) {
  for (int i = 0; i < n; i++)
    if (!strcmp(arg, tab[i]))
      return true;
  return false;
}

#define COUNT(tab) ((int)(sizeof(tab) / sizeof((tab)[0])))

// 表示して終わるもの
static void parse_info_opt(const char *arg) {
  if (!strcmp(arg, "--help")) {
    puts("slimcc [ -o <path> ] <file>");
    exit(0);
  }
  if (!strcmp(arg, "--version")) {
    version();
    exit(0);
  }
  if (!strcmp(arg, "-dumpmachine")) {
    if (!dumpmachine_str)
      error("'-dumpmachine' not configured");
    puts(dumpmachine_str);
    exit(0);
  }
  if (!strcmp(arg, "-print-search-dirs") || !strcmp(arg, "--print-search-dirs")) {
    StringArray dirs = {0};
    platform_search_dirs(&dirs);
    printf("libraries: =");
    for (int i = 0; i < dirs.len; i++)
      printf("%s%s", dirs.data[i], (i + 1 != dirs.len) ? ":" : "\n");
    exit(0);
  }
  if (!strcmp(arg, "-hashmap-test")) {
    hashmap_test();
    exit(0);
  }
}

// 値のない、決まった名前のもの
static bool parse_simple_opt(ArgState *st, const char *arg) {
  static const BoolOpt tab[] = {
    {"-v", &opt_verbose, true},
    {"--verbose", &opt_verbose, true},
    {"-S", &opt_S, true},
    {"-c", &opt_c, true},
    {"-E", &opt_E, true},
    {"-P", &opt_P, true},
    {"-dM", &opt_dM, true},
    {"-s", &opt_s, true},
    {"-fintegrated-as", &opt_integrated_as, true},
    {"-fno-integrated-as", &opt_integrated_as, false},
    {"-dump-internal-as", &opt_dump_internal_as, true},
    {"-nostartfiles", &opt_nostartfiles, true},
    {"-nodefaultlibs", &opt_nodefaultlibs, true},
    {"-nolibc", &opt_nolibc, true},
    {"-Werror", &opt_werror, true},
    {"-Wno-error", &opt_werror, false},
  };
  if (match_bool(arg, tab, COUNT(tab)))
    return true;

  if (!strcmp(arg, "-###")) {
    opt_verbose_noop = opt_verbose = true;
    return true;
  }
  if (!strcmp(arg, "-fsyntax-only")) {
    opt_S = opt_fsyntax_only = true;
    return true;
  }
  if (!strcmp(arg, "-nostdinc")) {
    st->nostdinc = true;
    return true;
  }
  if (!strcmp(arg, "-nostdlib")) {
    opt_nostartfiles = opt_nodefaultlibs = true;
    return true;
  }
  return false;
}

// 前処理のもの（-I・-D など）
static bool parse_pp_opt(ArgState *st) {
  char **argv = st->argv;
  const char *arg;
  if (take_arg_s(argv, &st->i, &arg, "-I"))
    add_include_path(&include_paths, arg);
  else if (take_arg_s(argv, &st->i, &arg, "-isystem"))
    strarray_push(&st->isystem, arg);
  else if (take_arg_s(argv, &st->i, &arg, "-idirafter"))
    strarray_push(&st->idirafter, arg);
  else if (take_arg_s(argv, &st->i, &arg, "-iquote"))
    add_include_path(&iquote_paths, arg);
  else if (take_arg_s(argv, &st->i, &arg, "-D"))
    macrochange_push(&macrodefs, arg, true);
  else if (take_arg_s(argv, &st->i, &arg, "-U"))
    macrochange_push(&macrodefs, arg, false);
  else if (take_arg_s(argv, &st->i, &arg, "-imacros"))
    strarray_push(&opt_imacros, arg);
  else if (take_arg_s(argv, &st->i, &arg, "-include"))
    strarray_push(&opt_include, arg);
  else
    return false;
  return true;
}

// 入力と出力、アセンブラとリンカに渡すもの
static bool parse_file_opt(ArgState *st) {
  char **argv = st->argv;
  const char *arg;
  if (take_arg_s(argv, &st->i, &arg, "-o")) {
    opt_o = arg;
  } else if (take_arg_s(argv, &st->i, &arg, "-B")) {
    st->opt_B = arg;
  } else if (take_arg_s(argv, &st->i, &arg, "-x")) {
    strarray_push(st->input_args, "-x");
    strarray_push(st->input_args, arg);
    st->non_input_cnt += 2;
  } else if (take_arg_s(argv, &st->i, &arg, "-L")) {
    strarray_push(&st->libpaths, arg);
  } else if (startswith(argv[st->i], &arg, "-Wa,")) {
    comma_arg(arg, &as_args);
  } else if (startswith(argv[st->i], &arg, "-Wl,")) {
    strarray_push(st->input_args, argv[st->i]);
  } else if (take_arg_s(argv, &st->i, &arg, "-l")) {
    strarray_push(st->input_args, format("-Wl,-l%s", arg));
  } else if (take_arg(argv, &st->i, &arg, "-Xlinker")) {
    strarray_push(st->input_args, format("-Wl,%s", arg));
  } else if (take_arg_s(argv, &st->i, &arg, "-z")) {
    strarray_push(st->input_args, format("-Wl,-z,%s", arg));
  } else {
    return false;
  }
  return true;
}

static void add_dep_target(const char *name) {
  opt_MT = opt_MT ? format("%s %s", opt_MT, name) : name;
}

// 依存の出力（-M の仲間）
static bool parse_dep_opt(ArgState *st) {
  char **argv = st->argv;
  char *cur = argv[st->i];
  const char *arg;
  if (!strcmp(cur, "-M")) {
    opt_M = true;
  } else if (!strcmp(cur, "-MM")) {
    opt_M = opt_MM = true;
  } else if (!strcmp(cur, "-MD")) {
    opt_MD = true;
  } else if (!strcmp(cur, "-MMD")) {
    opt_MD = opt_MM = true;
  } else if (startswith(cur, &arg, "-Wp,-MD,")) {
    opt_MD = true;
    opt_MF = arg;
  } else if (startswith(cur, &arg, "-Wp,-MMD,")) {
    opt_MD = opt_MM = true;
    opt_MF = arg;
  } else if (!strcmp(cur, "-MG")) {
    opt_MG = true;
  } else if (!strcmp(cur, "-MP")) {
    opt_MP = true;
  } else if (take_arg_s(argv, &st->i, &arg, "-MF")) {
    opt_MF = arg;
  } else if (take_arg_s(argv, &st->i, &arg, "-MT") || startswith(cur, &arg, "-Wp,-MT,")) {
    add_dep_target(arg);
  } else if (take_arg_s(argv, &st->i, &arg, "-MQ") || startswith(cur, &arg, "-Wp,-MQ,")) {
    add_dep_target(quote_makefile(arg));
  } else {
    return false;
  }
  return true;
}

// 規格・デバッグ・最適化の段
static bool parse_std_opt(ArgState *st) {
  char *cur = st->argv[st->i];
  const char *arg;
  if (startswith(cur, &arg, "-g")) {
    opt_g = strcmp(arg, "0");
    return true;
  }
  if (startswith(cur, &arg, "-O")) {
    if (*arg == 's' || *arg == 'z')
      opt_fn_align = 1;
    else if ((*arg == '2' || *arg == '3') && opt_fn_align == 1)
      opt_fn_align = 16;
    return true;
  }
  if (!strcmp(cur, "-ansi")) {
    set_std(true, "89");
    return true;
  }
  if (!strcmp(cur, "--tmpflagstdgnu2y")) {
    set_std(false, "29");
    return true;
  }
  if (startswith(cur, &arg, "-std=") || startswith(cur, &arg, "--std=") ||
      take_arg(st->argv, &st->i, &arg, "--std")) {
    if (startswith(arg, &arg, "c"))
      set_std(true, arg);
    else if (startswith(arg, &arg, "gnu"))
      set_std(false, arg);
    else if (startswith(arg, &arg, "iso9899:"))
      set_std_iso(arg);
    else
      error("unknown c standard");
    return true;
  }
  if (startswith(cur, &arg, "-ffp-contract=")) {
    if (!strcmp(arg, "off"))
      opt_fp_contract = 0;
    else if (!strcmp(arg, "on") || !strcmp(arg, "fast"))
      opt_fp_contract = 1;
    else
      error("unknown -ffp-contract: %s", arg);
    return true;
  }
  return false;
}

// -falign-functions の「-f」の後ろ（arg は名前の後ろ）
static void parse_align_functions(const char *arg, bool on) {
  if (*arg == '\0') {
    opt_fn_align = on ? 16 : 1;
    return;
  }
  if (on && *arg == '=') {
    char *end;
    if (!(opt_fn_align = strtoul(arg + 1, &end, 10)))
      opt_fn_align = 16;
    if (*end == '\0' && is_pow_of_two(opt_fn_align))
      return;
  }
  error("unsupported form of '-falign-functions'");
}

// 「no-」を付けられないもの（arg は「-f」の後ろ）
static bool parse_f_only_opt(const char *arg) {
  if (!strcmp(arg, "signed-char") || !strcmp(arg, "unsigned-char")) {
    ty_pchar->is_unsigned = *arg == 'u';
    return true;
  }
  static const BoolOpt tab[] = {
    {"defer-ts", &opt_fdefer_ts, true},
    {"disable-visibility", &opt_disable_visibility, true},
    {"fake-always-inline", &opt_fake_always_inline, true},
  };
  if (match_bool(arg, tab, COUNT(tab)))
    return true;
  if (startswith(arg, &arg, "stack-reuse=")) {
    opt_reuse_stack = !strcmp(arg, "all");
    return true;
  }
  if (startswith(arg, &opt_visibility, "visibility=") || startswith(arg, &opt_use_as, "use-as="))
    return true;
  if (startswith(arg, &arg, "use-ld=")) {
    opt_use_ld = !strcmp(arg, "lld") ? "ld.lld" : arg;
    return true;
  }
  return false;
}

// -f… と -fno-…
static bool parse_f_opt(ArgState *st) {
  const char *arg;
  if (!startswith(st->argv[st->i], &arg, "-f"))
    return false;
  bool on = !startswith(arg, &arg, "no-");

  const BoolOpt tab[] = {
    {"common", &opt_fcommon, on},
    {"plt", &opt_use_plt, on},
    {"function-sections", &opt_func_sections, on},
    {"data-sections", &opt_data_sections, on},
    {"openmp", &opt_openmp, on},
    {"emulated-tls", &opt_femulated_tls, on},
    {"short-enums", &opt_short_enums, on},
    {"gnu89-inline", &opt_gnu89_inline, on},
    {"ms-anon-struct", &opt_ms_anon_struct, on},
    {"ms-anonymous-structs", &opt_ms_anon_struct, on},
    {"strict-aliasing", &opt_strict_aliasing, on},   // 型による別名の判定（ir_may_alias）
    {"slimcc-direct", &opt_slimcc_direct, on},       // -c で、中間表現の関数を文字列を経ずに内蔵アセンブラへ
    {"slimcc-ir", &opt_ir, on},                      // 中間表現（SSA）を使うコード生成
    {"schedule-insns2", &opt_sched, on},             // 命令の並べ替え（GCC と同じ名前）
    {"unroll-loops", &opt_unroll, on},               // ループの展開（ir_unroll_for）
    {"tree-vectorize", &opt_vectorize, on},          // ループのベクトル化（ir_vec.c。GCC と同じ名前）
  };
  if (match_bool(arg, tab, COUNT(tab)))
    return true;

  // 受けるだけのもの
  static const char *const ignored[] = {"strict-overflow", "omit-frame-pointer", "schedule-insns"};
  if (match_name(arg, ignored, COUNT(ignored)))
    return true;

  if (!strcmp(arg, "asm") || !strcmp(arg, "gnu-keywords")) {
    opt_gnu_keywords = on;
    st->has_gnu_keywords_option = true;
    return true;
  }
  if (startswith(arg, &arg, "align-functions")) {
    parse_align_functions(arg, on);
    return true;
  }
  if (!strcmp(arg, "pic") || !strcmp(arg, "PIC")) {
    opt_fpic = on ? (*arg == 'P' ? 2 : 1) : 0;
    opt_fpie = 0;
    return true;
  }
  if (!strcmp(arg, "pie") || !strcmp(arg, "PIE")) {
    opt_fpic = 0;
    opt_fpie = on ? (*arg == 'P' ? 2 : 1) : 0;
    return true;
  }
  return on && parse_f_only_opt(arg);
}

// つなぎ方のもの（「-」が 1 つでも 2 つでもよい）
static bool parse_link_opt(const char *cur) {
  static const BoolOpt tab[] = {
    {"r", &opt_r, true},
    {"rdynamic", &opt_rdynamic, true},
    {"static", &opt_static, true},
    {"static-pie", &opt_static_pie, true},
    {"static-libgcc", &opt_static_libgcc, true},
    {"shared", &opt_shared, true},
    {"pie", &opt_pie, true},
    {"nopie", &opt_nopie, true},
    {"pthread", &opt_pthread, true},
    {"pipe", &opt_pipe, true},
  };
  const char *arg = cur[1] == '-' ? cur + 2 : cur + 1;
  if (!strcmp(arg, "no-pie")) {
    opt_pie = false;
    opt_nopie = true;
    return true;
  }
  return match_bool(arg, tab, COUNT(tab));
}

// 受けるだけで、何もしないもの
static bool is_ignored_opt(const char *cur) {
  static const char *const tab[] = {
    "-fdollars-in-identifiers", "-ffreestanding", "-fno-builtin", "-fno-fast-math", "-fno-lto",
    "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", "-fno-delete-null-pointer-checks",
    "-fno-exceptions", "-fno-stack-protector", "-fwrapv", "-m64", "-malign-double", "-mfpmath=sse",
    "-mno-red-zone", "-pedantic", "--pedantic", "-pedantic-errors", "--pedantic-errors", "-w",
  };
  const char *arg;
  if (startswith(cur, &arg, "-W"))
    return !strchr(arg, ',');
  return startswith(cur, &arg, "-march=") || match_name(cur, tab, COUNT(tab));
}

// -B のフォルダに as・ld があれば、それを使う
static void use_tools_in(const char *dir) {
  char *as_b = format("%s/%s", dir, default_as);
  char *ld_b = format("%s/%s", dir, default_ld);
  if (file_exists(as_b))
    default_as = as_b;
  if (file_exists(ld_b))
    default_ld = ld_b;
}

int parse_args(int argc, char **argv, StringArray *input_args) {
  ArgState st = {.argv = argv, .input_args = input_args};

  for (st.i = 1; st.i < argc; st.i++) {
    char *cur = argv[st.i];
    if (*cur == '\0')
      continue;
    if (*cur != '-' || cur[1] == '\0') {
      strarray_push(input_args, cur);
      continue;
    }
    parse_info_opt(cur);
    if (parse_simple_opt(&st, cur) || parse_file_opt(&st) || parse_pp_opt(&st) || parse_dep_opt(&st) ||
        parse_std_opt(&st) || parse_f_opt(&st) || parse_link_opt(cur) || is_ignored_opt(cur))
      continue;
    error("unknown argument: %s", cur);
  }

  if (!opt_E && opt_dM)
    error("option -dM without -E not supported");
  if (opt_MG && !opt_M)
    error("option -MG must be used with -M or -MM");
  if (opt_disable_visibility && opt_visibility)
    error("-fvisibility disabled with -fdisable-visibility");
  if (!st.has_gnu_keywords_option)
    opt_gnu_keywords = !is_iso_std;

  if (st.opt_B)
    use_tools_in(st.opt_B);
  build_incl_paths(st.opt_B, st.nostdinc, &st.isystem, &st.idirafter);
  build_ld_paths(st.opt_B, &st.libpaths);

  return input_args->len - st.non_input_cnt;
}
