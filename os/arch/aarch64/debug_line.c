// デバッガーの番地と行: 変数の表（run -g）を引く、関数・行を番地から求める、ソースの行を出す

#include <stdlib.h>
#include <string.h>
#include "debug_int.h"

// ---- run -g の変数の表（cc/gen_debug.c の emit_dbg_table）----

typedef struct {
    uint64_t fn, n;
    const char *structs;
} DbgHead;

// 表を順にたどる: i 番目（すべてのオブジェクトの表を通して）
static bool table_at(SlimccImage *img, int want, const DbgHead **head, const DbgVar **vars)
{
    const void *data;
    size_t size;
    int k = 0;
    for (int r = 0; slimcc_debug_vars(img, r, &data, &size); r++) {
        const uint8_t *p = data, *end = p + size;
        while (p + sizeof(DbgHead) <= end) {
            const DbgHead *h = (const DbgHead *)p;
            const DbgVar *v = (const DbgVar *)(p + sizeof(DbgHead));
            if (h->n > 4096 || (const uint8_t *)(v + h->n) > end)
                break;
            if (k++ == want) {
                *head = h;
                *vars = v;
                return true;
            }
            // 次の表: 変数の後ろの名前・型の文字列と構造体の表を飛ばして、8 にそろえる
            const uint8_t *q = (const uint8_t *)(v + h->n);
            for (uint64_t i = 0; i < 2 * h->n + 1 && q < end; i++) {
                const uint8_t *z = memchr(q, 0, (size_t)(end - q));
                q = z ? z + 1 : end;
            }
            p = (const uint8_t *)(((uintptr_t)q + 7) & ~(uintptr_t)7);
        }
    }
    return false;
}

const DbgVar *dbg_vars_of(SlimccImage *img, uint64_t fn, int *n, const char **structs)
{
    const DbgHead *h;
    const DbgVar *v;
    for (int i = 0; table_at(img, i, &h, &v); i++)
        if (h->fn && h->fn == fn) {
            *n = (int)h->n;
            if (structs)
                *structs = h->structs;
            return v;
        }
    return nullptr;
}

const DbgVar *dbg_global_table(SlimccImage *img, int want, int *n, const char **structs)
{
    const DbgHead *h;
    const DbgVar *v;
    int k = 0;
    for (int i = 0; table_at(img, i, &h, &v); i++)
        if (!h->fn && k++ == want) {
            *n = (int)h->n;
            *structs = h->structs;
            return v;
        }
    return nullptr;
}

bool dbg_vars_any(SlimccImage *img)
{
    const void *d;
    size_t s;
    return slimcc_debug_vars(img, 0, &d, &s);
}

// ---- 行と関数 ----

uint64_t dbg_fn_of(uint64_t a)
{
    size_t off;
    return slimcc_symbol_at(dbg.img, (const void *)a, &off) ? a - off : 0;
}

const char *dbg_fn_name(uint64_t a)
{
    size_t off;
    const char *n = slimcc_symbol_at(dbg.img, (const void *)a, &off);
    return n ? n : "??";
}

bool dbg_line_of(uint64_t a, const char **file, int *line)
{
    return dbg_in_image(a) && slimcc_line_at(dbg.img, (const void *)a, file, line);
}

void dbg_build_lines(void)
{
    const void *a;
    const char *file;
    int line, cap = 0;
    for (int i = 0; slimcc_line_entry(dbg.img, i, &a, &file, &line); i++) {
        if (!file)
            continue;
        uint64_t addr = (uint64_t)a;
        if (dbg.nls && dbg.ls[dbg.nls - 1].addr == addr) {   // 同じ番地は後ろの項目
            dbg.nls--;
        } else if (dbg.nls && dbg.ls[dbg.nls - 1].line == line && !strcmp(dbg.ls[dbg.nls - 1].file, file) &&
                   dbg.ls[dbg.nls - 1].fn == dbg_fn_of(addr)) {
            continue;   // 同じ行の続き
        }
        if (!dbg_grow(&dbg.ls, dbg.nls, &cap, sizeof *dbg.ls))
            return;
        dbg.ls[dbg.nls++] = (LineStart){addr, dbg_fn_of(addr), file, line};
    }
}

// 関数の最初の行の始まり（プロローグの後）
uint64_t dbg_fn_first_line(uint64_t fn)
{
    for (int i = 0; i < dbg.nls; i++)
        if (dbg.ls[i].fn == fn)
            return dbg.ls[i].addr;
    return 0;
}

const char *dbg_base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

bool dbg_same_file(const char *a, const char *b)
{
    if (!strcmp(a, b))
        return true;
    size_t na = strlen(a), nb = strlen(b);
    // 片方がもう片方の終わり（/ の後）なら同じ
    if (na < nb)
        return b[nb - na - 1] == '/' && !strcmp(b + nb - na, a);
    if (nb < na)
        return a[na - nb - 1] == '/' && !strcmp(a + na - nb, b);
    return false;
}

// ---- ソースの行 ----

char *dbg_src_text;
const char *dbg_src_name;
int dbg_src_nlines;
const char **dbg_src_lines;

bool dbg_load_source(const char *file)
{
    if (dbg_src_name && !strcmp(dbg_src_name, file))
        return dbg_src_text != nullptr;
    free(dbg_src_text);
    free(dbg_src_lines);
    dbg_src_text = nullptr;
    dbg_src_lines = nullptr;
    dbg_src_nlines = 0;
    dbg_src_name = file;
    FILE *fp = fopen(file, "r");
    if (!fp)
        return false;
    int cap = 0, n = 0;
    while (dbg_grow(&dbg_src_text, n + 1, &cap, 1)) {   // 終わりの \0 の分も
        size_t k = fread(dbg_src_text + n, 1, (size_t)(cap - n - 1), fp);
        if (k == 0)
            break;
        n += (int)k;
    }
    fclose(fp);
    if (!dbg_src_text)
        return false;
    dbg_src_text[n] = '\0';
    int cl = 0;
    for (int i = 0; i <= n; i++)
        if (i == 0 || dbg_src_text[i - 1] == '\n') {
            if (i == n && i > 0)
                break;
            if (!dbg_grow(&dbg_src_lines, dbg_src_nlines, &cl, sizeof *dbg_src_lines))
                break;
            dbg_src_lines[dbg_src_nlines++] = dbg_src_text + i;
        }
    return true;
}

void dbg_print_line(const char *file, int line)
{
    if (!dbg_load_source(file) || line < 1 || line > dbg_src_nlines) {
        printf("%d\tin %s\n", line, file);
        return;
    }
    const char *p = dbg_src_lines[line - 1];
    size_t len = strcspn(p, "\n");
    printf("%d\t%.*s\n", line, (int)len, p);
}
