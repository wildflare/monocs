// fts_open・fts_read など（BSD。glibc と同じ動き。2026-12-22、FreeBSD の grep の -r が使う。picolibc にはない）。
// 宣言は os/api/include/fts.h（/usr/include/fts.h）。ftw.c と同じく、フォルダは名前を全部読んでから閉じて、それから
// 下へ進む（同時に開けるフォルダの数に関係なく深くたどれる）。
//
// 1 つのもの = FTSENT 1 つ。同じフォルダのものは fts_link でつなぎ、上のフォルダは fts_parent。使い終わったら消す。
// パスは FTS に 1 本だけ持ち（fts_path）、返すものの分だけを書き直す
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef FTS_LINUX_TEST       // tools/libc/test_fts.sh（Linux。glibc のものと名前を分ける）
#define fts_open my_open
#define fts_read my_read
#define fts_children my_children
#define fts_set my_set
#define fts_close my_close
#endif
#include "../api/include/fts.h"

static FTSENT *new_entry(const char *name, size_t len, FTSENT *parent)
{
    FTSENT *p = calloc(1, sizeof *p + len + sizeof(struct stat) + alignof(struct stat));
    if (!p)
        return nullptr;
    memcpy(p->fts_name, name, len);
    p->fts_namelen = (unsigned short)len;
    uintptr_t st = (uintptr_t)p + sizeof *p + len + alignof(struct stat) - 1;
    p->fts_statp = (struct stat *)(st & ~(uintptr_t)(alignof(struct stat) - 1));
    p->fts_parent = parent;
    p->fts_level = parent ? (short)(parent->fts_level + 1) : FTS_ROOTPARENTLEVEL;
    p->fts_instr = FTS_NOINSTR;
    return p;
}

static void free_list(FTSENT *p)
{
    while (p) {
        FTSENT *next = p->fts_link;
        free(p);
        p = next;
    }
}

// パスの始めの at 文字の後に name を書き、sp->fts_path を広げる
static bool put_path(FTS *sp, size_t at, const char *name, size_t len)
{
    if (at + len + 2 > (size_t)sp->fts_pathlen) {
        size_t cap = (at + len + 2) * 2 + 256;
        char *path = realloc(sp->fts_path, cap);
        if (!path)
            return false;
        sp->fts_path = path;
        sp->fts_pathlen = (int)cap;
    }
    memcpy(sp->fts_path + at, name, len);
    sp->fts_path[at + len] = '\0';
    return true;
}

// p のパスを sp->fts_path に作る（上のフォルダの分は、もう書いてある）
static bool set_path(FTS *sp, FTSENT *p)
{
    size_t at = 0;
    if (p->fts_level > FTS_ROOTLEVEL) {
        at = p->fts_parent->fts_pathlen;
        if (at == 0 || sp->fts_path[at - 1] != '/') {
            if (!put_path(sp, at, "/", 1))
                return false;
            at++;
        }
    }
    if (!put_path(sp, at, p->fts_name, p->fts_namelen))
        return false;
    p->fts_pathlen = (unsigned short)(at + p->fts_namelen);
    p->fts_path = p->fts_accpath = sp->fts_path;
    return true;
}

// sp->fts_path のものを stat して、種類を決める
static void look(FTS *sp, FTSENT *p)
{
    struct stat *st = p->fts_statp;
    p->fts_errno = 0;
    if (stat(sp->fts_path, st) != 0) {
        p->fts_errno = errno;
        memset(st, 0, sizeof *st);
        p->fts_info = FTS_NS;
        return;
    }
    p->fts_ino = st->st_ino;
    p->fts_dev = st->st_dev;
    p->fts_nlink = st->st_nlink;
    bool dots = p->fts_level > FTS_ROOTLEVEL && (!strcmp(p->fts_name, ".") || !strcmp(p->fts_name, ".."));
    p->fts_info = S_ISDIR(st->st_mode) ? (dots ? FTS_DOT : FTS_D) : S_ISREG(st->st_mode) ? FTS_F : FTS_DEFAULT;
}

static FTSENT *sort(FTS *sp, FTSENT *head, size_t n)
{
    FTSENT **a = sp->fts_compar && n > 1 ? malloc(sizeof *a * n) : nullptr;
    if (!a)
        return head;            // 並べ替えない（足りなければ、そのままの順。glibc と同じ）
    size_t i = 0;
    for (FTSENT *p = head; p; p = p->fts_link)
        a[i++] = p;
    qsort(a, n, sizeof *a, sp->fts_compar);
    for (i = 0; i + 1 < n; i++)
        a[i]->fts_link = a[i + 1];
    a[n - 1]->fts_link = nullptr;
    head = a[0];
    free(a);
    return head;
}

// 今のフォルダ dir の中のもの。空なら NULL で errno 0、読めなければ NULL で errno
static FTSENT *build(FTS *sp, FTSENT *dir)
{
    DIR *d = opendir(sp->fts_path);
    if (!d)
        return nullptr;
    FTSENT *head = nullptr, **tail = &head;
    size_t n = 0;
    int err = 0;
    for (struct dirent *de; (de = readdir(d)) != nullptr;) {
        const char *s = de->d_name;
        bool dots = s[0] == '.' && (s[1] == '\0' || (s[1] == '.' && s[2] == '\0'));
        if (dots && !(sp->fts_options & FTS_SEEDOT))
            continue;
        FTSENT *p = new_entry(s, strlen(s), dir);
        if (!p) {
            err = ENOMEM;
            break;
        }
        *tail = p;
        tail = &p->fts_link;
        n++;
        if ((sp->fts_options & FTS_NOSTAT) && de->d_type != DT_DIR && de->d_type != DT_UNKNOWN)
            p->fts_info = FTS_NSOK;
    }
    closedir(d);
    for (FTSENT *p = head; p && !err; p = p->fts_link) {
        if (!set_path(sp, p))
            err = ENOMEM;
        else if (p->fts_info != FTS_NSOK)
            look(sp, p);
    }
    sp->fts_path[dir->fts_pathlen] = '\0';
    if (err) {
        free_list(head);
        head = nullptr;
    }
    errno = err;
    return sort(sp, head, n);
}

