// コード生成の全体の流れ（変数・関数を順に出力する）。中の構成は gen_int.h・ir_int.h

#include "ir_int.h"

// 読み終えて、まだ作っていない関数（2027-01-01。docs/slimcc-compile-speed.md の 13）。構文木が GEN_BATCH を超えるか、ファイルを
// 読み終えたら、まとめて作る。前は 1 つ読むたびに作っていた。まとめるのは、いくつかのコアで分けるため: 作る間は読み進めないので、
// どのコアがいつ作っても、見える宣言は同じ。区切る所も構文木の量だけで決まり、出すコードは動かすたびに変わらない
#define GEN_BATCH (16 << 20)

typedef struct {
  Obj *fn;
  Arena arena;      // 構文木（cur が NULL なら、後ろの関数のものと一緒: OpenMP で切り出した関数）
} GenJob;

TLS static GenJob *jobs;
TLS static int njobs, capjobs;
TLS static size_t jobs_size;
TLS static bool one_by_one;     // 前と同じく、1 つ読むたびに作る（メモリが足りなかったときのやり直し。libslimcc.c）
TLS bool job_grouped;           // 2 つ以上をためた（1 つずつにすれば、使うメモリが減る）

// emit_text が作った関数ごとの出力。構文解析の途中（job_flush）に作られるので、
// エラーで中断したときは codegen_reset で解放する（ライブラリとして何度もコンパイルするため）
TLS static FuncObj **emitted;
TLS static int emitted_len, emitted_cap;
TLS static bool in_emit_text;

#ifdef SLIMCC_LIBRARY
__attribute__((weak)) void slimcc_progress(void);   // 進み具合（cc/libslimcc.h。使う側が定義していなければ NULL）
#endif

static void emit_text(Obj *fn) {
  if (emitted_len == emitted_cap) {
    emitted_cap = emitted_cap ? emitted_cap * 2 : 64;
    emitted = realloc(emitted, emitted_cap * sizeof(*emitted));
  }
  if (!debug_file_used) {
    debug_file_used = calloc(1, display_files.len * sizeof(bool));
    debug_file_id = malloc(display_files.len * sizeof(int));
  }
  fn->output = calloc(1, sizeof(FuncObj));
  emitted[emitted_len++] = fn->output;
  output_file = open_memstream(&fn->output->buf, &fn->output->buflen);
  in_emit_text = true;

  const char *fn_name = asm_name(fn);

  if (fn->is_ctor)
    emit_cdtor("init_array", fn->ctor_prior, fn_name);
  if (fn->is_dtor)
    emit_cdtor("fini_array", fn->dtor_prior, fn_name);

  emit_symbol(fn, fn_name);

  if (fn->section_name)
    Printftn(".section \"%s\",\"ax\",@progbits", fn->section_name);
  else if (opt_func_sections)
    Printftn(".section .text.\"%s\",\"ax\",@progbits", fn_name);
  else
    Printstn(".text");

  int fnalign = fn->alt_align ? fn->alt_align : opt_fn_align;
  Printftn(".balign %d", MAX(fnalign, 4));
  Printftn(".type \"%s\", @function", fn_name);
  Printfsn("\"%s\":", fn_name);

  if (opt_g)
    print_loc(fn->body->tok);

  if (fn->is_naked) {
    gen_stmt_naked(fn->body);

    Printftn(".size \"%s\", .-\"%s\"", fn_name, fn_name);

    fclose(output_file);
    output_file = NULL;
    in_emit_text = false;
    return;
  }

  ext_refs = &(HashMap){0};
  lm_file = -1;
  if (opt_debug_vars) {
    gen_fn_code(fn);    // run -g: 最適化しない。変数はすべてスタックに（reg_select をしない）
    emit_var_table(fn, fn_name);
  } else if (!ir_gen_fn(fn)) {
    reg_select(fn);
    gen_fn_code(fn);
  }
#ifdef SLIMCC_LIBRARY
  if (slimcc_progress)
    slimcc_progress();    // 進み具合（libslimcc.h）
#endif

  Printftn(".size \"%s\", .-\"%s\"", fn_name, fn_name);

  {
    Obj head = {.next = fn->static_lvars};
    bool has_change;
    do {
      has_change = false;
      Obj *cur = &head;
      for (Obj *var = head.next; var; var = var->next) {
        if (var->is_live || var->is_used) {
          emit_data(var);
          has_change = true;
          continue;
        }
        cur = cur->next = var;
      }
      cur->next = NULL;
    } while (has_change);
  }

  if (ext_refs->buckets)
    free(ext_refs->buckets);
  ext_refs = NULL;
  codegen_fn = NULL;

  fclose(output_file);
  output_file = NULL;
  in_emit_text = false;
}

