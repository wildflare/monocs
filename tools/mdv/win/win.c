// Windows にない関数（win.h）
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#undef wcwidth
#define wcwidth table_wcwidth           // 表と引き方は、Monocs の C ライブラリと同じもの（os/libc/wcwidth.c）
#define wcswidth table_wcswidth
#define wchar_t uint32_t
#include "wcwidth.c"
#undef wchar_t

void win_start(int argc, char **argv)
{
    _setmode(0, _O_BINARY);
    _setmode(1, _O_BINARY);
    for (int i = 1; i < argc; i++)
        for (char *p = argv[i]; *p; p++)
            *p = *p == '\\' ? '/' : *p;
}

int win_wcwidth(uint32_t c) { return table_wcwidth(c); }

uint32_t win_towlower(uint32_t c)
{
    return c > 0xFFFF ? c : (uint32_t)(uintptr_t)CharLowerW((LPWSTR)(uintptr_t)c) & 0xFFFF;
}

int win_iswalnum(uint32_t c) { return c > 0xFFFF ? c >= 0x20000 : IsCharAlphaNumericW(c); }    // 0x20000 から先は漢字
int win_iswupper(uint32_t c) { return c <= 0xFFFF && IsCharUpperW(c); }

char *win_strndup(const char *s, size_t n)
{
    size_t len = strnlen(s, n);
    char *r = malloc(len + 1);
    if (r) {
        memcpy(r, s, len);
        r[len] = '\0';
    }
    return r;
}

char *win_strchrnul(const char *s, int c)
{
    while (*s && *s != (char)c)
        s++;
    return (char *)s;
}

void *win_memmem(const void *s, size_t n, const void *t, size_t m)
{
    for (const char *p = s; n >= m; p++, n--)
        if (!memcmp(p, t, m))
            return (void *)p;
    return nullptr;
}

char *win_strcasestr(const char *s, const char *t)
{
    size_t m = strlen(t);
    for (; *s; s++)
        if (!strncasecmp(s, t, m))
            return (char *)s;
    return m ? nullptr : (char *)s;
}

int win_clock(struct timespec *t)
{
    ULONGLONG ms = GetTickCount64();
    *t = (struct timespec){.tv_sec = ms / 1000, .tv_nsec = ms % 1000 * 1000000};
    return 0;
}
