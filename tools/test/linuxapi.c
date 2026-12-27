// Linux のプログラムがよく使う関数（2026-11-14 に OS API の表に足したもの）を一通り呼んで、結果を表示する。
// 同じソースを Linux（gcc と glibc）と Monocs で動かして、出力を比べる（tools/test/linuxapi.sh）。
//   linuxapi -a -b x --long=y --flag file1 -- -file2
// 出力が環境で変わるもの（日時、乱数、パス）は表示しない
#define _GNU_SOURCE
#include <sys/random.h>
#include <err.h>
#include <dirent.h>
#include <net/if.h>
#include <syslog.h>
#include <ctype.h>
#include <errno.h>
#include <fnmatch.h>
#include <getopt.h>
#include <glob.h>
#include <locale.h>
#include <regex.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sched.h>
#include <pthread.h>
#include <sys/resource.h>
#include <dlfcn.h>
#include <pwd.h>
#include <wchar.h>
#include <wctype.h>
#include <dirent.h>
#include <ftw.h>
#include <error.h>
#include <uchar.h>
#include <langinfo.h>
#include <stdint.h>
#include <endian.h>
#include <byteswap.h>

static volatile sig_atomic_t got;
static void on_sig(int sig) { got = sig; }
static void on_info(int sig, siginfo_t *info, void *ctx) { (void)ctx; got = 100 + (info->si_signo == sig); }   // 番号は Linux と picolibc で違うので出さない

// nftw・ftw（2026-11-27、fd）: 見たものを「種類 深さ 名前」で覚え、順は readdir で違うので並べてから出す
static char ftw_seen[32][64];
static int ftw_n, ftw_first_root;
static long ftw_bytes;
static int ftw_rec(const char *path, const struct stat *st, int type, struct FTW *f)
{
    if (ftw_n == 0)
        ftw_first_root = f->level == 0;
    if (ftw_n < 32)
        snprintf(ftw_seen[ftw_n++], 64, "%d %d %s", type, f->level, path + f->base);
    if (type == FTW_F)
        ftw_bytes += st->st_size;
    return 0;
}
static int ftw_skip(const char *path, const struct stat *st, int type, struct FTW *f)
{
    (void)st;
    ftw_n++;
    return type == FTW_D && strcmp(path + f->base, "sub") == 0 ? FTW_SKIP_SUBTREE : FTW_CONTINUE;
}
static int ftw_old(const char *path, const struct stat *st, int type)
{
    (void)path;
    (void)st;
    ftw_n += type == FTW_F ? 1 : 100;
    return 0;
}
static int ftw_rm(const char *path, const struct stat *st, int type, struct FTW *f)
{
    (void)st;
    (void)f;
    ftw_n++;
    if (type == FTW_DP && f->level == 0)
        ftw_first_root = ftw_n;
    return remove(path);
}
static int cmp_str(const void *a, const void *b) { return strcmp(a, b); }

static int cmp_r(const void *a, const void *b, void *arg)
{
    int dir = *(int *)arg;
    return dir * (*(const int *)a - *(const int *)b);
}

static char names_buf[80];
static int nodots(const struct dirent *e)
{
    return e->d_name[0] != '.';
}

