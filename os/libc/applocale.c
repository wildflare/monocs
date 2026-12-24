// アプリの setlocale・nl_langinfo: glibc と同じ名前だけを受け付け、分類ごとの名前を覚える

#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <locale.h>
#include <langinfo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "posix.h"
#include "posix_int.h"

// LC_CTYPE と LC_ALL のほかの分類の名前（app_setlocale）。アプリを始めるとき・終わったときに全体の名前にそろえる
#define LOCALE_CATS 7       // LC_ALL（0）〜 LC_MESSAGES（6）
static char cat_names[LOCALE_CATS][32];

void posix_locale_names_reset(const char *name)
{
    for (int i = 0; i < LOCALE_CATS; i++)
        snprintf(cat_names[i], sizeof cat_names[0], "%s", name ? name : "C");
}

// nl_langinfo: CODESET は glibc と同じく文字の種類の名前（UTF-8 か、C の ANSI_X3.4-1968）。picolibc はロケールの
// 名前（C.UTF-8）を返していた。ほかは picolibc のまま
char *app_nl_langinfo(nl_item item)
{
    if (item == CODESET)
        return MB_CUR_MAX > 1 ? "UTF-8" : "ANSI_X3.4-1968";
    return nl_langinfo(item);
}

static bool locale_name_ok(const char *name)
{
    if (!strcmp(name, "C") || !strcmp(name, "POSIX"))
        return true;
    const char *dot = strchr(name, '.');
    if (!dot)
        return false;
    // 文字の種類（. の後、@ の前）が UTF-8・utf8（大文字・小文字は問わない）
    char cs[8];
    size_t n = strcspn(dot + 1, "@");
    if (n >= sizeof cs)
        return false;
    for (size_t i = 0; i < n; i++)
        cs[i] = (char)tolower((unsigned char)dot[1 + i]);
    cs[n] = '\0';
    return !strcmp(cs, "utf-8") || !strcmp(cs, "utf8");
}

// setlocale（アプリから。OS API 表）: picolibc の setlocale は "" をいつも「C」にするので、Linux（POSIX）と同じく
// 環境変数 LC_ALL、LC_CTYPE（LC_ALL・LC_CTYPE を選ぶとき）、LANG の順に見る。Monocs の既定は LANG=C.UTF-8
// （os/libc/syscalls.c）。picolibc が区別するのは文字の種類（LC_CTYPE）だけで、ほかの分類は名前を受け取るだけ
char *app_setlocale(int category, const char *name)
{
    if (name && !*name) {
        const char *v = getenv("LC_ALL");
        if ((!v || !*v) && (category == LC_ALL || category == LC_CTYPE))
            v = getenv("LC_CTYPE");
        if (!v || !*v)
            v = getenv("LANG");
        name = v && *v ? v : "C";
    }
    // 名前を受け付けるのは、Linux の glibc にいつもあるもの（C・POSIX）と、文字の種類が UTF-8 のもの
    // （C.UTF-8 と同じに扱う: 小数点・日付の形などは C のまま）だけ。ほかは Linux でその言語のロケールを入れて
    // いないときと同じく NULL（picolibc の setlocale はどんな名前でも受け付け、Lua のテストが pt_BR を受け付けたと
    // 見て「3,4」を数として読めず止まった。2026-11-20）
    if (name && !locale_name_ok(name)) {
        errno = ENOENT;
        return nullptr;
    }
    // picolibc が区別するのは LC_CTYPE だけで、ほかの分類を聞くと全体の名前を返す。glibc と同じく、分類ごとに
    // 最後に選んだ名前を返す（setlocale(LC_NUMERIC, "C") は "C"）
    if (category != LC_ALL && category != LC_CTYPE && category > 0 && category < LOCALE_CATS) {
        if (!setlocale(category, name ? name : nullptr))
            return nullptr;
        if (name)   // glibc と同じく、POSIX は C と同じ名前にする
            snprintf(cat_names[category], sizeof cat_names[0], "%s", strcmp(name, "POSIX") ? name : "C");
        return cat_names[category][0] ? cat_names[category] : (char *)"C";
    }
    char *r = setlocale(category, name);
    if (r && name && category == LC_ALL)
        posix_locale_names_reset(r);
    return r;
}
