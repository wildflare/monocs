// 行を字句に切る。同時に、LIST に出す形（キーワードと変数は大文字、? は PRINT）に書き直す
#include "basic.h"
#include <ctype.h>

static const struct { const char *s; uint16_t op; } words[] = {
    {"ABS", F_ABS}, {"AND", K_AND}, {"AS", K_AS}, {"ASC", F_ASC}, {"ATN", F_ATN}, {"AUTO", K_AUTO}, {"BEEP", K_BEEP},
    {"CDBL", F_CDBL}, {"CHDIR", K_CHDIR}, {"CHR$", F_CHR}, {"CINT", F_CINT}, {"CIRCLE", K_CIRCLE}, {"CLEAR", K_CLEAR}, {"CLOSE", K_CLOSE},
    {"CLS", K_CLS}, {"COLOR", K_COLOR}, {"CONSOLE", K_CONSOLE}, {"CONT", K_CONT}, {"COS", F_COS}, {"CSNG", F_CSNG},
    {"CSRLIN", F_CSRLIN}, {"DATA", K_DATA}, {"DATE$", F_DATE}, {"DEF", K_DEF}, {"DEFDBL", K_DEFDBL},
    {"DEFINT", K_DEFINT}, {"DEFSNG", K_DEFSNG}, {"DEFSTR", K_DEFSTR}, {"DELETE", K_DELETE}, {"DIM", K_DIM},
    {"EDIT", K_EDIT}, {"ELSE", K_ELSE}, {"END", K_END}, {"EOF", F_EOF}, {"EQV", K_EQV}, {"ERASE", K_ERASE},
    {"ERL", F_ERL}, {"ERR", F_ERR}, {"ERROR", K_ERROR}, {"EXIT", K_SYSTEM}, {"EXP", F_EXP}, {"FILES", K_FILES}, {"FIX", F_FIX},
    {"FOR", K_FOR}, {"FRE", F_FRE}, {"GET", K_GET}, {"GHEIGHT", F_GHEIGHT}, {"GOSUB", K_GOSUB}, {"GOTO", K_GOTO}, {"GPIO", F_GPIO}, {"GWIDTH", F_GWIDTH}, {"HEX$", F_HEX},
    {"IF", K_IF}, {"IMP", K_IMP}, {"INKEY$", F_INKEY}, {"INPUT", K_INPUT}, {"INPUT$", F_INPUT}, {"INSTR", F_INSTR},
    {"INT", F_INT}, {"KEY", F_KEY}, {"KILL", K_KILL}, {"LEFT$", F_LEFT}, {"LEN", F_LEN}, {"LET", K_LET}, {"LINE", K_LINE},
    {"LIST", K_LIST}, {"LOAD", K_LOAD}, {"LOCATE", K_LOCATE}, {"LOF", F_LOF}, {"LOG", F_LOG}, {"MERGE", K_MERGE},
    {"MID$", F_MID}, {"MOD", K_MOD}, {"MOUSE", F_MOUSE}, {"NAME", K_NAME}, {"NEW", K_NEW}, {"NEXT", K_NEXT}, {"NOT", K_NOT},
    {"OCT$", F_OCT}, {"ON", K_ON}, {"OPEN", K_OPEN}, {"OPTION", K_OPTION}, {"OR", K_OR}, {"PAINT", K_PAINT}, {"PLAY", K_PLAY}, {"POINT", F_POINT}, {"POS", F_POS},
    {"PRESET", K_PRESET}, {"PRINT", K_PRINT}, {"PSET", K_PSET}, {"PUT", K_PUT}, {"QUIT", K_SYSTEM}, {"RANDOMIZE", K_RANDOMIZE}, {"READ", K_READ}, {"REM", K_REM}, {"RENUM", K_RENUM},
    {"RESTORE", K_RESTORE}, {"RESUME", K_RESUME}, {"RETURN", K_RETURN}, {"RIGHT$", F_RIGHT}, {"RND", F_RND},
    {"RUN", K_RUN}, {"SAVE", K_SAVE}, {"SCREEN", K_SCREEN}, {"SGN", F_SGN}, {"SHELL", K_SHELL}, {"SIN", F_SIN},
    {"SLEEP", K_SLEEP}, {"SPACE$", F_SPACE}, {"SPC", F_SPC}, {"SQR", F_SQR}, {"STEP", K_STEP}, {"STOP", K_STOP},
    {"STR$", F_STR}, {"STRING$", F_STRING}, {"SWAP", K_SWAP}, {"SYSTEM", K_SYSTEM}, {"TAB", F_TAB}, {"TAN", F_TAN},
    {"THEN", K_THEN}, {"TIME$", F_TIME}, {"TIMER", F_TIMER}, {"TO", K_TO}, {"TROFF", K_TROFF}, {"TRON", K_TRON},
    {"USING", K_USING}, {"VAL", F_VAL}, {"WEND", K_WEND}, {"WHILE", K_WHILE}, {"WIDTH", K_WIDTH}, {"WRITE", K_WRITE},
    {"XOR", K_XOR},
};

static int find_word(const char *s, int len)
{
    int lo = 0, hi = sizeof(words) / sizeof(*words) - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2, c = strncmp(s, words[m].s, len);
        if (!c && words[m].s[len])
            c = -1;
        if (!c)
            return words[m].op;
        if (c < 0)
            hi = m - 1;
        else
            lo = m + 1;
    }
    return 0;
}

// 作りかけの行
static struct { Tok *t; int n, cap; char *text; int len, size; } b;

