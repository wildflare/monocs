// Mermaid の図のうち、円グラフ（pie）と、棒グラフ・折れ線（xychart。xychart-beta も）。ほかの図は、書いた文字のまま出す
//   pie showData title 題            xychart-beta horizontal
//     "名前" : 値                      title "題"
//                                      x-axis "題" [a, b, c]    x-axis 題 1 --> 10 も
//                                      y-axis "題" 0 --> 100
//                                      bar "名前" [1, 2, 3]     line も
// 形は画像として描き（image_canvas）、文字は周りの桁に置く。色はグレーだけなので、円グラフの名前は線で結ぶ。
// 画像を出せないとき・狭くて入らないとき・horizontal は、文字の棒（█）で出す
#include "mdv.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_POINTS = 400, MAX_SERIES = 8 };
typedef struct { char *name; double *v; int n; bool line; } Series;
typedef struct {
    bool pie, show, across;
    char *title, *x_title, *y_title;
    char *label[MAX_POINTS];
    int nlabel;
    Series series[MAX_SERIES];
    int nseries, points;        // points: 横に並ぶ数
    bool ranged, numbers;       // y の範囲が書いてある、x が数の範囲
    double lo, hi;
} Chart;

// ---- 読む ----

static void skip(const char **p) { *p += strspn(*p, " \t\r"); }

static bool word(const char **p, const char *w)
{
    size_t n = strlen(w);
    if (strncmp(*p, w, n) || !strchr(" \t\r[\"", (*p)[n]))
        return false;
    *p += n;
    skip(p);
    return true;
}

static char *string(const char **p, const char *stop)       // "…" か、stop の文字の手前まで
{
    const char *s = *p;
    size_t n;
    if (*s == '"' || *s == '\'') {
        const char *e = strchr(s + 1, *s);
        n = e ? (size_t)(e - s - 1) : strlen(s + 1);
        *p = s + 1 + n + (e ? 1 : 0);
        s++;
    } else {
        n = strcspn(s, stop);
        *p = s + n;
        while (n && strchr(" \t\r", s[n - 1]))
            n--;
    }
    skip(p);
    return strndup(s, n);
}

static bool number(const char **p, double *v)
{
    char *e;
    *v = strtod(*p, &e);
    if (e == *p || !isfinite(*v))
        return false;
    *p = e;
    skip(p);
    return true;
}

static bool range(const char **p, double *a, double *b)     // 0 --> 100
{
    const char *s = *p;
    if (!number(&s, a) || strncmp(s, "-->", 3))
        return false;
    s += 3;
    skip(&s);
    if (!number(&s, b) || *b == *a)
        return false;
    *p = s;
    return true;
}

static void set(char **s, char *v)
{
    free(*s);
    *s = v;
}

static bool axis_title(const char **p, char **title)        // 範囲・[ の前にある題
{
    double a, b;
    const char *s = *p;
    if (*s && *s != '[' && !range(&s, &a, &b))
        set(title, string(p, " \t["));
    return true;
}

static bool read_series(Chart *c, const char *p, bool line)
{
    if (c->nseries == MAX_SERIES)
        return false;
    Series *s = &c->series[c->nseries++];
    *s = (Series){.line = line, .v = malloc(MAX_POINTS * sizeof(double))};
    if (*p != '[')
        s->name = string(&p, "[");
    if (*p++ != '[')
        return false;
    for (skip(&p); *p && *p != ']'; s->n++) {
        if (s->n == MAX_POINTS || !number(&p, &s->v[s->n]))
            return false;
        p += *p == ',';
        skip(&p);
    }
    c->points = s->n > c->points ? s->n : c->points;
    return *p == ']' && s->n;
}

static bool read_x(Chart *c, const char *p, double *a, double *b)
{
    axis_title(&p, &c->x_title);
    if (range(&p, a, b))
        return c->numbers = true;
    if (*p != '[')
        return !*p;
    for (p++, skip(&p); *p && *p != ']'; ) {
        if (c->nlabel == MAX_POINTS)
            return false;
        c->label[c->nlabel++] = string(&p, ",]");
        p += *p == ',';
        skip(&p);
    }
    return *p == ']';
}

