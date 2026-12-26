// 文を動かす: 流れを変える文（FOR・GOSUB・IF など）、エラーの扱い、文の振り分け
#include "basic.h"
#include <math.h>
#include <signal.h>
#include <time.h>

Line *cur_line;
Tok *ip;
jmp_buf top_jmp;
int err_code, err_line;
volatile int break_flag;
bool tracing;

For for_stack[FOR_MAX + 1];
Pos while_stack[FOR_MAX + 1];
Gosub *gosubs;
int nfor, nwhile, ngosub, gosub_cap;

Tok *stmt_ip;                       // 今の文の頭
static Pos cont;                    // CONT で続ける所（line が NULL ならない）
static int on_error;                // ON ERROR GOTO の行（0 はなし）
static bool in_handler;             // エラーの処理の中（RESUME まで）
static Pos resume;

static const char *const messages[] = {
    [E_NEXT] = "NEXT without FOR", [E_SYNTAX] = "Syntax error", [E_RETURN] = "RETURN without GOSUB",
    [E_DATA] = "Out of DATA", [E_ILLEGAL] = "Illegal function call", [E_OVERFLOW] = "Overflow",
    [E_MEMORY] = "Out of memory", [E_LINE] = "Undefined line number", [E_SUBSCRIPT] = "Subscript out of range",
    [E_DUPLICATE] = "Duplicate Definition", [E_DIV0] = "Division by zero", [E_DIRECT] = "Illegal direct",
    [E_TYPE] = "Type mismatch", [E_CONT] = "Can't continue", [E_FN] = "Undefined user function",
    [E_NORESUME] = "No RESUME", [E_RESUME] = "RESUME without error", [E_MISSING] = "Missing operand",
    [E_LINEBUF] = "Line buffer overflow", [E_FOR] = "FOR without NEXT", [E_WHILE] = "WHILE without WEND",
    [E_WEND] = "WEND without WHILE", [E_FILENO] = "Bad file number", [E_NOFILE] = "File not found",
    [E_OPENED] = "File already open", [E_PASTEND] = "Input past end", [E_FILENAME] = "Bad file name",
    [E_DIRECTFILE] = "Direct statement in file", [E_NOTOPEN] = "File not OPEN", [E_IO] = "Disk I/O error",
};

const char *err_text(int code)
{
    int n = sizeof(messages) / sizeof(*messages);
    return code > 0 && code < n && messages[code] ? messages[code] : "Unprintable error";
}

void err(int code) { longjmp(top_jmp, code); }
void stop_to_top(void) { longjmp(top_jmp, JMP_TOP); }

void poll_events(void)
{
    // Monocs のシグナルの関数は、アプリが待つところでだけ呼ばれる。計算し続けるプログラムも Ctrl-C で止まるように、
    // 届いているものをここで受ける（空の集合を止める = 何も変えない）
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_BLOCK, &none, NULL);
    if (break_flag)
        longjmp(top_jmp, JMP_BREAK);
    static int64_t shown;           // たまった表示は 30ms ごとに出す
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    int64_t now = ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
    if (now - shown >= 30) {
        shown = now;
        keys_poll();
        if (break_flag)
            longjmp(top_jmp, JMP_BREAK);
        show_flush(false);
        fflush(stdout);
    }
}

// ---- 位置を移す ----

static void go_line(Line *l)
{
    cur_line = l;
    ip = l->tok;
    if (tracing && l->no >= 0) {
        char buf[16];
        put_text(&screen, buf, sprintf(buf, "[%d]", l->no));
    }
}

static int line_number(void)
{
    if (ip->op != T_NUM)
        err(at_end() ? E_MISSING : E_SYNTAX);
    double d = ip++->d;
    if (d < 0 || d > 65529)
        err(E_SYNTAX);
    return (int)d;
}

static void go_to(int no) { go_line(need_line(no)); }

static Tok *line_end(void) { return &cur_line->tok[cur_line->ntok - 1]; }

Tok *skip_stmt(Tok *t)
{
    while (t->op != T_EOL && t->op != ':')
        t++;
    return t;
}

