// 表。幅が足りなければ、広い列から縮めて、ますの中で折り返す
#include "mdv.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct { const Ch *s; int n; } Piece;
typedef struct { Ch *s; int n, align; bool head; Piece *piece; int npiece; } Cell;
static Cell *cell;
static int ncell, cols;
static Cell *now;                   // 折り返しの結果を入れるます

void table_begin(int n)
{
    cols = n;
    ncell = 0;
}

void table_cell(const Ch *s, int n, int align, bool head)
{
    cell = grow(cell, ncell, sizeof(Cell));
    Ch *c = malloc((n + 1) * sizeof(Ch));
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (s[i].c == '\\' && i + 1 < n && s[i + 1].c == '|')   // コードの中の「\|」（GitHub と同じく | だけに）
            continue;
        c[k] = s[i];
        c[k++].attr |= head ? BOLD : 0;
    }
    cell[ncell++] = (Cell){.s = c, .n = k, .align = align, .head = head};
}

static void add_piece(const Ch *s, int n, int)
{
    now->piece = grow(now->piece, now->npiece, sizeof(Piece));
    now->piece[now->npiece++] = (Piece){s, n};
}

// 列の幅。どの列も入るなら要るだけ。入らなければ、狭い列はそのまま、残りの列で分け合う
static void fit(int *w, int room)
{
    bool fixed[cols] = {};
    int sum = 0, left = room, rest = cols;
    for (int i = 0; i < cols; i++)
        sum += w[i];
    if (sum <= room)
        return;
    for (bool again = true; again;) {
        again = false;
        for (int i = 0; i < cols; i++) {
            if (!fixed[i] && rest && w[i] <= left / rest) {
                fixed[i] = again = true;
                left -= w[i];
                rest--;
            }
        }
    }
    for (int i = 0; i < cols; i++) {
        if (!fixed[i]) {
            w[i] = left / rest > 4 ? left / rest : 4;
            left -= w[i];
            rest--;
        }
    }
}

static Ch *fill(Ch *o, uint32_t c, int n, int color)
{
    while (n-- > 0)
        *o++ = (Ch){c, color, -1, 1};
    return o;
}

static void border(const int *w, int total, uint32_t line, uint32_t cross, int color)
{
    Ch *l = malloc(total * sizeof(Ch)), *o = l;
    for (int c = 0; c < cols; c++) {
        o = fill(o, line, w[c] + (c > 0) + (c < cols - 1), color | NOCOPY);
        if (c < cols - 1)
            o = fill(o, cross, 1, color | NOCOPY);
    }
    put_line(l, o - l, false);
    free(l);
}

void table_end(void)
{
    if (!cols || !ncell)
        return;
    int w[cols] = {}, rows = ncell / cols, room = room_left(term.full) - 3 * (cols - 1), total = 3 * (cols - 1);
    for (int i = 0; i < ncell; i++) {
        int k = 0;
        for (int j = 0; j <= cell[i].n; j++) {      // <br> があれば、いちばん長い行
            if (j == cell[i].n || cell[i].s[j].c == '\n') {
                w[i % cols] = k > w[i % cols] ? k : w[i % cols];
                k = 0;
            } else {
                k += cell[i].s[j].w;
            }
        }
    }
    fit(w, room < cols * 4 ? cols * 4 : room);
    bool tall = false;
    int most = 0;
    for (int i = 0; i < ncell; i++) {
        now = &cell[i];
        wrap(now->s, now->n, w[i % cols], add_piece);
        tall |= now->npiece > 1;
        most = now->n > most ? now->n : most;
    }
    for (int c = 0; c < cols; c++)
        total += w[c];
    Ch *l = malloc((total + most * cols + 1) * sizeof(Ch));
    for (int r = 0; r < rows; r++) {
        Cell *row = &cell[r * cols];
        int h = 0;
        for (int c = 0; c < cols; c++)
            h = row[c].npiece > h ? row[c].npiece : h;
        for (int y = 0; y < h; y++) {
            Ch *o = l;
            for (int c = 0; c < cols; c++) {
                Piece p = y < row[c].npiece ? row[c].piece[y] : (Piece){0};
                int space = w[c] - width_of(p.s, p.n);
                space = space < 0 ? 0 : space;
                int before = row[c].align == 3 ? space : row[c].align == 2 ? space / 2 : 0;     // MD_ALIGN_RIGHT・CENTER
                o = fill(o, ' ', before, NOCOPY);
                if (p.n)
                    memcpy(o, p.s, p.n * sizeof(Ch));
                o = fill(o + p.n, ' ', c < cols - 1 ? space - before : 0, NOCOPY);
                if (c < cols - 1) {
                    o = fill(o, ' ', 1, NOCOPY);
                    o = fill(o, L'│', 1, C_DIM | TAB);
                    o = fill(o, ' ', 1, NOCOPY);
                }
            }
            put_line(l, o - l, false);
        }
        if (row[0].head && r + 1 < rows && !row[cols].head)
            border(w, total, L'━', L'┿', C_DIM);
        else if (tall && r + 1 < rows)
            border(w, total, L'─', L'┼', C_DIM);
    }
    free(l);
    for (int i = 0; i < ncell; i++) {
        free(cell[i].s);
        free(cell[i].piece);
    }
    ncell = 0;
}
