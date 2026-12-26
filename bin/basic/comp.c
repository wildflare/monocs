// プログラムを C に直す: 文を順にたどって 1 つずつ C にし、前後（変数の宣言など）を付ける。流れを変える文は cflow.c
#include "comp.h"
#include <stdarg.h>
#include <stddef.h>

Place *places, *entries;
int nplaces, nentries;
Part *parts;
int nparts;
uint8_t cdeftype[26];
Tok *cp;
int cur_id;
bool made_string;
At at;

static Part *part;                  // 今の部分

static jmp_buf bad;
static int ntemp;
static bool runtime_ready;

void cannot(void) { longjmp(bad, 1); }

// ---- 文字列をためる ----

typedef struct { char *s; size_t n, cap; } Text;

static void text_vadd(Text *t, const char *format, va_list ap)
{
    for (;;) {
        va_list ap2;
        va_copy(ap2, ap);
        size_t room = t->cap - t->n;
        size_t k = vsnprintf(t->s ? t->s + t->n : NULL, room, format, ap2);
        va_end(ap2);
        if (k < room) {
            t->n += k;
            return;
        }
        t->cap = (t->cap + k) * 2 + 256;
        t->s = realloc(t->s, t->cap);
    }
}

static void text_add(Text *t, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    text_vadd(t, format, ap);
    va_end(ap);
}

static Text stmt;                   // 今の文

void out(const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    text_vadd(&stmt, format, ap);
    va_end(ap);
}

int new_temp(void) { return ++ntemp; }
int last_temp(void) { return ntemp; }

void need_runtime(void)
{
    if (!runtime_ready)
        out("cnt-=20;FLUSH rt_at(%d);", cur_id);
    runtime_ready = true;
}

void sweep(void)
{
    if (made_string)
        out("rt_sweep();");
    made_string = false;
}

bool c_at_end(void) { return cp->op == T_EOL || cp->op == ':' || cp->op == K_ELSE || cp->op == K_REM; }

// ---- 変数 ----

typedef struct { Name *n; uint8_t type, nd; bool array, modified; } Slot;
static Slot *slots;
static int nslots;

int cvar_type(const Name *n, int type) { return type == VT_DEFAULT ? cdeftype[n->s[0] - 'A'] : type; }

int name_slot(Name *n, int type, bool array, int nd)
{
    for (int i = part->slot; i < nslots; i++)
        if (slots[i].n == n && slots[i].type == type && slots[i].array == array && slots[i].nd == nd)
            return i;
    if (nslots % 64 == 0)
        slots = realloc(slots, (nslots + 64) * sizeof(*slots));
    slots[nslots] = (Slot){.n = n, .type = type, .array = array, .nd = nd};
    return nslots++;
}

void set_modified(Name *n, int type) { slots[name_slot(n, type, false, 0)].modified = true; }

static const char *const local_type[] = {"int", "float", "double"};

static bool is_local(const Slot *s) { return !s->array && s->type != VT_STR; }

// プログラムの中の DEFINT などを、書いてある順にすべて当てはめる。動かすときの型がこれと違う間は入らない（native_run）
static void collect_deftypes(void)
{
    memset(cdeftype, VT_SNG, sizeof(cdeftype));
    for (int i = 0; i < nlines; i++) {
        for (Tok *t = lines[i]->tok; t->op != T_EOL; t++) {
            int type = t->op == K_DEFINT ? VT_INT : t->op == K_DEFSNG ? VT_SNG : t->op == K_DEFDBL ? VT_DBL : t->op == K_DEFSTR ? VT_STR : -1;
            if (type < 0)
                continue;
            while (t[1].op == T_VAR) {
                int from = (++t)->n->s[0], to = from;
                if (t[1].op == '-' && t[2].op == T_VAR)
                    to = (t += 2)->n->s[0];
                for (int c = from; c <= to; c++)
                    cdeftype[c - 'A'] = type;
                if (t[1].op == ',')
                    t++;
            }
        }
    }
}

Tok *find_def(Name *n, int type)
{
    Tok *found = NULL;
    for (int i = 0; i < nlines; i++)
        for (Tok *t = lines[i]->tok; t->op != T_EOL; t++)
            if (t[0].op == K_DEF && t[1].op == T_FN && t[1].n == n && cvar_type(n, t[1].type) == type) {
                if (found)
                    cannot();
                found = t + 2;
            }
    if (!found)
        cannot();
    return found;
}

