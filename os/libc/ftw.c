// ftw・nftw（POSIX。glibc と同じ動き。2026-11-27、ユーザーのファイルマネージャー fd が、フォルダの大きさを数える・
// 消すのに nftw を使う。picolibc にはない）。宣言は os/api/include/ftw.h（/usr/include/ftw.h）。
// フォルダは中の名前を全部読んでから閉じ、それから下へ進む（開いたままにしないので、VFS の同時に開けるフォルダの数
// VFS_MAX_DIRS に関係なく深くたどれる。nopenfd は見ない）。順は readdir の順（glibc も並べ替えない）。「.」と「..」は飛ばす。
// FAT にはシンボリックリンクがないので、FTW_PHYS は何も変えない
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "../api/include/ftw.h"

struct walk {
    char *path;             // 今のもののパス（始めのパスに / 名前 を足していく）
    size_t cap;
    int flags;
    bool old;               // ftw（コールバックに struct FTW がない）
    __ftw_func_t ftw_fn;
    __nftw_func_t nftw_fn;
    char *cwd0;             // FTW_CHDIR のとき、始めのカレントディレクトリ
};

static bool reserve(struct walk *w, size_t need)
{
    if (need <= w->cap)
        return true;
    size_t cap = w->cap * 2 > need ? w->cap * 2 : need;
    char *p = realloc(w->path, cap);
    if (!p)
        return false;
    w->path = p;
    w->cap = cap;
    return true;
}

static int call(struct walk *w, const struct stat *st, int type, int base, int level)
{
    if (w->old)
        return w->ftw_fn(w->path, st, type);
    struct FTW f = {.base = base, .level = level};
    return w->nftw_fn(w->path, st, type, &f);
}

// フォルダの中の名前（「.」「..」を除く）を、1 つの塊に「名前\0名前\0…」で読む。だめなら NULL（errno）
static char *list_dir(const char *path, size_t *count)
{
    DIR *d = opendir(path);
    if (!d)
        return nullptr;
    size_t cap = 256, len = 0, n = 0;
    char *buf = malloc(cap);
    struct dirent *de;
    while (buf && (de = readdir(d)) != nullptr) {
        const char *s = de->d_name;
        if (s[0] == '.' && (s[1] == '\0' || (s[1] == '.' && s[2] == '\0')))
            continue;
        size_t l = strlen(s) + 1;
        if (len + l > cap) {
            while (len + l > cap)
                cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) {
                free(buf);
                buf = nullptr;
                break;
            }
            buf = nb;
        }
        memcpy(buf + len, s, l);
        len += l;
        n++;
    }
    int e = errno;
    closedir(d);
    if (!buf)
        errno = ENOMEM;
    else
        errno = e;
    *count = n;
    return buf;
}

// FTW_CHDIR: path の始めの len 文字のフォルダへ（len が 0 なら始めのカレントディレクトリへ）
static void chdir_prefix(struct walk *w, size_t len)
{
    if (len == 0) {
        chdir(w->cwd0);
        return;
    }
    char c = w->path[len];
    w->path[len] = '\0';
    if (w->path[0] == '/') {
        chdir(w->path);
    } else {
        size_t a = strlen(w->cwd0), b = strlen(w->path);
        char *abs = malloc(a + b + 2);
        if (abs) {
            memcpy(abs, w->cwd0, a);
            abs[a] = '/';
            memcpy(abs + a + 1, w->path, b + 1);
            chdir(abs);
            free(abs);
        }
    }
    w->path[len] = c;
}

static bool actionretval(const struct walk *w)
{
    return !w->old && (w->flags & FTW_ACTIONRETVAL);
}

