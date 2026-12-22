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
// かけらで内蔵アセンブラに渡すため。cc/ir.inc）。-fno-slimcc-direct で今までどおり（文字列を一時ファイルに）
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

static bool set_bool(const char *p, bool val, const char *str, bool *opt) {
  if (!strcmp(p, str)) {
    *opt = val;
    return true;
  }
  return false;
}

static bool set_true(const char *p, const char *str, bool *opt) {
  return set_bool(p, true, str, opt);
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

int parse_args(int argc, char **argv, StringArray *input_args) {
  const char *opt_B = NULL;
  bool opt_nostdinc = false;
  bool has_gnu_keywords_option = false;
  int non_input_cnt = 0;

  StringArray libpaths = {0};
  StringArray isystem = {0};
  StringArray idirafter = {0};

  const char *arg;
  for (int i = 1; i < argc; i++) {
    if (*argv[i] == '\0')
      continue;

    if (*argv[i] != '-' || argv[i][1] == '\0') {
      strarray_push(input_args, argv[i]);
      continue;
    }

    if (!strcmp(argv[i], "-###")) {
      opt_verbose_noop = opt_verbose = true;
      continue;
    }

    if (!strcmp(argv[i], "-v") || !strcmp(argv[i], "--verbose")) {
      opt_verbose = true;
      continue;
    }

    if (!strcmp(argv[i], "--help")) {
      puts("slimcc [ -o <path> ] <file>");
      exit(0);
    }

    if (!strcmp(argv[i], "--version")) {
      version();
      exit(0);
    }

    if (!strcmp(argv[i], "-dumpmachine")) {
      if (!dumpmachine_str)
        error("'-dumpmachine' not configured");
      puts(dumpmachine_str);
      exit(0);
    }

    if (!strcmp(argv[i], "-print-search-dirs") ||
        !strcmp(argv[i], "--print-search-dirs")) {
      StringArray dirs = {0};
      platform_search_dirs(&dirs);
      printf("libraries: =");
      for (int i = 0; i < dirs.len; i++)
        printf("%s%s", dirs.data[i], (i + 1 != dirs.len) ? ":" : "\n");
      exit(0);
    }

    if (!strcmp(argv[i], "-hashmap-test")) {
      hashmap_test();
      exit(0);
    }

    if (take_arg_s(argv, &i, &arg, "-o")) {
      opt_o = arg;
      continue;
    }

    if (!strcmp(argv[i], "-S")) {
      opt_S = true;
      continue;
    }

    if (!strcmp(argv[i], "-fintegrated-as")) {
      opt_integrated_as = true;
      continue;
    }

    if (!strcmp(argv[i], "-fno-integrated-as")) {
      opt_integrated_as = false;
      continue;
    }

    if (!strcmp(argv[i], "-dump-internal-as")) {
      opt_dump_internal_as = true;
      continue;
    }

    if (!strcmp(argv[i], "-fsyntax-only")) {
      opt_S = opt_fsyntax_only = true;
      continue;
    }

    if (!strcmp(argv[i], "-c")) {
      opt_c = true;
      continue;
    }

    if (!strcmp(argv[i], "-E")) {
      opt_E = true;
      continue;
    }

    if (!strcmp(argv[i], "-P")) {
      opt_P = true;
      continue;
    }

    if (!strcmp(argv[i], "-dM")) {
      opt_dM = true;
      continue;
    }

    if (take_arg_s(argv, &i, &opt_B, "-B"))
      continue;

    if (take_arg_s(argv, &i, &arg, "-I")) {
      add_include_path(&include_paths, arg);
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-isystem")) {
      strarray_push(&isystem, arg);
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-idirafter")) {
      strarray_push(&idirafter, arg);
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-iquote")) {
      add_include_path(&iquote_paths, arg);
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-D")) {
      macrochange_push(&macrodefs, arg, true);
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-U")) {
      macrochange_push(&macrodefs, arg, false);
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-imacros")) {
      strarray_push(&opt_imacros, arg);
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-include")) {
      strarray_push(&opt_include, arg);
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-x")) {
      strarray_push(input_args, "-x");
      strarray_push(input_args, arg);
      non_input_cnt += 2;
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-L")) {
      strarray_push(&libpaths, arg);
      continue;
    }

    if (startswith(argv[i], &arg, "-Wa,")) {
      comma_arg(arg, &as_args);
      continue;
    }

    if (startswith(argv[i], &arg, "-Wl,")) {
      strarray_push(input_args, argv[i]);
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-l")) {
      strarray_push(input_args, format("-Wl,-l%s", arg));
      continue;
    }

    if (take_arg(argv, &i, &arg, "-Xlinker")) {
      strarray_push(input_args, format("-Wl,%s", arg));
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-z")) {
      strarray_push(input_args, format("-Wl,-z,%s", arg));
      continue;
    }

    if (!strcmp(argv[i], "-s")) {
      opt_s = true;
      continue;
    }

    if (!strcmp(argv[i], "-M")) {
      opt_M = true;
      continue;
    }

    if (!strcmp(argv[i], "-MM")) {
      opt_M = opt_MM = true;
      continue;
    }

    if (!strcmp(argv[i], "-MD")) {
      opt_MD = true;
      continue;
    }

    if (!strcmp(argv[i], "-MMD")) {
      opt_MD = opt_MM = true;
      continue;
    }

    if (startswith(argv[i], &arg, "-Wp,-MD,")) {
      opt_MD = true;
      opt_MF = arg;
      continue;
    }

    if (startswith(argv[i], &arg, "-Wp,-MMD,")) {
      opt_MD = opt_MM = true;
      opt_MF = arg;
      continue;
    }

    if (!strcmp(argv[i], "-MG")) {
      opt_MG = true;
      continue;
    }

    if (!strcmp(argv[i], "-MP")) {
      opt_MP = true;
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-MF")) {
      opt_MF = arg;
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-MT") || startswith(argv[i], &arg, "-Wp,-MT,")) {
      if (opt_MT == NULL)
        opt_MT = arg;
      else
        opt_MT = format("%s %s", opt_MT, arg);
      continue;
    }

    if (take_arg_s(argv, &i, &arg, "-MQ") || startswith(argv[i], &arg, "-Wp,-MQ,")) {
      if (opt_MT == NULL)
        opt_MT = quote_makefile(arg);
      else
        opt_MT = format("%s %s", opt_MT, quote_makefile(arg));
      continue;
    }

    if (startswith(argv[i], &arg, "-g")) {
      opt_g = strcmp(arg, "0");
      continue;
    }

    if (startswith(argv[i], &arg, "-O")) {
      switch (*arg) {
      case 's':
      case 'z': {
        opt_fn_align = 1;
        break;
      }
      case '2':
      case '3':
        if (opt_fn_align == 1)
          opt_fn_align = 16;
        break;
      }
      continue;
    }

    if (!strcmp(argv[i], "-ansi")) {
      set_std(true, "89");
      continue;
    }

    if (startswith(argv[i], &arg, "-std=") ||
        startswith(argv[i], &arg, "--std=") ||
        take_arg(argv, &i, &arg, "--std")) {
      if (startswith(arg, &arg, "c"))
        set_std(true, arg);
      else if (startswith(arg, &arg, "gnu"))
        set_std(false, arg);
      else if (startswith(arg, &arg, "iso9899:"))
        set_std_iso(arg);
      else
        error("unknown c standard");
      continue;
    }

    if (!strcmp(argv[i], "--tmpflagstdgnu2y")) {
      set_std(false, "29");
      continue;
    }

    if (startswith(argv[i], &arg, "-ffp-contract=")) {
      if (!strcmp(arg, "off"))
        opt_fp_contract = 0;
      else if (!strcmp(arg, "on") || !strcmp(arg, "fast"))
        opt_fp_contract = 1;
      else
        error("unknown -ffp-contract: %s", arg);
      continue;
    }

    if (startswith(argv[i], &arg, "-f")) {
      bool b = !startswith(arg, &arg, "no-");

      if (set_bool(arg, b, "common", &opt_fcommon) ||
          set_bool(arg, b, "plt", &opt_use_plt) ||
          set_bool(arg, b, "function-sections", &opt_func_sections) ||
          set_bool(arg, b, "openmp", &opt_openmp) ||
          set_bool(arg, b, "data-sections", &opt_data_sections) ||
          set_bool(arg, b, "emulated-tls", &opt_femulated_tls) ||
          set_bool(arg, b, "short-enums", &opt_short_enums) ||
          set_bool(arg, b, "gnu89-inline", &opt_gnu89_inline))
        continue;

      if (set_bool(arg, b, "ms-anon-struct", &opt_ms_anon_struct) ||
          set_bool(arg, b, "ms-anonymous-structs", &opt_ms_anon_struct))
        continue;

      if (!strcmp(arg, "asm") || !strcmp(arg, "gnu-keywords")) {
        opt_gnu_keywords = b;
        has_gnu_keywords_option = true;
        continue;
      }

      if (!strncmp(arg, "align-functions", 15)) {
        arg += 15;
        if (*arg == '\0') {
          opt_fn_align = b ? 16 : 1;
          continue;
        }
        if (b && *arg == '=') {
          char *end;
          if (!(opt_fn_align = strtoul(arg + 1, &end, 10)))
            opt_fn_align = 16;
          if (*end == '\0' && is_pow_of_two(opt_fn_align))
            continue;
        }
        error("unsupported form of '-falign-functions'");
      }

      if (!strcmp(arg, "pic")) {
        opt_fpic = 1 * b, opt_fpie = 0;
        continue;
      }
      if (!strcmp(arg, "PIC")) {
        opt_fpic = 2 * b, opt_fpie = 0;
        continue;
      }
      if (!strcmp(arg, "pie")) {
        opt_fpic = 0, opt_fpie = 1 * b;
        continue;
      }
      if (!strcmp(arg, "PIE")) {
        opt_fpic = 0, opt_fpie = 2 * b;
        continue;
      }

      // These options are ignored for now.
      // -fstrict-aliasing（既定）・-fno-strict-aliasing: 型による別名の判定（ir.inc の ir_may_alias）
      if (!strcmp(arg, "strict-aliasing")) {
        opt_strict_aliasing = b;
        continue;
      }
      if (!strcmp(arg, "strict-overflow") ||
          !strcmp(arg, "omit-frame-pointer"))
        continue;

      // -fslimcc-direct（既定）・-fno-slimcc-direct: -c で、中間表現の関数を文字列を経ずに内蔵アセンブラへ
      if (!strcmp(arg, "slimcc-direct")) {
        opt_slimcc_direct = b;
        continue;
      }
      // -fslimcc-ir（既定）・-fno-slimcc-ir: 中間表現（SSA）を使うコード生成
      if (!strcmp(arg, "slimcc-ir")) {
        opt_ir = b;
        continue;
      }
      // -fschedule-insns2（既定）・-fno-schedule-insns2: 命令の並べ替え（GCC と同じ名前。-fschedule-insns は受けるだけ）
      if (!strcmp(arg, "schedule-insns2")) {
        opt_sched = b;
        continue;
      }
      if (!strcmp(arg, "schedule-insns"))
        continue;
      // -funroll-loops（既定）・-fno-unroll-loops: ループの展開（ir.inc の ir_unroll_for）
      if (!strcmp(arg, "unroll-loops")) {
        opt_unroll = b;
        continue;
      }

      // -f only options
      if (b) {
        if (set_true(arg, "defer-ts", &opt_fdefer_ts))
          continue;

        if (set_bool(arg, false, "signed-char", &ty_pchar->is_unsigned) ||
            set_bool(arg, true, "unsigned-char", &ty_pchar->is_unsigned))
          continue;

        if (startswith(arg, &arg, "stack-reuse=")) {
          opt_reuse_stack = !strcmp(arg, "all");
          continue;
        }

        if (set_true(arg, "disable-visibility", &opt_disable_visibility))
          continue;
        if (set_true(arg, "fake-always-inline", &opt_fake_always_inline))
          continue;

        if (startswith(arg, &opt_visibility, "visibility=") ||
            startswith(arg, &opt_use_as, "use-as="))
          continue;

        if (startswith(arg, &arg, "use-ld=")) {
          if (!strcmp(arg, "lld")) {
            opt_use_ld = "ld.lld";
            continue;
          }
          opt_use_ld = arg;
          continue;
        }
      }
    }

    if (argv[i][0] == '-') {
      arg = (argv[i][1] == '-') ? &argv[i][2] : &argv[i][1];

      if (set_true(arg, "r", &opt_r) ||
          set_true(arg, "rdynamic", &opt_rdynamic) ||
          set_true(arg, "static", &opt_static) ||
          set_true(arg, "static-pie", &opt_static_pie) ||
          set_true(arg, "static-libgcc", &opt_static_libgcc) ||
          set_true(arg, "shared", &opt_shared) ||
          set_true(arg, "pie", &opt_pie) ||
          set_true(arg, "nopie", &opt_nopie) ||
          set_true(arg, "pthread", &opt_pthread) ||
          set_true(arg, "pipe", &opt_pipe))
        continue;

      if (!strcmp(arg, "no-pie")) {
        opt_pie = false;
        opt_nopie = true;
        continue;
      }
    }

    if (!strcmp(argv[i], "-nostdinc")) {
      opt_nostdinc = true;
      continue;
    }

    if (set_true(argv[i], "-nostartfiles", &opt_nostartfiles) ||
        set_true(argv[i], "-nodefaultlibs", &opt_nodefaultlibs) ||
        set_true(argv[i], "-nolibc", &opt_nolibc))
      continue;

    if (!strcmp(argv[i], "-nostdlib")) {
      opt_nostartfiles = opt_nodefaultlibs = true;
      continue;
    }

    if (set_bool(argv[i], true, "-Werror", &opt_werror) ||
        set_bool(argv[i], false, "-Wno-error", &opt_werror))
      continue;

    if (startswith(argv[i], &arg, "-W")) {
      if (strchr(arg, ','))
        error("unknown argument: %s", argv[i]);
      continue;
    }

    // These options are ignored for now.
    if (startswith(argv[i], &arg, "-march=") ||
        !strcmp(argv[i], "-fdollars-in-identifiers") ||
        !strcmp(argv[i], "-ffreestanding") ||
        !strcmp(argv[i], "-ffp-contract=off") ||
        !strcmp(argv[i], "-fno-builtin") ||
        !strcmp(argv[i], "-fno-fast-math") ||
        !strcmp(argv[i], "-fno-lto") ||
        !strcmp(argv[i], "-fno-unwind-tables") ||
        !strcmp(argv[i], "-fno-asynchronous-unwind-tables") ||
        !strcmp(argv[i], "-fno-delete-null-pointer-checks") ||
        !strcmp(argv[i], "-fno-exceptions") ||
        !strcmp(argv[i], "-fno-stack-protector") ||
        !strcmp(argv[i], "-fwrapv") ||
        !strcmp(argv[i], "-m64") ||
        !strcmp(argv[i], "-malign-double") ||
        !strcmp(argv[i], "-mfpmath=sse") ||
        !strcmp(argv[i], "-mno-red-zone") ||
        !strcmp(argv[i], "-pedantic") ||
        !strcmp(argv[i], "--pedantic") ||
        !strcmp(argv[i], "-pedantic-errors") ||
        !strcmp(argv[i], "--pedantic-errors") ||
        !strcmp(argv[i], "-w"))
      continue;

    error("unknown argument: %s", argv[i]);
  }

  if (!opt_E && opt_dM)
    error("option -dM without -E not supported");

  if (opt_MG && !opt_M)
    error("option -MG must be used with -M or -MM");

  if (opt_disable_visibility && opt_visibility)
    error("-fvisibility disabled with -fdisable-visibility");

  if (!has_gnu_keywords_option)
    opt_gnu_keywords = !is_iso_std;

  if (opt_B) {
    char *as_b = format("%s/%s", opt_B, default_as);
    char *ld_b = format("%s/%s", opt_B, default_ld);
    if (file_exists(as_b))
      default_as = as_b;
    if (file_exists(ld_b))
      default_ld = ld_b;
  }

  build_incl_paths(opt_B, opt_nostdinc, &isystem, &idirafter);

  build_ld_paths(opt_B, &libpaths);

  return input_args->len - non_input_cnt;
}