// ---- 場所 ----

At at_tok(const Line *l, const Tok *t) { return (At){l->idx, t - l->tok}; }

int place(At p)
{
    if (nplaces % 256 == 0)
        places = realloc(places, (nplaces + 256) * sizeof(*places));
    places[nplaces] = (Place){lines[p.li], &lines[p.li]->tok[p.ti]};
    return nplaces++;
}

int entry(At p)
{
    Tok *t = &lines[p.li]->tok[p.ti];
    for (int i = 0; i < nentries; i++)
        if (entries[i].tok == t)
            return i + 1;
    if (nentries % 64 == 0)
        entries = realloc(entries, (nentries + 64) * sizeof(*entries));
    entries[nentries] = (Place){lines[p.li], t};
    return ++nentries;
}

static uint8_t **used;              // 行と字句ごとの印: 飛んでくる所

static At settle_at(At p)           // 何もしない所は飛ばす
{
    while (p.li < nlines) {
        int op = lines[p.li]->tok[p.ti].op;
        if (op == ':' || op == K_DATA)
            p.ti++;
        else if (op == T_EOL || op == K_REM || op == K_ELSE)
            p = (At){p.li + 1, 0};
        else
            break;
    }
    return p;
}

void jump(At p)
{
    p = settle_at(p);
    if (p.li >= nlines) {
        out("goto END;");
    } else if (p.li < part->first || p.li >= part->end) {
        out("BAIL(-%d);", entry(p));
    } else {
        used[p.li][p.ti] = 1;
        out("goto P%d_%d;", p.li, p.ti);
    }
}

void poll_at(At to)
{
    out("if(--cnt<0){FLUSH rt_poll(%d);cnt=4000;}", place(to));
}

// ---- 文 ----

static void assign(void)
{
    Name *n = cp->n;
    Lval v = c_lvalue();
    c_expect('=');
    Opd o = c_expr();
    char s[240];
    to_type(&o, v.type, s, sizeof(s));
    if (v.type == VT_STR) {
        out("rt_set(&%s,%s);", v.s, s);
        made_string = false;        // rt_set が一緒に捨てる
        return;
    }
    out("%s=%s;", v.s, s);
    if (v.local)
        set_modified(n, v.type);
}

static void swap(void)
{
    Name *n = cp->n;
    Lval a = c_lvalue();
    c_expect(',');
    Name *m = cp->n;
    Lval b = c_lvalue();
    if (a.type != b.type)
        cannot();
    int t = new_temp();
    out("%s t%d=%s;%s=%s;%s=t%d;", a.type == VT_STR ? "void*" : "double", t, a.s, a.s, b.s, b.s, t);
    if (a.local && a.type != VT_STR)
        set_modified(n, a.type);
    if (b.local && b.type != VT_STR)
        set_modified(m, b.type);
}

static void pset(bool set)
{
    c_expect('(');
    Opd x = settle(as_int16(c_expr_num()));
    c_expect(',');
    Opd y = settle(as_int16(c_expr_num()));
    c_expect(')');
    Opd c = {.s = "-1"};
    if (!set)
        strcpy(c.s, "-2");
    if (c_accept(','))
        c = in_range(c_expr_num(), 0, 15);
    out("cnt-=4;rt_pset(%s,%s,%s);", x.s, y.s, c.s);
}

// 流れを変えない文か。直せなければ、この場でインタプリタの文を呼ぶ
static bool is_simple(int op)
{
    switch (op) {
    case T_VAR: case K_LET: case K_PRINT: case K_READ: case K_RESTORE: case K_DEF: case K_DIM: case K_ERASE: case K_SWAP: case F_MID:
    case K_RANDOMIZE: case K_OPTION: case K_WRITE: case K_INPUT: case K_LINE: case K_PSET: case K_PRESET: case K_CIRCLE:
    case K_PAINT: case K_GET: case K_PUT: case K_SCREEN: case K_OPEN: case K_CLOSE: case K_CLS: case K_LOCATE: case K_COLOR:
    case K_BEEP: case K_PLAY: case K_CONSOLE: case K_WIDTH: case F_GPIO: case K_SLEEP: case K_FILES: case K_KILL: case K_CHDIR: case K_NAME:
    case K_SHELL: case K_LIST: case K_SAVE: return true;
    }
    return false;
}

