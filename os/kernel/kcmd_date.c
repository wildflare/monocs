// シェルの date（日時の表示と設定）

#define _DEFAULT_SOURCE
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "clock.h"
#include "kcmd_int.h"

// ---- date +書式（GNU の date と同じ） ----
// % の後: 印（- 詰めない、_ 空白で、0 0 で詰める、^ 大文字、# 大文字と小文字を逆に）、幅、E・O（読み飛ばす）、変換の文字。
// 変換そのものは strftime に任せ、印・幅と、strftime にない %s・%N・%P・%q・%:z をここで足す

// 数の変換の、ふつうの幅と詰める文字。数でなければ 0
static int number_width(char c, char *pad)
{
    *pad = strchr("ekl", c) ? ' ' : '0';
    if (strchr("CdegHIklmMSUVWy", c))
        return 2;
    return c == 'Y' || c == 'G' ? 4 : c == 'j' ? 3 : strchr("suwq", c) ? 1 : 0;
}

static void print_zone(const struct tm *tm, int colons)
{
    char z[16];
    strftime(z, sizeof z, "%z", tm);        // +hhmm
    if (strlen(z) != 5 || colons == 0)
        printf("%s", z);
    else if (colons == 3 && !strcmp(z + 3, "00"))
        printf("%.3s", z);
    else
        printf("%.3s:%s%s", z, z + 3, colons == 2 ? ":00" : "");
}

static void print_format(const char *f, const struct tm *tm, time_t t, long ns)
{
    for (; *f; f++) {
        if (*f != '%') {
            putchar(*f);
            continue;
        }
        const char *start = f++;
        char flag = 0;          // 詰め方（- _ 0）
        bool upper = false, swap = false;
        for (; *f && strchr("-_0^#", *f); f++) {
            if (*f == '^')
                upper = true;
            else if (*f == '#')
                swap = true;
            else
                flag = *f;
        }
        int width = -1;
        for (; isdigit((unsigned char)*f); f++)
            if (width < 1000)
                width = (width < 0 ? 0 : width) * 10 + (*f - '0');
        int colons = 0;
        for (; *f == ':'; f++)
            colons++;
        if (*f == 'E' || *f == 'O')
            f++;
        char c = *f;
        if (!c || !strchr("%aAbBcCdDeFgGhHIjklmMnNpPqrRsStTuUVwWxXyYzZ", c) || (colons && (c != 'z' || colons > 3))) {
            // 知らない書き方はそのまま出す
            if (!c)
                f--;
            printf("%.*s", (int)(f - start + 1), start);
            continue;
        }
        if (c == 'z') {
            print_zone(tm, colons);
            continue;
        }
        if (c == 'N') {         // ナノ秒。幅は上からの桁数（%3N はミリ秒）
            char b[16];
            snprintf(b, sizeof b, "%09ld", ns);
            int n = width > 0 && width < 9 ? width : 9;
            for (; flag == '-' && n > 1 && b[n - 1] == '0'; n--)
                ;
            printf("%.*s", n, b);
            for (; n < width; n++)
                putchar('0');
            continue;
        }
        char b[128], pad;
        int w = number_width(c, &pad);
        if (c == 's') {
            snprintf(b, sizeof b, "%lld", (long long)t);
        } else if (c == 'q') {
            snprintf(b, sizeof b, "%d", tm->tm_mon / 3 + 1);
        } else {
            char one[3] = {'%', c == 'P' ? 'p' : c, '\0'};
            if (strftime(b, sizeof b, one, tm) == 0)
                b[0] = '\0';
        }
        const char *s = b;
        if (w) {                // 数: 詰めたものを外して、詰め直す
            while ((*s == ' ' || *s == '0') && s[1])
                s++;
        } else {
            pad = ' ';
        }
        if (flag == '_')
            pad = ' ';
        else if (flag == '0')
            pad = '0';
        if (width >= 0)
            w = width;
        for (int n = (int)strlen(s); flag != '-' && n < w; n++)
            putchar(pad);
        bool lower = c == 'P' || (swap && (c == 'p' || c == 'Z'));  // # は、ふだん大文字のものを小文字に
        for (; *s; s++)
            putchar(lower ? tolower((unsigned char)*s) : upper || swap ? toupper((unsigned char)*s) : *s);
    }
}

