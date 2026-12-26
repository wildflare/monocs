// プログラムの行: 足す・消す・LIST・RENUM・LOAD・SAVE
#include "basic.h"
#include <ctype.h>
#include <errno.h>

Line **lines;
int nlines;
static int cap;

int find_line(int no)
{
    int lo = 0, hi = nlines;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (lines[m]->no < no)
            lo = m + 1;
        else
            hi = m;
    }
    return lo;
}

Line *need_line(int no)
{
    int i = find_line(no);
    if (i == nlines || lines[i]->no != no)
        err(E_LINE);
    return lines[i];
}

static void number_from(int i)
{
    for (; i < nlines; i++)
        lines[i]->idx = i;
}

void delete_lines(int from, int to)
{
    int a = find_line(from), b = find_line(to + 1);
    if (a == b)
        return;
    native_drop();
    for (int i = a; i < b; i++)
        free_line(lines[i]);
    memmove(lines + a, lines + b, (nlines - b) * sizeof(*lines));
    nlines -= b - a;
    number_from(a);
}

// 変えると変数と CONT は消える（reset_run は呼ぶ側）
void enter_line(int no, const char *src)
{
    Line *l = *src ? make_line(no, src) : NULL;
    if (!l && (find_line(no) == nlines || lines[find_line(no)]->no != no))
        err(E_LINE);
    delete_lines(no, no);
    if (!l)
        return;
    native_drop();
    if (nlines == cap) {
        cap = cap ? cap * 2 : 256;
        lines = realloc(lines, cap * sizeof(*lines));
    }
    int i = find_line(no);
    memmove(lines + i + 1, lines + i, (nlines - i) * sizeof(*lines));
    lines[i] = l;
    nlines++;
    number_from(i);
}

void new_program(void)
{
    reset_run(true);
    delete_lines(0, 65529);
    tracing = false;
}

void list_lines(File *f, int from, int to)
{
    for (int i = find_line(from); i < nlines && lines[i]->no <= to && !break_flag; i++) {
        char no[16];
        put_text(f, no, sprintf(no, "%d ", lines[i]->no));
        put_text(f, lines[i]->text, strlen(lines[i]->text));
        put_text(f, "\n", 1);
    }
}

// ---- RENUM ----

// 行の番号として読む数か（GOTO などの後ろ。GOTO 10,20,30 の並びも）
static bool is_line_ref(const Tok *tok, int i)
{
    if (tok[i].op != T_NUM)
        return false;
    for (i--; i >= 1 && tok[i].op == ',' && tok[i - 1].op == T_NUM; i -= 2)
        ;
    if (i < 0)
        return false;
    switch (tok[i].op) {
    case K_GOTO: case K_GOSUB: case K_THEN: case K_ELSE: case K_RESTORE: case K_RESUME: case K_RETURN: case K_RUN:
        return true;
    }
    return false;
}

void renum(int new_no, int old_no, int step)
{
    int first = find_line(old_no);
    if (step <= 0 || (first && lines[first - 1]->no >= new_no) || new_no + (nlines - first - 1) * (long)step > 65529)
        err(E_ILLEGAL);
    native_drop();
    for (int i = 0; i < nlines; i++) {
        Line *l = lines[i];
        char *text = NULL;
        size_t size;
        FILE *f = NULL;
        int done = 0;               // l->text のここまで書いた
        for (int k = 0; k < l->ntok; k++) {
            if (!is_line_ref(l->tok, k))
                continue;
            int no = (int)l->tok[k].d, at = find_line(no);
            if (at == nlines || lines[at]->no != no) {
                char buf[60];
                if (no)
                    put_text(&screen, buf, sprintf(buf, "Undefined line %d in %d\n", no, l->no));
                continue;
            }
            if (!f)
                f = open_memstream(&text, &size);
            fprintf(f, "%.*s%d", l->tok[k].pos - done, l->text + done, at < first ? no : new_no + (at - first) * step);
            done = l->tok[k].pos + (int)strspn(l->text + l->tok[k].pos, "0123456789");
        }
        if (!f)
            continue;
        fputs(l->text + done, f);
        fclose(f);
        Line *n = make_line(l->no, text);
        n->idx = i;
        lines[i] = n;
        free_line(l);
        free(text);
    }
    for (int i = first; i < nlines; i++)
        lines[i]->no = new_no + (i - first) * step;
}

// ---- ファイル ----

// 名前に . がなければ .bas を付ける。読むときは、書いたとおりの名前も .BAS も探す
static FILE *open_program(const char *name, const char *mode)
{
    char path[512];
    const char *base = strrchr(name, '/');
    FILE *f = NULL;
    if (!*name)
        err(E_FILENAME);
    bool dot = strchr(base ? base : name, '.');
    if (dot || *mode == 'r')
        f = fopen(name, mode);
    for (int i = 0; !f && !dot && i < (*mode == 'r' ? 2 : 1); i++) {
        snprintf(path, sizeof(path), "%s%s", name, i ? ".BAS" : ".bas");
        f = fopen(path, mode);
    }
    if (!f)
        err(*mode == 'r' && errno == ENOENT ? E_NOFILE : E_IO);
    return f;
}

void load_program(const char *name, bool merge)
{
    FILE *f = open_program(name, "r");
    if (merge)
        reset_run(true);
    else
        new_program();
    char *buf = NULL;
    size_t size = 0;
    ssize_t n;
    bool bad = false;
    while (!bad && (n = getline(&buf, &size, f)) >= 0) {
        while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == 0x1A))
            buf[--n] = '\0';
        char *p = buf + strspn(buf, " \t"), *q;
        if (!*p)
            continue;
        long no = strtol(p, &q, 10);
        if (q == p || no > 65529 || !isdigit((unsigned char)*p)) {
            bad = true;
        } else {
            q += *q == ' ';
            if (*q)
                enter_line((int)no, q);
        }
    }
    free(buf);
    fclose(f);
    if (bad)
        err(E_DIRECTFILE);
}

void save_program(const char *name)
{
    FILE *f = open_program(name, "w");
    list_lines(&(File){.f = f}, 0, 65529);
    bool bad = ferror(f);
    if (fclose(f) || bad)
        err(E_IO);
}