FTS *fts_open(char *const *argv, int options, int (*compar)(const FTSENT **, const FTSENT **))
{
    if (options & ~FTS_OPTIONMASK) {
        errno = EINVAL;
        return nullptr;
    }
    FTS *sp = calloc(1, sizeof *sp);
    FTSENT *top = sp ? new_entry("", 0, nullptr) : nullptr, *head = nullptr, **tail = &head;
    if (!top)
        goto nomem;
    sp->fts_options = options | FTS_NOCHDIR;
    sp->fts_rfd = -1;
    sp->fts_compar = (int (*)(const void *, const void *))compar;
    size_t n = 0;
    for (; *argv; argv++, n++) {
        size_t len = strlen(*argv);
        FTSENT *p = new_entry(*argv, len, top);
        if (!p)
            goto nomem;
        *tail = p;
        tail = &p->fts_link;
        if (!set_path(sp, p))
            goto nomem;
        look(sp, p);
    }
    // 始めの「今のもの」は印だけ（FTS_INIT）。次が、渡されたものの最初
    FTSENT *init = new_entry("", 0, top);
    if (!init)
        goto nomem;
    init->fts_info = FTS_INIT;
    init->fts_link = sort(sp, head, n);
    sp->fts_cur = init;
    return sp;
nomem:
    free_list(head);
    free(top);
    if (sp)
        free(sp->fts_path);
    free(sp);
    errno = ENOMEM;
    return nullptr;
}

// 次に返すものとして p を今のものにする
static FTSENT *enter(FTS *sp, FTSENT *p)
{
    sp->fts_cur = p;
    if (!set_path(sp, p)) {
        sp->fts_options |= FTS_STOP;
        errno = ENOMEM;
        return nullptr;
    }
    if (p->fts_level == FTS_ROOTLEVEL) {
        // 渡されたものの fts_name は、パスの最後の名前だけにする（「/」と、/ で終わるものは「/」の後の空。BSD と同じ）
        char *cut = strrchr(p->fts_name, '/');
        if (cut && (cut != p->fts_name || cut[1])) {
            p->fts_namelen = (unsigned short)strlen(++cut);
            memmove(p->fts_name, cut, p->fts_namelen + 1u);
        }
        sp->fts_dev = p->fts_dev;
    }
    return p;
}

FTSENT *fts_read(FTS *sp)
{
    if (!sp->fts_cur || (sp->fts_options & FTS_STOP))
        return nullptr;
    FTSENT *p = sp->fts_cur;
    int instr = p->fts_instr;
    p->fts_instr = FTS_NOINSTR;
    if (instr == FTS_AGAIN) {
        look(sp, p);
        return p;
    }
    if (p->fts_info == FTS_D) {
        if (instr == FTS_SKIP) {
            free_list(sp->fts_child);
            sp->fts_child = nullptr;
            p->fts_info = FTS_DP;
            return p;
        }
        FTSENT *child = sp->fts_child;
        errno = 0;
        if (!child)
            child = build(sp, p);
        sp->fts_child = nullptr;
        if (child)
            return enter(sp, child);
        p->fts_errno = errno;
        p->fts_info = errno ? FTS_DNR : FTS_DP;
        return p;
    }
    // 同じフォルダの次へ。なければ上のフォルダに戻る
    FTSENT *next, *parent = p->fts_parent;
    while ((next = p->fts_link) != nullptr) {
        free(p);
        p = next;
        if (p->fts_instr != FTS_SKIP)
            return enter(sp, p);
    }
    free(p);
    sp->fts_cur = parent;
    if (parent->fts_level == FTS_ROOTPARENTLEVEL) {
        free(parent);
        sp->fts_cur = nullptr;
        errno = 0;
        return nullptr;
    }
    sp->fts_path[parent->fts_pathlen] = '\0';
    parent->fts_path = parent->fts_accpath = sp->fts_path;
    parent->fts_info = parent->fts_errno ? FTS_ERR : FTS_DP;
    return parent;
}

FTSENT *fts_children(FTS *sp, int options)
{
    if (options && options != FTS_NAMEONLY) {
        errno = EINVAL;
        return nullptr;
    }
    errno = 0;
    FTSENT *p = sp->fts_cur;
    if (!p || (sp->fts_options & FTS_STOP))
        return nullptr;
    if (p->fts_info == FTS_INIT)
        return p->fts_link;
    if (p->fts_info != FTS_D)
        return nullptr;
    free_list(sp->fts_child);
    sp->fts_child = nullptr;
    return sp->fts_child = build(sp, p);
}

int fts_set(FTS *sp, FTSENT *p, int instr)
{
    (void)sp;
    if (instr && instr != FTS_AGAIN && instr != FTS_FOLLOW && instr != FTS_NOINSTR && instr != FTS_SKIP) {
        errno = EINVAL;
        return 1;
    }
    p->fts_instr = (unsigned short)instr;
    return 0;
}

int fts_close(FTS *sp)
{
    free_list(sp->fts_child);
    for (FTSENT *p = sp->fts_cur; p;) {
        FTSENT *parent = p->fts_parent;
        free_list(p);
        p = parent;
    }
    free(sp->fts_path);
    free(sp);
    return 0;
}