void job_start(bool one) {
  one_by_one = one;
  job_grouped = false;
}

// 読み終えた関数を、作る一覧に足す
void job_push(Obj *fn) {
  if (njobs == capjobs) {
    capjobs = capjobs ? capjobs * 2 : 64;
    jobs = realloc(jobs, capjobs * sizeof(*jobs));
  }
  jobs[njobs++] = (GenJob){.fn = fn};
  job_grouped |= njobs > 1;
}

// 宣言を 1 つ読み終えた: その中に関数があれば、構文木（ast_arena）を作るまで残す。なければ捨てる
void job_end_decl(void) {
  if (!njobs || jobs[njobs - 1].arena.cur) {
    arena_off(&ast_arena);
    return;
  }
  jobs[njobs - 1].arena = ast_arena;
  jobs_size += arena_size(&ast_arena);
  ast_arena.cur = NULL;
  if (one_by_one || jobs_size > GEN_BATCH)
    job_flush();
}

bool job_pending(void) {
  return njobs;
}

// 一覧の関数を、読んだ順に作る
void job_flush(void) {
  for (int i = 0; i < njobs; i++) {
    int k = i;
    while (!jobs[k].arena.cur)
      k++;
    ast_arena = jobs[k].arena;    // 作る間に足す節は、その関数の構文木の続きに
    emit_text(jobs[i].fn);
    if (k == i)
      arena_off(&ast_arena);
    else
      jobs[k].arena = ast_arena;
  }
  ast_arena.cur = NULL;
  njobs = 0;
  jobs_size = 0;
}

// 関数呼び出しの引数の置き場所を決める（gen_funcall と同じ規則で）。
// スタックで渡す引数は呼び出し時の sp からの位置に、それ以外は局所変数として置く
void prepare_funcall(Node *node, Scope *scope) {
  calling_convention(node->call.args, &(int){0}, &(int){0});

  if (scope->has_alloca) {
    Obj head = {0};
    Obj *cur = &head;
    for (Obj *var = node->call.args; var; var = var->param_next) {
      cur = cur->param_next = new_lvar(var->ty);
      cur->arg_expr = var->arg_expr;

      if (var->is_zero_sized_arg) {
        cur->is_zero_sized_arg = true;
        var->arg_expr = new_node(ND_NULL_EXPR, cur->arg_expr->tok);
      } else {
        var->arg_expr = new_var_node(cur, cur->arg_expr->tok);
      }
      add_type(var->arg_expr);
    }
    node->call.alloca_args = head.param_next;
  }

  for (Obj *var = node->call.args; var; var = var->param_next) {
    var->kind = OBJ_LOCAL;
    if (var->pass_by_stack) {
      var->ofs = var->stack_offset;
      var->ptr = "sp";
      continue;
    }
    if (var->is_zero_sized_arg)
      continue;
    var->next = scope->locals;
    scope->locals = var;
  }
}

static void peep_redunt_jmp(char *p) {
  while ((p = strstr(p, "\n\tb "))) {
    char *write_p = p;
    char *name_p = p + 4;
    p = strchr(name_p, '\n');
    size_t write_len = p - write_p;
    size_t name_len = p - name_p;

    while (*p == '\n') {
      char *name_p2 = p + 1;
      size_t ins_len = strcspn(name_p2, ":;#\n");
      if (name_p2[ins_len] != ':')
        break;
      p = name_p2 + ins_len + 1;
      if (ins_len == name_len && !memcmp(name_p2, name_p, name_len)) {
        memset(write_p, ' ', write_len);
        break;
      }
    }
  }
}