// date: 日時の表示と設定（os/kernel/clock.c）。Monocs には時計がないので、nos.py がつなぐたびに Pi 5 の日時を送る
//   date                 今の日時（GNU の date と同じ形）
//   date +書式           GNU の date と同じ書き方（date +%s、date "+%Y-%m-%d %H:%M"）
//   date -s @秒          UNIX 時間で設定（小数も可）
//   date -s '年-月-日 時:分[:秒]'  地方時で設定
//   date -z +0900        タイムゾーン（UTC からの差）
int cmd_date(int argc, char **argv)
{
    const char *fmt = nullptr;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-z") && i + 1 < argc) {
            const char *z = argv[++i];
            int sign = z[0] == '-' ? -1 : 1;
            if (z[0] == '+' || z[0] == '-')
                z++;
            int hhmm = atoi(z);
            if (strlen(z) != 4 || hhmm % 100 >= 60) {
                printf("date: invalid time zone '%s'（+0900 の形）\n", argv[i]);
                return 1;
            }
            clock_set_tz(sign * (hhmm / 100 * 60 + hhmm % 100));
        } else if (!strcmp(argv[i], "-s") && i + 1 < argc) {
            const char *v = argv[++i];
            if (v[0] == '@') {
                char *end;
                double sec = strtod(v + 1, &end);
                if (end == v + 1 || *end) {
                    printf("date: invalid date '%s'\n", v);
                    return 1;
                }
                clock_set((int64_t)(sec * 1000000));
            } else {
                // 「年-月-日 時:分」は、引用符で囲まずに 2 つの引数で書いてもよい
                bool more = i + 1 < argc && argv[i + 1][0] != '-' && argv[i + 1][0] != '+';
                char buf[64];
                snprintf(buf, sizeof(buf), "%s%s%s", v, more ? " " : "", more ? argv[i + 1] : "");
                if (more)
                    i++;
                for (char *q = buf; *q; q++)
                    if (*q == '\'' || *q == '"')
                        *q = ' ';
                struct tm tm = {0};
                int n = sscanf(buf, " %d-%d-%d %d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour,
                               &tm.tm_min, &tm.tm_sec);
                if (n < 5) {
                    printf("date: invalid date '%s'（@秒 か '年-月-日 時:分[:秒]'）\n", buf);
                    return 1;
                }
                tm.tm_year -= 1900;
                tm.tm_mon -= 1;
                tm.tm_isdst = 0;
                clock_set((int64_t)mktime(&tm) * 1000000);
            }
        } else if (argv[i][0] == '+' && !fmt) {
            fmt = argv[i] + 1;
        } else {
            fprintf(stderr, "usage: date [-s @秒|'年-月-日 時:分[:秒]'] [-z +0900] [+書式]\n");
            return 1;
        }
    }
    int64_t us = clock_realtime_us();
    time_t t = (time_t)(us / 1000000);
    struct tm tm;
    localtime_r(&t, &tm);
    if (fmt) {
        print_format(fmt, &tm, t, (long)(us % 1000000) * 1000);
        putchar('\n');
        return 0;
    }
    char buf[64];
    strftime(buf, sizeof(buf), "%a %b %e %H:%M:%S %Z %Y", &tm);
    printf("%s%s\n", buf, clock_known() ? "" : clock_approx() ? "（推定。前に覚えた時刻から。まだネットワークで合わせていない）"
                                                       : "（日時は未設定。起動を 2026-01-01 として数えている）");
    return 0;
}