void reset_run(bool vars)
{
    nfor = nwhile = ngosub = 0;
    cont.line = NULL;
    if (vars) {
        on_error = 0;
        in_handler = false;
        close_files();
        clear_vars();
        play_reset();
        restore_data(-1);
    }
}

void run_program(int no)
{
    if (!nlines)
        stop_to_top();
    native_start();
    if (no >= 0)
        go_to(no);
    else
        go_line(lines[0]);
}

// ---- FOR・WHILE ----

// p から後ろで、組になる NEXT か WEND の次へ移す（open は FOR か WHILE）。繰り返しを 1 回もしないとき
bool find_loop_end(Pos *p, int open, int close)
{
    int depth = 1;
    Line *l = p->line;
    for (Tok *t = p->ip;; t++) {
        if (t->op == T_EOL) {
            if (l->no < 0 || l->idx + 1 >= nlines)
                return false;
            l = lines[l->idx + 1];
            t = l->tok - 1;
        } else if (t->op == open && (open == K_WHILE || (t[1].op == T_VAR && t[2].op == '='))) {
            depth++;                    // OPEN … FOR INPUT は数えない
        } else if (t->op == close) {
            for (;;) {                  // NEXT J,I は 2 つ分
                if (--depth == 0) {
                    *p = (Pos){l, t + 1 + (close == K_NEXT && t[1].op == T_VAR)};
                    return true;
                }
                if (close != K_NEXT || t[1].op != T_VAR || t[2].op != ',')
                    break;
                t += 2;
            }
        }
    }
}

static void skip_loop(int open, int close, int error)
{
    Pos p = {cur_line, ip};
    if (!find_loop_end(&p, open, close))
        err(error);
    cur_line = p.line;
    ip = p.ip;
}

int for_begin(For f)
{
    for (int i = 0; i < nfor; i++)      // 同じ変数の FOR に入り直したら、そこから内側を捨てる
        if (fors[i].var == f.var)
            nfor = i;
    if (f.step >= 0 ? *f.var > f.limit : *f.var < f.limit)
        return 1;
    if (nfor == FOR_MAX)
        return 2;
    double k = f.step >= 0 ? floor(f.limit) : ceil(f.limit);
    f.ilimit = k > 40000 ? 40000 : k < -40000 ? -40000 : (int)k;
    fors[nfor++] = f;
    return 0;
}

static void next_loops(void);

static void stmt_for(void)
{
    Ref r = parse_ref();
    if (r.type == VT_STR)
        err(E_TYPE);
    expect('=');
    double from = fit(r.type, expr_num());
    expect(K_TO);
    double limit = fit(r.type == VT_INT ? VT_SNG : r.type, expr_num());
    double step = accept(K_STEP) ? fit(r.type, expr_num()) : 1;
    if (!at_end())
        err(E_SYNTAX);
    *r.d = from;
    switch (for_begin((For){.var = r.d, .limit = limit, .step = step, .type = r.type, .line = cur_line, .ip = ip})) {
    case 1:
        skip_loop(K_FOR, K_NEXT, E_FOR);
        if (accept(','))
            next_loops();
        break;
    case 2: err(E_MEMORY);
    }
}

static void next_loops(void)
{
    do {
        if (!at_end()) {
            Ref r = parse_ref();
            int i = nfor - 1;
            while (i >= 0 && fors[i].var != r.d)
                i--;
            if (i < 0)
                err(E_NEXT);
            nfor = i + 1;
        }
        if (!nfor)
            err(E_NEXT);
        For *f = &fors[nfor - 1];
        double d = *f->var + f->step;
        if (f->type == VT_SNG)
            d = (float)d;
        bool done = f->step >= 0 ? d > f->limit : d < f->limit;
        if (f->type != VT_INT || (d >= -32768 && d <= 32767))
            *f->var = d;
        else if (!done)
            err(E_OVERFLOW);
        if (!done) {
            cur_line = f->line;
            ip = f->ip;
            return;
        }
        nfor--;
    } while (accept(','));
}

