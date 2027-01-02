// マークダウンを、画面の幅に合わせた行の並びにする。読むのは MD4C（かたまり・飾りの始まりと終わり、文字を順に知らせてくる）
#include "mdv.h"
#include <ctype.h>
#include <entity.h>
#include <md4c.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <wchar.h>
#include <wctype.h>

static Doc *doc;
static const char *doc_path;

static Ch *buf;                     // 今の段落（見出し・表のます）の文字
static int nbuf;
static int bold, italic, strike, code, link = -1, images_open;
static bool soft;                   // 直前が、書く人の都合の改行
static bool gap;                    // 次のかたまりの前を空ける
static int pos;
static int heading;                 // 見出しの中なら 1〜6
static const char *source;          // 読んでいる文書
static size_t source_len;
static MD_BLOCKTYPE verbatim;       // コード・HTML のかたまりの中
static bool in_table;

static int npicture;                // 段落の後に出す画像の数（doc->image の終わりのほう）
static int alt_from = -1;           // 画像の代わりの文の始まり
static char *image_src;

// 引用・一覧の入れ子。行の頭に、外から順に飾りを付ける
typedef struct { enum { QUOTE, ITEM, LIST } kind; int w, nmark, number; bool used, ordered; Ch mark[12]; } Box;
static Box *box;
static int nbox;

// ---- 文字 ----

int utf8_put(char *s, uint32_t c)
{
    if (c < 0x80)
        return s[0] = c, 1;
    int n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    for (int i = n - 1; i > 0; i--, c >>= 6)
        s[i] = 0x80 | (c & 0x3F);
    s[0] = (0xF00 >> n) | c;
    return n;
}

int utf8_get(const char *s, size_t len, uint32_t *c)
{
    static const uint32_t least[] = {0, 0, 0x80, 0x800, 0x10000};
    unsigned char b = len ? *s : 0;
    int n = b < 0x80 ? 1 : b < 0xC0 ? 0 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : b < 0xF8 ? 4 : 0;
    if (!b || !n || (size_t)n > len)
        return 0;
    *c = n == 1 ? b : b & (0x7F >> n);
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80)
            return 0;
        *c = *c << 6 | (s[i] & 0x3F);
    }
    return n > 1 && (*c < least[n] || *c > 0x10FFFF || (*c >= 0xD800 && *c < 0xE000)) ? 0 : n;
}

Ch *decode(const char *s, size_t len, uint16_t attr, int *n)
{
    Ch *r = malloc((len + 1) * sizeof(Ch));
    *n = 0;
    for (size_t i = 0; i < len;) {
        uint32_t c;
        int k = utf8_get(s + i, len - i, &c);
        if (!k) {
            c = 0xFFFD;
            k = 1;
        }
        i += k;
        if (c == '\n' || c == '\t') {
            r[(*n)++] = (Ch){c, attr, -1, 0};
            continue;
        }
        if (c < ' ' || (c >= 0x7F && c < 0xA0))         // 端末への命令を、文章の中から出さない
            continue;
        int w = wcwidth(c);
        r[(*n)++] = (Ch){c, attr, -1, w < 0 ? 1 : w};
    }
    return r;
}

int width_of(const Ch *s, int n)
{
    int w = 0;
    for (int i = 0; i < n; i++)
        w += s[i].w;
    return w;
}

static uint16_t attr_now(void)
{
    int color = code ? C_CODE : heading == 6 ? C_DIM : heading ? C_HEAD : C_TEXT;
    return color | (bold || heading ? BOLD : 0) | (italic ? ITALIC : 0) | (strike ? STRIKE : 0) | (link >= 0 ? UNDER : 0);
}

static void push(Ch c)
{
    buf = grow(buf, nbuf, sizeof(Ch));
    buf[nbuf++] = c;
}

static void push_char(uint32_t c)
{
    Ch ch = {c, attr_now(), link, wcwidth(c) < 0 ? 1 : wcwidth(c)};
    if (soft && nbuf && buf[nbuf - 1].c != '\n' && !(buf[nbuf - 1].w == 2 && ch.w == 2))   // 日本語の間の改行は、詰める
        push((Ch){' ', ch.attr, link, 1});
    soft = false;
    push(ch);
}

