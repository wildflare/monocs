// C の規格・POSIX の関数の抜けを埋めたもの（2026-12-27。jq を動かしたとき）が、Linux（glibc）と同じ結果か。
// 数は、最後の数桁の丸めの違いが出ない桁数で出す
#define _GNU_SOURCE
#include <errno.h>
#include <fenv.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <uchar.h>
#include <unistd.h>
#include <locale.h>
#include <wchar.h>

static const double xs[] = {-2.5, -0.75, 0.0, 0.3, 1.0, 1.5, 7.25, 1e-9, 1e5};
#define N (sizeof xs / sizeof *xs)
#define F1(f) do { printf(#f); for (size_t i = 0; i < N; i++) printf(" %.4g", (double)f((float)xs[i])); puts(""); } while (0)
#define D1(f) do { printf(#f); for (size_t i = 0; i < N; i++) printf(" %.11g", f(xs[i])); puts(""); } while (0)
#define L1(f) do { printf(#f); for (size_t i = 0; i < N; i++) printf(" %.24Lg", f((long double)xs[i])); puts(""); } while (0)
#define I1(f, t) do { printf(#f); for (size_t i = 0; i < N; i++) printf(" %lld", (long long)f((t)xs[i])); puts(""); } while (0)
// NaN の符号は環境で違う
static double ab(double x) { return isnan(x) ? NAN : x; }
#define printf(...) printf(__VA_ARGS__)

static void math(void)
{
    F1(asinhf); F1(expm1f); F1(logbf); F1(erff); F1(erfcf); F1(tgammaf); F1(nearbyintf); F1(rintf); F1(exp10f);
    I1(lrintf, float); I1(llrintf, float); I1(lroundf, float); I1(llroundf, float);
    printf("float2 %.4g %.4g %.4g %.4g %.4g %.4g %.4g\n", acoshf(3), atanhf(.5f), log1pf(.5f), lgammaf(4.5f),
           remainderf(7, 4), fdimf(5, 3), fmaf(2, 3, 4));
    printf("float3 %.9g %.9g %.4g %.4g %d\n", nextafterf(1, 2), nexttowardf(1, 0), scalbnf(3, 4), scalblnf(3, -2), ilogbf(100));
    int q;
    float r = remquof(29, 3, &q);
    printf("remquof %g %d nanf %d\n", r, q & 7, !!isnan(nanf("")));
    D1(exp10); D1(j0); D1(j1); D1(significand);
    printf("double2 %.11g %.11g %.11g %.11g %.11g %.11g\n", jn(2, 3.5), y0(3.5), y1(3.5), yn(2, 3.5), drem(7, 4), scalb(3, 4));
    double s, c;
    sincos(1.25, &s, &c);
    int sg;
    double g = lgamma_r(-2.5, &sg);
    printf("sincos %.11g %.11g lgamma_r %.11g %d gamma %.11g nexttoward %.17g\n", s, c, g, sg, gamma(4.5), nexttoward(1, 2.0L));
    L1(atanl); L1(asinhl); L1(sinhl); L1(coshl); L1(tanhl); L1(exp2l); L1(expm1l); L1(logbl); L1(cbrtl); L1(erfl);
    L1(erfcl); L1(nearbyintl); L1(rintl);
    I1(lrintl, long double); I1(llrintl, long double); I1(lroundl, long double); I1(llroundl, long double);
    long double ip, fp = modfl(-3.75L, &ip);
    printf("ldbl2 %.24Lg %.24Lg %.24Lg %.24Lg %.24Lg %.24Lg\n", acosl(.3L), asinl(.3L), atan2l(1, 3), acoshl(3), atanhl(.5L), hypotl(3, 4));
    printf("ldbl3 %.24Lg %.24Lg %.24Lg %.24Lg %.24Lg\n", log10l(50), log1pl(.5L), log2l(50), lgammal(4.5L), tgammal(4.5L));
    printf("ldbl4 %.24Lg %.24Lg %.24Lg %.24Lg %.24Lg %.24Lg %.24Lg\n", fp, ip, remainderl(7, 4), copysignl(3, -1), fdiml(5, 3), fmaxl(2, 3), fminl(2, 3));
    printf("ldbl5 %.30Lg %d %.24Lg %.24Lg %.24Lg %d\n", nextafterl(1, 2) - 1, ilogbl(100), scalbnl(3, 4), scalblnl(3, -2), fmal(2, 3, 4), !!isnan(nanl("")));
    printf("isinf %d %d %d finite %d %d\n", !!(isinf)(INFINITY), !!(isinf)(-INFINITY), !!(isnan)(ab(NAN)), !!finite(1), !!finite(INFINITY));
}