static bool read_slice(Chart *c, const char *p)
{
    double v;
    if (*p != '"' && *p != '\'')
        return false;
    char *name = string(&p, ":");
    if (*p != ':' || c->nlabel == 64 || (p++, skip(&p), !number(&p, &v)) || v < 0) {
        free(name);
        return false;
    }
    c->label[c->nlabel++] = name;
    c->series[0].v[c->series[0].n++] = v;
    return true;
}

static bool read_chart(Chart *c, char *text)
{
    double a = 0, b = 0, sum = 0;
    bool head = false, front = false;
    for (char *line = text, *next; line; line = next) {
        if ((next = strchr(line, '\n')))
            *next++ = '\0';
        const char *p = line;
        skip(&p);
        if (!head && !strncmp(p, "---", 3)) {               // 初めの設定のかたまり
            front = !front;
        } else if (front) {
            if (!strncmp(p, "title:", 6))
                p += 6, skip(&p), set(&c->title, string(&p, ""));
        } else if (!*p || !strncmp(p, "%%", 2)) {
            ;
        } else if (!head) {
            head = true;
            if (word(&p, "pie")) {
                c->pie = true;
                c->nseries = 1;
                c->series[0].v = malloc(MAX_POINTS * sizeof(double));
                c->show = word(&p, "showData");
                if (word(&p, "title"))
                    set(&c->title, string(&p, ""));
            } else if (word(&p, "xychart-beta") || word(&p, "xychart")) {
                c->across = word(&p, "horizontal");
            } else {
                return false;
            }
        } else if (word(&p, "title")) {
            set(&c->title, string(&p, ""));
        } else if (!strncmp(p, "accTitle", 8) || !strncmp(p, "accDescr", 8)) {
            ;
        } else if (c->pie) {
            if (word(&p, "showData"))
                c->show = true;
            else if (!read_slice(c, p))
                return false;
        } else if (word(&p, "x-axis")) {
            if (!read_x(c, p, &a, &b))
                return false;
        } else if (word(&p, "y-axis")) {
            axis_title(&p, &c->y_title);
            c->ranged = range(&p, &c->lo, &c->hi) && c->hi > c->lo;
        } else if (word(&p, "bar")) {
            if (!read_series(c, p, false))
                return false;
        } else if (!word(&p, "line") || !read_series(c, p, true)) {
            return false;
        }
    }
    if (c->pie) {
        for (int i = 0; i < c->nlabel; i++)
            sum += c->series[0].v[i];
        return sum > 0 && isfinite(sum);
    }
    c->points = c->nlabel > c->points ? c->nlabel : c->points;
    for (int i = c->nlabel; i < c->points; i++) {           // 名前がなければ、範囲の数か、1 からの番号
        char s[40];
        snprintf(s, sizeof(s), "%.4g", !c->numbers ? i + 1 : c->points > 1 ? a + (b - a) * i / (c->points - 1) : a);
        c->label[c->nlabel++] = strdup(s);
    }
    return c->nseries;
}

static void free_chart(Chart *c)
{
    free(c->title);
    free(c->x_title);
    free(c->y_title);
    for (int i = 0; i < c->nlabel; i++)
        free(c->label[i]);
    for (int i = 0; i < c->nseries; i++) {
        free(c->series[i].name);
        free(c->series[i].v);
    }
}

// ---- 1 行の文字を組む ----

static Ch *row;                 // 今の行
static int nrow, crow;          // 文字の数、桁

static void fill(uint32_t c, int attr, int n)
{
    for (; n > 0; n--) {
        row = grow(row, nrow, sizeof(Ch));
        row[nrow++] = (Ch){c, attr, -1, 1};
        crow++;
    }
}

static void put(const char *s, int attr, int width)         // 長ければ … で切る
{
    int n, w = 0;
    Ch *c = decode(s, strlen(s), attr, &n);
    bool cut = width_of(c, n) > width;
    for (int i = 0; i < n && w + c[i].w <= width - cut; i++) {
        if (c[i].c == '\n' || c[i].c == '\t')
            continue;
        row = grow(row, nrow, sizeof(Ch));
        row[nrow++] = c[i];
        w += c[i].w;
    }
    crow += w;
    if (cut && width > 0)
        fill(L'…', attr, 1);
    free(c);
}

