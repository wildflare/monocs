// 流れを変える文を C に直す: FOR・NEXT・WHILE・WEND・GOTO・GOSUB・RETURN・ON・IF
//
// FOR と NEXT の組は、動かすまで決まらない（NEXT は積み重ねのいちばん上に戻る）。書いてある順で組を決めておき、
// 積み重ねの上がそのとおりなら C の goto で戻る。違えば BAIL（インタプリタが正しい所へ戻す）
#include "comp.h"

typedef struct { bool is_for; Name *n; int type; At body; int id; bool fixed; double step; } Loop;
static Loop open_loops[FOR_MAX];        // 書いてある順で、まだ閉じていないもの
static int nopen;
static Loop *seen;                      // 今までに出てきた FOR
static int nseen;

void flow_reset(void)
{
    nopen = nseen = 0;
    free(seen);
    seen = NULL;
}

static void open_loop(Loop l)
{
    if (nopen < FOR_MAX)
        open_loops[nopen++] = l;
    if (nseen % 32 == 0)
        seen = realloc(seen, (nseen + 32) * sizeof(*seen));
    seen[nseen++] = l;
}

static int line_index(void)             // 行の番号を読む。その行がなければ -1
{
    if (cp->op != T_NUM)
        cannot();
    double d = cp++->d;
    if (d < 0 || d > 65529)
        cannot();
    int i = find_line((int)d);
    return i < nlines && lines[i]->no == (int)d ? i : -1;
}

static void go_line(int li)
{
    if (li < 0) {
        out("BAIL(%d);", cur_id);
        return;
    }
    At to = {li, 0};
    if (li <= at.li)
        poll_at(to);
    jump(to);
}

static const char *condition(Opd o)     // 0 でないか
{
    static char s[300];
    if (o.k == O_STR)
        cannot();
    o = checked(o);
    if (made_string)                    // 文字列を捨てる前に計算を済ませる
        o = settle(o);
    sweep();
    snprintf(s, sizeof(s), o.k == O_BOOL ? "%s" : "(%s!=0)", o.s);
    return s;
}

static unsigned long address(At p) { return (unsigned long)&lines[p.li]->tok[p.ti]; }

// ---- FOR・NEXT ----

static bool fixed_step(double *step)    // STEP の後ろが数だけか
{
    bool neg = cp->op == '-';
    Tok *t = cp + neg;
    if (t->op != T_NUM || !(t[1].op == T_EOL || t[1].op == ':' || t[1].op == K_ELSE || t[1].op == K_REM))
        return false;
    *step = neg ? -t->d : t->d;
    return true;
}

static void c_for(void)
{
    if (cp->op != T_VAR || cp[1].op == '(')
        cannot();
    Loop l = {.is_for = true, .n = cp->n, .type = cvar_type(cp->n, cp->type), .fixed = true, .step = 1};
    if (l.type == VT_STR)
        cannot();
    int v = name_slot(l.n, l.type, false, 0);
    char s[3][240] = {"", "", "1"};
    cp++;
    c_expect('=');
    Opd from = c_expr_num();
    to_type(&from, l.type, s[0], 240);
    c_expect(K_TO);
    Opd limit = c_expr_num();
    to_type(&limit, l.type == VT_INT ? VT_SNG : l.type, s[1], 240);
    if (c_accept(K_STEP)) {
        l.fixed = fixed_step(&l.step);
        if (l.fixed && l.type != VT_DBL && l.step != (l.type == VT_INT ? (int)l.step : (float)l.step))
            l.fixed = false;            // 型に合わせて丸める
        Opd step = c_expr_num();
        to_type(&step, l.type, s[2], 240);
    }
    if (!c_at_end())
        cannot();
    l.body = at_tok(lines[at.li], cp);
    l.id = place(l.body);
    int t = new_temp();
    out("double t%d=%s;int q=rt_for((void*)%#lx,%d,t%d,%s,%s,%d);if(q==2)BAIL(%d);", t, s[0], (long)&l.n->v[l.type], l.type, t, s[1],
        s[2], l.id, cur_id);
    sweep();
    Pos skip = {lines[at.li], cp};      // 1 回も動かさないときの行き先
    bool found = find_loop_end(&skip, K_FOR, K_NEXT) && skip.ip->op != ',';
    if (!found)
        out("if(q)BAIL(%d);", cur_id);
    out("v%d=t%d;", v, t);
    if (found) {
        out("if(q)");
        jump(at_tok(skip.line, skip.ip));
    }
    set_modified(l.n, l.type);
    entry(l.body);
    open_loop(l);
}

