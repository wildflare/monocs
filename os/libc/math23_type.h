// math23.c の本体。float・double・long double のそれぞれで 1 回ずつ読む（T 型、N(x) 名前に付ける f・l、ほかは math23.c の頭）

// ---- 丸め・隣の数・大小 ----

T N(roundeven)(T x)
{
    T y = N(round)(x);      // 端数がちょうど半分なら 0 から遠いほうへ
    if (N(fabs)(y - x) == (T)0.5)
        y = 2 * N(round)(x / 2);
    return N(copysign)(y, x);
}

// いちばん近い、大きいほうの数（印は立てない）
T N(nextup)(T x)
{
    if (x != x)
        return x + x;
    BITS b = TO_BITS(x);
    if (x == 0)
        return FROM_BITS((BITS)1);
    if (b == INF_BITS)
        return x;
    return FROM_BITS(b & SIGN ? b - 1 : b + 1);
}

T N(nextdown)(T x)
{
    return -N(nextup)(-x);
}

// fmaximum・fminimum: NaN があれば NaN、-0 < +0。_num は数のほうを取る。_mag は絶対値で比べる
T N(fmaximum)(T x, T y)
{
    if (x != x || y != y)
        return x + y;
    return x > y || (x == y && !signbit(x)) ? x : y;
}

T N(fminimum)(T x, T y)
{
    if (x != x || y != y)
        return x + y;
    return x < y || (x == y && signbit(x)) ? x : y;
}

// NaN の片方だけを選ぶ（信号の NaN なら印を立てる）
static T N(number)(T x, T y)
{
    volatile T quiet = x + y;
    (void)quiet;
    return x != x ? y : x;
}

#define NUM_OR(op) return (x != x) != (y != y) ? N(number)(x, y) : op
T N(fmaximum_num)(T x, T y) { NUM_OR(N(fmaximum)(x, y)); }
T N(fminimum_num)(T x, T y) { NUM_OR(N(fminimum)(x, y)); }

T N(fmaximum_mag)(T x, T y)
{
    T a = N(fabs)(x), b = N(fabs)(y);
    return a > b ? x : b > a ? y : N(fmaximum)(x, y);
}

T N(fminimum_mag)(T x, T y)
{
    T a = N(fabs)(x), b = N(fabs)(y);
    return a < b ? x : b < a ? y : N(fminimum)(x, y);
}

T N(fmaximum_mag_num)(T x, T y) { NUM_OR(N(fmaximum_mag)(x, y)); }
T N(fminimum_mag_num)(T x, T y) { NUM_OR(N(fminimum_mag)(x, y)); }
#undef NUM_OR

long N(llogb)(T x)
{
    if (x == 0 || x != x || N(fabs)(x) == (T)INFINITY)
        feraiseexcept(FE_INVALID);
    if (x == 0)
        return -__LONG_MAX__;       // FP_LLOGB0（glibc の AArch64 と同じ値）
    if (x != x || N(fabs)(x) == (T)INFINITY)
        return __LONG_MAX__;        // FP_LLOGBNAN と、無限大
    return N(ilogb)(x);
}

// ---- 決まった幅の整数に丸める（戻り値は C23 のとおり浮動小数点。glibc 2.41 までは intmax_t） ----

static T N(to_int)(T x, int rnd, unsigned width, bool is_unsigned, bool exact)
{
    T r;
    switch (rnd) {
    case FP_INT_UPWARD:             r = N(ceil)(x); break;
    case FP_INT_DOWNWARD:           r = N(floor)(x); break;
    case FP_INT_TOWARDZERO:         r = N(trunc)(x); break;
    case FP_INT_TONEARESTFROMZERO:  r = N(round)(x); break;
    default:                        r = N(roundeven)(x); break;
    }
    bool ok = width > 0;
    if (ok && is_unsigned) {
        ok = r >= 0 && (width >= (unsigned)MAX_EXP || r < N(ldexp)(1, (int)width));
    } else if (ok && width <= (unsigned)MAX_EXP) {
        T lim = N(ldexp)(1, (int)width - 1);
        ok = r >= -lim && r < lim;
    }
    if (!ok || N(fabs)(r) == (T)INFINITY) {     // NaN・無限大・入らない
        feraiseexcept(FE_INVALID);
        errno = EDOM;
        return (T)NAN;
    }
    if (exact && r != x)
        feraiseexcept(FE_INEXACT);
    return N(copysign)(r, x);
}

T N(fromfp)(T x, int rnd, unsigned width) { return N(to_int)(x, rnd, width, false, false); }
T N(fromfpx)(T x, int rnd, unsigned width) { return N(to_int)(x, rnd, width, false, true); }
T N(ufromfp)(T x, int rnd, unsigned width) { return N(to_int)(x, rnd, width, true, false); }
T N(ufromfpx)(T x, int rnd, unsigned width) { return N(to_int)(x, rnd, width, true, true); }

// ---- 指数・対数 ----

