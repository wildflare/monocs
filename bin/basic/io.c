// PRINT・INPUT・ファイル
#include "basic.h"
#include <errno.h>

#define ZONE  14        // PRINT の , で進む幅
#define WIDTH 80
#define FILES 16

File screen;
static File files[FILES];

// ---- 書く ----

void put_text(File *f, const char *s, int len)
{
    if (f == &screen)
        show_text(s, len);          // 端末にカーソルの位置を聞くことがあるので、書く前に
    fwrite(s, 1, len, f->f);
    int start = 0;
    for (int i = 0; i < len; i++) {
        if (s[i] == '\n' || s[i] == '\r') {
            f->col = 0;
            start = i + 1;
        }
    }
    f->col += text_width(s + start, len - start);
}

void put_newline(File *f)
{
    put_text(f, "\n", 1);
    if (f != &screen && ferror(f->f))
        err(E_IO);
}

void put_pad(File *f, int col)
{
    while (f->col < col)
        put_text(f, " ", 1);
}

void fresh_line(void)
{
    if (screen.col)
        put_newline(&screen);
}

static File *output_arg(void)       // PRINT #1, の番号。なければ画面
{
    if (!accept('#'))
        return &screen;
    File *f = get_file(expr_int());
    if (f->mode == 'I')
        err(E_ILLEGAL);
    if (!at_end())
        expect(',');
    return f;
}

void stmt_print(void)
{
    File *f = output_arg();
    bool newline = true;
    while (!at_end()) {
        newline = true;
        switch (ip->op) {
        case ';':
            ip++;
            newline = false;
            break;
        case ',': {
            ip++;
            int next = (f->col / ZONE + 1) * ZONE;
            if (f == &screen && next + ZONE > WIDTH)
                put_newline(f);
            else
                put_pad(f, next);
            newline = false;
            break;
        }
        case F_TAB:
        case F_SPC: {
            bool tab = ip++->op == F_TAB;
            expect('(');
            int n = expr_range(0, 255);
            expect(')');
            if (tab && f->col > n)
                put_newline(f);
            put_pad(f, tab ? n : f->col + n);
            newline = false;
            break;
        }
        case K_USING:
            ip++;
            print_using(f);
            return;
        default: {
            Value v = expr();
            if (v.type == VT_STR) {
                put_text(f, v.s->s, v.s->len);
            } else {
                char buf[48];
                int n = fmt_number(buf, &v);
                buf[n++] = ' ';
                put_text(f, buf, n);
            }
        }
        }
    }
    if (newline)
        put_newline(f);
}

void stmt_write(void)               // 文字列は引用符、値の間は ,
{
    File *f = output_arg();
    while (!at_end()) {
        Value v = expr();
        if (v.type == VT_STR) {
            put_text(f, "\"", 1);
            put_text(f, v.s->s, v.s->len);
            put_text(f, "\"", 1);
        } else {
            char buf[48];
            int n = fmt_number(buf, &v), skip = *buf == ' ';
            put_text(f, buf + skip, n - skip);
        }
        if (!accept(',') && !accept(';'))
            break;
        put_text(f, ",", 1);
    }
    put_newline(f);
}

// ---- 読む ----

