// 流れを変えない文: DIM・READ・DEF FN・SWAP、プログラムの出し入れなど
#include "basic.h"
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

// ---- DATA・READ ----

static int data_line;               // 次に探す行（lines の番号）
static Tok *data_tok;               // 行の中の次の字句（NULL なら行の頭から）
static const char *data_ptr;        // 読みかけの DATA の中の位置（NULL なら次の DATA を探す）

void restore_data(int no)
{
    data_line = no < 0 ? 0 : need_line(no)->idx;
    data_tok = NULL;
    data_ptr = NULL;
}

// 次の値を切り出す。引用符の中はそのまま、ほかは前後の空白を除く
static Str *next_data(bool *quoted)
{
    while (!data_ptr) {
        if (data_line >= nlines)
            err(E_DATA);
        Tok *t = data_tok ? data_tok : lines[data_line]->tok;
        while (t->op != T_EOL && t->op != K_DATA)
            t++;
        if (t->op == K_DATA) {
            data_ptr = t->s->s;
            data_tok = t + 1;
        } else {
            data_line++;
            data_tok = NULL;
        }
    }
    const char *p = data_ptr + strspn(data_ptr, " \t"), *e;
    *quoted = *p == '"';
    if (*quoted) {
        e = strchr(++p, '"');
        e = e ? e : p + strlen(p);
        data_ptr = strchr(e, ',');
    } else {
        e = data_ptr = strchr(p, ',');
        e = e ? e : p + strlen(p);
        while (e > p && e[-1] == ' ')
            e--;
    }
    data_ptr = data_ptr ? data_ptr + 1 : NULL;
    return str_new(p, e - p);
}

void read_data(void)
{
    do {
        Ref r = parse_ref();
        bool quoted;
        Str *s = next_data(&quoted);
        if (r.type == VT_STR) {
            store(r, str(s));
            continue;
        }
        const char *end;
        int type;
        double d = parse_number(s->s, &end, &type);
        if (quoted || (*end && s->len))
            err(E_SYNTAX);
        store(r, num(d, type));
    } while (accept(','));
}

// ---- DEF FN ----

static void stmt_def(void)
{
    if (ip->op != T_FN)
        err(E_SYNTAX);
    if (cur_line->no < 0)
        err(E_DIRECT);
    Name *n = ip->n;
    int type = var_type(n, ip->type);
    ip++;
    Func f = {.line = cur_line};
    if (accept('(')) {
        do {
            if (ip->op != T_VAR || f.np == 8)
                err(E_SYNTAX);
            f.p[f.np++] = (Param){ip->n, var_type(ip->n, ip->type)};
            ip++;
        } while (accept(','));
        expect(')');
    }
    expect('=');
    f.body = ip;
    if (!n->fn[type])
        n->fn[type] = malloc(sizeof(Func));
    *n->fn[type] = f;
    ip = skip_stmt(ip);
}

// 仮引数の変数に値を入れて式を計算し、元に戻す
Value call_fn(Name *n, int type)
{
    static int depth;
    Func *f = n->fn[type];
    if (!f)
        err(E_FN);
    Value arg[8];
    if (f->np) {
        expect('(');
        for (int i = 0; i < f->np; i++) {
            if (i)
                expect(',');
            arg[i] = expr();
            if ((arg[i].type == VT_STR) != (f->p[i].type == VT_STR))
                err(E_TYPE);
            if (arg[i].type != VT_STR)
                arg[i].d = fit(f->p[i].type, arg[i].d);
        }
        expect(')');
    }
    if (depth > 100) {              // 自分を呼び続けている
        depth = 0;
        err(E_MEMORY);
    }
    union { double d; Str *s; } old[8];
    for (int i = 0; i < f->np; i++) {
        int t = f->p[i].type;
        Name *v = f->p[i].n;
        if (t == VT_STR) {
            old[i].s = v->v[t].s;
            arg[i].s->refs++;
            v->v[t].s = arg[i].s;
        } else {
            old[i].d = v->v[t].d;
            v->v[t].d = arg[i].d;
        }
    }
    Tok *back = ip;
    ip = f->body;
    // 本体で誤りが起きても、仮引数を元に戻してから知らせる
    jmp_buf save;
    memcpy(&save, &top_jmp, sizeof(save));
    Value r = {0};
    volatile int code = setjmp(top_jmp);
    if (!code) {
        depth++;
        r = expr();
        depth--;
        if (!at_end())
            code = E_SYNTAX;
    } else {
        depth = 0;
    }
    memcpy(&top_jmp, &save, sizeof(save));
    for (int i = f->np - 1; i >= 0; i--) {
        int t = f->p[i].type;
        if (t == VT_STR) {
            str_later(f->p[i].n->v[t].s);
            f->p[i].n->v[t].s = old[i].s;
        } else {
            f->p[i].n->v[t].d = old[i].d;
        }
    }
    if (code)
        longjmp(top_jmp, code);
    ip = back;
    if ((r.type == VT_STR) != (type == VT_STR))
        err(E_TYPE);
    return type == VT_STR ? r : num(fit(type, r.d), type);
}

