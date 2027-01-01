// コード生成の全体の流れ（変数・関数を順に出力する）。中の構成は gen_int.h・ir_int.h

#include "ir_int.h"

// emit_text が作った関数ごとの出力。構文解析の途中（job_flush）に作られるので、
// エラーで中断したときは codegen_reset で解放する（ライブラリとして何度もコンパイルするため）
TLS static FuncObj *emitted;
TLS static bool in_emit_text;
TLS static bool in_static_data;     // 関数の static の変数を出している

#ifdef SLIMCC_LIBRARY
__attribute__((weak)) void slimcc_progress(void);   // 進み具合（cc/libslimcc.h。使う側が定義していなければ NULL）
#endif

// ラベルの番号は関数ごとに分ける（関数の番号 << LABEL_BITS から）
#define LABEL_BITS 24

static void emit_close(void) {
  FILE *f = output_file;
  output_file = NULL;
  in_emit_text = false;
  text_close(f);
}

void emit_text(Obj *fn) {
  gen_begin(fn);
  label_count = (int64_t)fn->gen_seq << LABEL_BITS;
  if (!debug_file_used) {
    debug_file_used = calloc(1, display_files.len * sizeof(bool));
    debug_file_id = malloc(display_files.len * sizeof(int));
  }
  fn->output = calloc(1, sizeof(FuncObj));
  fn->output->next = emitted;
  emitted = fn->output;
  output_file = text_open(&fn->output->buf, &fn->output->buflen);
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

    emit_close();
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
    in_static_data = true;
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
    in_static_data = false;
  }

  if (ext_refs->buckets)
    free(ext_refs->buckets);
  ext_refs = NULL;
  codegen_fn = NULL;

  emit_close();
}

// 作っている途中でやめる（手分けした間。gen_jobs.c）。作り直せない所（static の変数を出し始めた後）なら真
bool emit_abort(void) {
  capture_abort();
  ir_rec_abort();
  ir_free_all();
  if (in_emit_text) {
    fclose(output_file);
    in_emit_text = false;
  }
  output_file = NULL;
  codegen_fn = NULL;
  reg_analysis = false;     // 下見（出力を捨てる回）の途中で落ちたとき。残ると、次からの出力が欠ける
  tmp_stack.depth = 0;
  bool hard = in_static_data;
  in_static_data = false;
  return hard;
}

// 手伝うコアが作ったものを、頼んだコアへ渡す
FuncObj *emitted_take(void) {
  FuncObj *p = emitted;
  emitted = NULL;
  return p;
}

void emitted_give(FuncObj *p) {
  while (p) {
    FuncObj *next = p->next;
    p->next = emitted;
    emitted = p;
    p = next;
  }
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
  emit_abort();
  ir_pool_forget();
  ir_slot_reset();
  for (FuncObj *p = emitted; p; p = p->next)
    free(p->buf);
  emitted = NULL;
  job_reset();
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
  tmp_stack.capacity = 0;
  label_count = 1;
}

int codegen(Obj *prog, FILE *out) {
  output_file = out;
  label_count = (int64_t)(job_count() + 1) << LABEL_BITS;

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
