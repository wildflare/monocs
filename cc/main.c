// slimcc のコマンド: 入力のファイルごとの流れ、1 つのファイルのコンパイル（cc1）、依存の出力（-M。中の構成は main_int.h）

#include "main_int.h"

static StringArray dep_files;

bool in_sysincl_path(int idx) {
  return idx >= incl_cnt;
}

bool ignore_missing_dep(const char *path, const char *filename, Token *tok) {
  if (!path) {
    if (opt_MG) {
      add_dep_file(filename, false);
      return true;
    }
    if (tok)
      error_tok(tok, "'%s' file not found", filename);
    error("`%s` file not found", filename);
  }
  return false;
}

void add_dep_file(const char *path, bool is_sys) {
  if (opt_M || opt_MD) {
    if (is_sys && opt_MM)
      return;

    static HashMap map;
    HashEntry *ent = hashmap_get_or_insert(&map, path, strlen(path));
    if (ent->val)
      return;
    ent->val = (void *)1;
    strarray_push(&dep_files, path);
  }
}

static const char *skip_dot_slash(const char *p) {
  if (*p == '.' && p[1] == '/') {
    for (p += 2; *p == '/';)
      p++;
  }
  return p;
}

static const char *print_dep_outpath(const char *input) {
  if (opt_MF)
    return opt_MF;
  if (opt_MD)
    return replace_extn(opt_o ? opt_o : input, ".d");
  return opt_o ? opt_o : "-";
}

static void print_dependencies(const char *input, FILE *out) {
  if (opt_MT)
    fprintf(out, "%s:", opt_MT);
  else
    fprintf(out, "%s:", quote_makefile(replace_extn(input, ".o")));

  for (int i = 0; i < dep_files.len; i++)
    fprintf(out, " \\\n  %s", skip_dot_slash(dep_files.data[i]));

  fputc('\n', out);

  if (opt_MP)
    for (int i = 1; i < dep_files.len; i++)
      fprintf(out, "%s:\n", quote_makefile(skip_dot_slash(dep_files.data[i])));
}

void cc1(const char *input, const char *output, bool is_asm_pp) {
  if (is_asm_pp)
    opt_E = opt_cc1_asm_pp = true;

  arena_on(&cc1_arena);
  arena_on(&pp_arena);

  init_macros();
  platform_init_cc1();
  define_cli_macros(is_asm_pp);

  FILE *out = open_file(output);

  Token *tok = preprocess(input, &opt_include, &opt_imacros);

  if (opt_M) {
    print_dependencies(input, out);

    close_file(out);
    arena_off(&pp_arena);
    arena_off(&cc1_arena);
    return;
  }

  if (opt_MD) {
    FILE *out2 = open_file(print_dep_outpath(input));

    print_dependencies(input, out2);

    close_file(out2);
  }

  if (opt_E) {
    if (opt_dM)
      dump_defines(out);
    else
      print_tokens(tok, out);

    close_file(out);
    arena_off(&pp_arena);
    arena_off(&cc1_arena);
    return;
  }

  tok = prepare_parse(tok);

  arena_off(&pp_arena);

  // 関数は構文解析の中で出力されるので、その前に決める
  opt_direct = cc1_make_obj && !opt_fsyntax_only;
  Obj *prog = parse(tok);

  if (cc1_make_obj && !opt_fsyntax_only) {
    // .o まで作る（アセンブリの文字列はメモリに置き、中間表現の関数はかけらで渡す）
    close_file(out);
    char *buf;
    size_t len;
    FILE *mem = open_memstream(&buf, &len);
    codegen(prog, mem);
    fclose(mem);
    arena_off(&cc1_arena);
    AsmObj *obj = asm_assemble(buf, input);
    slimcc_frag_free_all();
    FILE *of = open_file(output);
    asm_write_elf(obj, of);
    close_file(of);
    free(buf);
    return;
  }

  if (!opt_fsyntax_only)
    codegen(prog, out);

  close_file(out);
  arena_off(&cc1_arena);
}