// MD4C は、コードの行の頭のタブを空白に直して渡す。コピーしたときにタブに戻るよう、元の文（行の中身の直前）を見て印を付ける
static void mark_tabs(const char *s)
{
    if (verbatim != MD_BLOCK_CODE || s <= source || s > source + source_len || (s[-1] != '\t' && s[-1] != ' '))
        return;
    int k = 0, col = 0;
    while (k < nbuf && buf[nbuf - 1 - k].c == ' ')
        k++;
    if (k < nbuf && buf[nbuf - 1 - k].c != '\n')
        return;
    const char *p = s, *t = s;
    while (p > source && p[-1] != '\n')
        p--;
    while (t > p && (t[-1] == '\t' || t[-1] == ' '))
        t--;
    for (int pass = 0, start = 0; pass < 2; pass++, start = col - k, col = 0) {     // 初めに全体の桁を数え、次に印を付ける
        for (const char *q = p; q < s; q++) {
            int next = *q == '\t' ? (col / 4 + 1) * 4 : col + 1;
            for (int i = col; pass && *q == '\t' && q >= t && col >= start && i < next; i++)
                buf[nbuf - k + i - start].attr |= i == col ? TAB : NOCOPY;
            col = next;
        }
    }
}

static void push_text(const char *s, size_t len)
{
    mark_tabs(s);
    int n;
    Ch *c = decode(s, len, 0, &n);
    for (int i = 0; i < n; i++) {
        if (c[i].c == '\t')
            for (int k = 0; k < (verbatim ? 4 : 1); k++) {
                push_char(' ');
                buf[nbuf - 1].attr |= !verbatim ? 0 : k ? NOCOPY : TAB;
            }
        else if (c[i].c == '\n')
            push((Ch){'\n', 0, -1, 0});
        else
            push_char(c[i].c);
    }
    free(c);
}

static void push_entity(const char *s, size_t len)
{
    unsigned c[2] = {0};
    if (len > 3 && s[1] == '#') {
        c[0] = tolower(s[2]) == 'x' ? strtoul(s + 3, nullptr, 16) : strtoul(s + 2, nullptr, 10);
        if (c[0] < ' ' || (c[0] >= 0x7F && c[0] < 0xA0) || c[0] > 0x10FFFF)
            c[0] = 0xFFFD;
    } else {
        const ENTITY *e = entity_lookup(s, len);
        if (!e) {
            push_text(s, len);
            return;
        }
        memcpy(c, e->codepoints, sizeof(c));
    }
    for (int i = 0; i < 2 && c[i]; i++)
        push_char(c[i] == 0xA0 ? ' ' : c[i]);
}

static char *attribute(const MD_ATTRIBUTE *a)       // 制御文字を除いて写す（&amp; だけ直す）
{
    char *r = malloc(a->size + 1);
    size_t n = 0;
    for (size_t i = 0; i < a->size; i++) {
        if ((unsigned char)a->text[i] < ' ' || a->text[i] == 0x7F)
            continue;
        r[n++] = a->text[i];
        if (a->text[i] == '&' && !strncmp(a->text + i, "&amp;", a->size - i < 5 ? a->size - i : 5) && a->size - i >= 5)
            i += 4;
    }
    r[n] = '\0';
    return r;
}

// ---- 折り返し ----

static bool wide_break(const Ch *a, const Ch *b)        // a と b の間で折り返してよいか
{
    static const wchar_t no_start[] = L"、。，．・：；？！゛゜ヽヾゝゞ々ー」』】〕〉》）］｝ぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ,.:;?!)]}…‥",
                         no_end[] = L"「『【〔〈《（［｛([{";
    if (a->c == ' ')
        return b->c != ' ';
    if (a->w != 2 && b->w != 2)
        return false;
    return b->c != ' ' && !wcschr(no_start, b->c) && !wcschr(no_end, a->c);
}

void wrap(const Ch *s, int n, int width, Emit *emit)
{
    int from = 0;
    width = width < 4 ? 4 : width;
    do {
        int i = from, w = 0, at = -1;
        for (; i < n && s[i].c != '\n'; i++) {
            if (i > from && wide_break(&s[i - 1], &s[i]))
                at = i;
            if (w + s[i].w > width && s[i].c != ' ')
                break;
            w += s[i].w;
        }
        bool end = i == n || s[i].c == '\n';
        int next = end ? i + 1 : at > from ? at : i, to = end ? i : next;
        while (to > from && s[to - 1].c == ' ')
            to--;
        bool space = !end && (to < next || (next < n && s[next].c == ' '));
        emit(s + from, to - from, end ? 0 : space ? MORE_SPACE : MORE);
        from = next;
        while (!end && from < n && s[from].c == ' ')
            from++;
    } while (from < n);
}