static Tok *add(int op)
{
    if (b.n == b.cap) {
        b.cap = b.cap ? b.cap * 2 : 32;
        b.t = realloc(b.t, b.cap * sizeof(Tok));
    }
    Tok *t = &b.t[b.n++];
    *t = (Tok){.op = op, .pos = b.len};
    return t;
}

static void text(const char *s, int len)
{
    if (b.len + len + 1 > b.size) {
        b.size = (b.len + len + 1) * 2;
        b.text = realloc(b.text, b.size);
    }
    memcpy(b.text + b.len, s, len);
    b.len += len;
    b.text[b.len] = '\0';
}

// 英字で始まる語（キーワードか変数）。次の位置を返す
static const char *lex_word(const char *p)
{
    char w[64];
    int n = 0;
    const char *q = p;
    for (; isalnum((unsigned char)*q) || *q == '.'; q++)
        if (n < 40)
            w[n++] = toupper((unsigned char)*q);
    // GOTO100・THEN100 のように、番号が続けて書いてある
    static const char *const jumps[] = {"GOTO", "GOSUB", "THEN", "ELSE"};
    for (int i = 0; i < 4; i++) {
        int l = strlen(jumps[i]);
        if (n > l && !strncmp(w, jumps[i], l) && isdigit((unsigned char)w[l])) {
            q = p + l;
            n = l;
        }
    }
    w[n] = '\0';
    if (*q == '$') {        // LEFT$ など
        w[n] = '$';
        int op = find_word(w, n + 1);
        if (op) {
            add(op);
            text(w, n + 1);
            return q + 1;
        }
    }
    int op = find_word(w, n);
    if (op) {
        Tok *t = add(op);
        text(w, n);
        const char *r = q + strspn(q, " ");
        if (op == K_REM) {
            text(q, strlen(q));
            return q + strlen(q);
        }
        if (op == K_DATA) {     // : まで（引用符の中は除く）をそのまま持つ
            bool quoted = false;
            for (r = q; *r && (quoted || *r != ':'); r++)
                quoted ^= *r == '"';
            t->s = str_static(q, r - q);
            text(q, r - q);
            return r;
        }
        return q;
    }
    bool fn = n > 2 && w[0] == 'F' && w[1] == 'N';
    Tok *t = add(fn ? T_FN : T_VAR);
    t->n = find_name(w, n);
    text(w, n);
    static const char suffix[] = "%!#$";
    const char *k = *q ? strchr(suffix, *q) : NULL;
    t->type = k ? k - suffix : VT_DEFAULT;
    if (k)
        text(q++, 1);
    return q;
}

static const char *lex_symbol(const char *p)
{
    static const struct { char s[3]; uint8_t op; } two[] = {
        {"<=", T_LE}, {"=<", T_LE}, {">=", T_GE}, {"=>", T_GE}, {"<>", T_NE}, {"><", T_NE},
    };
    for (int i = 0; i < 6; i++) {
        if (p[0] == two[i].s[0] && p[1] == two[i].s[1]) {
            add(two[i].op);
            text(p, 2);
            return p + 2;
        }
    }
    if ((unsigned char)*p >= 0x80) {        // 円記号（U+00A5）は \ と同じ。ほかの文字は、動かすときに Syntax error
        int len;
        add(utf8_decode(p, &len) == 0xA5 ? '\\' : '`');
        text(p, len);
        return p + len;
    }
    add(*p);
    text(p, 1);
    return p + 1;
}

// 変数がまだ持っている文字列（A$="abc"）は、最後の参照が外れるときに捨てる
static void free_strings(Tok *t, int n)
{
    for (int i = 0; i < n; i++)
        if ((t[i].op == T_STR || t[i].op == K_DATA) && t[i].s && (t[i].s->refs -= STATIC_REF) == 0)
            free(t[i].s);
}

Line *make_line(int no, const char *p)
{
    free_strings(b.t, b.n);         // 前の行が途中の誤り（&HFFFFF など）で終わっていれば、その分
    b.n = b.len = 0;
    text("", 0);
    while (*p) {
        const char *end;
        if (*p == ' ' || *p == '\t') {
            text(" ", 1);
            p++;
        } else if (*p == '?') {
            add(K_PRINT);
            text("PRINT", 5);
            p++;
            if (*p && *p != ' ')
                text(" ", 1);
        } else if (*p == '\'') {
            add(K_REM);
            text(p, strlen(p));
            break;
        } else if (*p == '"') {
            end = strchr(p + 1, '"');
            int len = end ? end - p - 1 : (int)strlen(p + 1);
            add(T_STR)->s = str_static(p + 1, len);
            text(p, len + 1);
            text("\"", 1);
            p = end ? end + 1 : p + 1 + len;
        } else if (isdigit((unsigned char)*p) || *p == '.' || *p == '&') {
            int type;
            double d = parse_number(p, &end, &type);
            if (end == p) {
                p = lex_symbol(p);
                continue;
            }
            Tok *t = add(T_NUM);
            t->d = d;
            t->type = type;
            for (; p < end; p++)
                text(&(char){toupper((unsigned char)*p)}, 1);
        } else if (isalpha((unsigned char)*p)) {
            p = lex_word(p);
        } else {
            p = lex_symbol(p);
        }
    }
    while (b.len && b.text[b.len - 1] == ' ')
        b.text[--b.len] = '\0';
    add(T_EOL);
    Line *l = malloc(sizeof(Line));
    *l = (Line){.no = no, .ntok = b.n, .text = strdup(b.text), .tok = malloc(b.n * sizeof(Tok))};
    memcpy(l->tok, b.t, b.n * sizeof(Tok));
    b.n = 0;
    return l;
}

void free_line(Line *l)
{
    free_strings(l->tok, l->ntok);
    free(l->tok);
    free(l->text);
    free(l);
}