static Loop pair_of(Name *n, int type)      // NEXT の相手。n が NULL なら、いちばん内側
{
    for (int i = nopen - 1; i >= 0; i--) {
        Loop l = open_loops[i];
        if (l.is_for && (!n || (l.n == n && l.type == type))) {
            nopen = i;
            return l;
        }
    }
    for (int i = nseen - 1; n && i >= 0; i--)
        if (seen[i].is_for && seen[i].n == n && seen[i].type == type)
            return seen[i];
    cannot();
}

static void next_one(const Loop *l, int k)
{
    static const char *const types[] = {"int", "float", "double"};
    int v = name_slot(l->n, l->type, false, 0);
    const char *limit = l->type == VT_INT ? "ilimit" : "limit", *cast = l->type == VT_SNG ? "(float)" : "";
    out("{struct F*g=f-%d;%s d=v%d+", k, types[l->type], v);
    if (l->fixed)
        out(l->type == VT_INT ? "(%.0f);" : l->type == VT_SNG ? "(%af);" : "(%a);", l->step);
    else
        out("(%s)g->step;", types[l->type]);
    if (l->fixed)
        out("if(d%s%sg->%s){", l->step >= 0 ? "<=" : ">=", cast, limit);
    else
        out("if(g->step>=0?d<=%sg->%s:d>=%sg->%s){", cast, limit, cast, limit);
    if (l->type == VT_INT)
        out("if(d>32767||d<-32768){FLUSH rt_error(%d,%d);}", cur_id, E_OVERFLOW);
    out("v%d=d;", v);
    poll_at(l->body);
    jump(l->body);
    out("}");
    if (l->type == VT_INT)
        out("if(d<=32767&&d>=-32768)");
    out("v%d=d;NF=NF-1;}", v);
    set_modified(l->n, l->type);
}

static void c_next(void)
{
    Loop l[8];
    int n = 0;
    if (c_at_end()) {
        l[n++] = pair_of(NULL, 0);
    } else {
        do {
            if (cp->op != T_VAR || cp[1].op == '(' || n == 8)
                cannot();
            l[n++] = pair_of(cp->n, cvar_type(cp->n, cp->type));
            cp++;
        } while (c_accept(','));
    }
    if (!c_at_end())
        cannot();
    out("struct F*f=FORS+NF;if(NF<%d", n);      // FORS は 1 つ前から始まる（basic.h の for_stack）
    for (int i = 0; i < n; i++)
        out("||f[-%d].ip!=(void*)%#lx", i, address(l[i].body));
    out(")BAIL(%d);", cur_id);
    for (int i = 0; i < n; i++)
        next_one(&l[i], i);
}

// ---- WHILE・WEND ----

static void c_while(void)
{
    At me = at;
    const char *c = condition(c_expr_num());
    if (!c_at_end())
        cannot();
    out("struct P*w=WHILES+NW;if(!(%s)){if(w->ip==(void*)%#lx)NW=NW-1;", c, address(me));
    Pos skip = {lines[at.li], cp};
    if (find_loop_end(&skip, K_WHILE, K_WEND))
        jump(at_tok(skip.line, skip.ip));
    else
        out("BAIL(%d);", cur_id);
    out("}");
    out("if(w->ip!=(void*)%#lx){if(NW==%d)BAIL(%d);NW=NW+1;w[1].line=(void*)%#lx;w[1].ip=(void*)%#lx;}", address(me), FOR_MAX, cur_id,
        (long)lines[me.li], address(me));
    entry(me);
    open_loop((Loop){.body = me});
}