static void mark_live(Obj *var) {
  if (var->is_live)
    return;
  var->is_live = true;

  if (!var->is_definition) {
    if (var->alias_name) {
      Obj *alias = get_symbol_var(var->alias_name);
      if (alias && alias->is_definition)
        mark_live(alias);
    }
    return;
  }

  if (var->ty->kind == TY_FUNC) {
    for (int i = 0; i < var->output->ref_cnt; i++)
      mark_live(var->output->refs[i]);
  } else {
    for (Relocation *rel = var->rel; rel; rel = rel->next)
      if (rel->var)
        mark_live(rel->var);
  }
}

void codegen_reset(void) {
  // 中間表現の確保（関数 1 つ分）。関数の途中でエラー・中断で抜けると残り、ir_bump がゾーンの捨てた塊を指したままになる。
  // 使い回しの塊もゾーンのものなので忘れる（Linux 用のドライバでは解放せずに残る。1 回のコンパイルで終わるため）
  ir_rec_abort();
  ir_free_all();
  ir_pool_forget();
  ir_slot_reset();
  if (in_emit_text) {
    fclose(output_file);
    in_emit_text = false;
  }
  output_file = NULL;
  for (int i = 0; i < emitted_len; i++)
    free(emitted[i]->buf);
  free(emitted);
  free(jobs);
  jobs = NULL;
  njobs = capjobs = 0;
  jobs_size = 0;
  emitted = NULL;
  emitted_len = emitted_cap = 0;
  free(bitint_fn_map.buckets);
  bitint_fn_map = (HashMap){0};
  free(debug_file_used);
  free(debug_file_id);
  debug_file_used = NULL;
  debug_file_id = NULL;
  free(debug_files.data);
  debug_files = (StringArray){0};
  free(tmp_stack.data);
  tmp_stack.data = NULL;
  tmp_stack.capacity = tmp_stack.depth = 0;
  codegen_fn = NULL;
  reg_analysis = false;     // 下見（出力を捨てる回）の途中で落ちたとき。残ると、次からの出力が欠ける
  label_count = 1;
}

int codegen(Obj *prog, FILE *out) {
  output_file = out;

  if (opt_g)
    for (int i = 0; i < debug_files.len; i++)
      Printftn(".file %d \"%s\"", i + 1, debug_files.data[i]);

  for (Obj *var = prog; var; var = var->next) {
    if (var->is_definition && var->ty->kind == TY_FUNC && !var->is_static && !var->export_fn) {
      if (var->is_always_inline && opt_fake_always_inline) {
        var->is_static = true;
        char *p = ((FuncObj *)var->output)->buf;
        if ((p = strstr(p, ".globl ")))
          memcpy(p, ".local", 6);
        continue;
      }
      var->is_definition = false;
      free(((FuncObj *)var->output)->buf);
      ((FuncObj *)var->output)->buf = NULL;
      var->output = NULL;
      continue;
    }
    if (var->alias_name)
      var->is_definition = false;
  }

  for (Obj *var = prog; var; var = var->next)
    if ((!var->is_static || var->is_used) && (var->is_definition || var->alias_name))
      mark_live(var);

  for (Obj *var = prog; var; var = var->next) {
    if (!var->is_definition) {
      if (var->is_live && (var->alias_name || var->visibility || var->is_weak))
        emit_symbol2(var, asm_name(var), var->visibility);
      continue;
    }
    if (var->ty->kind == TY_ASM) {
      Printfsn("%s", var->asm_name);
      continue;
    }
    if (var->ty->kind != TY_ARRAY && var->ty->size < 0)
      error("object \'%s\' has incomplete type", gen_symbol(var));
    if (!var->is_live)
      continue;
    if (var->ty->kind == TY_FUNC) {
      FuncObj *fn = var->output;
      peep_redunt_jmp(fn->buf);
      fwrite(fn->buf, 1, fn->buflen, out);
      continue;
    }
    emit_data(var);
    continue;
  }
  if (opt_debug_vars)
    emit_global_var_table(prog);
  Printstn(".section  .note.GNU-stack,\"\",@progbits");

  // 関数ごとの出力（open_memstream のバッファ）は codegen_reset で解放する
  return 0;
}