T N(logp1)(T x) { return N(log1p)(x); }
// 小さい所は 1 を足し引きせず、大きい所は 2^n・10^n がちょうどになるように
T N(exp2m1)(T x) { return N(fabs)(x) < 1 ? N(expm1)(x * LN2) : N(exp2)(x) - 1; }
T N(exp10m1)(T x) { return N(fabs)(x) < (T)0.25 ? N(expm1)(x * LN10) : N(exp10)(x) - 1; }

T N(log2p1)(T x)
{
    T u = 1 + x;
    return u - 1 == x && N(fabs)(x) >= (T)0.5 ? N(log2)(u) : N(log1p)(x) * LOG2E;
}

T N(log10p1)(T x)
{
    T u = 1 + x;
    return u - 1 == x && N(fabs)(x) >= (T)0.5 ? N(log10)(u) : N(log1p)(x) * LOG10E;
}

// ---- べき ----

T N(rsqrt)(T x) { return 1 / N(sqrt)(x); }

// x^n。n が仮数に入らないときは、入る 2 つに分けて掛ける（偶数か奇数かで符号が決まるので、丸めてはいけない）
T N(pown)(T x, long long n)
{
    if (n == 0)
        return 1;
    long long low = MANT_DIG >= 64 ? 0 : n % (1LL << (MANT_DIG - 2)), high = n - low;
    if (high == 0)
        return N(pow)(x, (T)n);
    T r = N(pow)(N(fabs)(x), (T)high);
    if (low)
        r *= N(pow)(N(fabs)(x), (T)low);
    return (n & 1) && signbit(x) ? -r : r;
}

// exp(y * log(x)) の決まり（pow と違い、負の x や 0^0 は誤り）
T N(powr)(T x, T y)
{
    if (x != x || y != y)
        return x + y;
    T inf = (T)INFINITY;
    if (x < 0 || (y == 0 && (x == 0 || x == inf)) || (x == 1 && N(fabs)(y) == inf)) {
        feraiseexcept(FE_INVALID);
        errno = EDOM;
        return (T)NAN;
    }
    return N(pow)(N(fabs)(x), y);
}

T N(rootn)(T x, long long n)
{
    if (x != x)
        return x + x;
    if (n == 0 || (x < 0 && !(n & 1))) {
        feraiseexcept(FE_INVALID);
        errno = EDOM;
        return (T)NAN;
    }
    T a = N(fabs)(x), y;
    if (n == 1 || n == -1)
        return n == 1 ? x : 1 / x;
    if (a == 0 || a == (T)INFINITY)
        y = N(pow)(a, n > 0 ? (T)1 : (T)-1);
    else if (n == 2)
        y = N(sqrt)(a);
    else if (n == 3)
        y = N(cbrt)(a);
    else {
        y = N(pow)(a, 1 / (T)n);
        T p = N(pown)(y, n);        // 1/n を丸めた分のずれを、1 回だけ直す
        if (p > 0 && p < (T)INFINITY)
            y += y * ((a - p) / p) / (T)n;
    }
    return (n & 1) ? N(copysign)(y, x) : y;
}

// (1 + x)^n。1 + x を丸めた分は、後から exp で掛ける
T N(compoundn)(T x, long long n)
{
    if (x < -1) {
        feraiseexcept(FE_INVALID);
        errno = EDOM;
        return (T)NAN;
    }
    if (n == 0)
        return 1;
    if (x != x)
        return x + x;
    T u = 1 + x;
    T c = N(fabs)(x) < 1 ? x - (u - 1) : 1 - (u - x);
    T r = N(pown)(u, n);
    if (u == 0 || u == (T)INFINITY || c == 0 || r == 0 || r == (T)INFINITY)
        return r;
    return r * N(exp)((T)n * (c / u));
}

// ---- π を掛けた三角関数 ----

// |x| を 1/2 の倍数 q/2 と残り r（|r| <= 1/4）に分け、sin(πr)・cos(πr) を求める。戻り値は q を 4 で割った余り
static int N(sincos_pi)(T x, T *s, T *c)
{
    x = N(fabs)(x);
    T q = N(roundeven)(2 * x), r = x - q / 2;
    T hi = PI_HI * r, lo = N(fma)(PI_HI, r, -hi) + PI_LO * r;
    T sh = N(sin)(hi), ch = N(cos)(hi);
    *s = sh + lo * ch;
    *c = ch - lo * sh;
    return (int)(q - 4 * N(floor)(q / 4));
}

static T N(pi_domain)(T x)      // NaN・無限大
{
    if (x == x)
        errno = EDOM;
    return x - x;
}

T N(sinpi)(T x)
{
    if (!(N(fabs)(x) < (T)INFINITY))
        return N(pi_domain)(x);
    T s, c;
    int q = 2 * N(fabs)(x) < (T)INFINITY ? N(sincos_pi)(x, &s, &c) : 0;
    if (N(fabs)(x) >= MAX_ODD)
        return N(copysign)(0, x);       // どれも偶数
    T r = q == 0 ? s : q == 1 ? c : q == 2 ? -s : -c;
    return r == 0 ? N(copysign)(0, x) : signbit(x) ? -r : r;
}

