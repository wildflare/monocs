// xxd [-p] [-i] [-r] [-u] [-c COLS] [-g BYTES] [-l LEN] [-s SEEK] [INFILE [OUTFILE]]: 16 進で見る・戻す（vim の xxd と
// 同じ書き方と出力の形。2026-11-27）。-r は 16 進（ふつうの形・-p）からバイトに戻す
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "closeout.h"

static int hexv(int c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// -r: 16 進を読んでバイトに戻す。plain でなければ、行の頭の「番地:」から書く位置を決め、右の文字の欄は読まない
static int revert(FILE *in, FILE *out, bool plain, int cols)
{
    char *line = nullptr;
    size_t cap = 0;
    long long pos = 0;
    while (getline(&line, &cap, in) >= 0) {
        char *p = line;
        if (!plain) {
            char *colon = strchr(line, ':');
            if (!colon)
                continue;
            long long off = strtoll(line, nullptr, 16);
            for (; pos < off; pos++)
                fputc(0, out);
            p = colon + 1;
        }
        int hi = -1, got = 0;
        int spaces = 0;
        for (; *p; p++) {
            int v = hexv((unsigned char)*p);
            if (v < 0) {
                if (!plain && *p == ' ' && ++spaces >= 2 && hi < 0)
                    break;      // 16 進の欄の終わり（2 つ続いた空白）
                continue;
            }
            spaces = 0;
            if (hi < 0) {
                hi = v;
            } else {
                fputc(hi << 4 | v, out);
                pos++;
                hi = -1;
                if (!plain && ++got >= cols)
                    break;
            }
        }
    }
    free(line);
    return 0;
}

// 書いたファイルを閉じて終わる（書けていなければ、本物と同じ 3）
static int done(FILE *out, const char *name, int status)
{
    return out != stdout && !close_out(out, "xxd", name) ? 3 : status;
}

int main(int argc, char **argv)
{
    bool plain = false, include = false, rev = false, upper = false;
    int cols = 0, group = -1;
    long long len = -1, seek = 0;
    int c;
    while ((c = getopt(argc, argv, "pirhuc:g:l:s:")) != -1) {
        switch (c) {
        case 'p': plain = true; break;
        case 'i': include = true; break;
        case 'r': rev = true; break;
        case 'u': upper = true; break;
        case 'c': cols = (int)strtol(optarg, nullptr, 0); break;
        case 'g': group = (int)strtol(optarg, nullptr, 0); break;
        case 'l': len = strtoll(optarg, nullptr, 0); break;
        case 's': seek = strtoll(optarg, nullptr, 0); break;
        default:
            fprintf(stderr, "Usage:\n       xxd [options] [infile [outfile]]\n    or\n       xxd -r [-s offset] [-c cols] [-p] [infile [outfile]]\n");
            return 1;
        }
    }
    FILE *in = stdin, *out = stdout;
    const char *inname = nullptr;
    if (optind < argc && strcmp(argv[optind], "-")) {
        inname = argv[optind];
        in = fopen(inname, "rb");
        if (!in) {
            fprintf(stderr, "xxd: %s: %s\n", inname, strerror(errno));
            return 2;
        }
    }
    if (optind + 1 < argc && (out = fopen(argv[optind + 1], "wb")) == nullptr) {
        fprintf(stderr, "xxd: %s: %s\n", argv[optind + 1], strerror(errno));
        return 2;
    }
    const char *outname = out == stdout ? "" : argv[optind + 1];
    if (!cols)
        cols = plain ? 30 : include ? 12 : 16;
    if (cols > 256)
        cols = 256;
    if (rev)
        return done(out, outname, revert(in, out, plain, cols));
    if (group < 0)
        group = plain || include ? 0 : 2;
    for (long long k = 0; k < seek; k++)
        if (fgetc(in) == EOF)
            break;
    const char *hx = upper ? "%02X" : "%02x";
    unsigned char buf[256];
    long long off = seek, total = 0;
    if (include) {
        // C の配列の形（名前は入力のファイルの名前の、英数字でない文字を _ にしたもの）
        char name[256] = "";
        if (inname) {
            snprintf(name, sizeof name, "%s%s", isdigit((unsigned char)inname[0]) ? "__" : "", inname);
            for (char *q = name; *q; q++)
                if (!isalnum((unsigned char)*q))
                    *q = '_';
            fprintf(out, "unsigned char %s[] = {\n", name);
        }
        int ch, n = 0;
        while ((len < 0 || total < len) && (ch = fgetc(in)) != EOF) {
            fprintf(out, n % cols == 0 ? (n ? ",\n  " : "  ") : ", ");
            fprintf(out, upper ? "0X%02X" : "0x%02x", ch);
            n++;
            total++;
        }
        if (n)
            fputc('\n', out);
        if (inname)
            fprintf(out, "};\nunsigned int %s_len = %d;\n", name, n);
        return done(out, outname, 0);
    }
    for (;;) {
        size_t want = (size_t)cols;
        if (len >= 0 && (long long)want > len - total)
            want = (size_t)(len - total);
        if (!want)
            break;
        size_t n = fread(buf, 1, want, in);
        if (!n)
            break;
        if (plain) {
            for (size_t k = 0; k < n; k++)
                fprintf(out, hx, buf[k]);
            fputc('\n', out);
        } else {
            fprintf(out, "%08llx:", off);
            int width = 0;
            // 16 進の欄: group バイトごとに空白（group 0 は区切らない）
            for (size_t k = 0; k < n; k++) {
                if (k == 0 || (group && k % (size_t)group == 0)) {
                    fputc(' ', out);
                    width++;
                }
                fprintf(out, hx, buf[k]);
                width += 2;
            }
            // 1 行分の欄の幅まで詰める
            int full = cols * 2 + (group ? (cols + group - 1) / group : 1);
            for (; width < full; width++)
                fputc(' ', out);
            fputs("  ", out);
            for (size_t k = 0; k < n; k++)
                fputc(buf[k] >= 0x20 && buf[k] < 0x7f ? buf[k] : '.', out);
            fputc('\n', out);
        }
        off += (long long)n;
        total += (long long)n;
    }
    return done(out, outname, 0);
}
