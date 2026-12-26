// 組み込みの関数
#include "basic.h"
#include <math.h>
#include <time.h>
#include <unistd.h>

// ---- 乱数（xorshift64*） ----

static uint64_t rnd_state = 0x9E3779B97F4A7C15;
static double rnd_last;

void seed_random(double d)
{
    memcpy(&rnd_state, &d, 8);
    rnd_state = (rnd_state ^ 0x9E3779B97F4A7C15) * 0xBF58476D1CE4E5B9 | 1;
}

static double next_random(void)
{
    rnd_state ^= rnd_state >> 12;
    rnd_state ^= rnd_state << 25;
    rnd_state ^= rnd_state >> 27;
    return rnd_last = (double)((rnd_state * 0x2545F4914F6CDD1D) >> 40) / (1 << 24);     // 24 ビットなので 1 にならない
}

// ---- 引数（parse_args が並べた値を受け取る） ----

static double number(Value v)
{
    if (v.type == VT_STR)
        err(E_TYPE);
    return v.d;
}

static Str *string(Value v)
{
    if (v.type != VT_STR)
        err(E_TYPE);
    return v.s;
}

static int range(Value v, int lo, int hi)       // expr_range と同じ
{
    double d = floor(number(v) + 0.5);
    if (!(d >= lo && d <= hi))
        err(E_ILLEGAL);
    return (int)d;
}

static Str *substr(const Str *s, int from, int count)   // from は 0 から、文字の数で
{
    int a = str_offset(s, from), e = count >= s->chars - from ? s->len : str_offset(s, from + count);
    return str_new(s->s + a, e - a);
}

static Value math_func(int op, Value v)
{
    double d = number(v);
    int type = v.type;
    switch (op) {       // 型を変えないもの
    case F_ABS:
        type = type == VT_INT && d == -32768 ? VT_SNG : type;
        return num(fit(type, fabs(d)), type);
    case F_INT: return num(floor(d), type);
    case F_FIX: return num(trunc(d), type);
    case F_SGN: return num((d > 0) - (d < 0), VT_INT);
    case F_CINT: return num(to_int16(d), VT_INT);
    case F_CSNG: return num(fit(VT_SNG, d), VT_SNG);
    case F_CDBL: return num(d, VT_DBL);
    }
    switch (op) {
    case F_SQR:
        if (d < 0)
            err(E_ILLEGAL);
        d = sqrt(d);
        break;
    case F_LOG:
        if (d <= 0)
            err(E_ILLEGAL);
        d = log(d);
        break;
    case F_SIN: d = sin(d); break;
    case F_COS: d = cos(d); break;
    case F_TAN: d = tan(d); break;
    case F_ATN: d = atan(d); break;
    case F_EXP: d = exp(d); break;
    }
    type = type == VT_DBL ? VT_DBL : VT_SNG;
    return num(fit(type, d), type);
}

static Value now_string(const char *format)
{
    char buf[40];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    return str(str_new(buf, strftime(buf, sizeof(buf), format, &tm)));
}

static Value instr(const Value *a, int n)       // INSTR([始め,]文字列,探すもの)
{
    int from = n == 3 ? to_int16(number(a[0])) : 1;
    if (from < 1)
        err(E_ILLEGAL);
    Str *s = string(a[n - 2]), *b = string(a[n - 1]);
    if (from > s->chars)
        return num(0, VT_INT);
    int at = str_offset(s, from - 1);
    char *p = memmem(s->s + at, s->len - at, b->s, b->len);
    if (!p)
        return num(0, VT_INT);
    int k = 1;
    for (char *q = s->s; q < p; q++)
        k += (*q & 0xC0) != 0x80;
    return num(k, VT_INT);
}

static Value repeat(int n, const Value *v)      // STRING$(n, 文字か番号)、SPACE$(n)（v は NULL）
{
    char c[4] = " ";
    int len = 1;
    if (v && v->type != VT_STR) {
        len = utf8_encode(c, to_int16(v->d) & 0xFFFF);
    } else if (v) {
        if (!v->s->len)
            err(E_ILLEGAL);
        len = str_offset(v->s, 1);
        memcpy(c, v->s->s, len);
    }
    Str *s = str_alloc(n * len);
    for (int i = 0; i < n; i++)
        memcpy(s->s + i * len, c, len);
    return str(str_done(s));
}

static Value radix(const char *format, double d)
{
    d = floor(d + 0.5);
    if (!(d >= -32768 && d <= 65535))
        err(E_OVERFLOW);
    char buf[16];
    return str(str_new(buf, sprintf(buf, format, (unsigned)(int)d & 0xFFFF)));
}

double rnd(double d)
{
    if (d < 0)
        seed_random(d);
    return d == 0 ? rnd_last : next_random();
}

