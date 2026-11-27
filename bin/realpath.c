// realpath [-e|-m] [-s] [-q] [-z] FILE...: 絶対のパスにする（GNU と同じ書き方。2026-11-27）。FAT にはシンボリック
// リンクがないので、. と .. を文字の上で解く（-s と同じ結果）。既定は最後のもの以外がある（GNU の -E）、-e は全部
// ある、-m はなくてもよい
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool normalize(const char *in, char *out, size_t size)
{
    char buf[PATH_MAX * 2];
    if (in[0] == '/') {
        snprintf(buf, sizeof buf, "%s", in);
    } else {
        char cwd[PATH_MAX];
        if (!getcwd(cwd, sizeof cwd))
            return false;
        snprintf(buf, sizeof buf, "%s/%s", cwd, in);
    }
    size_t n = 0;
    out[n++] = '/';
    for (char *tok = strtok(buf, "/"); tok; tok = strtok(nullptr, "/")) {
        if (!strcmp(tok, "."))
            continue;
        if (!strcmp(tok, "..")) {
            while (n > 1 && out[n - 1] != '/')
                n--;
            if (n > 1)
                n--;
            continue;
        }
        size_t l = strlen(tok);
        if (n + l + 2 > size)
            return false;
        if (n > 1)
            out[n++] = '/';
        memcpy(out + n, tok, l);
        n += l;
    }
    out[n] = '\0';
    return true;
}

int main(int argc, char **argv)
{
    char mode = 'E', end = '\n';
    bool quiet = false;
    int c;
    while ((c = getopt(argc, argv, "emsqzLP")) != -1) {
        if (c == 'e' || c == 'm')
            mode = (char)(c == 'e' ? 'e' : 'm');
        else if (c == 'q')
            quiet = true;
        else if (c == 'z')
            end = '\0';
        else if (!strchr("sLP", c))
            return 1;
    }
    if (optind >= argc) {
        fprintf(stderr, "realpath: missing operand\nTry 'realpath --help' for more information.\n");
        return 1;
    }
    int status = 0;
    for (int i = optind; i < argc; i++) {
        char path[PATH_MAX];
        struct stat st;
        bool ok = argv[i][0] && normalize(argv[i], path, sizeof path);
        if (ok && mode != 'm') {
            if (mode == 'e') {
                ok = stat(path, &st) == 0;
            } else {
                // 最後のもの以外があること（親がフォルダ）
                char parent[PATH_MAX];
                snprintf(parent, sizeof parent, "%s", path);
                char *slash = strrchr(parent, '/');
                if (slash == parent)
                    slash[1] = '\0';
                else if (slash)
                    *slash = '\0';
                ok = stat(parent, &st) == 0 && S_ISDIR(st.st_mode);
                if (!ok)
                    errno = ENOENT;
            }
        }
        if (!ok) {
            if (!quiet)
                fprintf(stderr, "realpath: %s: %s\n", argv[i], strerror(argv[i][0] ? errno : ENOENT));
            status = 1;
            continue;
        }
        printf("%s%c", path, end);
    }
    return status;
}
