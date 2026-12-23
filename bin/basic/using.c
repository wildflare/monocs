// PRINT USING。書式の文字:
//   # 桁  . 小数点  , 3 桁ごとの区切り  + 符号（前か後）  - 負の印（後）  ** 空きを * で埋める
//   \\ か $$ 通貨の印を数の前に  **\ その両方  ^^^^ 指数の形
//   ! 文字列の 1 文字目  & & 間の空白と合わせた文字数  @ 文字列の全部  _ 次の文字をそのまま
#include "basic.h"
#include <math.h>

typedef struct {
    int width;                      // 小数点より前の桁（符号・通貨・区切りの場所を含む）
    int dec;                        // 小数点より後の桁（-1 は小数点なし）
    bool star, comma, plus, plus_after, minus_after, exp;
    const char *yen;
} Format;

// p から数の書式を読む。書式でなければ NULL
static const char *parse_format(const char *p, Format *f)
{
    *f = (Format){.dec = -1};
    const char *s = p;
    if (*p == '+' && strchr("#.*\\$", p[1]) && p[1]) {
        f->plus = true;
        f->width++;
        p++;
    }
    if (p[0] == '*' && p[1] == '*') {
        f->star = true;
        f->width += 2;
        p += 2;
        if (*p == '\\' || *p == '$') {
            f->yen = *p == '$' ? "$" : "¥";
            f->width++;
            p++;
        }
    } else if ((*p == '\\' || *p == '$') && p[1] == *p) {
        f->yen = *p == '$' ? "$" : "¥";
        f->width += 2;
        p += 2;
    }
    const char *digits = p;
    for (; *p == '#' || (*p == ',' && p > digits); p++) {
        f->width++;
        f->comma |= *p == ',';
    }
    if (*p == '.' && (p[1] == '#' || p > s)) {
        f->dec = strspn(++p, "#");
        p += f->dec;
    }
    if (p == s || (f->dec <= 0 && !f->width) || (p == s + 1 && f->plus))
        return NULL;
    if (!strncmp(p, "^^^^", 4)) {
        f->exp = true;
        p += 4;
    }
    if (!f->plus && (*p == '+' || *p == '-')) {
        f->plus_after = *p == '+';
        f->minus_after = *p == '-';
        p++;
    }
    return p;
}

static void put_number(File *out, const Format *f, double d)
{
    char body[400], buf[480];
    int dec = f->dec < 0 ? 0 : f->dec, n = 0, tail = 0;
    bool neg = d < 0;
    if (f->exp) {                   // 符号の場所を 1 つ残し、ほかの桁を全部使う
        int lead = f->width - 1 > 0 ? f->width - 1 : 0, ex = 0;
        double m = fabs(d);
        if (m) {
            ex = (int)floor(log10(m)) + 1 - lead;
            m /= pow(10, ex);
            if (round(m * pow(10, dec)) >= pow(10, lead + dec)) {
                m /= 10;
                ex++;
            }
        }
        n = sprintf(body, "%.*f", dec, m);
        if (!lead && *body == '0')
            memmove(body, body + 1, n--);
        sprintf(body + n, "E%c%02d", ex < 0 ? '-' : '+', abs(ex));
        tail = 4;
    } else {
        n = snprintf(body, sizeof(body), "%.*f", dec, fabs(d));
    }
    if (f->dec == 0) {              // 「###.」は小数点だけ付く
        memmove(body + n + 1, body + n, tail + 1);
        body[n] = '.';
    }
    int len = (int)strlen(body), whole = (int)strcspn(body, ".E");
    char *o = buf;
    if (f->plus || (neg && !f->plus_after && !f->minus_after))
        *o++ = neg ? '-' : '+';
    if (f->yen)
        o = stpcpy(o, f->yen);
    int room = f->width - text_width(buf, o - buf);
    char *b = body;
    if (whole == 1 && *b == '0' && dec && room < 1)         // .## は 0 を書かない
        b++, whole--, len--;
    int used = whole + (f->comma ? (whole - 1) / 3 : 0);
    for (int i = 0; i < len; i++) {
        *o++ = b[i];
        if (f->comma && i < whole - 1 && (whole - 1 - i) % 3 == 0)
            *o++ = ',';
    }
    if (f->plus_after || f->minus_after)
        *o++ = neg ? '-' : f->plus_after ? '+' : ' ';
    if (used > room)
        put_text(out, "%", 1);      // 入りきらない印
    for (int i = used; i < room; i++)
        put_text(out, f->star ? "*" : " ", 1);
    put_text(out, buf, o - buf);
}

// 文字列を n 文字に（余れば空白で埋める）
static void put_field(File *f, const Str *s, int n)
{
    put_text(f, s->s, str_offset(s, n));
    for (int i = s->chars; i < n; i++)
        put_text(f, " ", 1);
}

// 書式を p から進める。値が要る所まで来たら v を書いて次の位置を返す。値の要る所がなければ NULL
static const char *put_item(File *f, const char *p, const Value *v)
{
    while (*p) {
        Format fm;
        const char *q;
        if (*p == '_' && p[1]) {
            int n = utf8_len(p[1]);
            put_text(f, p + 1, n);
            p += 1 + n;
        } else if (*p == '!' || *p == '@' || (*p == '&' && p[1 + strspn(p + 1, " ")] == '&')) {
            if (!v)
                return p;
            if (v->type != VT_STR)
                err(E_TYPE);
            int gap = *p == '&' ? (int)strspn(p + 1, " ") : 0;
            put_field(f, v->s, *p == '!' ? 1 : *p == '@' ? v->s->chars : gap + 2);
            return p + (*p == '&' ? gap + 2 : 1);
        } else if ((q = parse_format(p, &fm))) {
            if (!v)
                return p;
            if (v->type == VT_STR)
                err(E_TYPE);
            put_number(f, &fm, v->d);
            return q;
        } else {
            int n = utf8_len(*p);
            put_text(f, p, n);
            p += n;
        }
    }
    return NULL;
}

void print_using(File *f)
{
    Str *format = expr_str();
    expect(';');
    const char *p = format->s;
    bool newline = true;
    while (!at_end()) {
        Value v = expr();
        const char *q = put_item(f, p, &v);
        if (!q && p != format->s)           // 書式を使い切ったら、頭から
            q = put_item(f, format->s, &v);
        if (!q)
            err(E_ILLEGAL);
        p = q;
        newline = !(accept(';') || accept(','));
        if (newline && !at_end())
            err(E_SYNTAX);
    }
    put_item(f, p, NULL);                   // 残りの、値の要らない文字
    if (newline)
        put_newline(f);
}
