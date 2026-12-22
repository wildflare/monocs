// os/libc の regcomp.c・regexec.c を glibc の regcomp・regexec と比べる: 乱数のパターンと文字列。
//   test [回数 [種]]   違いの種類ごとの数と、はじめのいくつかを出す。ふつうの書き方（^ は頭、$ は終わりだけ、\\< などと
//                     後方参照を混ぜない）で違えば失敗
//   test wild 回数 [種] 何でもありの書き方（数を見るだけ。残る違いは、確かめた範囲では glibc の不具合: 途中の $ が文字の
//                     前で合う、改行の指定がなくても ^ が改行の後で合う、大文字小文字を見ないとき \\a が a に合わない）
// [あ-ん] は、glibc が C.UTF-8 では断る（REG_ECOLLATE）ので、比べずに main の頭で確かめる
// かっこの中（部分の一致）は、glibc 自身が POSIX の決まりと違うことがある（入れ子の繰り返しなど）ので、別に数える
#include <locale.h>
#include <regex.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

int mine(const char *pat, int ere, int icase, int nl, int nosub, const char *s, int notbol, int noteol, int so, int eo, int n, int *out);

static int theirs(const char *pat, int ere, int icase, int nl, int nosub, const char *s, int notbol, int noteol, int so, int eo, int n, int *out)
{
    regex_t re;
    int r = regcomp(&re, pat, (ere ? REG_EXTENDED : 0) | (icase ? REG_ICASE : 0) | (nl ? REG_NEWLINE : 0) | (nosub ? REG_NOSUB : 0));
    if (r)
        return -r;
    regmatch_t m[16] = {{so, eo}};
    r = regexec(&re, s, (size_t)n, m, (notbol ? REG_NOTBOL : 0) | (noteol ? REG_NOTEOL : 0) | (so >= 0 ? REG_STARTEND : 0));
    for (int i = 0; i < n && r == 0 && !nosub; i++) {
        out[i * 2] = (int)m[i].rm_so;
        out[i * 2 + 1] = (int)m[i].rm_eo;
    }
    regfree(&re);
    return r;
}

// glibc は、空に合う繰り返しの入れ子で終わらなくなることがある（((い*\nb)?|[a-]|A*x{,2})+ など。2.41）。0.2 秒で見切る
static sigjmp_buf too_slow;
static void on_alarm(int sig) { (void)sig; siglongjmp(too_slow, 1); }
static void limit(int us)
{
    struct itimerval t = {{0, 0}, {0, us}};
    setitimer(ITIMER_REAL, &t, 0);
}

static unsigned long long seed;
static unsigned rnd(unsigned n)
{
    seed = seed * 6364136223846793005ull + 1442695040888963407ull;
    return (unsigned)(seed >> 33) % n;
}

static const char *const parts[] = {
    "a", "b", "c", "a", "b", "ab", "A", ".", ".", "あ", "い", "é", "É", "1", "_", " ", "-", "\n", "x", "[ab]", "[^a]", "[a-c]",
    "[[:alpha:]]", "[[:upper:]]", "[^[:space:]]", "[]a]", "[a-]", "[é]", "\\w", "\\W", "\\s", "\\S", "\\.", "\\*", "\\\\",
    "\\<", "\\>", "\\b", "\\B",
};
static const char *const anchors[] = {"^", "$", "\\<", "\\>", "\\b", "\\B"};
static int wild, words;     // words: 今のパターンに \\< などを使ってよい
static const char *const odd[] = {
    "(", ")", "\\(", "\\)", "{", "}", "\\{", "\\}", "[", "]", "\\", "*", "+", "?", "|", "\\|", "\\+", "\\?", "{1", "{1,2", "{2,1}", "{,2}", "\\1",
    "\\2", "[b-a]", "[[:foo:]]", "[[.a.]]", "[[=a=]]", "[[.ab.]]", "[a-c-e]", "[", "[^", "[[:alpha:]", "{a}", "\\{1\\}", "[--a]", "[a-[.c.]]", "[%--]",
};
static const char *const reps[] = {"*", "*", "+", "?", "{2}", "{1,2}", "{0,1}", "{2,}", "{,2}", "{0}"};
#define PICK(a) a[rnd(sizeof a / sizeof a[0])]

static char pat[4096];
static int nref;
static void cat(const char *s) { if (strlen(pat) + strlen(s) + 1 < sizeof pat) strcat(pat, s); }
static void op(int ere, const char *s) { if (!ere) cat("\\"); cat(s); }

static void gen(int ere, int depth, int refs)
{
    int n = 1 + (int)rnd(4);
    for (int i = 0; i < n; i++) {
        if (depth > 0 && rnd(3) == 0) {
            op(ere, "(");
            gen(ere, depth - 1, refs);
            op(ere, ")");
            nref++;
            if (refs && !wild) continue;
        } else if (refs && nref > 0 && rnd(4) == 0) {
            char b[3] = {'\\', (char)('1' + rnd((unsigned)(nref < 9 ? nref : 9))), 0};
            cat(b);
        } else {
            const char *q = wild && rnd(6) == 0 ? PICK(anchors) : PICK(parts);
            cat(!wild && !words && q[0] == '\\' && strchr("<>bB", q[1]) ? "a" : q);
        }
        if (rnd(3) == 0) {
            const char *r = PICK(reps);
            if (*r == '*') cat(r);
            else if (ere) cat(r);
            else if (*r == '{') { cat("\\"); strncat(pat, r, strlen(r) - 1); cat("\\}"); }
            else { cat("\\"); cat(r); }
        }
        if (rnd(6) == 0) {
            op(ere, "|");
            if (rnd(8)) gen(ere, 0, refs);
        }
    }
}