// ---- 行を足す ----

static Line *add_line(int room)
{
    doc->line = grow(doc->line, doc->nline, sizeof(Line));
    Line *l = &doc->line[doc->nline++];
    *l = (Line){.ch = malloc((room + nbox * 12 + 1) * sizeof(Ch)), .image = -1, .pos = pos};
    return l;
}

static void add_prefix(Line *l, bool blank)
{
    for (int i = 0; i < nbox; i++) {
        Box *b = &box[i];
        if (b->kind == QUOTE) {
            l->ch[l->n++] = (Ch){L'▌', C_QUOTE | NOCOPY, -1, 1};
            l->ch[l->n++] = (Ch){' ', NOCOPY, -1, 1};
        } else if (b->kind == ITEM) {
            bool mark = !b->used && !blank;
            for (int k = 0; k < (mark ? b->nmark : b->w); k++)
                l->ch[l->n++] = mark ? b->mark[k] : (Ch){' ', 0, -1, 1};
            b->used |= !blank;
        }
    }
    l->prefix = l->n;
}

void put_line(const Ch *s, int n, int more)
{
    Line *l = add_line(n);
    add_prefix(l, false);
    if (n)
        memcpy(l->ch + l->n, s, n * sizeof(Ch));
    l->n += n;
    l->more = more;
    for (int i = 0; i < n; i++)
        pos += s[i].c != ' ';
}

void put_blank_before(void)
{
    if (gap && doc->nline)
        add_prefix(add_line(0), true);
    gap = false;
}

int room_left(int width)
{
    for (int i = 0; i < nbox; i++)
        width -= box[i].kind == QUOTE ? 2 : box[i].kind == ITEM ? box[i].w : 0;
    return width < 8 ? 8 : width;
}

static void rule(uint32_t c, int color, int width)
{
    Ch *s = malloc(width * sizeof(Ch));
    for (int i = 0; i < width; i++)
        s[i] = (Ch){c, color | NOCOPY, -1, 1};
    int keep = pos;
    put_line(s, width, false);
    pos = keep;
    free(s);
}

// ---- 画像 ----

char *resolve(const char *base, const char *target)
{
    const char *slash = base && target[0] != '/' && !(target[0] && target[1] == ':') ? strrchr(base, '/') : nullptr;
    int dir = slash ? slash - base + 1 : 0;
    char *r = malloc(dir + strlen(target) + 2), *w = r;
    memcpy(r, base ? base : "", dir);
    w += dir;
    for (const char *p = target; *p && *p != '#' && *p != '?'; p++) {
        int c;
        if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2]) && sscanf(p + 1, "%2x", &c) == 1 && c >= ' ')
            *w++ = c, p += 2;
        else
            *w++ = *p;
    }
    *w = '\0';
    // 「./」と「名前/..」をまとめる
    char *o = r;
    for (char *p = r; *p;) {
        char *e = strchrnul(p, '/');
        size_t n = e - p;
        char *last = o;
        while (last > r && last - 1 > r && last[-2] != '/')
            last--;
        last = last > r ? last - 1 : r;
        bool up = n == 2 && p[0] == '.' && p[1] == '.';
        if (up && o > r + (*r == '/') && strncmp(last, "../", 3)) {
            o = last;
        } else if (!(n == 1 && *p == '.') && (n || p == r)) {
            memmove(o, p, n);
            o += n;
            if (*e)
                *o++ = '/';
        }
        p = *e ? e + 1 : e;
    }
    *o = '\0';
    return r;
}

static bool remote(const char *s) { return strstr(s, "://") || !strncmp(s, "data:", 5) || !strncmp(s, "mailto:", 7); }

static Image *open_picture(const char *src)
{
    if (term.gfx == G_NONE || in_table || remote(src))
        return nullptr;
    char *path = resolve(doc_path, src);
    Image *im = image_open(path, room_left(term.full) * term.cell_w, (term.rows > 6 ? term.rows - 3 : 3) * term.cell_h);
    free(path);
    return im;
}