static void stmt_while(void)
{
    Pos at = {cur_line, stmt_ip};
    bool yes = expr_num() != 0;
    while (nwhile && whiles[nwhile - 1].ip == at.ip)
        nwhile--;
    if (!yes) {
        skip_loop(K_WHILE, K_WEND, E_WHILE);
        return;
    }
    if (nwhile == FOR_MAX)
        err(E_MEMORY);
    whiles[nwhile++] = at;
}

static void stmt_wend(void)
{
    if (!nwhile)
        err(E_WEND);
    Pos p = whiles[nwhile - 1];
    cur_line = p.line;
    ip = p.ip;
}

// ---- GOSUB・ON・IF ----

static void push_gosub(Tok *after)
{
    if (ngosub == GOSUB_MAX)
        err(E_MEMORY);
    if (ngosub == gosub_cap) {
        gosub_cap = gosub_cap ? gosub_cap * 2 : 64;
        gosub_cap = gosub_cap > GOSUB_MAX ? GOSUB_MAX : gosub_cap;
        gosubs = realloc(gosubs, gosub_cap * sizeof(*gosubs));
    }
    gosubs[ngosub++] = (Gosub){{cur_line, after}, nfor, nwhile};
}

static void stmt_return(void)
{
    if (!ngosub)
        err(E_RETURN);
    int no = at_end() ? -1 : line_number();
    Gosub g = gosubs[--ngosub];
    nfor = g.nfor < nfor ? g.nfor : nfor;
    nwhile = g.nwhile < nwhile ? g.nwhile : nwhile;
    if (no >= 0) {
        go_to(no);
    } else {
        cur_line = g.at.line;
        ip = g.at.ip;
    }
}

// 行へ移ったときは、もう次の文の頭にいる（呼んだ側は文の終わりを確かめない）
static void stmt_on(void)
{
    if (accept(K_ERROR)) {
        expect(K_GOTO);
        int no = line_number();
        if (no)
            need_line(no);
        on_error = no;
        if (!no && in_handler) {        // 処理の中の ON ERROR GOTO 0 は、もとのエラーとして止まる
            in_handler = false;
            err(err_code);
        }
        return;
    }
    int n = expr_range(0, 255), no = -1;
    bool sub = ip->op == K_GOSUB;
    if (!accept(K_GOSUB))
        expect(K_GOTO);
    do {
        int l = line_number();
        if (--n == 0)
            no = l;
    } while (accept(','));
    if (!at_end())
        err(E_SYNTAX);
    if (no < 0)
        return;
    if (sub)
        push_gosub(ip);
    go_to(no);
}

static void stmt_if(void)
{
    Value v = expr();
    if (v.type == VT_STR)
        err(E_TYPE);
    accept(',');
    if (ip->op != K_GOTO)
        expect(K_THEN);
    if (v.d == 0) {                     // 組になる ELSE へ。なければ行の終わりへ
        int depth = 0;
        for (;; ip++) {
            if (ip->op == T_EOL)
                return;
            if (ip->op == K_IF)
                depth++;
            else if (ip->op == K_ELSE && depth-- == 0)
                break;
        }
        ip++;
    }
    if (ip->op == T_NUM)
        go_to(line_number());
}

static void stmt_resume(void)
{
    if (!in_handler)
        err(E_RESUME);
    if (accept(K_NEXT)) {
        cur_line = resume.line;
        ip = skip_stmt(resume.ip);
    } else {
        int no = ip->op == T_NUM ? line_number() : 0;
        if (no) {
            go_to(no);
        } else {
            cur_line = resume.line;
            ip = resume.ip;
        }
    }
    in_handler = false;
}

static void stmt_run(void)
{
    if (ip->op == T_STR || ip->op == T_VAR) {
        char *name = strdup(expr_str()->s);
        load_program(name, false);
        free(name);
        run_program(-1);
        return;
    }
    int no = ip->op == T_NUM ? line_number() : -1;
    if (no >= 0)
        need_line(no);
    reset_run(true);
    run_program(no);
}

// ---- 振り分け ----

static void assign(void)
{
    Ref r = parse_ref();
    expect('=');
    store(r, expr());
}