static void call_interpreter(Tok *t, Tok *end)
{
    out("cnt-=100;FLUSH rt_step(%d);", cur_id);
    switch (t->op) {
    case T_VAR: case K_LET: case K_READ: case K_INPUT: case K_LINE: case K_SWAP:
        for (; t < end; t++) {      // 書き換えたかもしれない変数を読み直す
            if (t->op != T_VAR || t[1].op == '(')
                continue;
            int type = cvar_type(t->n, t->type);
            if (type != VT_STR) {
                int k = name_slot(t->n, type, false, 0);
                out("v%d=M%d;", k, k);
            }
        }
        break;
    case K_DIM: case K_ERASE: out("ARRAYS");
    }
}

// at の文を stmt に直す。次の字句の番号を返す
static int translate_statement(void)
{
    Line *l = lines[at.li];
    Tok *t = &l->tok[at.ti];
    cur_id = place(at);
    stmt.n = 0;
    runtime_ready = made_string = false;
    c_expr_reset();
    cp = t;
    if (!setjmp(bad)) {
        int op = t->op;
        if (op == T_VAR || op == K_LET) {
            cp += op == K_LET;
            assign();
        } else {
            cp++;
            if (flow_statement(op))
                return cp - l->tok;
            if (op == K_SWAP)
                swap();
            else if (op == K_PSET || op == K_PRESET)
                pset(op == K_PSET);
            else
                cannot();
        }
        if (!c_at_end())
            cannot();
        sweep();
        return cp - l->tok;
    }
    stmt.n = 0;
    made_string = false;
    Tok *end = t + 1;
    while (end->op != T_EOL && end->op != ':' && end->op != K_ELSE && end->op != K_REM && !(t->op == K_IF && end->op == K_THEN))
        end++;
    if (is_simple(t->op))
        call_interpreter(t, end);
    else
        out("BAIL(%d);", cur_id);
    return end - l->tok + (end->op == K_THEN);
}

// ---- 全体 ----

typedef struct { At at; char *text; } Piece;
static Piece *pieces;
static int npieces;

static void add_piece(void)
{
    if (npieces % 256 == 0)
        pieces = realloc(pieces, (npieces + 256) * sizeof(*pieces));
    pieces[npieces++] = (Piece){at, strndup(stmt.s, stmt.n)};
}

// 行の番号が書いてある所（GOTO の後ろなど）で、戻る方向に飛ぶ行・GOSUB で呼ぶ行は、入れる所にする
static void mark_entries(void)
{
    entry((At){0, 0});
    bool all = false;               // エラーの処理から戻る所は、どの行にもなる
    for (int i = 0; i < nlines; i++)
        for (Tok *t = lines[i]->tok; t->op != T_EOL; t++)
            all |= t->op == K_RESUME;
    for (int i = 0; i < nlines; i++) {
        if (all)
            entry((At){i, 0});
        int from = 0;
        for (Tok *t = lines[i]->tok; t->op != T_EOL; t++) {
            if (t->op == T_NUM && from) {
                int k = find_line((int)t->d);
                if (k < nlines && lines[k]->no == (int)t->d && (from == K_GOSUB || k <= i))
                    entry((At){k, 0});
            } else if (t->op != ',') {
                from = t->op == K_GOTO || t->op == K_GOSUB || t->op == K_THEN || t->op == K_ELSE ? t->op : 0;
            }
        }
    }
}

// ---- 部分に分ける ----

#ifndef PART_SIZE                   // 試験では小さくする
#define PART_SIZE 700               // 字句の数。これを越えたら、次の区切れる所で
#endif

// 行の前で区切ってよいか（FOR〜NEXT・WHILE〜WEND と、GOTO で戻る範囲の中は区切らない）
static bool *cuttable(void)
{
    bool *ok = malloc(nlines);
    memset(ok, true, nlines);
    for (int i = 0; i < nlines; i++) {
        int from = 0;
        for (Tok *t = lines[i]->tok; t->op != T_EOL; t++) {
            if (t->op == K_FOR || t->op == K_WHILE) {
                Pos p = {lines[i], t + 1};
                if (find_loop_end(&p, t->op, t->op == K_FOR ? K_NEXT : K_WEND))
                    for (int k = i + 1; k <= p.line->idx; k++)
                        ok[k] = false;
            } else if (t->op == T_NUM && from) {
                int k = find_line((int)t->d);
                for (k++; k <= i; k++)
                    ok[k] = false;
            }
            if (t->op != ',' && t->op != T_NUM)
                from = t->op == K_GOTO || t->op == K_THEN || t->op == K_ELSE;
        }
    }
    return ok;
}