static void picture_end(int from)               // buf[from..] は、代わりの文
{
    Image *im = open_picture(image_src);
    if (im) {
        nbuf = from;
        doc->image = grow(doc->image, doc->nimage, sizeof(Image *));
        doc->image[doc->nimage++] = im;
        npicture++;
        return;
    }
    int n = nbuf - from, open = link;
    Ch *alt = malloc((n + 1) * sizeof(Ch));
    memcpy(alt, buf + from, n * sizeof(Ch));
    nbuf = from;
    if (link < 0) {                             // 画像のファイルへのリンクにする
        doc->link = grow(doc->link, doc->nlink, sizeof(char *));
        doc->link[doc->nlink] = strdup(image_src);
        link = doc->nlink++;
    }
    push_text("[image: ", 8);
    if (n) {
        for (int i = 0; i < n; i++)
            push_char(alt[i].c);
    } else {
        const char *name = strrchr(image_src, '/');
        push_text(name ? name + 1 : image_src, strlen(name ? name + 1 : image_src));
    }
    push_text("]", 1);
    link = open;
    free(alt);
}

int add_image(Image *im)
{
    doc->image = grow(doc->image, doc->nimage, sizeof(Image *));
    doc->image[doc->nimage] = im;
    return doc->nimage++;
}

void put_image_line(const Ch *s, int n, int at, int image, int row)
{
    put_line(s, n, false);
    Line *l = &doc->line[doc->nline - 1];
    l->image = image;
    l->row = row;
    l->at = width_of(l->ch, l->prefix) + at;
}

static void put_pictures(void)
{
    for (int k = doc->nimage - npicture; k < doc->nimage; k++) {
        put_blank_before();
        for (int row = 0; row < image_rows(doc->image[k]); row++) {
            put_image_line(nullptr, 0, 0, k, row);
        }
        gap = true;
    }
    npicture = 0;
}

// ---- 段落と見出し ----

static void flush_text(int width)
{
    while (nbuf && (buf[nbuf - 1].c == ' ' || buf[nbuf - 1].c == '\n'))
        nbuf--;
    if (nbuf) {
        put_blank_before();
        wrap(buf, nbuf, room_left(width), put_line);
    }
    nbuf = 0;
    soft = false;
    if (npicture) {
        gap |= doc->nline > 0;
        put_pictures();
    }
}

static void flush_inline(void) { flush_text(term.width); }

// GitHub と同じ作り方の、見出しへの行き先の名前: 小文字にし、記号を除き、空白を - に。同じ名前には -1、-2…
static char *slug(const Ch *s, int n)
{
    char *r = malloc(n * 4 + 16), *w = r;
    for (int i = 0; i < n; i++) {
        uint32_t c = towlower(s[i].c);
        if (c == ' ')
            *w++ = '-';
        else if (iswalnum(c) || c == '-' || c == '_')
            w += utf8_put(w, c);
    }
    *w = '\0';
    for (int k = 0;; k++) {
        k ? sprintf(w, "-%d", k) : 0;
        bool used = false;
        for (int i = 0; i < doc->nanchor && !used; i++)
            used = !strcmp(doc->anchor[i].name, r);
        if (!used)
            return r;
    }
}

// 6 段階は、どの端末でも同じに見えるように、線と印だけで見分ける（文字の大きさも色も変えない。どれも太字）:
// # 太い線、## 細い線、### ■、#### ▪、##### 印なし、###### グレー
static void put_heading(void)
{
    while (nbuf && buf[nbuf - 1].c == ' ')
        nbuf--;
    put_blank_before();
    doc->anchor = grow(doc->anchor, doc->nanchor, sizeof(Anchor));
    doc->anchor[doc->nanchor] = (Anchor){slug(buf, nbuf), doc->nline};
    char *title = malloc(nbuf * 4 + 1), *t = title;
    for (int i = 0; i < nbuf; i++)
        t += utf8_put(t, buf[i].c);
    *t = '\0';
    doc->heading = grow(doc->heading, doc->nheading, sizeof(Heading));
    doc->heading[doc->nheading++] = (Heading){title, heading, doc->nanchor++};
    int level = heading;
    if (level == 3 || level == 4) {
        nbuf ? push(buf[nbuf - 1]), push(buf[nbuf - 1]) : (void)0;      // 頭に印を入れる場所
        if (nbuf) {
            memmove(buf + 2, buf, (nbuf - 2) * sizeof(Ch));
            buf[0] = (Ch){level == 3 ? L'■' : L'▪', C_HEAD | BOLD | NOCOPY, -1, 1};
            buf[1] = (Ch){' ', NOCOPY, -1, 1};
        }
    }
    flush_inline();
    if (level < 3)
        rule(level == 1 ? L'━' : L'─', level == 1 ? C_HEAD : C_DIM, room_left(term.width));
    gap = true;
}

