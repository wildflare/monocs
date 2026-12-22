// アプリの環境変数: setenv・unsetenv・putenv（2026-11-14。2026-12-22 に作り直した）。
// Linux では、子のプロセスが変えた環境変数は親（シェル）に残らない。Monocs のアプリは、始めは親と同じ一覧
// （environ）を見て、最初に変えるときに一覧の写しを自分用に作る。アプリが終わったら environ の指す先を親の一覧に
// 戻し、自分用のものはすべて解放する。変えないアプリには負担がない。入れ子のアプリ（system()）は段ごとに持つ。
// - 置き換えた・消した古い文字列は、アプリが終わるまで残す（getenv で受け取ったポインタを持っているかもしれない。
//   glibc と同じ）。同じ文字列をまた入れるときは、前のものを使う（繰り返しても増えない。これも glibc と同じ考え）
// - putenv は、渡した文字列そのものではなく写しを入れる（POSIX では文字列そのものが入り、後から書き換えると値も変わる）
// - サービスは変えられない（EPERM。環境変数はコア 0 のアプリとシェルのもの）
// 前は、一覧を文字列ごと写しておいて終わりに 1 つずつ戻していた。picolibc の setenv は置き換えた文字列を解放せず、
// カーネル用のヒープに置いていたので、setenv を使うアプリを動かすたびにその分が残った（tools/test/leak で見つけた）。

#define _DEFAULT_SOURCE
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "env.h"
#include "../kernel/lock.h"
#include "../kernel/svc.h"

extern char **environ;
struct __lock { struct klock k; };
extern struct __lock __lock___libc_recursive_mutex;     // picolibc の getenv と同じロック（os/kernel/lock.c）
#define LOCK()   klock_acquire(&__lock___libc_recursive_mutex.k)
#define UNLOCK() klock_release(&__lock___libc_recursive_mutex.k)

#define ENV_NEST_MAX 10     // アプリの入れ子（8 段）とシェルの分より多く

typedef struct EnvStr {
    struct EnvStr *next;
    char text[];            // 「NAME=VALUE」
} EnvStr;

typedef struct {
    char **outer;           // 始めたときの environ（親の一覧）
    char **list;            // 自分用の一覧（まだ変えていなければ NULL）
    size_t cap;             // list の大きさ
    EnvStr *strs;           // このアプリが入れた文字列のすべて
} EnvLevel;

static EnvLevel levels[ENV_NEST_MAX];
static int nlevels;         // 動いているアプリの段の数

void env_app_begin(void)
{
    if (nlevels < ENV_NEST_MAX)
        levels[nlevels] = (EnvLevel){.outer = environ};
    nlevels++;
}

void env_app_end(void)
{
    if (nlevels == 0 || --nlevels >= ENV_NEST_MAX)
        return;
    EnvLevel *l = &levels[nlevels];
    LOCK();
    environ = l->outer;
    UNLOCK();
    free(l->list);
    while (l->strs) {
        EnvStr *next = l->strs->next;
        free(l->strs);
        l->strs = next;
    }
}

static size_t count(void)
{
    size_t n = 0;
    while (environ && environ[n])
        n++;
    return n;
}

// 名前（長さ len）が name の項目の位置。なければ -1
static int find(const char *name, size_t len)
{
    for (int i = 0; environ && environ[i]; i++)
        if (!strncmp(environ[i], name, len) && environ[i][len] == '=')
            return i;
    return -1;
}

// environ を自分用の一覧にして、あと 1 つ入る大きさにする
static bool make_own(EnvLevel *l)
{
    size_t n = count();
    if (environ == l->list && l->list && n + 2 <= l->cap)
        return true;
    size_t cap = n + 16;
    char **v = malloc(cap * sizeof *v);
    if (!v)
        return false;
    if (n)
        memcpy(v, environ, n * sizeof *v);
    v[n] = nullptr;
    environ = v;
    free(l->list);
    l->list = v;
    l->cap = cap;
    return true;
}

// 「NAME=VALUE」の文字列（前に作った同じものがあれば、それ）
static char *make_text(EnvLevel *l, const char *name, size_t len, const char *value)
{
    size_t vlen = strlen(value);
    for (EnvStr *s = l->strs; s; s = s->next)
        if (!strncmp(s->text, name, len) && s->text[len] == '=' && !strcmp(s->text + len + 1, value))
            return s->text;
    EnvStr *s = malloc(sizeof *s + len + 1 + vlen + 1);
    if (!s)
        return nullptr;
    memcpy(s->text, name, len);
    s->text[len] = '=';
    memcpy(s->text + len + 1, value, vlen + 1);
    s->next = l->strs;
    l->strs = s;
    return s->text;
}

// 今のアプリの段。変えられないとき（サービス、アプリの外）は NULL
static EnvLevel *current(void)
{
    if (svc_owner() > 0 || nlevels == 0 || nlevels > ENV_NEST_MAX) {
        errno = EPERM;
        return nullptr;
    }
    return &levels[nlevels - 1];
}

static int set(const char *name, size_t len, const char *value, bool overwrite)
{
    EnvLevel *l = current();
    if (!l)
        return -1;
    LOCK();
    int i = find(name, len), r = 0;
    if (i < 0 || overwrite) {
        char *text = make_own(l) ? make_text(l, name, len, value) : nullptr;
        if (!text) {
            errno = ENOMEM;
            r = -1;
        } else if (i >= 0) {
            environ[i] = text;
        } else {
            size_t n = count();
            environ[n + 1] = nullptr;
            environ[n] = text;
        }
    }
    UNLOCK();
    return r;
}

int app_setenv(const char *name, const char *value, int overwrite)
{
    if (!name || !*name || strchr(name, '=')) {
        errno = EINVAL;
        return -1;
    }
    return set(name, strlen(name), value, overwrite != 0);
}

int app_unsetenv(const char *name)
{
    if (!name || !*name || strchr(name, '=')) {
        errno = EINVAL;
        return -1;
    }
    EnvLevel *l = current();
    if (!l)
        return -1;
    size_t len = strlen(name);
    int i, r = 0;
    LOCK();
    while (!r && (i = find(name, len)) >= 0) {
        if (!make_own(l)) {
            errno = ENOMEM;
            r = -1;
        } else {
            memmove(&environ[i], &environ[i + 1], (count() - (size_t)i) * sizeof *environ);     // 終わりの NULL も
        }
    }
    UNLOCK();
    return r;
}

int app_putenv(char *string)
{
    char *eq = string ? strchr(string, '=') : nullptr;
    if (!eq)    // 「=」のないもの: glibc と同じく、その名前を消す
        return string && *string ? app_unsetenv(string) : (errno = EINVAL, -1);
    if (eq == string) {
        errno = EINVAL;
        return -1;
    }
    return set(string, (size_t)(eq - string), eq + 1, true);
}