T N(cospi)(T x)
{
    if (!(N(fabs)(x) < (T)INFINITY))
        return N(pi_domain)(x);
    if (N(fabs)(x) >= MAX_ODD)
        return 1;
    T s, c;
    int q = N(sincos_pi)(x, &s, &c);
    T r = q == 0 ? c : q == 1 ? -s : q == 2 ? -c : s;
    return r == 0 ? 0 : r;
}

T N(tanpi)(T x)
{
    if (!(N(fabs)(x) < (T)INFINITY))
        return N(pi_domain)(x);
    if (N(fabs)(x) >= MAX_ODD)
        return N(copysign)(0, x);
    T s, c, r;
    int q = N(sincos_pi)(x, &s, &c);
    if (q & 1) {
        if (s == 0)
            errno = ERANGE;
        r = s == 0 ? (q == 1 ? 1 : -1) / N(fabs)(s) : -c / s;
    } else {
        r = s == 0 ? (q == 0 ? (T)0 : -(T)0) : s / c;
    }
    return signbit(x) ? -r : r;
}

T N(asinpi)(T x) { return N(asin)(x) / PI_HI; }
T N(acospi)(T x) { return N(acos)(x) / PI_HI; }
T N(atanpi)(T x) { return N(atan)(x) / PI_HI; }
T N(atan2pi)(T y, T x) { return N(atan2)(y, x) / PI_HI; }

// ---- 表し方（NaN の中身・全部の順番） ----

int N(canonicalize)(T *cx, const T *x)
{
    *cx = *x * 1;       // 信号の NaN は、ふつうの NaN に
    return 0;
}

// -NaN < -∞ < … < -0 < +0 < … < +∞ < +NaN の順で x <= y か
int N(totalorder)(const T *x, const T *y)
{
    BITS a = TO_BITS(*x), b = TO_BITS(*y);
    bool na = a & SIGN, nb = b & SIGN;
    return na != nb ? na : na ? a >= b : a <= b;
}

int N(totalordermag)(const T *x, const T *y)
{
    return (TO_BITS(*x) & ~SIGN) <= (TO_BITS(*y) & ~SIGN);
}

T N(getpayload)(const T *x)
{
    return *x != *x ? (T)(TO_BITS(*x) & (QUIET - 1)) : -1;
}

static int N(set_payload)(T *res, T pl, BITS quiet)
{
    if (!(pl >= (quiet ? 0 : 1) && pl < N(ldexp)(1, MANT_DIG - 2) && N(trunc)(pl) == pl) || signbit(pl)) {
        *res = 0;
        return 1;
    }
    *res = FROM_BITS(INF_BITS | quiet | (BITS)pl);
    return 0;
}

int N(setpayload)(T *res, T pl) { return N(set_payload)(res, pl, QUIET); }
int N(setpayloadsig)(T *res, T pl) { return N(set_payload)(res, pl, 0); }

// ---- 狭い型に 1 回だけ丸める足し算など（fadd・daddl …）の下ごしらえ ----

// s に、丸めで落ちた分の符号 e を覚えさせる（最後のビットを奇数に: round to odd）。狭い型への 2 回目の丸めが、
// 正しい値を 1 回で丸めたのと同じになる
static T N(odd)(T s, T e)
{
    if (e == 0 || e != e || s != s || N(fabs)(s) == (T)INFINITY || (TO_BITS(s) & 1))
        return s;
    return e > 0 ? N(nextup)(s) : N(nextdown)(s);
}

static T N(two_sum)(T a, T b, T *e)
{
    T s = a + b, t = s - a;
    *e = (a - (s - t)) + (b - t);
    return s;
}

static T N(two_sum_err)(T a, T b)
{
    T e;
    N(two_sum)(a, b, &e);
    return e;
}

static T N(odd_add)(T x, T y)
{
    T e, s = N(two_sum)(x, y, &e);
    return N(odd)(s, e);
}

static T N(odd_mul)(T x, T y)
{
    T p = x * y;
    return N(odd)(p, N(fma)(x, y, -p));
}

static T N(odd_div)(T x, T y)
{
    T q = x / y, r = N(fma)(-q, y, x);
    return N(odd)(q, signbit(y) ? -r : r);
}

static T N(odd_sqrt)(T x)
{
    T q = N(sqrt)(x);
    return q > 0 ? N(odd)(q, N(fma)(-q, q, x)) : q;
}

static T N(odd_fma)(T x, T y, T z)
{
    T p = x * y, r = N(fma)(x, y, z);
    if (!(N(fabs)(p) < (T)INFINITY) || !(N(fabs)(r) < (T)INFINITY) || p == 0 ||
        N(fabs)(r) < N(ldexp)(1, 2 * MANT_DIG - MAX_EXP))   // 小さすぎて下の計算の端数が消える。狭い型では 0
        return r;
    T pe = N(fma)(x, y, -p), e1, e2, e3;
    T lo = N(two_sum)(z, pe, &e1);      // x*y + z = p + lo + e1
    T s = N(two_sum)(p, lo, &e2);       //         = s + e2 + e1
    s = N(two_sum)(s, N(odd)(e2 + e1, N(two_sum_err)(e2, e1)), &e3);
    return N(odd)(s, e3);
}