// ---- 小さな文 ----

static void stmt_dim(void)
{
    do {
        if (ip->op != T_VAR)
            err(E_SYNTAX);
        Name *n = ip->n;
        int type = var_type(n, ip->type), upper[8], nd = 0;
        ip++;
        expect('(');
        do {
            if (nd == 8)
                err(E_SUBSCRIPT);
            upper[nd++] = expr_range(0, 32767);
        } while (accept(','));
        expect(')');
        dim_array(n, type, nd, upper);
    } while (accept(','));
}

static void stmt_erase(void)
{
    do {
        if (ip->op != T_VAR)
            err(E_SYNTAX);
        int type = var_type(ip->n, ip->type);
        if (!ip->n->arr[type])
            err(E_ILLEGAL);
        erase_array(ip++->n, type);
    } while (accept(','));
}

static void stmt_deftype(int type)      // DEFINT A-Z,X
{
    do {
        if (ip->op != T_VAR || ip->n->s[1])
            err(E_SYNTAX);
        int from = ip++->n->s[0], to = from;
        if (accept('-')) {
            if (ip->op != T_VAR || ip->n->s[1])
                err(E_SYNTAX);
            to = ip++->n->s[0];
        }
        set_deftype(from, to, type);
    } while (accept(','));
}

static void stmt_swap(void)
{
    Ref a = parse_ref();
    expect(',');
    Ref b = parse_ref();
    if (a.type != b.type)
        err(E_TYPE);
    if (a.type == VT_STR) {
        Str *t = *a.s;
        *a.s = *b.s;
        *b.s = t;
    } else {
        double t = *a.d;
        *a.d = *b.d;
        *b.d = t;
    }
}

static void stmt_mid(void)              // MID$(A$,n[,m])=B$: 長さは変えない
{
    expect('(');
    Ref r = parse_ref();
    if (r.type != VT_STR)
        err(E_TYPE);
    expect(',');
    int from = expr_range(1, 32767) - 1, n = accept(',') ? expr_range(0, 32767) : 32767;
    expect(')');
    expect('=');
    Str *b = expr_str(), *a = *r.s;
    if (!a || from >= a->chars)
        err(E_ILLEGAL);
    n = n > b->chars ? b->chars : n;
    n = n > a->chars - from ? a->chars - from : n;
    int head = str_offset(a, from), tail = str_offset(a, from + n), mid = str_offset(b, n);
    Str *s = str_alloc(head + mid + a->len - tail);
    memcpy(s->s, a->s, head);
    memcpy(s->s + head, b->s, mid);
    memcpy(s->s + head + mid, a->s + tail, a->len - tail);
    store(r, str(str_done(s)));
}

static void stmt_randomize(void)
{
    if (at_end()) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        seed_random(ts.tv_sec + ts.tv_nsec / 1e9);
    } else {
        seed_random(expr_num());
    }
}

// ---- プログラムとファイル ----

static int opt_line(int def)
{
    if (ip->op != T_NUM)
        return def;
    double d = ip++->d;
    if (d < 0 || d > 65529)
        err(E_SYNTAX);
    return (int)d;
}

static void line_range(int *from, int *to)      // 100、100-、-200、100-200
{
    bool one = ip->op == T_NUM;
    *from = opt_line(0);
    *to = accept('-') ? opt_line(65529) : one ? *from : 65529;
}

static void stmt_list(void)
{
    int from, to;
    line_range(&from, &to);
    fresh_line();
    list_lines(&screen, from, to);
}

static void stmt_delete(void)
{
    int from, to;
    if (at_end())
        err(E_MISSING);
    line_range(&from, &to);
    if (find_line(from) == find_line(to + 1))
        err(E_LINE);
    delete_lines(from, to);
    reset_run(true);
    stop_to_top();
}

static void stmt_renum(void)
{
    int new_no = opt_line(10), old_no = accept(',') ? opt_line(0) : 0, step = accept(',') ? opt_line(10) : 10;
    renum(new_no, old_no, step);
    reset_run(true);
    stop_to_top();
}

// 空の行か Ctrl-C まで、番号を付けながら打つ
static void stmt_auto(void)
{
    int no = opt_line(10), step = accept(',') ? opt_line(10) : 10;
    reset_run(true);
    char prompt[16], buf[1024];
    for (; no <= 65529 && step > 0; no += step) {
        sprintf(prompt, "%d ", no);
        int i = find_line(no);
        const char *old = i < nlines && lines[i]->no == no ? lines[i]->text : NULL;
        if (read_line(prompt, buf, sizeof(buf), old, false) <= 0)
            break;
        enter_line(no, buf);
    }
    break_flag = 0;
    stop_to_top();
}