int main(int argc, char **argv)
{
    // ロケール: 始めは C、"" は環境変数（Monocs の既定は LANG=C.UTF-8。linuxapi.sh は Linux も LANG=C.UTF-8 で動かす）
    printf("locale start %s\n", setlocale(LC_ALL, NULL));
    printf("locale \"\" %s\n", setlocale(LC_ALL, ""));
    // ない言語のロケールは NULL（Linux で入れていないものと同じ。Pi 5 には pt_BR・ptb がない）
    printf("locale pt_BR %d ptb %d C %s POSIX %s\n", setlocale(LC_NUMERIC, "pt_BR") != NULL,
           setlocale(LC_NUMERIC, "ptb") != NULL, setlocale(LC_NUMERIC, "C"), setlocale(LC_NUMERIC, "POSIX"));
    setlocale(LC_ALL, "");

    // getopt_long（入れ替え: -- の前のファイルの名前は後ろに回る）
    static const struct option longs[] = {
        {"long", required_argument, NULL, 'L'}, {"flag", no_argument, NULL, 'F'}, {NULL, 0, NULL, 0},
    };
    printf("optind before: %d\n", optind);
    int c;
    while ((c = getopt_long(argc, argv, "ab:", longs, NULL)) != -1)
        printf("opt %c%s%s\n", c, optarg ? " arg=" : "", optarg ? optarg : "");
    for (int i = optind; i < argc; i++)
        printf("rest %s\n", argv[i]);

    // 環境変数
    setenv("MONOCS_TEST", "one", 1);
    setenv("MONOCS_TEST", "two", 0);
    printf("env %s\n", getenv("MONOCS_TEST"));
    char put[] = "MONOCS_PUT=yes";
    putenv(put);
    printf("putenv %s\n", getenv("MONOCS_PUT"));
    unsetenv("MONOCS_PUT");
    printf("unset %s\n", getenv("MONOCS_PUT") ? "still" : "gone");

    // 文字列
    char buf[] = "a,b,,c";
    char *p = buf, *t;
    while ((t = strsep(&p, ",")))
        printf("strsep [%s]\n", t);
    char sep2[] = ",a,,b,", sep3[] = "";
    for (p = sep2; (t = strsep(&p, ","));)
        printf("strsep2 [%s]\n", t);
    p = sep3;
    printf("strsep3 %d", (t = strsep(&p, ",")) && !*t);
    printf(" %d\n", strsep(&p, ",") == NULL);
    char d[16];
    printf("stpcpy %td\n", stpcpy(d, "hello") - d);
    printf("strlcpy %zu [%s]\n", strlcpy(d, "truncate me please", 8), d);
    printf("memmem %s\n", (char *)memmem("haystack", 8, "st", 2));
    printf("memrchr %s\n", (char *)memrchr("a/b/c", '/', 5));
    printf("strchrnul %d\n", *strchrnul("abc", 'z'));
    printf("strverscmp %d\n", strverscmp("file9", "file10") < 0);
    printf("index %s rindex %s ffs %d\n", index("a.b.c", '.'), rindex("a.b.c", '.'), ffs(0x50));
    char eb[64];
    printf("strerror_r %s\n", strerror_r(ENOENT, eb, sizeof eb));
    char *as;
    int n = asprintf(&as, "%d-%s", 42, "x");
    printf("asprintf %d %s\n", n, as);
    free(as);

    // open_memstream・fmemopen
    char *ms;
    size_t ml;
    FILE *f = open_memstream(&ms, &ml);
    fprintf(f, "mem %d", 7);
    fclose(f);
    printf("open_memstream %zu [%s]\n", ml, ms);
    free(ms);
    char src[] = "12 34";
    f = fmemopen(src, strlen(src), "r");
    int x, y;
    fscanf(f, "%d %d", &x, &y);
    fclose(f);
    printf("fmemopen %d\n", x + y);

    // qsort_r（GNU）、reallocarray、getsubopt
    int arr[] = {3, 1, 2};
    int dir = -1;
    qsort_r(arr, 3, sizeof(int), cmp_r, &dir);
    printf("qsort_r %d %d %d\n", arr[0], arr[1], arr[2]);
    int *ra = reallocarray(NULL, 4, sizeof(int));
    printf("reallocarray %s\n", ra ? "ok" : "fail");
    free(ra);
    char subopts[] = "rw,size=10";
    char *so = subopts, *val;
    char *const tokens[] = {"ro", "rw", "size", NULL};
    while (*so) {
        int k = getsubopt(&so, tokens, &val);
        printf("getsubopt %d %s\n", k, val ? val : "-");
    }

    // 時刻（固定の値）
    time_t tt = 86400 * 365;
    struct tm tm;
    gmtime_r(&tt, &tm);
    char ab[64];
    printf("asctime %s", asctime_r(&tm, ab));
    printf("timegm %lld\n", (long long)timegm(&tm));
    struct tm tm2 = {0};
    char *end = strptime("2026-11-14 12:34:56", "%Y-%m-%d %H:%M:%S", &tm2);
    printf("strptime %d %d %d %d:%d:%d rest=%d\n", tm2.tm_year, tm2.tm_mon, tm2.tm_mday, tm2.tm_hour, tm2.tm_min,
           tm2.tm_sec, end ? *end : -1);
    srandom(1);
    printf("random %s\n", random() >= 0 ? "ok" : "bad");

    // fnmatch・正規表現
    printf("fnmatch %d %d %d\n", fnmatch("*.c", "a.c", 0), fnmatch("*.c", "a.h", 0) != 0,
           fnmatch("*", ".x", FNM_PERIOD) != 0);
    regex_t re;
    regmatch_t m[3];
    if (regcomp(&re, "([a-z]+)=([0-9]+)", REG_EXTENDED) == 0) {
        if (regexec(&re, "  key=123 ", 3, m, 0) == 0)
            printf("regex %d-%d %d-%d %d-%d\n", (int)m[0].rm_so, (int)m[0].rm_eo, (int)m[1].rm_so,
                   (int)m[1].rm_eo, (int)m[2].rm_so, (int)m[2].rm_eo);
        printf("regex nomatch %d\n", regexec(&re, "none", 0, NULL, 0) == REG_NOMATCH);
        regfree(&re);
    }
    if (regcomp(&re, "a\\{2\\}b", 0) == 0) {    // BRE
        printf("regex bre %d %d\n", regexec(&re, "xaab", 0, NULL, 0), regexec(&re, "xab", 0, NULL, 0) != 0);
        regfree(&re);
    }
    if (regcomp(&re, "(.)本\\1|^x[^あ]?\\>|q(ab?)+$", REG_EXTENDED) == 0) {   // 日本語の 1 文字、後方参照、GNU の \>
        static const char *const s[] = {"日本日", "日本語", "xい", "xあ", "x", "qabaab"};
        for (size_t i = 0; i < sizeof s / sizeof s[0]; i++) {
            int r = regexec(&re, s[i], 3, m, 0);
            printf("regex %s: %d", s[i], r);
            for (int k = 0; k < 3 && r == 0; k++)
                printf(" %d-%d", (int)m[k].rm_so, (int)m[k].rm_eo);
            puts("");
        }
        regfree(&re);
    }
    static const char *const bad[] = {"[a", "a{2,1}", "(a", "\\1", "[[:foo:]]", "a\\", "[b-a]"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        char msg[80];
        regerror(regcomp(&re, bad[i], REG_EXTENDED), &re, msg, sizeof msg);
        printf("regerror %s: %s\n", bad[i], msg);
    }
    char eb2[64];
    int rc = regcomp(&re, "(", REG_EXTENDED);
    regerror(rc, &re, eb2, sizeof eb2);
    printf("regerror %s\n", rc ? "error" : "none");

    // glob（パターンは / を含まない、どこで動かしても同じもの）
    glob_t g;
    printf("glob nomatch %d\n", glob("no-such-file-*", 0, NULL, &g) == GLOB_NOMATCH);
    if (glob("no-such-*", GLOB_NOCHECK, NULL, &g) == 0) {
        printf("glob nocheck %zu %s\n", g.gl_pathc, g.gl_pathv[0]);
        globfree(&g);
    }

    // ワイド文字
    const wchar_t *ws = L"日本語abc";
    printf("wcslen %zu wcswidth %d\n", wcslen(ws), wcswidth(ws, wcslen(ws)));
    wchar_t wb[32];
    wcscpy(wb, ws);
    wcscat(wb, L"!");
    printf("wcscmp %d wcschr %td wcsstr %td\n", wcscmp(wb, ws) > 0, wcschr(wb, L'a') - wb, wcsstr(wb, L"bc") - wb);
    printf("wcstol %ld\n", wcstol(L"  -123x", NULL, 10));
    printf("wcstod %.2f\n", wcstod(L"3.25", NULL));
    swprintf(wb, 32, L"%d:%ls", 5, L"かな");
    char mb[64];
    wcstombs(mb, wb, sizeof mb);
    printf("swprintf %s\n", mb);
    printf("isw %d %d %d %d\n", !!iswalpha(L'a'), !!iswdigit(L'5'), !!iswspace(L' '), !!iswupper(L'A'));
    printf("tow %lc %lc\n", (wint_t)towupper(L'a'), (wint_t)towlower(L'Z'));
    printf("isw-ja %d %d\n", !!iswalpha(L'あ'), !!iswprint(L'あ'));
    printf("tow-latin %x %x\n", (unsigned)towupper(0xE4), (unsigned)towlower(0xC4));
    int si = 0;
    wchar_t sw[16] = L"";
    int sn = swscanf(L"12 かなab", L"%d %ls", &si, sw);
    wcstombs(mb, sw, sizeof mb);
    printf("swscanf %d %d %s\n", sn, si, mb);
    printf("printf-ls [%ls] [%lc] [%5ls]\n", L"日本語", (wint_t)L'あ', L"ab");
    // シグナル（その場で届くもの）
    void (*prev)(int) = signal(SIGUSR1, on_sig);
    printf("signal prev dfl %d\n", prev == SIG_DFL);
    raise(SIGUSR1);
    printf("raise %d\n", got == SIGUSR1);
    got = 0;
    kill(getpid(), SIGUSR1);
    printf("kill %d kill0 %d\n", got == SIGUSR1, kill(getpid(), 0));
    struct sigaction sa = {0};
    sa.sa_sigaction = on_info;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGUSR2, &sa, NULL);
    got = 0;
    raise(SIGUSR2);
    struct sigaction now;
    sigaction(SIGUSR2, NULL, &now);
    printf("siginfo %d resethand %d\n", (int)got, now.sa_handler == SIG_DFL);
    signal(SIGUSR2, on_sig);
    sigset_t set, pend;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR2);
    sigprocmask(SIG_BLOCK, &set, NULL);
    got = 0;
    raise(SIGUSR2);
    sigpending(&pend);
    printf("blocked %d pending %d\n", (int)got, sigismember(&pend, SIGUSR2));
    sigprocmask(SIG_UNBLOCK, &set, NULL);
    printf("unblocked %d\n", got == SIGUSR2);
    signal(SIGUSR1, SIG_IGN);
    got = 0;
    raise(SIGUSR1);
    printf("ignored %d\n", (int)got);
    signal(SIGCHLD, SIG_DFL);
    raise(SIGCHLD);     // 既定で無視
    printf("sigchld default ignored\n");

    // popen
    FILE *pp = popen("echo hello; echo world", "r");
    char pl[64];
    while (pp && fgets(pl, sizeof pl, pp))
        printf("popen-r %s", pl);
    printf("pclose %d\n", pp ? pclose(pp) : -9);
    pp = popen("cat /no-such-file-monocs 2>/dev/null", "r");
    printf("pclose fail %d\n", pp ? WEXITSTATUS(pclose(pp)) : -9);
    fflush(stdout);
    pp = popen("wc -l", "w");
    if (pp) {
        fputs("a\nb\nc\n", pp);
        printf("pclose w %d\n", pclose(pp));
    }

    // /dev の乱数と 0
    {
        unsigned char z[1000], q[1000];
        memset(z, 1, sizeof z);
        int f = open("/dev/zero", O_RDWR), u = open("/dev/urandom", O_RDONLY);
        int n0 = (int)read(f, z, sizeof z), n1 = (int)read(u, q, sizeof q), nz = 0, bits = 0;
        for (int i = 0; i < 1000; i++)
            nz += z[i], bits += __builtin_popcount(q[i]);
        printf("dev %d %d %d %d %d\n", n0, nz, n1, bits > 3600 && bits < 4400, (int)write(f, q, 10));
        struct stat ds;
        printf("dev chr %d\n", fstat(u, &ds) == 0 && S_ISCHR(ds.st_mode));
        close(f), close(u);
    }

    // ワイド文字の出力（1 つのストリームはバイト用とワイド用のどちらかなので、別のファイルに書いて読み直す）
    FILE *wf = fopen("linuxapi.tmp", "w");
    if (wf) {
        fputws(L"日本語", wf);
        fputwc(L'!', wf);
        fclose(wf);
        wf = fopen("linuxapi.tmp", "r");
        char rb[64] = "";
        size_t rn = fread(rb, 1, sizeof rb - 1, wf);
        rb[rn] = '\0';
        fclose(wf);
        printf("fputws %zu %s\n", rn, rb);
        wf = fopen("linuxapi.tmp", "r");
        wint_t w1 = fgetwc(wf), w2 = fgetwc(wf);
        fclose(wf);
        printf("fgetwc %x %x\n", (unsigned)w1, (unsigned)w2);
        remove("linuxapi.tmp");
    }

    // ファイルの終わりより先への lseek は大きさを変えず、write で 0 が入る。ftruncate・fsync・F_SETLK・mmap
    // （2026-11-20、SQLite で使うもの）
    int fd = open("linuxapi.db", O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        struct stat st;
        char rb[16] = {1};
        off_t o = lseek(fd, 24, SEEK_SET);
        ssize_t rn = read(fd, rb, sizeof rb);
        fstat(fd, &st);
        printf("lseek past end %lld read %zd size %lld\n", (long long)o, rn, (long long)st.st_size);
        ssize_t wn = write(fd, "AB", 2);
        fstat(fd, &st);
        lseek(fd, 0, SEEK_SET);
        rn = read(fd, rb, sizeof rb);
        int zeros = 0;
        for (int i = 0; i < rn; i++)
            zeros += rb[i] == 0;
        printf("write after gap %zd size %lld read %zd zeros %d cur %lld\n", wn, (long long)st.st_size, rn, zeros,
               (long long)lseek(fd, 0, SEEK_CUR));
        lseek(fd, 5, SEEK_SET);
        int t1 = ftruncate(fd, 10000);
        fstat(fd, &st);
        long long sz1 = st.st_size, cur1 = lseek(fd, 0, SEEK_CUR);
        int t2 = ftruncate(fd, 3);
        fstat(fd, &st);
        printf("ftruncate %d size %lld cur %lld, %d size %lld cur %lld, fsync %d\n", t1, sz1, cur1, t2,
               (long long)st.st_size, (long long)lseek(fd, 0, SEEK_CUR), fsync(fd));
        struct flock lk = {.l_type = F_WRLCK, .l_whence = SEEK_SET, .l_start = 0, .l_len = 1};
        int l1 = fcntl(fd, F_SETLK, &lk);
        lk.l_type = F_WRLCK;
        int l2 = fcntl(fd, F_GETLK, &lk);
        printf("lock %d getlk %d unlocked %d\n", l1, l2, lk.l_type == F_UNLCK);
        ftruncate(fd, 8192);
        char *m = mmap(nullptr, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (m != MAP_FAILED) {
            int before = m[0] + m[1] + m[2] + m[4000];
            memcpy(m + 100, "mapped", 6);
            int r1 = munmap(m, 8192);
            char back[7] = "";
            lseek(fd, 100, SEEK_SET);
            read(fd, back, 6);
            printf("mmap %d munmap %d back %s\n", before, r1, back);
        }
        char *a = mmap(nullptr, 100, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        printf("anon %d aligned %d\n", a != MAP_FAILED && a[50] == 0, ((unsigned long)a & 4095) == 0);
        munmap(a, 100);
        close(fd);
        struct stat s1, s2, s3;
        fd = open("linuxapi2.db", O_RDWR | O_CREAT, 0644);
        close(fd);
        stat("linuxapi.db", &s1);
        stat("linuxapi2.db", &s2);
        stat("./linuxapi.db", &s3);
        printf("ino differ %d same %d\n", s1.st_ino != s2.st_ino, s1.st_ino == s3.st_ino && s1.st_dev == s3.st_dev);
        remove("linuxapi.db");
        remove("linuxapi2.db");
    }
    // 読み出し専用で先に開いた fd・FILE からも、ほかで書いて閉じたものが見える
    {
        FILE *w = fopen("linuxapi.vis", "w");
        FILE *r = fopen("linuxapi.vis", "r");
        int fd2 = open("linuxapi.vis", O_RDONLY);
        char b1[16] = "", b2[16] = "";
        size_t n0 = fread(b1, 1, sizeof b1, r);
        fputs("hello", w);
        fclose(w);
        fseek(r, 0, SEEK_SET);
        size_t n1 = fread(b1, 1, sizeof b1 - 1, r);
        struct stat st2;
        fstat(fd2, &st2);
        ssize_t n2 = read(fd2, b2, sizeof b2 - 1);
        b1[n1] = '\0';
        b2[n2 > 0 ? n2 : 0] = '\0';
        FILE *r2 = fopen("linuxapi.vis", "r");
        char b3[16] = "";
        size_t n3 = fread(b3, 1, sizeof b3 - 1, r2);
        b3[n3] = '\0';
        printf("visible %zu %zu %s %lld %zd %s %s\n", n0, n1, b1, (long long)st2.st_size, n2, b2, b3);
        fclose(r);
        fclose(r2);
        close(fd2);
        // O_APPEND: lseek しても write は終わりへ。書いたそばから、ほかの fd で読める
        int wa = open("linuxapi.vis", O_WRONLY | O_APPEND);
        int rd = open("linuxapi.vis", O_RDONLY);
        lseek(wa, 0, SEEK_SET);
        write(wa, "XY", 2);
        char b4[16] = "";
        ssize_t n4 = read(rd, b4, sizeof b4 - 1);
        b4[n4 > 0 ? n4 : 0] = '\0';
        printf("append %zd %s %lld\n", n4, b4, (long long)lseek(wa, 0, SEEK_CUR));
        close(wa);
        close(rd);
        remove("linuxapi.vis");
    }
    // pipe（同じプログラムの中。2026-11-21）
    {
        int pf[2];
        int r = pipe(pf);
        char b[16] = {0};
        ssize_t w = write(pf[1], "hello", 5);
        struct pollfd pp[2] = {{pf[0], POLLIN, 0}, {pf[1], POLLOUT, 0}};
        int pr = poll(pp, 2, 0);
        int avail = -1;
        ioctl(pf[0], FIONREAD, &avail);
        ssize_t rd = read(pf[0], b, sizeof b);
        fcntl(pf[0], F_SETFL, fcntl(pf[0], F_GETFL) | O_NONBLOCK);
        ssize_t again = read(pf[0], b + 8, 1);
        int e_again = errno == EAGAIN;
        struct stat pst;
        fstat(pf[0], &pst);
        int acc = fcntl(pf[1], F_GETFL) & O_ACCMODE;
        close(pf[1]);
        ssize_t eof = read(pf[0], b + 8, 1);
        pp[0].revents = 0;
        poll(pp, 1, 0);
        printf("pipe %d w %zd poll %d %x %x avail %d read %zd '%s' again %zd %d fifo %d acc %d eof %zd hup %d\n", r, w,
               pr, pp[0].revents & POLLIN, pp[1].revents, avail, rd, b, again, e_again, S_ISFIFO(pst.st_mode),
               acc == O_WRONLY, eof, (pp[0].revents & (POLLIN | POLLHUP)) != 0);
        close(pf[0]);
        signal(SIGPIPE, SIG_IGN);
        pipe(pf);
        close(pf[0]);
        errno = 0;
        ssize_t ep = write(pf[1], "x", 1);
        printf("pipe epipe %zd %d\n", ep, errno == EPIPE);
        close(pf[1]);
        signal(SIGPIPE, SIG_DFL);
    }
    // struct tm の tm_gmtoff・tm_zone（glibc と同じ。2026-11-20）
    {
        char *old_tz = getenv("TZ") ? strdup(getenv("TZ")) : NULL;
        setenv("TZ", "JST-9", 1);
        tzset();
        time_t t0 = 1700000000;
        struct tm lt, gt;
        localtime_r(&t0, &lt);
        gmtime_r(&t0, &gt);
        struct tm *lp = localtime(&t0);
        struct tm mk = {.tm_year = 126, .tm_mon = 10, .tm_mday = 20, .tm_hour = 12, .tm_isdst = -1};
        time_t mt = mktime(&mk);
        printf("tm_gmtoff local %ld %s gm %ld %s localtime %ld %s mktime %lld %ld %s\n", lt.tm_gmtoff, lt.tm_zone,
               gt.tm_gmtoff, gt.tm_zone, lp->tm_gmtoff, lp->tm_zone, (long long)mt, mk.tm_gmtoff, mk.tm_zone);
        if (old_tz)
            setenv("TZ", old_tz, 1);
        else
            unsetenv("TZ");
        tzset();
        free(old_tz);
    }
    struct rusage ru;
    struct rlimit rl;
    printf("getrusage %d getrlimit %d nofile %d\n", getrusage(RUSAGE_SELF, &ru), getrlimit(RLIMIT_NOFILE, &rl),
           rl.rlim_cur >= 64);
    void *dl = dlopen("libnothere.so", RTLD_NOW);
    printf("dlopen %d error %d\n", dl != nullptr, dlerror() != nullptr);
    // GCC の __atomic_*・__sync_*・数学の組み込み（slimcc は 2026-11-20 から）
    long av = 5, exp = 5, out = 0;
    unsigned char flag = 0;
    long a1 = __atomic_fetch_add(&av, 3, __ATOMIC_SEQ_CST), a2 = __atomic_add_fetch(&av, 2, __ATOMIC_RELAXED);
    bool c1 = __atomic_compare_exchange_n(&av, &exp, 100, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    long e1 = exp, x1 = __atomic_exchange_n(&av, 7, __ATOMIC_ACQ_REL);
    __atomic_store_n(&av, 9, __ATOMIC_RELEASE);
    __atomic_load(&av, &out, __ATOMIC_ACQUIRE);
    bool t1 = __atomic_test_and_set(&flag, __ATOMIC_SEQ_CST), t2 = __atomic_test_and_set(&flag, __ATOMIC_SEQ_CST);
    __atomic_clear(&flag, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    printf("atomic %ld %ld %d %ld %ld %ld %ld %d %d %d %d\n", a1, a2, c1, e1, x1, out, __atomic_load_n(&av, __ATOMIC_RELAXED),
           t1, t2, flag, __atomic_always_lock_free(sizeof av, 0));
    int sv = 10;
    int s1 = __sync_fetch_and_sub(&sv, 4), s2 = __sync_or_and_fetch(&sv, 1);
    int s3 = __sync_val_compare_and_swap(&sv, 7, 42), s4 = __sync_bool_compare_and_swap(&sv, 1, 2);
    int s5 = __sync_lock_test_and_set(&sv, 3);
    __sync_synchronize();
    __sync_lock_release(&sv);
    printf("sync %d %d %d %d %d %d\n", s1, s2, s3, s4, s5, sv);
    volatile double dv = -2.5;
    printf("builtin math %g %g %g %g %g %g %g\n", __builtin_ceil(dv), __builtin_floor(dv), __builtin_trunc(dv),
           __builtin_round(dv), __builtin_fabs(dv), __builtin_sqrt(6.25), (double)__builtin_floorf(1.5f));
    // nftw・ftw・dirfd と fstatat・futimens・utimensat・lchown（2026-11-27、fd）
    {
        mkdir("ftwt", 0755);
        mkdir("ftwt/sub", 0755);
        mkdir("ftwt/sub/deep", 0755);
        mkdir("ftwt/empty", 0755);
        const char *fs[] = {"ftwt/a.txt", "ftwt/sub/b.txt", "ftwt/sub/deep/c.txt"};
        for (int i = 0; i < 3; i++) {
            FILE *f = fopen(fs[i], "w");
            fputs(i == 0 ? "abc" : i == 1 ? "hello" : "1234567", f);
            fclose(f);
        }
        ftw_n = 0;
        int r = nftw("ftwt", ftw_rec, 8, FTW_PHYS);
        qsort(ftw_seen, ftw_n, 64, cmp_str);
        printf("nftw %d n %d root first %d bytes %ld:", r, ftw_n, ftw_first_root, ftw_bytes);
        for (int i = 0; i < ftw_n; i++)
            printf(" [%s]", ftw_seen[i]);
        printf("\n");
        ftw_n = 0;
        int r2 = nftw("ftwt/", ftw_skip, 8, FTW_PHYS | FTW_ACTIONRETVAL);
        int n2 = ftw_n;
        ftw_n = 0;
        int r3 = ftw("ftwt", ftw_old, 8);
        errno = 0;
        int r4 = nftw("ftwt-nothere", ftw_rec, 8, 0);
        printf("nftw skip %d %d ftw %d %d none %d %d\n", r2, n2, r3, ftw_n, r4, errno == ENOENT);
        DIR *d = opendir("ftwt");
        struct stat st;
        int q1 = fstatat(dirfd(d), "sub", &st, 0) == 0 && S_ISDIR(st.st_mode);
        int q2 = fstatat(dirfd(d), "a.txt", &st, AT_SYMLINK_NOFOLLOW) == 0 ? (int)st.st_size : -1;
        errno = 0;
        int q3 = fstatat(dirfd(d), "nothere", &st, 0);
        int q3e = errno == ENOENT;
        int q4 = fstatat(AT_FDCWD, "ftwt/sub/b.txt", &st, 0) == 0 ? (int)st.st_size : -1;
        struct timespec ts[2] = {{.tv_sec = 1500000000}, {.tv_sec = 1500000000}};
        int u1 = utimensat(dirfd(d), "sub/b.txt", ts, 0);
        stat("ftwt/sub/b.txt", &st);
        long m1 = (long)st.st_mtime;
        closedir(d);
        int fd = open("ftwt/a.txt", O_WRONLY | O_APPEND);
        write(fd, "def", 3);
        ts[1].tv_sec = 1600000000;
        int u2 = futimens(fd, ts);
        close(fd);
        stat("ftwt/a.txt", &st);
        long m2 = (long)st.st_mtime, sz = (long)st.st_size;
        struct timespec omit[2] = {{.tv_nsec = UTIME_OMIT}, {.tv_nsec = UTIME_OMIT}};
        int u3 = utimensat(AT_FDCWD, "ftwt/a.txt", omit, 0);
        stat("ftwt/a.txt", &st);
        int u3same = (long)st.st_mtime == m2;
        printf("fstatat %d %d %d %d %d utimensat %d %ld futimens %d %ld %ld omit %d %d lchown %d\n", q1, q2, q3, q3e,
               q4, u1, m1, u2, m2, sz, u3, u3same, lchown("ftwt/a.txt", getuid(), getgid()));
        ftw_n = 0;
        ftw_first_root = 0;
        int r5 = nftw("ftwt", ftw_rm, 8, FTW_DEPTH | FTW_PHYS);
        printf("nftw rm %d n %d root last %d gone %d\n", r5, ftw_n, ftw_first_root == ftw_n, stat("ftwt", &st) != 0);
    }
    {   // フォルダを open で開く・unlinkat・setpriority（2026-12-18。xz・zstd）
        mkdir("odir", 0755);
        FILE *fp = fopen("odir/f.txt", "w");
        fputs("hello\n", fp);
        fclose(fp);
        int d = open("odir", O_RDONLY);
        struct stat st;
        char c;
        int isdir = d >= 0 && fstat(d, &st) == 0 && S_ISDIR(st.st_mode);
        errno = 0;
        int rd = (int)read(d, &c, 1);
        int rde = errno;
        int fs = fsync(d);
        int f2 = openat(d, "f.txt", O_RDONLY);
        int n = f2 >= 0 ? (int)read(f2, &c, 1) : -1;
        close(f2);
        int fsa = fstatat(d, "f.txt", &st, 0) == 0 ? (int)st.st_size : -1;
        errno = 0;
        int w = open("odir", O_WRONLY);
        int we = errno;
        errno = 0;
        int nd = open("odir/f.txt", O_RDONLY | O_DIRECTORY);
        int nde = errno;
        int od = open("odir", O_RDONLY | O_DIRECTORY);
        close(od);
        int root = open("/", O_RDONLY);
        int rootdir = root >= 0 && fstat(root, &st) == 0 && S_ISDIR(st.st_mode);
        close(root);
        char before[512], after[512];
        getcwd(before, sizeof before);
        int fc = fchdir(d);
        int here = access("f.txt", F_OK) == 0;
        chdir(before);
        getcwd(after, sizeof after);
        int u1 = unlinkat(d, "f.txt", 0);
        int gone = access("odir/f.txt", F_OK) != 0;
        mkdir("odir/sub", 0755);
        errno = 0;
        int u2 = unlinkat(d, "sub", 0);
        int u2e = errno;
        int u3 = unlinkat(d, "sub", AT_REMOVEDIR);
        close(d);
        int u4 = unlinkat(AT_FDCWD, "odir", AT_REMOVEDIR);
        printf("open dir %d read %d %s fsync %d openat %d c %c fstatat %d wronly %d %s O_DIRECTORY %d %s %d root %d\n",
               isdir, rd, strerror(rde), fs, f2 >= 0, n == 1 ? c : '-', fsa, w, strerror(we), nd, strerror(nde),
               od >= 0, rootdir);
        printf("fchdir %d here %d back %d unlinkat %d gone %d dir %d %s rmdir %d %d\n", fc, here,
               !strcmp(before, after), u1, gone, u2, u2 == 0 ? "-" : (u2e == EISDIR ? "EISDIR" : strerror(u2e)), u3, u4);
        int p1 = setpriority(PRIO_PROCESS, 0, 5);
        errno = 0;
        int p2 = getpriority(PRIO_PROCESS, 0);
        int p2e = errno;
        int p3 = setpriority(99, 0, 0);
        int p3e = errno;
        printf("setpriority %d getpriority %d errno %d bad %d %s\n", p1, p2, p2e, p3, strerror(p3e));
    }
    struct passwd *pw = getpwuid(0);
    printf("getpwuid %s %s\n", pw ? pw->pw_name : "-", pw ? pw->pw_dir : "-");
    {   // 時計と眠る（2026-12-03）: clock_getres・clock_nanosleep・sched の優先度の範囲（root でなくても決まるもの）
        struct timespec res, t0, t1;
        int g = clock_getres(CLOCK_MONOTONIC, &res);
        int gbad = clock_getres(12345, &res) == -1 && errno == EINVAL;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        int r1 = clock_nanosleep(CLOCK_MONOTONIC, 0, &(struct timespec){0, 2000000}, NULL);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        long long el = (t1.tv_sec - t0.tv_sec) * 1000000000LL + (t1.tv_nsec - t0.tv_nsec);
        struct timespec until = t1;
        until.tv_nsec += 3000000;
        if (until.tv_nsec >= 1000000000) { until.tv_sec++; until.tv_nsec -= 1000000000; }
        int r2 = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &until, NULL);
        struct timespec t2;
        clock_gettime(CLOCK_MONOTONIC, &t2);
        int after = t2.tv_sec > until.tv_sec || (t2.tv_sec == until.tv_sec && t2.tv_nsec >= until.tv_nsec);
        int r3 = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &(struct timespec){0, 0}, NULL);   // 過ぎた時刻
        int r4 = clock_nanosleep(CLOCK_MONOTONIC, 0, &(struct timespec){0, 1000000000}, NULL);    // tv_nsec が範囲の外
        int r5 = clock_nanosleep(CLOCK_REALTIME, 0, &(struct timespec){0, 1000000}, NULL);
        int prio = sched_get_priority_max(SCHED_FIFO), pmin = sched_get_priority_min(SCHED_RR),
            pother = sched_get_priority_max(SCHED_OTHER), pbad = sched_get_priority_max(1234) == -1 && errno == EINVAL;
        int pol = sched_getscheduler(0);
        struct sched_param sp = {.sched_priority = 0};
        int sp0 = sched_setscheduler(0, SCHED_OTHER, &sp);
        sp.sched_priority = 5;
        int sp5 = sched_setscheduler(0, SCHED_OTHER, &sp) == -1 && errno == EINVAL;
        int tp, tpol;
        struct sched_param tsp;
        tp = pthread_getschedparam(pthread_self(), &tpol, &tsp);
        printf("clock getres %d %d fine %d bad %d nanosleep %d %d abs %d %d past %d einval %d realtime %d\n", g,
               res.tv_sec == 0 && res.tv_nsec > 0, res.tv_nsec <= 1000, gbad, r1, el >= 2000000, r2, after, r3,
               r4 == EINVAL, r5);
        printf("sched max %d min %d other %d bad %d policy %d set %d bad %d pthread %d %d %d\n", prio, pmin, pother, pbad,
               pol, sp0, sp5, tp, tpol, tsp.sched_priority);
    }
    {   // getrandom・if_nametoindex・syslog（2026-12-04、libevent）
        unsigned char rb[300];
        ssize_t gr = getrandom(rb, sizeof rb, 0);
        errno = 0;
        unsigned ix = if_nametoindex("nosuch9");
        int ie = errno == ENODEV;
        char nm[IF_NAMESIZE];
        openlog("linuxapi", LOG_PID, LOG_USER);
        syslog(LOG_DEBUG, "linuxapi test %d", 1);
        closelog();
        printf("getrandom %zd if_nametoindex %u %d indextoname %d names %d\n", gr, ix, ie,
               if_indextoname(9999, nm) == NULL, IF_NAMESIZE);
    }
    {   // pread・pwrite・mkdirat（2026-12-24）: 位置は動かない。読むだけ（キャッシュから）でも、書ける fd でも
        char b[32] = "", c[32] = "";
        int fd = open("prw.txt", O_RDWR | O_CREAT | O_TRUNC, 0644);
        ssize_t w0 = write(fd, "0123456789", 10);
        ssize_t w1 = pwrite(fd, "AB", 2, 3), w2 = pwrite(fd, "Z", 1, 14);
        ssize_t r1 = pread(fd, b, 5, 2), r2 = pread(fd, c, 20, 9);
        long at = (long)lseek(fd, 0, SEEK_CUR);
        printf("pwrite %zd %zd %zd pread %zd %.5s %zd %d%d%d%d%d%c at %ld\n", w0, w1, w2, r1, b, r2, c[0], c[1], c[2], c[3],
               c[4], c[5], at);
        close(fd);
        int ro = open("prw.txt", O_RDONLY);
        lseek(ro, 1, SEEK_SET);
        ssize_t r3 = pread(ro, b, 3, 3), r4 = pread(ro, b + 8, 3, 100);
        errno = 0;
        int e1 = pread(ro, c, 1, -1) == -1 && errno == EINVAL;
        errno = 0;
        int e2 = pwrite(ro, "x", 1, 0) == -1 && errno == EBADF;
        char one = 0;
        ssize_t r5 = read(ro, &one, 1);
        close(ro);
        int ap = open("prw.txt", O_WRONLY | O_APPEND), pp[2], d = open(".", O_RDONLY | O_DIRECTORY);
        ssize_t w3 = pwrite(ap, "end", 3, 0);     // O_APPEND では、位置を指定しても終わりに足す（Linux の動き）
        long size = (long)lseek(ap, 0, SEEK_END);
        close(ap);
        pipe(pp);
        errno = 0;
        int e3 = pread(pp[0], c, 1, 0) == -1 && errno == ESPIPE;
        errno = 0;
        int e4 = pread(d, c, 1, 0) == -1 && errno == EISDIR;
        close(pp[0]);
        close(pp[1]);
        int m1 = mkdirat(d, "mkat", 0755);
        errno = 0;
        int m2 = mkdirat(d, "mkat", 0755) == -1 && errno == EEXIST;
        int m3 = unlinkat(d, "mkat", AT_REMOVEDIR);
        close(d);
        printf("ro %zd %.3s %zd then %zd %c einval %d ebadf %d append %zd %ld espipe %d eisdir %d mkdirat %d %d %d\n", r3, b, r4,
               r5, one, e1, e2, w3, size, e3, e4, m1, m2, m3);
        unlink("prw.txt");
    }
    {   // fileno・rewinddir・openat・error など（2026-12-04、ncurses・nano）
        int fn = fileno(stdin) * 100 + fileno(stdout) * 10 + fileno(stderr);
        mkdir("lx_dir", 0755);
        for (int i = 0; i < 3; i++) {
            char n[32];
            snprintf(n, sizeof n, "lx_dir/f%d", i);
            FILE *f = fopen(n, "w");
            fputs("x", f);
            fclose(f);
        }
        DIR *d = opendir("lx_dir");
        int n1 = 0, n2 = 0;
        while (readdir(d))
            n1++;
        rewinddir(d);
        readdir(d);
        long p1 = telldir(d);
        char nm1[256];
        struct dirent *e = readdir(d);
        snprintf(nm1, sizeof nm1, "%s", e ? e->d_name : "");
        while (readdir(d))
            n2++;
        seekdir(d, p1);
        e = readdir(d);
        int afterseek = e && !strcmp(e->d_name, nm1);
        int dfd = dirfd(d);
        int ofd = openat(dfd, "f1", O_RDONLY);
        char ob[4] = {0};
        int orr = ofd >= 0 ? (int)read(ofd, ob, 3) : -1;
        if (ofd >= 0)
            close(ofd);
        int fa = faccessat(dfd, "f2", R_OK, 0), fa2 = faccessat(dfd, "nosuch", R_OK, 0) == -1 && errno == ENOENT;
        char cwd0[512], cwd1[512];
        getcwd(cwd0, sizeof cwd0);
        int fc = fchdir(dfd);
        getcwd(cwd1, sizeof cwd1);
        chdir(cwd0);
        closedir(d);
        char *canon = canonicalize_file_name("lx_dir/../lx_dir/f0");
        int canon_ok = canon && strstr(canon, "/lx_dir/f0") != NULL;
        free(canon);
        for (int i = 0; i < 3; i++) {
            char n[32];
            snprintf(n, sizeof n, "lx_dir/f%d", i);
            remove(n);
        }
        rmdir("lx_dir");
        printf("fileno %d dir %d %d %d seek %d openat %d %s faccessat %d %d fchdir %d %d canon %d\n", fn, n1, p1 >= 0,
               n2, afterseek, orr, ob, fa, fa2, fc, strcmp(cwd0, cwd1) != 0, canon_ok);
        char *oldloc = strdup(setlocale(LC_CTYPE, NULL));
        setlocale(LC_CTYPE, "C.UTF-8");     // glibc の C は ASCII だけ（Monocs の変換はいつも UTF-8）
        const char *src = "a\xe6\x97\xa5" "b";
        const char *sp = src;
        wchar_t wb[8];
        mbstate_t st = {0};
        size_t mr = mbsrtowcs(wb, &sp, 8, &st);
        sp = src;
        size_t mn = mbsnrtowcs(wb, &sp, 2, 8, &st);
        char32_t c32;
        mbstate_t st2 = {0};
        size_t r32 = mbrtoc32(&c32, "\xe6\x97\xa5", 3, &st2);
        char ob2[8];
        size_t w32 = c32rtomb(ob2, c32, &st2);
        setlocale(LC_CTYPE, oldloc);
        free(oldloc);
        struct passwd *pw = getpwent();
        int pwn = pw && !strcmp(pw->pw_name, "root");
        endpwent();
        printf("mbsrtowcs %zu %d %d %d mbsnrtowcs %zu c32 %zu %x %zu getpwent %d\n", mr, wb[0], wb[1], sp == NULL, mn,
               r32, (unsigned)c32, w32, pwn);
        fflush(stdout);
        error(0, ENOENT, "error test %d", 7);
        error_at_line(0, 0, "file.c", 12, "at line");
        fflush(stderr);
        printf("error count %u codeset %s\n", error_message_count, nl_langinfo(CODESET));
    }
    {
        // scandir・alphasort、<err.h> の warn・warnx（2026-12-13。Telescope）
        mkdir("sd_dir", 0755);
        const char *names[] = {"b.txt", "A.txt", "c.gmi", "Z.txt"};   // FAT は大文字・小文字を区別しない
        for (int i = 0; i < 4; i++) {
            char path[64];
            snprintf(path, sizeof path, "sd_dir/%s", names[i]);
            FILE *f = fopen(path, "w");
            fclose(f);
        }
        struct dirent **list;
        int n = scandir("sd_dir", &list, nodots, alphasort);
        printf("scandir %d:", n);
        for (int i = 0; i < n; i++) {
            printf(" %s", list[i]->d_name);
            snprintf(names_buf, sizeof names_buf, "sd_dir/%s", list[i]->d_name);
            unlink(names_buf);
            free(list[i]);
        }
        free(list);
        rmdir("sd_dir");
        printf(" missing %d %d\n", scandir("no_such_dir", &list, NULL, NULL), errno == ENOENT);
        fflush(stdout);
        warnx("warnx %d", 3);
        errno = ENOENT;
        warn("warn %s", "x");
        errno = EACCES;
        warn(NULL);
        fflush(stderr);
    }
    {
        // <endian.h>・<byteswap.h>（slimcc の __builtin_bswap は 2026-12-11 から）
        volatile uint32_t v32 = 0x11223344;
        volatile uint16_t v16 = 0xa1b2;
        volatile uint64_t v64 = 0x0102030405060708ULL;
        printf("endian %d %08x %08x %04x %04x %016llx %016llx bswap %08x %04x %016llx\n",
               BYTE_ORDER == LITTLE_ENDIAN, htobe32(v32), be32toh(v32), htobe16(v16), le16toh(v16),
               (unsigned long long)htobe64(v64), (unsigned long long)be64toh(v64), bswap_32(v32), bswap_16(v16),
               (unsigned long long)bswap_64(v64));
    }
    {   // いちばん上のフォルダの、いろいろな書き方（/ での "." が EINVAL になっていた。2026-12-24）
        static const char *const names[] = {"/", ".", "./", "..", "../..", "/.", "//", "/tmp/..", "tmp/.."};
        char before[512];
        struct stat top, st;
        getcwd(before, sizeof before);
        int cd = chdir("/"), ok = 0, same = 0, opened = 0;
        stat("/", &top);
        for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
            ok += stat(names[i], &st) == 0 && S_ISDIR(st.st_mode);
            same += st.st_ino == top.st_ino && st.st_dev == top.st_dev;
            int fd = open(names[i], O_RDONLY | O_DIRECTORY);
            opened += fd >= 0 && fstat(fd, &st) == 0 && S_ISDIR(st.st_mode);
            if (fd >= 0)
                close(fd);
        }
        chdir(before);
        printf("root cd %d stat %d same %d open %d\n", cd, ok, same, opened);
    }
    return 0;
}