void exec_simple(void)
{
    int op = ip->op;
    if (op != T_VAR)
        ip++;
    if (op == T_VAR || op == K_LET)
        assign();
    else if (op == K_PRINT)
        stmt_print();
    else if (!exec_other(op))
        err(E_SYNTAX);
    if (!at_end())
        err(E_SYNTAX);
}

// 文を続けて動かす。終わりは longjmp（stop_to_top・err）だけ
[[noreturn]] static void run(void)
{
    static int count;
    for (;;) {
        stmt_ip = ip;
        if (--count < 0) {
            count = 200;
            poll_events();
            if (cur_line->no >= 0)
                native_tick();
        }
        if (ip->entry && !tracing) {
            native_run();
            stmt_ip = ip;
        }
        if (ntemps)
            str_sweep();
        int op = ip->op;
        switch (op) {
        case T_EOL:
            if (cur_line->no < 0 || cur_line->idx + 1 >= nlines) {
                if (cur_line->no >= 0 && in_handler)
                    err(E_NORESUME);
                stop_to_top();
            }
            go_line(lines[cur_line->idx + 1]);
            continue;
        case ':': ip++; continue;
        case K_ELSE:                    // THEN の側を動かし終えた
        case K_REM: ip = line_end(); continue;
        case K_DATA: ip++; continue;
        case K_IF: ip++; stmt_if(); continue;
        case K_GOTO: ip++; go_to(line_number()); continue;
        case K_GOSUB: {
            ip++;
            int no = line_number();
            push_gosub(ip);
            go_to(no);
            continue;
        }
        case K_RETURN: ip++; stmt_return(); continue;
        case K_FOR: ip++; stmt_for(); break;
        case K_NEXT: ip++; next_loops(); break;
        case K_WHILE: ip++; stmt_while(); break;
        case K_WEND: ip++; stmt_wend(); continue;
        case K_ON: ip++; stmt_on(); continue;
        case K_RESUME: ip++; stmt_resume(); continue;
        case K_ERROR: ip++; err(expr_range(1, 255));
        case K_RUN: ip++; stmt_run(); continue;
        case K_END:
            ip++;
            if (cur_line->no >= 0) {
                close_files();
                cont = (Pos){cur_line, ip};
            }
            stop_to_top();
        case K_STOP:
            ip++;
            stmt_ip = ip;
            longjmp(top_jmp, JMP_BREAK);
        case K_CONT:
            if (!cont.line)
                err(E_CONT);
            cur_line = cont.line;
            ip = cont.ip;
            continue;
        default: exec_simple(); continue;
        }
        if (!at_end())
            err(E_SYNTAX);
    }
}

static bool in_use(const Line *l)
{
    for (int i = 0; i < nfor; i++)
        if (fors[i].line == l)
            return true;
    for (int i = 0; i < nwhile; i++)
        if (whiles[i].line == l)
            return true;
    for (int i = 0; i < ngosub; i++)
        if (gosubs[i].at.line == l)
            return true;
    return false;
}

static void report(const char *text)
{
    fresh_line();
    char buf[80];
    int n = cur_line->no >= 0 ? sprintf(buf, "%s in %d", text, cur_line->no) : sprintf(buf, "%s", text);
    put_text(&screen, buf, n);
    put_newline(&screen);
}

bool run_line(Line *l)
{
    go_line(l);
    stmt_ip = ip;
    int code = setjmp(top_jmp);
    if (code && code < JMP_BREAK) {
        str_sweep();
        bool program = cur_line->no >= 0;
        if (program && on_error && !in_handler) {
            err_code = code;
            err_line = cur_line->no;
            in_handler = true;
            resume = (Pos){cur_line, stmt_ip};
            go_to(on_error);
            code = 0;
        } else {
            report(err_text(code));
            err_code = code;
            err_line = program ? cur_line->no : 65535;
            if (program) {
                cont.line = NULL;
                in_handler = false;
            }
        }
    }
    if (!code)
        run();
    str_sweep();
    if (code == JMP_BREAK) {
        break_flag = 0;
        report("Break");
        if (cur_line->no >= 0)
            cont = (Pos){cur_line, stmt_ip};
    }
    if (!cont.line)
        reset_run(false);
    if (!in_use(l))
        free_line(l);
    return code >= JMP_BREAK;
}