static void code_line(const Ch *s, int n, bool more)    // 右の端まで地の色で埋める
{
    int width = room_left(term.width), w = width_of(s, n) + 1;
    Ch *l = malloc((n + width + 2) * sizeof(Ch));
    int k = 0;
    l[k++] = (Ch){' ', C_BLOCK | NOCOPY, -1, 1};
    for (int i = 0; i < n; i++)
        l[k] = s[i], l[k++].attr = C_BLOCK | (s[i].attr & (TAB | NOCOPY));
    for (; w < width; w++)
        l[k++] = (Ch){' ', C_BLOCK | NOCOPY, -1, 1};
    put_line(l, k, more);
    free(l);
}

static void code_wrap(const Ch *s, int n, int width)    // 空白で切らず、幅いっぱいで折り返す
{
    int from = 0;
    do {
        int i = from, w = 0;
        while (i < n && w + s[i].w <= width)
            w += s[i++].w;
        i += i == from && i < n;
        code_line(s + from, i - from, i < n);
        from = i;
    } while (from < n);
}

static bool mermaid;                // 今のコードのかたまりは、Mermaid の図

static void put_code(void)
{
    if (mermaid) {
        char *text = malloc(nbuf * 4 + 1), *t = text;
        for (int i = 0; i < nbuf; i++)
            t += utf8_put(t, buf[i].c);
        *t = '\0';
        bool ok = put_chart(text, room_left(term.width));
        free(text);
        if (ok) {
            nbuf = 0;
            gap = true;
            return;
        }
    }
    put_blank_before();
    if (nbuf && buf[nbuf - 1].c == '\n')
        nbuf--;
    for (int from = 0, i = 0; i <= nbuf; i++) {
        if (i == nbuf || buf[i].c == '\n') {
            code_wrap(buf + from, i - from, room_left(term.width) - 2);
            from = i + 1;
        }
    }
    nbuf = 0;
    gap = true;
}

// ---- HTML ----
//
// <br>・<img>・<hr> だけを読み、ほかのタグと注釈は捨てて、中の文字を残す

static char *tag_attribute(const char *tag, const char *end, const char *name)
{
    size_t l = strlen(name);
    for (const char *p = tag; p + l + 1 < end; p++) {
        if (!isspace((unsigned char)*p) || strncasecmp(p + 1, name, l) || p[1 + l] != '=')
            continue;
        p += l + 2;
        char q = *p == '"' || *p == '\'' ? *p++ : ' ';
        const char *e = p;
        while (e < end && *e != q && *e != '>')
            e++;
        return attribute(&(MD_ATTRIBUTE){.text = p, .size = e - p});
    }
    return strdup("");
}

static void push_html(const char *s, size_t len)
{
    const char *end = s + len;
    while (s < end) {
        if (*s != '<') {
            const char *e = s;
            while (e < end && *e != '<' && *e != '&' && !isspace((unsigned char)*e))
                e++;
            if (e > s) {
                push_text(s, e - s);
            } else if (*s == '&') {
                while (e < end && *e != ';' && !isspace((unsigned char)*e))
                    e++;
                e += e < end && *e == ';';
                push_entity(s, e - s);
            } else {
                while (e < end && isspace((unsigned char)*e))
                    e++;
                soft = true;
            }
            s = e;
            continue;
        }
        bool comment = end - s >= 4 && !strncmp(s, "<!--", 4);
        const char *e = comment ? memmem(s, end - s, "-->", 3) : memchr(s, '>', end - s);
        e = e ? e + (comment ? 3 : 1) : end;
        if (!strncasecmp(s, "<br", 3)) {
            push((Ch){'\n', 0, -1, 0});
        } else if (!strncasecmp(s, "<img", 4)) {
            char *alt = tag_attribute(s, e, "alt");
            int from = nbuf;
            free(image_src);
            image_src = tag_attribute(s, e, "src");
            push_text(alt, strlen(alt));
            picture_end(from);
            free(alt);
        }
        s = e;
    }
}