// path（長さ len、最後の名前は base から）をたどる。戻り値は 0（続ける）か、止める値（コールバックの戻り値・-1）。
// FTW_ACTIONRETVAL のときは、FTW_SKIP_SIBLINGS も呼んだ側（親のフォルダの繰り返し）に返す
static int visit(struct walk *w, size_t len, int base, int level, const struct stat *top)
{
    struct stat st;
    if (top)
        st = *top;
    else if (stat(w->path, &st) != 0) {
        memset(&st, 0, sizeof(st));
        return call(w, &st, FTW_NS, base, level);
    }
    if (!S_ISDIR(st.st_mode))
        return call(w, &st, FTW_F, base, level);

    size_t n;
    char *names = list_dir(w->path, &n);
    if (!names)
        return call(w, &st, FTW_DNR, base, level);   // 読めないフォルダの中へは進まない（glibc と同じ）
    int r = 0;
    bool depth = !w->old && (w->flags & FTW_DEPTH);
    if (!depth) {
        r = call(w, &st, FTW_D, base, level);
        if (r != 0) {
            free(names);
            return actionretval(w) && r == FTW_SKIP_SUBTREE ? 0 : r;
        }
    }
    bool cd = !w->old && (w->flags & FTW_CHDIR);
    if (cd)
        chdir_prefix(w, len);
    bool slash = len > 0 && w->path[len - 1] == '/';
    const char *s = names;
    for (size_t i = 0; i < n; i++, s += strlen(s) + 1) {
        size_t l = strlen(s);
        size_t at = slash ? len : len + 1;
        if (!reserve(w, at + l + 1)) {
            errno = ENOMEM;
            r = -1;
            break;
        }
        if (!slash)
            w->path[len] = '/';
        memcpy(w->path + at, s, l + 1);
        r = visit(w, at + l, (int)at, level + 1, nullptr);
        w->path[len] = '\0';
        if (r != 0) {
            if (actionretval(w) && r == FTW_SKIP_SIBLINGS)
                r = 0;
            break;
        }
    }
    free(names);
    if (cd)
        chdir_prefix(w, (size_t)base);
    if (r != 0)
        return r;
    if (depth) {
        r = call(w, &st, FTW_DP, base, level);
        if (actionretval(w) && r == FTW_SKIP_SUBTREE)
            r = 0;
    }
    return r;
}

static int walk(const char *dir, struct walk *w)
{
    struct stat st;
    if (!dir || !*dir) {
        errno = ENOENT;
        return -1;
    }
    if (stat(dir, &st) != 0)
        return -1;          // 始めのパスがなければ、コールバックを呼ばずに -1（glibc と同じ）
    size_t len = strlen(dir);
    w->cap = len + 256;
    w->path = malloc(w->cap);
    if (!w->path) {
        errno = ENOMEM;
        return -1;
    }
    memcpy(w->path, dir, len + 1);
    // 最後の名前の位置（終わりの / は飛ばす）
    size_t e = len;
    while (e > 1 && dir[e - 1] == '/')
        e--;
    int base = (int)e;
    while (base > 0 && dir[base - 1] != '/')
        base--;
    w->cwd0 = nullptr;
    if (!w->old && (w->flags & FTW_CHDIR)) {
        w->cwd0 = getcwd(nullptr, 0);
        if (!w->cwd0) {
            free(w->path);
            return -1;
        }
    }
    int r = visit(w, len, base, 0, &st);
    if (actionretval(w) && (r == FTW_SKIP_SUBTREE || r == FTW_SKIP_SIBLINGS))
        r = 0;
    if (w->cwd0) {
        int e2 = errno;
        chdir(w->cwd0);
        free(w->cwd0);
        errno = e2;
    }
    free(w->path);
    return r;
}

int nftw(const char *dir, __nftw_func_t fn, int nopenfd, int flags)
{
    (void)nopenfd;
    struct walk w = {.flags = flags, .nftw_fn = fn};
    return walk(dir, &w);
}

int ftw(const char *dir, __ftw_func_t fn, int nopenfd)
{
    (void)nopenfd;
    struct walk w = {.old = true, .ftw_fn = fn};
    return walk(dir, &w);
}