static void divide(void)
{
    bool *ok = cuttable();
    int size = 0;
    parts = malloc(sizeof(Part));
    parts[0] = (Part){0};
    nparts = 1;
    for (int i = 0; i < nlines; i++) {
        if (size > PART_SIZE && (ok[i] || size > PART_SIZE * 4)) {      // 長すぎる繰り返しは、途中でも
            parts[nparts - 1].end = i;
            parts = realloc(parts, (nparts + 1) * sizeof(Part));
            parts[nparts++] = (Part){.first = i};
            size = 0;
        }
        size += lines[i]->ntok;
    }
    parts[nparts - 1].end = nlines;
    free(ok);
}

int part_of(int li)
{
    int k = 0;
    while (li >= parts[k].end)
        k++;
    return k;
}

#define ADDRESS(name, type) text_add(t, "#define " #name " ((" type ")%#lx)\n", (long)&name)

static void header(Text *t, bool option)
{
    text_add(t, "struct A{int nd,dim[8];int total;double*d;};\n"
                "struct P{void*line,*ip;};\n"
                "struct F{double*var;double limit,step;int type,ilimit;void*line,*ip;};\n"
                "struct G{struct P at;int nfor,nwhile;};\n"
                "double fabs(double),floor(double),trunc(double),sqrt(double),pow(double,double),sin(double),cos(double),"
                "tan(double),atan(double),exp(double),log(double);float fabsf(float),sqrtf(float);\n"
                "#define BAIL(k) {r=k;goto out;}\nstatic int count=4000;\n");
    ADDRESS(rt_at, "void(*)(int)");
    ADDRESS(rt_step, "void(*)(int)");
    ADDRESS(rt_poll, "void(*)(int)");
    ADDRESS(rt_error, "void(*)(int,int)");
    ADDRESS(rt_for, "int(*)(void*,int,double,double,double,int)");
    ADDRESS(rt_num, "double(*)(int,int,int,double,double,double,void*,void*)");
    ADDRESS(rt_str, "void*(*)(int,int,int,double,double,double,void*,void*)");
    ADDRESS(rt_cat, "void*(*)(void*,void*)");
    ADDRESS(rt_compare, "int(*)(void*,void*)");
    ADDRESS(rt_set, "void(*)(void*,void*)");
    ADDRESS(rt_sweep, "void(*)(void)");
    ADDRESS(rt_pset, "void(*)(int,int,int)");
    ADDRESS(rt_point, "int(*)(int,int)");
    ADDRESS(rt_defined, "int(*)(void*,void*)");
    ADDRESS(rnd, "double(*)(double)");
    text_add(t, "#define EMPTY ((void*)%#lx)\n#define NF (*(int*)%#lx)\n#define NW (*(int*)%#lx)\n#define NG (*(int*)%#lx)\n"
                "#define GCAP (*(int*)%#lx)\n#define FORS ((struct F*)%#lx)\n#define WHILES ((struct P*)%#lx)\n"
                "#define GOSUBS (*(struct G**)%#lx)\n#define ENTRY(ip) (*(unsigned short*)((char*)(ip)+%d))\n",
             (long)&str_empty, (long)&nfor, (long)&nwhile, (long)&ngosub, (long)&gosub_cap, (long)for_stack, (long)while_stack,
             (long)&gosubs, (int)offsetof(Tok, entry));
    if (option)
        text_add(t, "#define OB (*(unsigned*)%#lx)\n", (long)&option_base);
    else
        text_add(t, "#define OB 0\n");
    for (int i = part->slot; i < part->slot_end; i++) {
        Slot *s = &slots[i];
        if (s->array) {
            text_add(t, "#define LOAD%d {struct A*p=*(struct A**)%#lx;if(p&&p->nd==%d){a%d=(void*)p->d;", i, (long)&s->n->arr[s->type], s->nd, i);
            for (int k = 0; k < s->nd; k++)
                text_add(t, "a%d_%d=p->dim[%d];", i, k, k);
            text_add(t, "}else a%d_0=0;}\n", i);
        } else {
            text_add(t, "#define %c%d (*(%s*)%#lx)\n", is_local(s) ? 'M' : 'v', i, is_local(s) ? "double" : "void*", (long)&s->n->v[s->type]);
        }
    }
    text_add(t, "#define FLUSH ");
    for (int i = part->slot; i < part->slot_end; i++)
        if (slots[i].modified)
            text_add(t, "M%d=v%d;", i, i);
    text_add(t, "\n#define ARRAYS ");
    for (int i = part->slot; i < part->slot_end; i++)
        if (slots[i].array)
            text_add(t, "LOAD%d ", i);
    text_add(t, "\nint prog(int entry){int r,cnt=count;\n");
    for (int i = part->slot; i < part->slot_end; i++) {
        Slot *s = &slots[i];
        if (is_local(s))
            text_add(t, "%s v%d=M%d;\n", local_type[s->type], i, i);
        else if (s->array) {
            text_add(t, "%s*a%d=0;unsigned a%d_0=0", s->type == VT_STR ? "void*" : "double", i, i);
            for (int k = 1; k < s->nd; k++)
                text_add(t, ",a%d_%d=0", i, k);
            text_add(t, ";\n");
        }
    }
    text_add(t, "ARRAYS\nenter:switch(entry){\n");
    for (int i = 0; i < nentries; i++) {
        At p = at_tok(entries[i].line, entries[i].tok);
        if (p.li < part->first || p.li >= part->end)
            continue;
        p = settle_at(p);
        if (p.li >= nlines) {
            text_add(t, "case %d:goto END;\n", i + 1);
        } else if (p.li >= part->end) {         // 続きは後ろの部分にある（入る所が増えるが、その部分を出すのはこの後）
            text_add(t, "case %d:BAIL(-%d);\n", i + 1, entry(p));
        } else {
            used[p.li][p.ti] = 1;
            text_add(t, "case %d:goto P%d_%d;\n", i + 1, p.li, p.ti);
        }
    }
    text_add(t, "}BAIL(-entry);\n");       // RETURN の戻る先が、ほかの部分
}