static const char *const chars[] = {"a", "b", "c", "a", "b", "ab", "A", "B", "あ", "い", "é", "É", "1", "_", " ", "-", "\n", "x", ".", "*", "\\", "[", "]"};

static void show(const char *s) { for (; *s; s++) if (*s == '\n') fputs("\\n", stdout); else putchar(*s); }

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "wild")) {
        wild = 1;
        argc--;
        argv++;
    }
    int m[2];
    if (mine("[あ-ん]+", 1, 0, 0, 0, "aかなア", 0, 0, -1, -1, 1, m) != 0 || m[0] != 1 || m[1] != 7 || mine("[^あ-ん]", 1, 0, 0, 0, "かな", 0, 0, -1, -1, 1, m) != 1) {
        puts("[あ-ん]: wrong");
        return 1;
    }
    long count = argc > 1 ? atol(argv[1]) : 300000;
    seed = argc > 2 ? strtoull(argv[2], 0, 0) : 1;
    setlocale(LC_ALL, "C.UTF-8");
    signal(SIGALRM, on_alarm);
    volatile long hung = 0;
    static long ok, compile, match, whole, sub, both_err, hits;
    int shown[4] = {0};
    for (volatile long t = 0; t < count; t++) {
        int ere = (int)rnd(2), icase = rnd(4) == 0, nl = rnd(4) == 0, nosub = rnd(8) == 0, refs = rnd(5) == 0;
        pat[0] = 0;
        nref = 0;
        if (!wild && rnd(6) == 0) cat("^");
        words = !refs && rnd(4) == 0;
        gen(ere, wild || !words ? 2 : 0, refs);
        if (!wild && rnd(6) == 0) cat("$");
        if (rnd(5) == 0) {
            if (!wild) icase = 0;   // [--a] のような範囲と大文字小文字は、glibc がパターンを大文字にするので違う
            // こわれた・めずらしい書き方を混ぜる
            char keep[4096];
            size_t at = rnd((unsigned)strlen(pat) + 1);
            while (at > 0 && ((unsigned char)pat[at] & 0xC0) == 0x80) at--;
            strcpy(keep, pat + at);
            pat[at] = 0;
            cat(PICK(odd));
            cat(keep);
        }
        for (volatile int k = 0; k < 4; k++) {
            char s[256] = "";
            int len = (int)rnd(9);
            for (int i = 0; i < len; i++) strcat(s, PICK(chars));
            if (!wild && !nl && strpbrk(pat, "^$"))      // glibc の不具合（上）
                for (char *q = s; (q = strchr(q, '\n')); ) *q = ' ';
            int notbol = rnd(8) == 0, noteol = rnd(8) == 0, so = -1, eo = -1;
            if (rnd(8) == 0 && (wild || !words)) {      // glibc の \\B は、REG_STARTEND の端で違う
                so = (int)rnd((unsigned)strlen(s) + 1);
                eo = so + (int)rnd((unsigned)strlen(s) - (unsigned)so + 1);
                while (so > 0 && ((unsigned char)s[so] & 0xC0) == 0x80) so--;
                while (((unsigned char)s[eo] & 0xC0) == 0x80) eo++;
            }
            int a[32], b[32];
            memset(a, 0xEE, sizeof a);
            memset(b, 0xEE, sizeof b);
            if (sigsetjmp(too_slow, 1)) {
                hung++;
                break;
            }
            limit(200000);
            int ra = theirs(pat, ere, icase, nl, nosub, s, notbol, noteol, so, eo, 8, a);
            limit(0);
            int rb = mine(pat, ere, icase, nl, nosub, s, notbol, noteol, so, eo, 8, b);
            int kind = -1;
            // a**、拡張形の頭の *・回数でない { は、GNU の grep・sed と同じく受ける（glibc の regcomp は誤りにする）
            // {\\0,1} は glibc だけが受ける。[|-é] のような ASCII の外への範囲は glibc（C.UTF-8）だけが断る
            if ((ra == -REG_BADRPT && rb >= 0) || (ere && rb >= 0 && (ra == -REG_BADBR || ra == -REG_EBRACE)) || (ra == -REG_ECOLLATE && rb >= 0) ||
                (rb == -10 && (strstr(pat, "\\0") || strstr(pat, "\\,") || strstr(pat, "\\1") || strstr(pat, "\\2"))))
                both_err++;
            else if ((ra < 0) != (rb < 0)) kind = 0, compile++;
            else if (ra < 0) both_err++;
            else if (ra != rb) kind = 1, match++;
            else if (ra == 0 && !nosub && memcmp(a, b, 8)) kind = 2, whole++;
            else if (ra == 0 && !nosub && memcmp(a, b, 64)) kind = 3, sub++;
            else ok++, hits += ra == 0;
            if (kind >= 0 && shown[kind]++ < 12) {
                static const char *const names[] = {"COMPILE", "MATCH", "WHOLE", "SUB"};
                printf("%s %s%s%s /", names[kind], ere ? "E" : "B", icase ? "i" : "", nl ? "n" : "");
                show(pat);
                printf("/ \"");
                show(s);
                printf("\" bol%d eol%d so%d eo%d: glibc %d mine %d", notbol, noteol, so, eo, ra, rb);
                if (ra == 0 && rb == 0)
                    for (int i = 0; i < 4; i++) printf(" (%d,%d)(%d,%d)", a[i * 2], a[i * 2 + 1], b[i * 2], b[i * 2 + 1]);
                puts("");
            }
            if (ra < 0 || rb < 0) break;
        }
    }
    printf("same %ld (matched %ld, both refused %ld); different: compile %ld, match %ld, whole %ld, groups only %ld; glibc hung %ld\n",
           ok + both_err, hits, both_err, compile, match, whole, sub, hung);
    return !wild && (compile || match || whole);
}