static volatile double one = 1, three = 3, big = 1e308, zero;

static void *thread_env(void *a)
{
    printf("thread rounding %s\n", fegetround() == FE_UPWARD ? "up (inherited)" : "?");
    fesetround(FE_DOWNWARD);
    feraiseexcept(FE_DIVBYZERO);
    return a;
}

static void env(void)
{
    static const int dir[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
    for (int i = 0; i < 4; i++) {
        int r = fesetround(dir[i]);
        printf("round %d %d %a %a %g %ld\n", r, fegetround() == dir[i], one / three, -one / three, rint(2.5), lrint(-2.5));
    }
    printf("bad %d\n", fesetround(12345) != 0);
    fesetround(FE_TONEAREST);
    feclearexcept(FE_ALL_EXCEPT);
    volatile double v = one / zero;
    v = big * 10;
    printf("flags %d %d %d\n", !!fetestexcept(FE_DIVBYZERO), !!fetestexcept(FE_OVERFLOW), !!fetestexcept(FE_INVALID));
    fexcept_t fx;
    fegetexceptflag(&fx, FE_ALL_EXCEPT);
    fenv_t e;
    feholdexcept(&e);
    printf("held %d\n", fetestexcept(FE_ALL_EXCEPT));
    feraiseexcept(FE_INVALID);
    feupdateenv(&e);
    printf("updated %d %d\n", !!fetestexcept(FE_INVALID), !!fetestexcept(FE_DIVBYZERO));
    fesetenv(FE_DFL_ENV);
    printf("default %d\n", fetestexcept(FE_ALL_EXCEPT));
    fesetexceptflag(&fx, FE_DIVBYZERO);
    printf("set %d %d\n", !!fetestexcept(FE_DIVBYZERO), !!fetestexcept(FE_OVERFLOW));
    feclearexcept(FE_ALL_EXCEPT);
    fesetround(FE_UPWARD);
    pthread_t t;
    pthread_create(&t, 0, thread_env, 0);
    pthread_join(t, 0);
    printf("main %d %d\n", fegetround() == FE_UPWARD, fetestexcept(FE_DIVBYZERO));   // 終わっても変えたまま
}

static void done(void *a) { printf("cleanup %s\n", (char *)a); }
static void key_done(void *a) { printf("key %s\n", (char *)a); }

static void *thread_exit(void *a)
{
    pthread_key_t k;
    pthread_key_create(&k, key_done);
    pthread_setspecific(k, "destructor");
    pthread_cleanup_push(done, "outer");
    pthread_cleanup_push(done, "popped");
    pthread_cleanup_pop(1);
    pthread_cleanup_push(done, "not run");
    pthread_cleanup_pop(0);
    pthread_cleanup_push(done, "inner");
    if (a)
        pthread_exit("exited");
    pthread_cleanup_pop(0);
    pthread_cleanup_pop(0);
    return 0;
}

static void small(void)
{
    pthread_t t;
    void *r;
    pthread_create(&t, 0, thread_exit, "x");
    pthread_join(t, &r);
    printf("%s\n", (char *)r);
    printf("pathconf %ld %ld %d %d\n", pathconf("/", _PC_NAME_MAX), pathconf(".", _PC_PIPE_BUF),
           pathconf("/", _PC_PATH_MAX) >= 1024, pathconf("", _PC_NAME_MAX) == -1 && errno == ENOENT);
    errno = 0;
    printf("pathconf bad %ld %d\n", pathconf("/", 9999), errno == EINVAL);
    imaxdiv_t d = imaxdiv(-17, 5);
    printf("imax %jd %jd %jd\n", imaxabs(-5), d.quot, d.rem);
    char b[16] = {0};
    char *e = memccpy(b, "abc:def", ':', 16);
    printf("memccpy %s %td\n", b, e - b);
    struct timespec ts = {5, 5};
    setlocale(LC_ALL, "C.UTF-8");
    char16_t w[3] = {0};
    mbstate_t st = {0};
    size_t n1 = mbrtoc16(w, "😀", 4, &st), n2 = mbrtoc16(w + 1, "", 0, &st);
    printf("c16 %zd %zd %x %x\n", n1, n2, w[0], w[1]);
    char o[8] = {0};
    mbstate_t s2 = {0};
    size_t m1 = c16rtomb(o, w[0], &s2), m2 = c16rtomb(o + m1, w[1], &s2);
    printf("c16rtomb %zu %zu %s\n", m1, m2, o);
    (void)ts;
}

// セマフォ: 受け渡し・時間切れ・シグナルの関数の中からの sem_post・EINTR
static sem_t s_go, s_done;
static int s_sum;

static void *sem_worker(void *arg)
{
    for (int i = 0; i < 1000; i++) {
        while (sem_wait(&s_go))
            ;
        s_sum += (int)(long)arg;
        sem_post(&s_done);
    }
    return 0;
}

static void on_alarm(int sig)
{
    (void)sig;
    sem_post(&s_go);
}

static void on_alarm2(int sig)
{
    (void)sig;
}

static void sems(void)
{
    int v = -1;
    printf("sem_init %d", sem_init(&s_go, 0, 2));
    sem_getvalue(&s_go, &v);
    printf(" value %d try %d %d", v, sem_trywait(&s_go), sem_trywait(&s_go));
    int r = sem_trywait(&s_go);
    printf(" then %d %s\n", r, errno == EAGAIN ? "EAGAIN" : "?");
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += 30000000;
    if (t.tv_nsec >= 1000000000)
        t.tv_sec++, t.tv_nsec -= 1000000000;
    r = sem_timedwait(&s_go, &t);
    printf("sem_timedwait %d %s\n", r, errno == ETIMEDOUT ? "ETIMEDOUT" : "?");
    sem_init(&s_done, 0, 0);
    pthread_t th[2];
    pthread_create(&th[0], 0, sem_worker, (void *)1);
    pthread_create(&th[1], 0, sem_worker, (void *)1);
    for (int i = 0; i < 2000; i++) {
        sem_post(&s_go);
        sem_wait(&s_done);
    }
    pthread_join(th[0], 0);
    pthread_join(th[1], 0);
    printf("sem sum %d\n", s_sum);
    struct sigaction sa = {0};
    sa.sa_handler = on_alarm;
    sa.sa_flags = SA_RESTART;
    sigaction(SIGALRM, &sa, 0);
    struct itimerval it = {{0, 0}, {0, 30000}};
    setitimer(ITIMER_REAL, &it, 0);
    printf("sem from a handler %d\n", sem_wait(&s_go));
    sa.sa_handler = on_alarm2;
    sa.sa_flags = 0;
    sigaction(SIGALRM, &sa, 0);
    setitimer(ITIMER_REAL, &it, 0);
    r = sem_wait(&s_go);
    printf("sem_wait %d %s\n", r, errno == EINTR ? "EINTR" : "?");
    sem_destroy(&s_go);
    sem_destroy(&s_done);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "env")) {  // 前のプログラムの丸めの向きが残っていない
        printf("start %d %d\n", fegetround() == FE_TONEAREST, fetestexcept(FE_ALL_EXCEPT));
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "wide")) {
        setlocale(LC_ALL, "C.UTF-8");
        fwide(stdout, 1);
        wprintf(L"wide %d %ls %.3f\n", 5, L"あいう", 1.5);
        fwprintf(stdout, L"%lc|%5ls|\n", L'漢', L"字");
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "key")) {
        pthread_key_t k;
        return pthread_key_create(&k, 0);
    }
    math();
    env();
    fflush(stdout);
    fesetround(FE_UPWARD);
    system("./cstd env");       // 子は始めの状態から、親は変えたまま
    printf("after system %d\n", fegetround() == FE_UPWARD);
    fesetround(FE_TONEAREST);
    small();
    sems();
    fesetround(FE_UPWARD);
    return 0;
}