// ---- MD4C からの知らせ ----

static Box *add_box(int kind)
{
    box = grow(box, nbox, sizeof(Box));
    box[nbox] = (Box){.kind = kind};
    return &box[nbox++];
}

static void set_mark(Box *b, const char *s, int color)
{
    Ch *c = decode(s, strlen(s), color, &b->nmark);
    b->nmark = b->nmark > 12 ? 12 : b->nmark;
    memcpy(b->mark, c, b->nmark * sizeof(Ch));
    b->w = width_of(b->mark, b->nmark);
    free(c);
}

static int enter_block(MD_BLOCKTYPE type, void *detail, void *)
{
    if (type != MD_BLOCK_DOC && type != MD_BLOCK_TH && type != MD_BLOCK_TD)
        flush_inline();
    switch (type) {
    case MD_BLOCK_QUOTE:
        put_blank_before();
        add_box(QUOTE);
        break;
    case MD_BLOCK_UL:
        put_blank_before();
        add_box(LIST);
        break;
    case MD_BLOCK_OL: {
        put_blank_before();
        Box *b = add_box(LIST);
        b->ordered = true;
        b->number = ((MD_BLOCK_OL_DETAIL *)detail)->start;
        break;
    }
    case MD_BLOCK_LI: {
        MD_BLOCK_LI_DETAIL *d = detail;
        char mark[16] = "• ";
        put_blank_before();
        int depth = 0;
        for (int i = 0; i < nbox; i++)
            depth += box[i].kind == LIST;
        if (box[nbox - 1].ordered)
            snprintf(mark, sizeof(mark), "%d. ", box[nbox - 1].number++);
        else if (depth > 1)
            strcpy(mark, depth % 2 ? "• " : "- ");
        if (d->is_task)
            strcpy(mark, d->task_mark == ' ' ? "[ ] " : "[x] ");
        set_mark(add_box(ITEM), mark, C_MARK);
        break;
    }
    case MD_BLOCK_HR:
        put_blank_before();
        rule(L'─', C_DIM, room_left(term.width));
        gap = true;
        break;
    case MD_BLOCK_H: heading = ((MD_BLOCK_H_DETAIL *)detail)->level; break;
    case MD_BLOCK_CODE: {
        const MD_ATTRIBUTE *lang = &((MD_BLOCK_CODE_DETAIL *)detail)->lang;
        mermaid = lang->size == 7 && !strncasecmp(lang->text, "mermaid", 7);
        verbatim = type;
        break;
    }
    case MD_BLOCK_HTML: verbatim = type; break;
    case MD_BLOCK_TABLE:
        put_blank_before();
        in_table = true;
        table_begin(((MD_BLOCK_TABLE_DETAIL *)detail)->col_count);
        break;
    default: break;
    }
    return 0;
}

static int leave_block(MD_BLOCKTYPE type, void *detail, void *)
{
    switch (type) {
    case MD_BLOCK_H:
        put_heading();
        heading = 0;
        break;
    case MD_BLOCK_CODE:
        put_code();
        verbatim = 0;
        break;
    case MD_BLOCK_HTML: {
        char *s = malloc(nbuf * 4 + 1), *w = s;     // タグが 2 回の知らせにまたがることがあるので、まとめてから読む
        for (int i = 0; i < nbuf; i++)
            w += utf8_put(w, buf[i].c);
        nbuf = 0;
        verbatim = 0;
        push_html(s, w - s);
        free(s);
        bool some = nbuf || npicture;
        flush_inline();
        gap |= some;
        break;
    }
    case MD_BLOCK_P:
        flush_inline();
        gap = true;
        break;
    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
        table_cell(buf, nbuf, ((MD_BLOCK_TD_DETAIL *)detail)->align, type == MD_BLOCK_TH);
        nbuf = 0;
        soft = false;
        break;
    case MD_BLOCK_TABLE:
        table_end();
        in_table = false;
        gap = true;
        break;
    case MD_BLOCK_LI: {
        flush_inline();
        if (!box[nbox - 1].used)                    // 中身のない項目
            put_line(nullptr, 0, false);
        nbox--;
        break;
    }
    case MD_BLOCK_QUOTE:
    case MD_BLOCK_UL:
    case MD_BLOCK_OL:
        flush_inline();
        nbox--;
        gap = true;
        if (type != MD_BLOCK_QUOTE && nbox && box[nbox - 1].kind == ITEM)
            gap = false;                            // 一覧の中の一覧の後は、詰める
        break;
    case MD_BLOCK_DOC: flush_inline(); break;
    default: break;
    }
    return 0;
}