// キーボードから 1 行（終わりの改行は除く）。次に呼ぶまで残る
static char *keyboard_line(void)
{
    static char *buf;
    static size_t size;
    show_flush(true);
    // 端末に聞いている間に打たれたもの。1 行そろっていればそれを使い、途中なら続きを端末から読む
    char head[1024];
    int nhead = 0, c = 0;
    while (nhead < (int)sizeof(head) - 4 && (c = pushed_key()) >= 0 && c != '\r' && c != '\n')
        head[nhead++] = c;
    put_text(&screen, head, nhead);
    if (nhead && c >= 0) {
        put_newline(&screen);
        free(buf);
        size = nhead + 1;
        buf = malloc(size);
        memcpy(buf, head, nhead);
        buf[nhead] = '\0';
        return buf;
    }
    fflush(stdout);
    term_cooked();
    ssize_t n;
    while ((n = getline(&buf, &size, stdin)) < 0) {
        if (break_flag) {
            show_unknown();
            clearerr(stdin);
            longjmp(top_jmp, JMP_BREAK);
        }
        if (!ferror(stdin) || errno != EINTR) {
            clearerr(stdin);
            err(E_PASTEND);
        }
        clearerr(stdin);            // 画面の大きさが変わったなど
    }
    if (break_flag)
        longjmp(top_jmp, JMP_BREAK);
    while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
        buf[--n] = '\0';
    show_typed(buf, n);             // 打った文字は端末が出している
    show_typed("\n", 1);
    if (nhead) {
        char *all = malloc(nhead + n + 1);
        memcpy(all, head, nhead);
        memcpy(all + nhead, buf, n + 1);
        free(buf);
        buf = all;
        size = nhead + n + 1;
    }
    screen.col = 0;
    return buf;
}

// , で区切った 1 つを切り出す。*p は次へ（なければ NULL）
static Str *split_field(char **p)
{
    char *s = *p + strspn(*p, " \t"), *e, *q;
    if (*s == '"') {
        e = strchr(++s, '"');
        e = e ? e : s + strlen(s);
        q = strchr(e, ',');
    } else {
        q = strchr(s, ',');
        e = q ? q : s + strlen(s);
        while (e > s && e[-1] == ' ')
            e--;
    }
    *p = q ? q + 1 : NULL;
    return str_new(s, e - s);
}

// ファイルから 1 つ。数は空白・,・改行で、文字列は ,・改行で終わる
static Str *file_field(FILE *f, bool number)
{
    int c, n = 0;
    static char buf[4096];
    do
        c = getc(f);
    while (c == ' ' || c == '\n' || c == '\r');
    if (c == EOF)
        err(E_PASTEND);
    bool quoted = c == '"' && !number;
    if (quoted)
        c = getc(f);
    for (; c != EOF && (quoted ? c != '"' : c != ',' && c != '\n' && !(number && c == ' ')); c = getc(f))
        if (n < (int)sizeof(buf))
            buf[n++] = c;
    bool more = quoted || (number && c == ' ');     // 「1 ,」「"a" ,」の , まで読む
    if (more)
        while ((c = getc(f)) == ' ')
            ;
    if (more && c != EOF && c != ',' && c != '\n' && c != '\r')
        ungetc(c, f);
    if (n && buf[n - 1] == '\r')
        n--;
    return str_new(buf, n);
}

static void prompt(void)            // "文";（? が付く）か "文",（付かない）
{
    bool question = true;
    if (ip->op == T_STR) {
        put_text(&screen, ip->s->s, ip->s->len);
        ip++;
        if (accept(','))
            question = false;
        else
            expect(';');
    }
    if (question)
        put_text(&screen, "? ", 2);
}

void stmt_input(void)
{
    if (accept('#')) {
        File *f = get_file(expr_int());
        if (f->mode != 'I')
            err(E_ILLEGAL);
        while (accept(',')) {
            Ref r = parse_ref();
            Str *s = file_field(f->f, r.type != VT_STR);
            const char *end;
            int type;
            store(r, r.type == VT_STR ? str(s) : num(parse_number(s->s, &end, &type), VT_DBL));
        }
        return;
    }
    accept(';');
    Tok *start = ip;
    for (;;) {
        ip = start;
        prompt();
        // まず全部の値を調べ、合っていれば入れる
        Tok *vars = ip;
        char *line = strdup(keyboard_line()), *p = line;
        bool ok = true;
        for (int pass = 0; pass < 2 && ok; pass++) {
            ip = vars;
            p = line;
            do {
                Ref r = parse_ref();
                if (!p) {
                    ok = false;
                    break;
                }
                Str *s = split_field(&p);
                const char *end = s->s;
                int type;
                double d = r.type == VT_STR ? 0 : parse_number(s->s, &end, &type);
                if (r.type != VT_STR && *end)
                    ok = false;
                else if (pass)
                    store(r, r.type == VT_STR ? str(s) : num(d, VT_DBL));
            } while (accept(','));
            ok = ok && !p;
        }
        free(line);
        if (ok)
            return;
        put_text(&screen, "?Redo from start\n", 17);
    }
}