// 引数の数。書いていない関数は 1 つ。最後の組は、かっこのないもの
static const struct { uint8_t min, max; } arity[T_LAST - F_FIRST] = {
#define A(op, lo, hi) [op - F_FIRST] = {lo + 1, hi + 1}
    A(F_LEFT, 2, 2), A(F_RIGHT, 2, 2), A(F_MID, 2, 3), A(F_INSTR, 2, 3), A(F_STRING, 2, 2), A(F_RND, 0, 1),
    A(F_INKEY, 0, 0), A(F_TIME, 0, 0), A(F_DATE, 0, 0), A(F_TIMER, 0, 0), A(F_ERR, 0, 0), A(F_ERL, 0, 0), A(F_CSRLIN, 0, 0),
    A(F_GWIDTH, 0, 0), A(F_GHEIGHT, 0, 0),
#undef A
};

void func_arity(int op, int *min, int *max)
{
    int lo = arity[op - F_FIRST].min, hi = arity[op - F_FIRST].max;
    *min = lo ? lo - 1 : 1;
    *max = lo ? hi - 1 : 1;
}

// 値のそろった関数。引数の数は、呼ぶ側が確かめてある
Value builtin(int op, const Value *a, int n)
{
    char buf[40];
    switch (op) {
    case F_ASC: {
        Str *s = string(a[0]);
        int len;
        if (!s->len)
            err(E_ILLEGAL);
        int c = utf8_decode(s->s, &len);
        return num(c, c > 32767 ? VT_SNG : VT_INT);
    }
    case F_CHR: {
        double d = number(a[0]);
        if (!(d >= 0 && d < 0x110000))
            err(E_ILLEGAL);
        return str(str_new(buf, utf8_encode(buf, (int)(d + 0.5))));
    }
    case F_LEN: {
        int k = string(a[0])->chars;
        return num(k, k > 32767 ? VT_SNG : VT_INT);
    }
    case F_LEFT:
    case F_RIGHT: {
        Str *s = string(a[0]);
        int k = range(a[1], 0, 32767);
        k = k > s->chars ? s->chars : k;
        return str(op == F_LEFT ? substr(s, 0, k) : substr(s, s->chars - k, k));
    }
    case F_MID: {
        Str *s = string(a[0]);
        int from = range(a[1], 1, 32767), k = n == 3 ? range(a[2], 0, 32767) : s->chars;
        return str(from > s->chars ? str_new("", 0) : substr(s, from - 1, k));
    }
    case F_INSTR: return instr(a, n);
    case F_STRING: return repeat(range(a[0], 0, 32767), &a[1]);
    case F_SPACE: return repeat(range(a[0], 0, 32767), NULL);
    case F_HEX: return radix("%X", number(a[0]));
    case F_OCT: return radix("%o", number(a[0]));
    case F_STR: number(a[0]); return str(str_new(buf, fmt_number(buf, &a[0])));
    case F_VAL: {
        Str *s = string(a[0]);
        const char *end;
        int type;
        double d = parse_number(s->s + strspn(s->s, " "), &end, &type);
        return num(d, type);
    }
    case F_RND: return num(rnd(n ? number(a[0]) : 1), VT_SNG);
    case F_INKEY: return str(inkey());
    case F_TIME: return now_string("%H:%M:%S");
    case F_DATE: return now_string("%y/%m/%d");
    case F_TIMER: {
        struct timespec ts;
        struct tm tm;
        clock_gettime(CLOCK_REALTIME, &ts);
        localtime_r(&ts.tv_sec, &tm);
        return num(fit(VT_SNG, tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec + ts.tv_nsec / 1e9), VT_SNG);
    }
    case F_ERR: return num(err_code, VT_INT);
    case F_ERL: return num(err_line, VT_SNG);
    case F_FRE: return num((double)sysconf(_SC_AVPHYS_PAGES) * sysconf(_SC_PAGESIZE), VT_DBL);
    case F_POS: number(a[0]); return num(screen.col, VT_INT);
    case F_CSRLIN: {
        int x, y;
        cursor_pos(&x, &y);
        return num(y, VT_INT);
    }
    case F_GWIDTH: return num(gwidth, VT_INT);
    case F_GHEIGHT: return num(gheight, VT_INT);
    case F_EOF: return num(file_eof(get_file((int)number(a[0]))) ? -1 : 0, VT_INT);
    case F_LOF: {
        FILE *f = get_file((int)number(a[0]))->f;
        long at = ftell(f);
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        fseek(f, at, SEEK_SET);
        return num(size, VT_DBL);
    }
    case F_KEY: return num(key_down((int)number(a[0])), VT_INT);
    case F_MOUSE: return num(mouse_get((int)number(a[0])), VT_INT);
    case F_GPIO: return num(gpio_value((int)number(a[0])), VT_INT);
    }
    return math_func(op, a[0]);
}

// 字句から引数を読んで動かす。ip は関数の名前の次
Value call_builtin(int op)
{
    switch (op) {
    case F_INPUT: expect('('); return str(input_chars());
    case F_POINT: return num(gfx_point(), VT_INT);
    case F_TAB:
    case F_SPC: err(E_SYNTAX);      // PRINT の中だけ（io.c）
    }
    Value a[3];
    int min, max, n = 0;
    func_arity(op, &min, &max);
    if (max && (min || ip->op == '(')) {
        expect('(');
        do {
            if (n == max)
                err(E_SYNTAX);
            a[n++] = expr();
        } while (accept(','));
        expect(')');
        if (n < min)
            err(E_SYNTAX);
    }
    return builtin(op, a, n);
}
