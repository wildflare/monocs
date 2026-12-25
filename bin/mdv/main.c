// mdv [オプション] [FILE.md]: マークダウンを端末で読む（2026-12-25）。FILE がなければ標準入力から（cat README.md | mdv）。
//   -p        画面を使わず、続けて出して終わる（cat のように。画像も出る）
//   -w 幅     文章の幅（桁）。なければ端末の幅で、100 桁まで
//   -n        画像を出さない
// キーは less と同じ。Tab で次のリンク、Enter で開く、Backspace で戻る、t で目次、h で説明。
// 出力が端末でなければ、色も画像もなしで続けて出す（mdv FILE.md | less、> FILE）。
// 画像（手元のファイル。PNG・JPEG・GIF・BMP）は、端末が Sixel を出せれば本物の点で、なければ色付きのブロックで出す。
// 環境変数 MDV_GRAPHICS（sixel・blocks・none）で決めることもできる。
// いちばん上の見出し（#）は、端末が出せれば縦横 2 倍の文字で出す（MDV_BIG=yes・no で決めることもできる）。
#include "mdv.h"
#include <errno.h>
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void *grow(void *p, int n, size_t size)
{
    if (n & (n - 1) || (n && n < 16))           // 16・32・64… 個になったときだけ広げる
        return p;
    p = realloc(p, (n < 16 ? 16 : n * 2) * size);
    if (!p) {
        fputs("mdv: out of memory\n", stderr);
        exit(1);
    }
    return p;
}

static char *read_all(FILE *f, size_t *len)
{
    size_t cap = 64 * 1024, n;
    char *text = malloc(cap + 1);
    for (*len = 0; text && (n = fread(text + *len, 1, cap - *len, f)) > 0;) {
        *len += n;
        if (*len == cap)
            text = realloc(text, (cap *= 2) + 1);
    }
    if (text)
        text[*len] = '\0';
    return text;
}

char *read_file(const char *path, size_t *len)
{
    struct stat st;
    if (!stat(path, &st) && S_ISDIR(st.st_mode)) {
        errno = EISDIR;
        return nullptr;
    }
    FILE *f = fopen(path, "rb");
    if (!f)
        return nullptr;
    char *text = read_all(f, len);
    fclose(f);
    return text;
}

int main(int argc, char **argv)
{
    bool print = false;
    int o;
    setlocale(LC_ALL, "");
    if (MB_CUR_MAX == 1)                        // ロケールの指定がなくても、文書は UTF-8
        setlocale(LC_ALL, "C.UTF-8");
    while ((o = getopt(argc, argv, "pnw:")) != -1) {
        switch (o) {
        case 'p': print = true; break;
        case 'n': setenv("MDV_GRAPHICS", "none", 1); break;
        case 'w': term.width = atoi(optarg); break;
        default: fputs("usage: mdv [-pn] [-w WIDTH] [FILE.md]\n", stderr); return 2;
        }
    }
    char *path = optind < argc ? argv[optind] : nullptr, *text;
    size_t len;
    if (path) {
        text = read_file(path, &len);
    } else if (isatty(0)) {
        fputs("usage: mdv [-pn] [-w WIDTH] [FILE.md]\n", stderr);
        return 2;
    } else {
        text = read_all(stdin, &len);
    }
    if (!text) {
        fprintf(stderr, "mdv: %s: %s\n", path ? path : "stdin", strerror(errno));
        return 1;
    }
    bool screen = term_init(!print);
    if (screen && !print) {
        view(path, text, len);
    } else {
        Doc *d = render(text, len, path);
        print_doc(d, screen);
        doc_free(d);
        free(text);
    }
    return 0;
}