void stmt_line_input(void)
{
    if (accept('#')) {
        File *f = get_file(expr_int());
        if (f->mode != 'I')
            err(E_ILLEGAL);
        expect(',');
        Ref r = parse_ref();
        char *buf = NULL;
        size_t size = 0;
        ssize_t n = getline(&buf, &size, f->f);
        if (n < 0) {
            free(buf);
            err(E_PASTEND);
        }
        while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
            n--;
        Str *s = str_new(buf, n);
        free(buf);
        store(r, str(s));
        return;
    }
    accept(';');
    if (ip->op == T_STR) {
        put_text(&screen, ip->s->s, ip->s->len);
        ip++;
        if (!accept(';'))
            expect(',');
    }
    Ref r = parse_ref();
    const char *s = keyboard_line();
    store(r, str(str_new(s, strlen(s))));
}

Str *input_chars(void)              // INPUT$(n[,#f])
{
    int n = expr_range(1, 32767);
    FILE *f = NULL;
    if (accept(',')) {
        accept('#');
        f = get_file(expr_int())->f;
    }
    expect(')');
    Str *s = str_alloc(n * 4);
    int len = 0;
    for (int i = 0; i < n; i++) {
        int c = f ? getc(f) : read_key_wait();
        if (c < 0)
            err(E_PASTEND);
        s->s[len++] = c;
        for (int k = c >= 0xC0 ? utf8_len(c) : 1; k > 1; k--)
            s->s[len++] = f ? getc(f) : read_key_wait();
    }
    s->len = len;
    return str_done(s);
}

// ---- ファイル ----

File *get_file(int no)
{
    if (no < 1 || no >= FILES)
        err(E_FILENO);
    if (!files[no].f)
        err(E_NOTOPEN);
    return &files[no];
}

int file_eof(File *f)
{
    if (f->mode != 'I')
        err(E_ILLEGAL);
    int c = getc(f->f);
    if (c == EOF)
        return 1;
    ungetc(c, f->f);
    return 0;
}

void stmt_open(void)                // OPEN "名前" FOR INPUT|OUTPUT|APPEND AS #1
{
    Str *name = expr_str();
    expect(K_FOR);
    int mode;
    if (accept(K_INPUT))
        mode = 'I';
    else if (ip->op == T_VAR && !strcmp(ip->n->s, "OUTPUT"))
        mode = 'O', ip++;
    else if (ip->op == T_VAR && !strcmp(ip->n->s, "APPEND"))
        mode = 'A', ip++;
    else
        err(E_SYNTAX);
    expect(K_AS);
    accept('#');
    int no = expr_int();
    if (no < 1 || no >= FILES)
        err(E_FILENO);
    if (files[no].f)
        err(E_OPENED);
    FILE *f = fopen(name->s, mode == 'I' ? "r" : mode == 'O' ? "w" : "a");
    if (!f)
        err(errno == ENOENT ? E_NOFILE : E_IO);
    files[no] = (File){.f = f, .mode = mode};
}

static bool close_file(int no)
{
    FILE *f = files[no].f;
    files[no] = (File){0};
    bool bad = f && ferror(f);
    return !f || (fclose(f) == 0 && !bad);
}

void close_files(void)
{
    for (int i = 1; i < FILES; i++)
        close_file(i);
}

void stmt_close(void)
{
    if (at_end()) {
        close_files();
        return;
    }
    do {
        accept('#');
        int no = expr_int();
        get_file(no);
        if (!close_file(no))
            err(E_IO);
    } while (accept(','));
}
