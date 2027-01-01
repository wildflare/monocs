// slimcc のコマンド: -f で始まるオプション

#include "main_int.h"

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
bool parse_f_opt(ArgState *st) {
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

  if (slimcc_parse_opt_info(st->argv[st->i])) {
    opt_info = slimcc_parse_opt_info(st->argv[st->i]);
    return true;
  }
  if (!strcmp(arg, "diagnostics-parseable-fixits")) {
    opt_fixits = on;
    return true;
  }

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