static FileType get_file_type(const char *filename) {
  const char *p = strrchr(filename, '.');
  if (p && p[1] && !p[2]) {
    switch (p[1]) {
    case 'c':
    case 'i': return FILE_C;
    case 's': return FILE_ASM;
    case 'S': return FILE_PP_ASM;
    case 'h':
      if (opt_E)
        return FILE_C;
      error("pch not supported");
    }
  }
  if (!strcmp(filename, "-")) {
    if (opt_E)
      return FILE_C;
    error("-E or -x required when input is from standard input");
  }
  return FILE_LDARG;
}

int main(int argc, char **argv) {
  argv0 = argv[0];
  platform_init_driver();

  StringArray input_args = {0};
  int input_cnt = parse_args(argc, argv, &input_args);

  if (opt_verbose)
    version();

  if (!input_cnt) {
    if (opt_verbose)
      exit(0);
    error("no input files");
  }

  if (opt_dump_internal_as) {
    for (int i = 0; i < input_args.len; i++) {
      const char *path = input_args.data[i];
      char *buf = read_whole_file(path);
      asm_dump(asm_assemble(buf, path), stdout);
      free(buf);
    }
    exit(0);
  }

  if (input_cnt == 1 && (opt_M || opt_E || opt_S))
    nofork = true;

  StringArray ld_args = {0};
  FileType opt_x = FILE_NONE;
  for (int i = 0; i < input_args.len; i++) {
    const char *input = input_args.data[i];

    if (!strcmp(input, "-x")) {
      opt_x = parse_opt_x(input_args.data[++i]);
      continue;
    }

    const char *arg;
    if (startswith(input, &arg, "-Wl,")) {
      if (opt_M || opt_E || opt_S || opt_c)
        continue;
      comma_arg(arg, &ld_args);
      continue;
    }

    FileType type = opt_x ? opt_x : get_file_type(input);

    if (type == FILE_LDARG) {
      if (opt_M || opt_E || opt_S || opt_c) {
        if (!file_exists(input)) {
          fprintf(stderr, "linker input file '%s' not found\n", input);
          cleanup_exit(1);
        }
        continue;
      }
      strarray_push(&ld_args, input);
      continue;
    }

    if (type == FILE_ASM) {
      if (opt_M || opt_E || opt_S)
        continue;

      if (opt_c) {
        run_assembler(&as_args, input, opt_o ? opt_o : replace_extn(input, ".o"));
        continue;
      }
      char *tmp = create_tmpfile();
      run_assembler(&as_args, input, tmp);
      strarray_push(&ld_args, tmp);
      continue;
    }

    if (type == FILE_PP_ASM) {
      if (opt_M) {
        run_cc1(input, print_dep_outpath(input), true);
        continue;
      }
      if (opt_E || opt_S) {
        run_cc1(input, (opt_o ? opt_o : "-"), true);
        continue;
      }
      if (opt_c) {
        run_cc1_as(input, (opt_o ? opt_o : replace_extn(input, ".o")), true);
        continue;
      }
      char *tmp = create_tmpfile();
      run_cc1_as(input, tmp, true);
      strarray_push(&ld_args, tmp);
      continue;
    }

    if (opt_M) {
      run_cc1(input, print_dep_outpath(input), false);
      continue;
    }
    if (opt_E) {
      run_cc1(input, (opt_o ? opt_o : "-"), false);
      continue;
    }
    if (opt_fsyntax_only) {
      run_cc1(input, "/dev/null", false);
      continue;
    }
    if (opt_S) {
      run_cc1(input, (opt_o ? opt_o : replace_extn(input, ".s")), false);
      continue;
    }
    if (opt_c) {
      run_cc1_as(input, (opt_o ? opt_o : replace_extn(input, ".o")), false);
      continue;
    }
    char *tmp = create_tmpfile();
    run_cc1_as(input, tmp, false);
    strarray_push(&ld_args, tmp);
    continue;
  }

  if (ld_args.len)
    run_linker(&ld_paths, &ld_args, opt_o ? opt_o : "a.out");

  cleanup_exit(0);
}