static int text_width(const char *s)
{
    int n;
    Ch *c = decode(s, strlen(s), 0, &n);
    int w = width_of(c, n);
    free(c);
    return w;
}

static void end_row(int at, int image, int k)               // image が負なら、文字だけの行
{
    if (image < 0)
        put_line(row, nrow, false);
    else
        put_image_line(row, nrow, at, image, k);
    nrow = crow = 0;
}

static void put_title(const char *s, int width)
{
    if (s && *s) {
        put(s, C_HEAD | BOLD, width);
        end_row(0, -1, 0);
    }
}

// ---- 描く ----
//
// 濃さは 0（地）〜 255 のグレー。端は、点の何割にかかるかで混ぜる

static double gray_of(int color)
{
    static const uint8_t gray[2][3] = {{238, 188, 128}, {8, 88, 138}};
    return color == C_SHADE ? term.back > 128 ? 188 : 88 : gray[term.back > 128][color == C_HEAD ? 0 : color == C_TEXT ? 1 : 2];
}

static double clamp(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

static void box(Image *im, double x0, double y0, double x1, double y1, double gray)
{
    for (int y = floor(y0); y < y1; y++)
        for (int x = floor(x0); x < x1; x++)
            image_blend(im, x, y, gray, clamp(fmin(x + 1, x1) - fmax(x, x0), 0, 1) * clamp(fmin(y + 1, y1) - fmax(y, y0), 0, 1));
}

static void stroke(Image *im, double x0, double y0, double x1, double y1, double width, double gray)
{
    double r = width / 2, dx = x1 - x0, dy = y1 - y0, len = dx * dx + dy * dy;
    for (int y = floor(fmin(y0, y1) - r); y <= fmax(y0, y1) + r; y++) {
        for (int x = floor(fmin(x0, x1) - r); x <= fmax(x0, x1) + r; x++) {
            double px = x + 0.5 - x0, py = y + 0.5 - y0, t = len > 0 ? clamp((px * dx + py * dy) / len, 0, 1) : 0;
            image_blend(im, x, y, gray, clamp(r + 0.5 - hypot(px - t * dx, py - t * dy), 0, 1));
        }
    }
}

static const uint8_t bar_color[3] = {C_DIM, C_SHADE, C_TEXT}, line_color[3] = {C_HEAD, C_TEXT, C_DIM};

static void put_names(const Chart *c, int left, int room, bool lines)      // 名前のある系列の説明。lines: 折れ線は線で
{
    int nb = 0, nl = 0;
    for (int k = 0; k < c->nseries; k++) {
        const Series *q = &c->series[k];
        bool line = lines && q->line;
        int color = line ? line_color[nl++ % 3] : bar_color[nb++ % 3];
        if (!q->name || !*q->name || crow + text_width(q->name) + 5 > room)
            continue;
        fill(' ', C_TEXT, crow ? 3 : left);
        fill(line ? L'━' : L'█', color, 2);
        fill(' ', C_TEXT, 1);
        put(q->name, C_TEXT, room);
    }
    if (nrow)
        end_row(0, -1, 0);
}

// ---- 文字の棒 ----

static bool same_as_before(const Chart *c, int k)           // 棒と折れ線に同じ数を書いたもの（よくある）は、1 回だけ出す
{
    for (int i = 0; i < k; i++)
        if (c->series[i].n == c->series[k].n && !c->series[k].name && !memcmp(c->series[i].v, c->series[k].v, c->series[k].n * sizeof(double)))
            return true;
    return false;
}

static void put_number(double v, int width)
{
    char s[40];
    snprintf(s, sizeof(s), "%.6g", v);
    fill(' ', C_TEXT, width - (int)strlen(s));
    put(s, C_TEXT, 40);
}

static void percent(char *s, double part)
{
    sprintf(s, "%.1f", part * 100);
    char *dot = strstr(s, ".0");
    strcpy(dot ? dot : s + strlen(s), "%");
}

static void draw_text(const Chart *c, int room)
{
    double max = 0, sum = 0;
    int name = 0, digits = 0, points = c->pie ? c->nlabel : c->points;
    char s[40];
    for (int k = 0; k < c->nseries; k++) {
        for (int i = 0; i < c->series[k].n; i++) {
            double v = c->series[k].v[i];
            max = v > max ? v : max;
            sum += v;
            int w = snprintf(s, sizeof(s), "%.6g", v);
            digits = w > digits ? w : digits;
        }
    }
    for (int i = 0; i < points; i++) {
        int w = text_width(c->label[i]);
        name = w > name ? w : name;
    }
    name = name > room / 3 ? room / 3 : name;
    int width = room - name - digits - 4 - (c->pie ? 7 : 0);
    put_title(c->title, room);
    if (c->y_title && *c->y_title) {
        put(c->y_title, C_DIM, room);
        end_row(0, -1, 0);
    }
    put_names(c, 0, room, false);
    for (int i = 0; i < points; i++) {
        for (int k = 0; k < c->nseries; k++) {
            const Series *q = &c->series[k];
            if (same_as_before(c, k))
                continue;
            if (k == 0)
                put(c->label[i], C_TEXT, name);
            fill(' ', C_TEXT, name + 1 - crow);
            if (i >= q->n) {
                end_row(0, -1, 0);
                continue;
            }
            put_number(q->v[i], digits);
            fill(' ', C_TEXT, 1);
            if (c->pie) {
                percent(s, q->v[i] / sum);
                fill(' ', C_TEXT, 6 - (int)strlen(s));
                put(s, C_TEXT, 6);
                fill(' ', C_TEXT, 1);
            }
            int eighths = max > 0 && q->v[i] > 0 && width > 0 ? lround(q->v[i] / max * width * 8) : 0;
            int color = bar_color[k % 3];
            fill(L'█', color, eighths / 8);
            if (eighths % 8)
                fill(L'█' + 8 - eighths % 8, color, 1);     // ▉▊▋▌▍▎▏ は █ の後に、細くなる順に並ぶ
            end_row(0, -1, 0);
        }
    }
}

// ---- 円グラフ ----

typedef struct { double from, mid, to; int row; bool right; char tail[48]; } Slice;

static int place(Slice *s, int n, bool right, int rows, double radius)      // 名前を置く行を決める。数を返す
{
    int order[64], k = 0;
    for (int i = 0; i < n; i++)                             // 右は時計回り、左は逆回りが、上から下
        if (s[right ? i : n - 1 - i].right == right)
            order[k++] = right ? i : n - 1 - i;
    for (int j = 0; j < k; j++) {
        int want = lround((rows * term.cell_h / 2.0 - radius * cos(s[order[j]].mid)) / term.cell_h - 0.5);
        s[order[j]].row = j && want <= s[order[j - 1]].row ? s[order[j - 1]].row + 1 : want < 0 ? 0 : want;
    }
    for (int j = k - 1, last = rows - 1; j >= 0; j--, last--) {
        last = s[order[j]].row < last ? s[order[j]].row : last;
        s[order[j]].row = last;
    }
    return k;
}

static void draw_pie(Image *im, const Slice *s, int n, double cx, double cy, double r, bool shown[])
{
    static const double depth[8] = {0.80, 0.42, 0.62, 0.30, 0.70, 0.36, 0.54, 0.24};
    double gap = fmax(1.5, term.cell_h / 10.0), strong = gray_of(C_HEAD), thin = fmax(1, term.cell_h / 16.0);
    int count = 0;
    for (int i = 0; i < n; i++) {                           // 名前への線。円が上から隠す
        if (!shown[i])
            continue;
        double side = s[i].right ? 1 : -1, y = (s[i].row + 0.5) * term.cell_h, elbow = cx + side * (r + term.cell_w);
        count++;
        stroke(im, cx + r * 0.97 * sin(s[i].mid), cy - r * 0.97 * cos(s[i].mid), elbow, y, thin, gray_of(C_DIM));
        stroke(im, elbow, y, s[i].right ? im_width(im) : 0, y, thin, gray_of(C_DIM));
    }
    for (int y = floor(cy - r) - 1; y <= cy + r + 1; y++) {
        for (int x = floor(cx - r) - 1; x <= cx + r + 1; x++) {
            double dx = x + 0.5 - cx, dy = y + 0.5 - cy, d = hypot(dx, dy), a = atan2(dx, -dy);
            double cover = clamp(r + 0.5 - d, 0, 1);
            if (cover <= 0)
                continue;
            a += a < 0 ? 2 * M_PI : 0;
            int i = 0;
            while (i < n - 1 && a >= s[i].to)
                i++;
            double t = depth[i == n - 1 && n > 1 && i % 8 == 0 ? 2 : i % 8];
            image_blend(im, x, y, term.back, cover);        // 下の線を消す
            if (count > 1) {                                // 隣との境目に、すき間を空ける
                double near = fmin(a - s[i].from, s[i].to - a);
                if (near < M_PI / 2)
                    cover *= clamp(d * sin(near) - gap / 2 + 0.5, 0, 1);
            }
            image_blend(im, x, y, term.back + (strong - term.back) * t, cover);
        }
    }
}

static bool put_pie(const Chart *c, int room)
{
    Slice s[64];
    bool shown[64];
    int n = c->nlabel, most = term.rows - 4 < 12 ? term.rows - 4 : 12, widest[2] = {0}, count[2] = {0};
    double sum = 0, at = 0, *v = c->series[0].v;
    for (int i = 0; i < n; i++)
        sum += v[i];
    for (int i = 0; i < n; i++) {
        s[i] = (Slice){.from = at, .mid = at + v[i] / sum * M_PI, .to = at + v[i] / sum * 2 * M_PI};
        at = s[i].to;
        s[i].right = s[i].mid <= M_PI;
        shown[i] = v[i] > 0;
        char p[16];
        percent(p, v[i] / sum);
        c->show ? snprintf(s[i].tail, sizeof(s[i].tail), "%.6g  %s", v[i], p) : snprintf(s[i].tail, sizeof(s[i].tail), "%s", p);
        if (!shown[i])                                      // 0 のものは線で結べないので、下に並べる
            continue;
        int w = text_width(c->label[i]) + 2 + strlen(s[i].tail) + 1;
        widest[s[i].right] = w > widest[s[i].right] ? w : widest[s[i].right];
        count[s[i].right]++;
    }
    int rows = most, need = count[0] > count[1] ? count[0] : count[1], cols;
    for (;; rows--) {
        cols = (rows * term.cell_h + 4 * term.cell_w + term.cell_w - 1) / term.cell_w;
        if (rows < 7 || rows < need)
            return false;
        if (cols + widest[0] + widest[1] <= room)
            break;
    }
    double r = rows * term.cell_h / 2.0 - 2;
    Slice right[64];                                        // 0 のものを除いて並べる
    int index[64], k = 0;
    for (int i = 0; i < n; i++)
        if (shown[i])
            index[k] = i, right[k++] = s[i];
    place(right, k, true, rows, r);
    place(right, k, false, rows, r);
    for (int i = 0; i < k; i++)
        s[index[i]] = right[i];
    Image *im = image_canvas(cols * term.cell_w, rows * term.cell_h);
    if (!im)
        return false;
    draw_pie(im, s, n, cols * term.cell_w / 2.0, rows * term.cell_h / 2.0, r, shown);
    put_title(c->title, room);
    if (c->title && *c->title)
        end_row(0, -1, 0);
    int image = add_image(im);
    for (int y = 0; y < rows; y++) {
        for (int side = 0; side < 2; side++) {
            for (int i = 0; i < n; i++) {
                if (!shown[i] || s[i].row != y || s[i].right != side)
                    continue;
                int w = text_width(c->label[i]) + 2 + strlen(s[i].tail);
                fill(' ', C_TEXT, side ? 1 : widest[0] - 1 - w);
                put(c->label[i], C_TEXT, room);
                fill(' ', C_TEXT, 2);
                put(s[i].tail, C_DIM, room);
            }
            fill(' ', C_TEXT, widest[0] + (side ? 0 : cols) - crow);
        }
        end_row(widest[0], image, y);
    }
    for (int i = 0; i < n; i++) {
        if (shown[i])
            continue;
        put(c->label[i], C_TEXT, room - 10);
        fill(' ', C_TEXT, 2);
        put(s[i].tail, C_DIM, 40);
        end_row(0, -1, 0);
    }
    return true;
}

// ---- 棒グラフと折れ線 ----

static double nice_step(double span)        // 目盛りの間: 1・2・2.5・5 × 10 のべき乗
{
    double raw = span / 4, mag = pow(10, floor(log10(raw))), f = raw / mag;
    return mag * (f <= 1 ? 1 : f <= 2 ? 2 : f <= 2.5 ? 2.5 : f <= 5 ? 5 : 10);
}

static void tick(char *s, double v) { sprintf(s, "%.6g", fabs(v) < 1e-300 ? 0 : v); }

static void draw_plot(Image *im, const Chart *c, double lo, double hi, double step, int rows)
{
    int W = im_width(im), bars = 0, nb = 0, nl = 0;
    double slot = (double)W / c->points, thin = fmax(1, term.cell_h / 20.0), faint = term.back + (gray_of(C_DIM) - term.back) * 0.4;
#define Y(v) ((0.5 + (hi - clamp(v, lo, hi)) / (hi - lo) * (rows - 1)) * term.cell_h)
    for (double k = ceil(lo / step - 1e-9); k * step <= hi + step * 1e-9; k++)
        stroke(im, 0, Y(k * step), W, Y(k * step), thin, faint);
    for (int k = 0; k < c->nseries; k++)
        bars += !c->series[k].line;
    for (int k = 0; k < c->nseries; k++) {
        const Series *s = &c->series[k];
        if (s->line)
            continue;
        double group = slot * 0.7, w = group / bars, gap = bars > 1 && w > 6 ? 2 : 0;
        for (int i = 0; i < s->n; i++) {
            double x = slot * i + (slot - group) / 2 + w * nb, y0 = Y(0), y1 = Y(s->v[i]);
            box(im, x, fmin(y0, y1), x + fmax(1, w - gap), fmax(y0, y1), gray_of(bar_color[nb % 3]));
        }
        nb++;
    }
    stroke(im, 0, Y(0), W, Y(0), thin * 1.5, gray_of(C_DIM));
    for (int k = 0; k < c->nseries; k++) {
        const Series *s = &c->series[k];
        double w = fmax(2, term.cell_h / 9.0), dot = slot > w * 4 ? w * 2.4 : w;
        if (!s->line)
            continue;
        for (int pass = 0; pass < 2; pass++) {              // 棒の上でも見えるように、先に地の色で縁を取る
            double more = pass ? 0 : w * 1.2, gray = pass ? gray_of(line_color[nl % 3]) : term.back;
            for (int i = 0; i < s->n; i++) {
                double x = slot * (i + 0.5), y = Y(s->v[i]);
                if (i + 1 < s->n)
                    stroke(im, x, y, x + slot, Y(s->v[i + 1]), w + more, gray);
                stroke(im, x, y, x, y, dot + more, gray);
            }
        }
        nl++;
    }
}

static void put_x_labels(const Chart *c, int left, int cols, int widest)
{
    double slot = (double)cols / c->points;
    int every = widest + 1 <= slot ? 1 : ceil((widest + 1) / slot);
    for (int i = 0; i < c->points; i += every) {
        int w = text_width(c->label[i]), at = left + lround(slot * (i + 0.5) - w / 2.0);
        at = at + w > left + cols ? left + cols - w : at;
        if (nrow && at <= crow)
            continue;
        fill(' ', C_TEXT, at - crow);
        put(c->label[i], C_TEXT, cols);
    }
    end_row(0, -1, 0);
}

static bool put_plot(const Chart *c, int room)
{
    double lo = INFINITY, hi = -INFINITY;
    bool bars = false;
    int widest = 0, left = 0;
    char s[40];
    for (int k = 0; k < c->nseries; k++) {
        bars |= !c->series[k].line;
        for (int i = 0; i < c->series[k].n; i++) {
            lo = fmin(lo, c->series[k].v[i]);
            hi = fmax(hi, c->series[k].v[i]);
        }
    }
    if (bars || (lo > 0 && lo < hi / 2))
        lo = fmin(lo, 0), hi = fmax(hi, 0);
    if (hi <= lo)
        hi = lo + 1;
    lo = c->ranged ? c->lo : lo;
    hi = c->ranged ? c->hi : hi;
    double step = nice_step(hi - lo);
    if (!isfinite(step) || step <= 0)
        return false;
    int rows = 13;
    if (c->ranged) {                                        // 目盛りが行の真ん中に来る高さを選ぶ
        double best = INFINITY;
        for (int n = 10; n <= 16; n++) {
            double off = 0;
            for (double k = ceil(lo / step - 1e-9); k * step <= hi + step * 1e-9; k++) {
                double at = (hi - k * step) / (hi - lo) * (n - 1);
                off = fmax(off, fabs(at - lround(at)));
            }
            if (off < best - 0.01)
                best = off, rows = n;
        }
    } else {                                       // 端を目盛りに合わせ、目盛りを行の真ん中に置く
        lo = floor(lo / step + 1e-9) * step;
        hi = ceil(hi / step - 1e-9) * step;
        int parts = lround((hi - lo) / step), each = lround(12.0 / parts);
        rows = parts * (each < 1 ? 1 : each) + 1;
    }
    if (rows > term.rows - 5)
        rows = term.rows - 5;
    for (double k = ceil(lo / step - 1e-9); k * step <= hi + step * 1e-9; k++) {
        tick(s, k * step);
        left = (int)strlen(s) + 1 > left ? (int)strlen(s) + 1 : left;
    }
    for (int i = 0; i < c->points; i++) {
        int w = text_width(c->label[i]);
        widest = w > widest ? w : widest;
    }
    int cols = room - left, want = c->points * (widest + 3 > 9 ? widest + 3 : 9);
    want = want < 36 ? 36 : want;
    cols = cols > want ? want : cols;
    if (rows < 5 || cols < 16 || c->points > cols * term.cell_w / 2 || (bars && !c->numbers && (double)cols / c->points < widest + 1))
        return false;                                       // 名前が入らない棒は、横に並べた文字の棒のほうが読める
    Image *im = image_canvas(cols * term.cell_w, rows * term.cell_h);
    if (!im)
        return false;
    draw_plot(im, c, lo, hi, step, rows);
    put_title(c->title, room);
    put_names(c, left, room, true);
    if (c->y_title && *c->y_title) {
        put(c->y_title, C_DIM, room);
        end_row(0, -1, 0);
    }
    int image = add_image(im);
    for (int y = 0; y < rows; y++) {
        for (double k = ceil(lo / step - 1e-9); k * step <= hi + step * 1e-9; k++) {
            if (lround((hi - k * step) / (hi - lo) * (rows - 1)) != y || nrow)
                continue;
            tick(s, k * step);
            fill(' ', C_DIM, left - 1 - (int)strlen(s));
            put(s, C_DIM, left);
        }
        fill(' ', C_TEXT, left + cols - crow);
        end_row(left, image, y);
    }
    put_x_labels(c, left, cols, widest);
    if (c->x_title && *c->x_title) {
        int w = text_width(c->x_title);
        fill(' ', C_DIM, left + (w < cols ? (cols - w) / 2 : 0));
        put(c->x_title, C_DIM, cols);
        end_row(0, -1, 0);
    }
    return true;
}

bool put_chart(char *text, int room)
{
    Chart c = {0};
    bool ok = read_chart(&c, text);
    if (ok) {
        put_blank_before();
        if (term.gfx == G_NONE || c.across || !(c.pie ? put_pie(&c, room) : put_plot(&c, room)))
            draw_text(&c, room);
    }
    free_chart(&c);
    free(row);
    row = nullptr;
    nrow = crow = 0;
    return ok;
}