static void translate_part(void)
{
    for (at.li = part->first; at.li < part->end; at.li++) {
        Tok *tok = lines[at.li]->tok;
        for (at.ti = 0; tok[at.ti].op != T_EOL && tok[at.ti].op != K_REM;) {
            int op = tok[at.ti].op, next;
            ntemp = 0;
            if (op == ':' || op == K_DATA) {
                at.ti++;
                continue;
            }
            if (op == K_ELSE) {         // THEN の側の終わり。後ろの番号は IF が見ている
                stmt.n = 0;
                jump((At){at.li + 1, 0});
                next = at.ti + 1 + (tok[at.ti + 1].op == T_NUM);
            } else {
                next = translate_statement();
            }
            add_piece();
            at.ti = next;
        }
    }
    at = (At){part->end - 1, lines[part->end - 1]->ntok - 1};
    stmt.n = 0;
    jump((At){part->end, 0});           // 次の部分へ
    add_piece();
}

void translate(void)
{
    collect_deftypes();
    places = entries = NULL;
    pieces = NULL;
    slots = NULL;
    nplaces = nentries = npieces = nslots = 0;
    used = malloc(nlines * sizeof(*used));
    bool option = false;
    for (int i = 0; i < nlines; i++) {
        used[i] = calloc(lines[i]->ntok, 1);
        for (Tok *t = lines[i]->tok; t->op != T_EOL; t++)
            option |= t->op == K_OPTION;
    }
    flow_reset();
    divide();
    mark_entries();
    for (part = parts; part < parts + nparts; part++) {
        part->slot = nslots;
        translate_part();
        part->slot_end = nslots;
    }
    Line *last = lines[nlines - 1];
    int end = place((At){nlines - 1, last->ntok - 1});
    Piece *p = pieces;                  // 入れる所は全部を直してからそろうので、つなぐのは最後
    for (part = parts; part < parts + nparts; part++) {
        Text t = {0};
        header(&t, option);
        for (; p < pieces + npieces && p->at.li < part->end; p++) {
            if (used[p->at.li][p->at.ti])
                text_add(&t, "P%d_%d:", p->at.li, p->at.ti);
            text_add(&t, "{%s}\n", p->text);
            free(p->text);
        }
        text_add(&t, "END:BAIL(%d)\nout:count=cnt;FLUSH return r;}\n", end);
        part->text = t.s;
    }
    for (int i = 0; i < nlines; i++)
        free(used[i]);
    free(used);
    free(pieces);
    free(slots);
}