static void c_wend(void)
{
    if (!c_at_end())
        cannot();
    int i = nopen - 1;
    while (i >= 0 && open_loops[i].is_for)
        i--;
    if (i < 0)
        cannot();
    nopen = i;
    At to = open_loops[i].body;
    out("if(WHILES[NW].ip!=(void*)%#lx)BAIL(%d);", address(to), cur_id);
    poll_at(to);
    jump(to);
}

// ---- GOSUB・RETURN・ON ----

static void push_gosub(void)            // 戻る所は cp
{
    At back = at_tok(lines[at.li], cp);
    entry(back);
    out("{int n=NG;if(n>=GCAP)BAIL(%d);struct G*g=GOSUBS+n;g->at.line=(void*)%#lx;g->at.ip=(void*)%#lx;g->nfor=NF;g->nwhile=NW;NG=n+1;}",
        cur_id, (long)lines[at.li], address(back));
}

static void c_gosub(void)
{
    int li = line_index();
    if (li < 0)
        cannot();
    push_gosub();
    go_line(li);
}

static void c_return(void)
{
    if (!c_at_end())
        cannot();
    out("int n=NG-1;if(n<0)BAIL(%d);struct G*g=GOSUBS+n;int e=ENTRY(g->at.ip);if(!e)BAIL(%d);"
        "NG=n;if(g->nfor<NF)NF=g->nfor;if(g->nwhile<NW)NW=g->nwhile;entry=e;goto enter;", cur_id, cur_id);
}

static void c_on(void)
{
    if (cp->op == K_ERROR)
        cannot();
    Opd o = settle(in_range(c_expr_num(), 0, 255));
    bool sub = c_accept(K_GOSUB);
    if (!sub)
        c_expect(K_GOTO);
    int to[64], n = 0;
    do {
        if (n == 64)
            cannot();
        to[n++] = line_index();
    } while (c_accept(','));
    if (!c_at_end())
        cannot();
    sweep();
    for (int i = 0; i < n; i++)
        if (to[i] < 0)
            out("if(%s==%d)BAIL(%d);", o.s, i + 1, cur_id);
    out("if(%s>=1&&%s<=%d){", o.s, o.s, n);
    if (sub)
        push_gosub();
    out("switch(%s){", o.s);
    for (int i = 0; i < n; i++) {
        out("case %d:", i + 1);
        go_line(to[i]);
    }
    out("}}");
}

// ---- IF ----

static void c_if(void)
{
    const char *c = condition(c_expr_num());
    c_accept(',');
    if (cp->op != K_GOTO)
        c_expect(K_THEN);
    int depth = 0;
    Tok *t = cp;                        // 偽のときの行き先: 組になる ELSE の次か、次の行
    for (; t->op != T_EOL; t++) {
        if (t->op == K_IF)
            depth++;
        else if (t->op == K_ELSE && depth-- == 0)
            break;
    }
    bool number = t->op == K_ELSE && t[1].op == T_NUM;
    At other = t->op == K_ELSE ? at_tok(lines[at.li], t + 1) : (At){at.li + 1, 0};
    bool only_number = cp->op == T_NUM;
    if (only_number) {
        out("if(%s){", c);
        go_line(line_index());
        out("}");
    } else {
        out("if(!%s){", c);
    }
    if (number) {
        Tok *back = cp;
        cp = t + 1;
        go_line(line_index());
        cp = back;
    } else {
        jump(other);
    }
    if (!only_number)
        out("}");
}

bool flow_statement(int op)
{
    switch (op) {
    case K_FOR: c_for(); return true;
    case K_NEXT: c_next(); return true;
    case K_WHILE: c_while(); return true;
    case K_WEND: c_wend(); return true;
    case K_GOTO: go_line(line_index()); return true;
    case K_GOSUB: c_gosub(); return true;
    case K_RETURN: c_return(); return true;
    case K_ON: c_on(); return true;
    case K_IF: c_if(); return true;
    }
    return false;
}