// 行を出して、その場で直す
static void stmt_edit(void)
{
    char src[1100], buf[1024], *end;
    Line *l = need_line(opt_line(-1));
    snprintf(src, sizeof(src), "%d %s", l->no, l->text);
    if (read_line("", buf, sizeof(buf), src, true) > 0) {
        long no = strtol(buf, &end, 10);
        if (end == buf || no < 0 || no > 65529)
            err(E_SYNTAX);
        reset_run(true);
        end += *end == ' ';
        enter_line((int)no, end);
    }
    stop_to_top();
}

static void stmt_files(void)
{
    const char *dir = at_end() ? "." : expr_str()->s;
    struct dirent **e;
    int n = scandir(dir, &e, NULL, alphasort);
    if (n < 0)
        err(E_NOFILE);
    fresh_line();
    for (int i = 0; i < n; i++) {
        char path[600];
        struct stat st;
        const char *name = e[i]->d_name;
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        if (*name != '.' && stat(path, &st) == 0) {
            bool d = S_ISDIR(st.st_mode);
            int w = text_width(name, strlen(name)) + d;
            if (screen.col && screen.col + (w < 19 ? 20 : w + 1) > 80)
                put_newline(&screen);
            put_text(&screen, name, strlen(name));
            if (d)
                put_text(&screen, "/", 1);
            put_pad(&screen, (screen.col / 20 + 1) * 20);
        }
        free(e[i]);
    }
    free(e);
    fresh_line();
}

static char *file_arg(void)     // 文が終わっても残る写し（次の呼び出しまで）
{
    static char *name[2];
    static int k;
    k ^= 1;
    free(name[k]);
    return name[k] = strdup(expr_str()->s);
}

static void need_ok(int r) { if (r) err(E_NOFILE); }

static void option_base_stmt(void)
{
    if (ip->op != T_VAR || strcmp(ip->n->s, "BASE"))
        err(E_SYNTAX);
    ip++;
    set_option_base(expr_range(0, 1));
}

bool exec_other(int op)
{
    switch (op) {
    case K_DIM: stmt_dim(); break;
    case K_READ: read_data(); break;
    case K_RESTORE: restore_data(opt_line(-1)); break;
    case K_DEF: stmt_def(); break;
    case K_DEFINT: stmt_deftype(VT_INT); break;
    case K_DEFSNG: stmt_deftype(VT_SNG); break;
    case K_DEFDBL: stmt_deftype(VT_DBL); break;
    case K_DEFSTR: stmt_deftype(VT_STR); break;
    case K_ERASE: stmt_erase(); break;
    case K_SWAP: stmt_swap(); break;
    case F_MID: stmt_mid(); break;
    case K_RANDOMIZE: stmt_randomize(); break;
    case K_OPTION: option_base_stmt(); break;
    case K_CLEAR: ip = skip_stmt(ip); reset_run(true); break;
    case K_TRON: tracing = true; break;
    case K_TROFF: tracing = false; break;
    case K_WRITE: stmt_write(); break;
    case K_INPUT: stmt_input(); break;
    case K_LINE: accept(K_INPUT) ? stmt_line_input() : stmt_line(); break;
    case K_PSET: case K_PRESET: stmt_pset(op == K_PSET); break;
    case K_CIRCLE: stmt_circle(); break;
    case K_PAINT: stmt_paint(); break;
    case K_GET: stmt_get(); break;
    case K_PUT: stmt_put(); break;
    case K_SCREEN: stmt_screen(); break;
    case K_OPEN: stmt_open(); break;
    case K_CLOSE: stmt_close(); break;
    case K_CLS: stmt_cls(); break;
    case K_LOCATE: stmt_locate(); break;
    case K_COLOR: stmt_color(); break;
    case K_BEEP: put_text(&screen, "\a", 1); break;
    case K_PLAY: stmt_play(); break;
    case K_CONSOLE: case K_WIDTH: ip = skip_stmt(ip); break;     // 端末では意味がないので読み捨てる
    case F_GPIO: stmt_gpio(); break;
    case K_SLEEP: stmt_sleep(); break;
    case K_LIST: stmt_list(); break;
    case K_DELETE: stmt_delete(); break;
    case K_RENUM: stmt_renum(); break;
    case K_AUTO: stmt_auto(); break;
    case K_EDIT: stmt_edit(); break;
    case K_NEW: new_program(); stop_to_top();
    case K_LOAD: load_program(file_arg(), false); stop_to_top();
    case K_MERGE: load_program(file_arg(), true); stop_to_top();
    case K_SAVE: save_program(file_arg()); break;
    case K_FILES: stmt_files(); break;
    case K_KILL: need_ok(unlink(file_arg())); break;
    case K_CHDIR: need_ok(chdir(file_arg())); break;
    case K_NAME: {
        char *from = file_arg();
        expect(K_AS);
        need_ok(rename(from, file_arg()));
        break;
    }
    case K_SHELL: {
        const char *cmd = at_end() ? "sh" : file_arg();
        fresh_line();
        show_flush(true);
        fflush(stdout);
        term_cooked();
        system(cmd);
        show_unknown();
        break_flag = 0;
        break;
    }
    case K_SYSTEM:
        close_files();
        term_exit();
        exit(0);
    default: return false;
    }
    return true;
}
