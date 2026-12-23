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

// ---- 引数 ----

static double arg_num(void)
{
    expect('(');
    double d = expr_num();
    expect(')');
    return d;
}

static Str *arg_str(void)
{
    expect('(');
    Str *s = expr_str();
    expect(')');
    return s;
}

static Str *substr(const Str *s, int from, int count)   // from は 0 から、文字の数で
{
    int a = str_offset(s, from), e = count >= s->chars - from ? s->len : str_offset(s, from + count);
    return str_new(s->s + a, e - a);
}

static Value math_func(int op)
{
    expect('(');
    Value v = expr();
    expect(')');
    if (v.type == VT_STR)
        err(E_TYPE);
    double d = v.d;
    int type = v.type;
    switch (op) {       // 型を変えないもの
    case F_ABS: return num(fit(type == VT_INT && d == -32768 ? VT_SNG : type, fabs(d)), type == VT_INT && d == -32768 ? VT_SNG : type);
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

static Value mid(void)
{
    expect('(');
    Str *s = expr_str();
    expect(',');
    int from = expr_range(1, 32767), n = accept(',') ? expr_range(0, 32767) : s->chars;
    expect(')');
    return str(from > s->chars ? str_new("", 0) : substr(s, from - 1, n));
}

static Value instr(void)
{
    expect('(');
    Value v = expr();
    int from = 1;
    if (v.type != VT_STR) {
        from = to_int16(v.d);
        if (from < 1)
            err(E_ILLEGAL);
        expect(',');
        v = str(expr_str());
    }
    expect(',');
    Str *a = v.s, *b = expr_str();
    expect(')');
    if (from > a->chars)
        return num(0, VT_INT);
    int at = str_offset(a, from - 1);
    char *p = memmem(a->s + at, a->len - at, b->s, b->len);
    if (!p)
        return num(0, VT_INT);
    int n = 1;
    for (char *q = a->s; q < p; q++)
        n += (*q & 0xC0) != 0x80;
    return num(n, VT_INT);
}

static Value repeat(int op)     // STRING$(n, 文字か番号)、SPACE$(n)
{
    expect('(');
    int n = expr_range(0, 32767), len = 1;
    char c[4] = " ";
    if (op == F_STRING) {
        expect(',');
        Value v = expr();
        if (v.type != VT_STR) {
            len = utf8_encode(c, to_int16(v.d) & 0xFFFF);
        } else {
            if (!v.s->len)
                err(E_ILLEGAL);
            len = str_offset(v.s, 1);
            memcpy(c, v.s->s, len);
        }
    }
    expect(')');
    Str *s = str_alloc(n * len);
    for (int i = 0; i < n; i++)
        memcpy(s->s + i * len, c, len);
    return str(str_done(s));
}

static Value radix(const char *format)
{
    double d = floor(arg_num() + 0.5);
    if (!(d >= -32768 && d <= 65535))
        err(E_OVERFLOW);
    char buf[16];
    return str(str_new(buf, sprintf(buf, format, (unsigned)(int)d & 0xFFFF)));
}

Value call_builtin(int op)
{
    char buf[40];
    switch (op) {
    case F_ASC: {
        Str *s = arg_str();
        int len;
        if (!s->len)
            err(E_ILLEGAL);
        int c = utf8_decode(s->s, &len);
        return num(c, c > 32767 ? VT_SNG : VT_INT);
    }
    case F_CHR: {
        double d = arg_num();
        if (!(d >= 0 && d < 0x110000))
            err(E_ILLEGAL);
        return str(str_new(buf, utf8_encode(buf, (int)(d + 0.5))));
    }
    case F_LEN: {
        int n = arg_str()->chars;
        return num(n, n > 32767 ? VT_SNG : VT_INT);
    }
    case F_LEFT:
    case F_RIGHT: {
        expect('(');
        Str *s = expr_str();
        expect(',');
        int n = expr_range(0, 32767);
        expect(')');
        n = n > s->chars ? s->chars : n;
        return str(op == F_LEFT ? substr(s, 0, n) : substr(s, s->chars - n, n));
    }
    case F_MID: return mid();
    case F_INSTR: return instr();
    case F_STRING:
    case F_SPACE: return repeat(op);
    case F_HEX: return radix("%X");
    case F_OCT: return radix("%o");
    case F_STR: {
        expect('(');
        Value v = expr();
        expect(')');
        if (v.type == VT_STR)
            err(E_TYPE);
        return str(str_new(buf, fmt_number(buf, &v)));
    }
    case F_VAL: {
        Str *s = arg_str();
        const char *end;
        int type;
        double d = parse_number(s->s + strspn(s->s, " "), &end, &type);
        return num(d, type);
    }
    case F_RND: {
        double d = ip->op == '(' ? arg_num() : 1;
        if (d < 0)
            seed_random(d);
        return num(d == 0 ? rnd_last : next_random(), VT_SNG);
    }
    case F_INKEY: return str(inkey());
    case F_INPUT:
        expect('(');
        return str(input_chars());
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
    case F_FRE:
        expect('(');
        expr();
        expect(')');
        return num((double)sysconf(_SC_AVPHYS_PAGES) * sysconf(_SC_PAGESIZE), VT_DBL);
    case F_POS: arg_num(); return num(screen.col, VT_INT);
    case F_CSRLIN: {
        int x, y;
        cursor_pos(&x, &y);
        return num(y, VT_INT);
    }
    case F_EOF: return num(file_eof(get_file((int)arg_num())) ? -1 : 0, VT_INT);
    case F_LOF: {
        FILE *f = get_file((int)arg_num())->f;
        long at = ftell(f);
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        fseek(f, at, SEEK_SET);
        return num(size, VT_DBL);
    }
    case F_POINT: return num(gfx_point(), VT_INT);
    case F_GPIO: return num(gpio_value((int)arg_num()), VT_INT);
    case F_TAB:
    case F_SPC: err(E_SYNTAX);      // PRINT の中だけ（io.c）
    }
    return math_func(op);
}