static int enter_span(MD_SPANTYPE type, void *detail, void *)
{
    switch (type) {
    case MD_SPAN_EM: italic++; break;
    case MD_SPAN_STRONG: bold++; break;
    case MD_SPAN_DEL: strike++; break;
    case MD_SPAN_CODE: code++; break;
    case MD_SPAN_A:
        doc->link = grow(doc->link, doc->nlink, sizeof(char *));
        doc->link[doc->nlink] = attribute(&((MD_SPAN_A_DETAIL *)detail)->href);
        if (soft && nbuf)                           // 改行の分の空白に、下線を引かない
            push((Ch){' ', attr_now(), -1, 1}), soft = false;
        link = doc->nlink++;
        break;
    case MD_SPAN_IMG:
        if (alt_from < 0) {
            alt_from = nbuf;
            free(image_src);
            image_src = attribute(&((MD_SPAN_IMG_DETAIL *)detail)->src);
        }
        images_open++;
        break;
    default: break;
    }
    return 0;
}

static int leave_span(MD_SPANTYPE type, void *, void *)
{
    switch (type) {
    case MD_SPAN_EM: italic--; break;
    case MD_SPAN_STRONG: bold--; break;
    case MD_SPAN_DEL: strike--; break;
    case MD_SPAN_CODE: code--; break;
    case MD_SPAN_A: link = -1; break;
    case MD_SPAN_IMG:
        if (--images_open == 0) {
            picture_end(alt_from);
            alt_from = -1;
        }
        break;
    default: break;
    }
    return 0;
}

static int text(MD_TEXTTYPE type, const MD_CHAR *s, MD_SIZE len, void *)
{
    switch (type) {
    case MD_TEXT_NULLCHAR: push_char(0xFFFD); break;
    case MD_TEXT_BR: push((Ch){'\n', 0, -1, 0}); break;
    case MD_TEXT_SOFTBR: soft = true; break;
    case MD_TEXT_ENTITY: push_entity(s, len); break;
    case MD_TEXT_HTML: verbatim ? push_text(s, len) : push_html(s, len); break;
    default: push_text(s, len); break;
    }
    return 0;
}

// ---- 全体 ----

Doc *render(const char *src, size_t len, const char *path)
{
    doc = calloc(1, sizeof(Doc));
    doc_path = path;
    nbuf = nbox = npicture = pos = heading = bold = italic = strike = code = images_open = 0;
    link = alt_from = -1;
    gap = soft = in_table = false;
    verbatim = 0;
    if (len >= 3 && !memcmp(src, "\xEF\xBB\xBF", 3))
        src += 3, len -= 3;
    source = src;
    source_len = len;
    MD_PARSER p = {.flags = MD_DIALECT_GITHUB, .enter_block = enter_block, .leave_block = leave_block,
                   .enter_span = enter_span, .leave_span = leave_span, .text = text};
    md_parse(src, len, &p, nullptr);
    return doc;
}

void doc_free(Doc *d)
{
    for (int i = 0; i < d->nline; i++)
        free(d->line[i].ch);
    for (int i = 0; i < d->nlink; i++)
        free(d->link[i]);
    for (int i = 0; i < d->nanchor; i++)
        free(d->anchor[i].name);
    for (int i = 0; i < d->nheading; i++)
        free(d->heading[i].title);
    for (int i = 0; i < d->nimage; i++)
        image_free(d->image[i]);
    free(d->line);
    free(d->link);
    free(d->anchor);
    free(d->heading);
    free(d->image);
    free(d);
}
