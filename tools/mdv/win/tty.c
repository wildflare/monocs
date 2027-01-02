// 端末の入出力（bin/mdv/tty.c の Windows 版）
// 入力も出力も、Linux の端末と同じエスケープシーケンスにしてもらう（ENABLE_VIRTUAL_TERMINAL_*。Windows 10 1809 から）。
// マウスも、mdv が出す ?1002・?1006 で、キーと同じ列に届く
#include <windows.h>
#include <io.h>
#include <stdlib.h>
#include "../src/mdv.h"

static HANDLE in = INVALID_HANDLE_VALUE, con;
static DWORD in_mode, out_mode;
static UINT code_page;
static bool watching, resized;               // resized: 大きさが変わって、まだ tty_size で見ていない
static int now_cols, now_rows;
static unsigned char queue[4096];           // 届いたキー（UTF-8）
static int head, tail;
static wchar_t high;                        // サロゲートの前の半分

bool tty_screen(void)
{
    DWORD m;
    return GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &m);
}

static void restore(void)
{
    SetConsoleMode(con, out_mode);
    SetConsoleOutputCP(code_page);
}

bool tty_open(void)
{
    con = GetStdHandle(STD_OUTPUT_HANDLE);
    in = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE || !GetConsoleMode(in, &in_mode) || !GetConsoleMode(con, &out_mode))
        return false;
    code_page = GetConsoleOutputCP();
    if (!SetConsoleMode(con, ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING))
        return false;                       // 古い Windows
    SetConsoleOutputCP(CP_UTF8);
    atexit(restore);
    return true;
}

void tty_raw(bool on)
{
    // ENABLE_EXTENDED_FLAGS だけを立てると、マウスでの選択（簡易編集）が止まり、マウスが mdv に届く
    SetConsoleMode(in, on ? ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS : in_mode | ENABLE_EXTENDED_FLAGS);
    if (!on)
        FlushConsoleInputBuffer(in);        // マウスの残りが、シェルに流れないように
}

void tty_write(const char *s, size_t n)
{
    while (n > 0) {
        DWORD k = n > 32768 ? 32768 : n, done;
        while (k < n && k > 1 && (s[k] & 0xC0) == 0x80)     // 文字の途中で分けない
            k--;
        if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), s, k, &done, nullptr) || !done)
            break;
        s += done;
        n -= done;
    }
}

void tty_copy(const char *s, size_t n)
{
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (n * 2 + 1) * sizeof(wchar_t));      // 改行は 2 文字になる
    if (!h)
        return;
    wchar_t *all = malloc((n + 1) * sizeof(wchar_t)), *w = GlobalLock(h);
    int k = all ? MultiByteToWideChar(CP_UTF8, 0, s, n, all, n) : 0;
    for (int i = 0; i < k; i++) {
        if (all[i] == L'\n')
            *w++ = L'\r';
        *w++ = all[i];
    }
    *w = 0;
    GlobalUnlock(h);
    free(all);
    bool ok = OpenClipboard(nullptr);
    if (ok) {
        EmptyClipboard();
        ok = SetClipboardData(CF_UNICODETEXT, h);
        CloseClipboard();
    }
    if (!ok)
        GlobalFree(h);
}

void tty_watch_size(void) { watching = true; }

static bool window(int *cols, int *rows)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info))
        return false;
    *cols = info.srWindow.Right - info.srWindow.Left + 1;
    *rows = info.srWindow.Bottom - info.srWindow.Top + 1;
    return true;
}

void tty_size(int *cols, int *rows)
{
    resized = false;
    if (window(cols, rows))
        now_cols = *cols, now_rows = *rows;
}

static void push(uint32_t c)
{
    char s[4];
    int n = utf8_put(s, c);
    for (int i = 0; i < n && (tail + 1) % (int)sizeof(queue) != head; i++) {
        queue[tail] = s[i];
        tail = (tail + 1) % sizeof(queue);
    }
}

static void fetch(void)                     // 届いているものを、全部 queue に移す
{
    INPUT_RECORD r[64];
    DWORD n;
    int cols = now_cols, rows = now_rows;   // 知らせ（WINDOW_BUFFER_SIZE_EVENT）は端末によって来ないことがあるので、いつも比べる
    resized |= watching && window(&cols, &rows) && (cols != now_cols || rows != now_rows);
    while (GetNumberOfConsoleInputEvents(in, &n) && n && ReadConsoleInputW(in, r, 64, &n)) {
        for (DWORD i = 0; i < n; i++) {
            if (r[i].EventType != KEY_EVENT)
                continue;
            KEY_EVENT_RECORD *k = &r[i].Event.KeyEvent;
            wchar_t c = k->uChar.UnicodeChar;
            if (!c || !(k->bKeyDown || k->wVirtualKeyCode == VK_MENU))      // Alt + 数字の文字は、Alt を離したときに届く
                continue;
            if (c >= 0xD800 && c < 0xDC00) {
                high = c;
                continue;
            }
            uint32_t full = c >= 0xDC00 && c < 0xE000 && high ? 0x10000 + ((high - 0xD800) << 10) + (c - 0xDC00) : c;
            high = 0;
            for (int j = 0; j < (k->wRepeatCount ? k->wRepeatCount : 1); j++)
                push(full);
        }
    }
}

int tty_key(int ms)
{
    ULONGLONG end = GetTickCount64() + (ms > 0 ? ms : 0);
    for (;;) {
        fetch();
        if (resized)
            return KEY_RESIZED;
        if (head != tail) {
            int c = queue[head];
            head = (head + 1) % sizeof(queue);
            return c;
        }
        ULONGLONG now = GetTickCount64();
        DWORD left = ms < 0 ? INFINITE : now < end ? (DWORD)(end - now) : 0;
        DWORD w = WaitForSingleObject(in, watching && left > 200 ? 200 : left);     // 大きさを、ときどき見る
        if (w == WAIT_TIMEOUT && left <= 200)
            return KEY_NONE;
        if (w != WAIT_OBJECT_0 && w != WAIT_TIMEOUT)
            return KEY_CLOSED;
    }
}

bool tty_ready(void)
{
    fetch();
    return head != tail;
}
