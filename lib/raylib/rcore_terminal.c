// raylib の端末用の差し込み口（Monocs のもの。raylib の一部ではない）。rcore.c が読み込む（PLATFORM_TERMINAL）
//
// 絵は raylib のソフトウェアの描画（rlsw）がメモリに描き、端末への出し入れは termscreen.c がする。
// キーを離したことを知らせる端末（Windows Terminal・postty）では、それをそのまま使う（exact_key）。ほかの端末は知らせないので、
// 押し続けると同じキーが続けて届くことから「押している」を作る（key_event）
#include "termscreen.h"
#include <math.h>
#include <signal.h>

extern CoreData CORE;

static uint64_t *touched;                 // 描かれた所の印（swTakeChanged）
static bool interrupted;                // Ctrl-C が 1 回押された

int InitPlatform(void);

static void not_here(const char *name) { TRACELOG(LOG_WARNING, "%s() is not available in a terminal", name); }

// ---- 窓 ----

bool WindowShouldClose(void) { return !CORE.Window.ready || CORE.Window.shouldClose; }

void SetWindowMinSize(int width, int height) { CORE.Window.screenMin = (Size){width, height}; }
void SetWindowMaxSize(int width, int height) { CORE.Window.screenMax = (Size){width, height}; }

int GetMonitorWidth(int monitor)
{
    int w, h;
    (void)monitor;
    term_size(&w, &h);
    return w;
}

int GetMonitorHeight(int monitor)
{
    int w, h;
    (void)monitor;
    term_size(&w, &h);
    return h;
}

void SetWindowSize(int width, int height)
{
    if (!CORE.Window.ready || width < 1 || height < 1 || (width == (int)CORE.Window.screen.width && height == (int)CORE.Window.screen.height))
        return;
    uint64_t *p = RL_CALLOC(height, sizeof(*p));
    if (!p)
        return;
    RL_FREE(touched);
    touched = p;
    rlResizeFramebuffer(width, height);
    CORE.Window.screen = CORE.Window.render = CORE.Window.currentFbo = CORE.Window.display = (Size){width, height};
    SetupViewport(width, height);
    CORE.Window.resizedLastFrame = true;
}

void SetWindowState(unsigned int flags) { CORE.Window.flags |= flags; }
void ClearWindowState(unsigned int flags) { CORE.Window.flags &= ~flags; }
void SetWindowTitle(const char *title) { CORE.Window.title = title; }
void SetWindowFocused(void) {}
int GetMonitorCount(void) { return 1; }
int GetCurrentMonitor(void) { return 0; }
Vector2 GetMonitorPosition(int monitor) { (void)monitor; return (Vector2){0}; }
int GetMonitorRefreshRate(int monitor) { (void)monitor; return 60; }
const char *GetMonitorName(int monitor) { (void)monitor; return "terminal"; }
Vector2 GetWindowPosition(void) { return (Vector2){0}; }
Vector2 GetWindowScaleDPI(void) { return (Vector2){1, 1}; }
void SetMouseCursor(int cursor) { CORE.Input.Mouse.cursor = cursor; }

void ShowCursor(void) { CORE.Input.Mouse.cursorHidden = false; }
void HideCursor(void) { CORE.Input.Mouse.cursorHidden = true; }
void EnableCursor(void) { CORE.Input.Mouse.cursorHidden = CORE.Input.Mouse.cursorLocked = false; }
void DisableCursor(void) { CORE.Input.Mouse.cursorHidden = CORE.Input.Mouse.cursorLocked = true; }
void SetMousePosition(int x, int y) { CORE.Input.Mouse.currentPosition = (Vector2){x, y}; }

double GetTime(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (t.tv_sec * 1000000000ULL + t.tv_nsec - CORE.Time.base) * 1e-9;
}

// ---- 端末でできないこと ----

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
void ToggleFullscreen(void)
{
    not_here(__func__);
}
void ToggleBorderlessWindowed(void)
{
    not_here(__func__);
}
void MaximizeWindow(void)
{
    not_here(__func__);
}
void MinimizeWindow(void)
{
    not_here(__func__);
}
void RestoreWindow(void)
{
    not_here(__func__);
}
void SetWindowIcon(Image image)
{
    not_here(__func__);
}
void SetWindowIcons(Image *images, int count)
{
    not_here(__func__);
}
void SetWindowPosition(int x, int y)
{
    not_here(__func__);
}
void SetWindowMonitor(int monitor)
{
    not_here(__func__);
}
void SetWindowOpacity(float opacity)
{
    not_here(__func__);
}
void *GetWindowHandle(void)
{
    not_here(__func__);
    return NULL;
}
int GetMonitorPhysicalWidth(int monitor)
{
    not_here(__func__);
    return 0;
}
int GetMonitorPhysicalHeight(int monitor)
{
    not_here(__func__);
    return 0;
}
void SetClipboardText(const char *text)
{
    not_here(__func__);
}
const char *GetClipboardText(void)
{
    not_here(__func__);
    return "";
}
Image GetClipboardImage(void)
{
    not_here(__func__);
    return (Image){0};
}
void OpenURL(const char *url)
{
    not_here(__func__);
}
int SetGamepadMappings(const char *mappings)
{
    not_here(__func__);
    return 0;
}
void SetGamepadVibration(int gamepad, float leftMotor, float rightMotor, float duration)
{
    not_here(__func__);
}
#pragma GCC diagnostic pop

// ---- 絵を出す ----

void SwapScreenBuffer(void)
{
    // 端末が前の絵を描いている間は、今の絵を飛ばす（変わった所は次に送られる）。速さを決めていないプログラムは待つ
    if (!term_ready() && CORE.Time.target > 0)
        return;
    while (!term_ready())
        term_wait(100);
    int w, h, shift = swTakeChanged(touched);
    const void *pixels = swGetColorBuffer(&w, &h);
    term_show(pixels, w, h, touched, shift);
}

// ---- キーとマウス ----

static struct { double until, last; bool repeating, again; } hold[MAX_KEYBOARD_KEYS];

static void press_key(int key, double now)
{
    if (!CORE.Input.Keyboard.currentKeyState[key] && CORE.Input.Keyboard.keyPressedQueueCount < MAX_KEY_PRESSED_QUEUE)
        CORE.Input.Keyboard.keyPressedQueue[CORE.Input.Keyboard.keyPressedQueueCount++] = key;
    CORE.Input.Keyboard.currentKeyState[key] = 1;
    hold[key].until = now + 0.15;
    if (key == CORE.Input.Keyboard.exitKey)
        CORE.Window.shouldClose = true;
}

// 押し続けたキーは、少し（0.25 秒以上）おいてから、短い間で続けて届く。それより早い 2 回目は、もう一度押したもの
static void key_event(int key, double now)
{
    double gap = now - hold[key].last;
    hold[key].last = now;
    if (!CORE.Input.Keyboard.currentKeyState[key]) {
        hold[key].repeating = gap > 0.2 && gap < 0.8;
        press_key(key, now);
    } else if (hold[key].repeating || gap < 0.02) {
        CORE.Input.Keyboard.keyRepeatInFrame[key] = 1;
        hold[key].until = now + 0.15;
    } else {
        hold[key].again = true;             // 1 枚分だけ離して、次に押す
        hold[key].until = 0;
    }
}

static void exact_key(int key, double now)      // 離したら TERM_KEY_UP が届くキー
{
    if (CORE.Input.Keyboard.currentKeyState[key])
        CORE.Input.Keyboard.keyRepeatInFrame[key] = 1;
    else
        press_key(key, now);
    hold[key].again = false;
    hold[key].until = HUGE_VAL;
}

static void touch(int action)
{
#if SUPPORT_GESTURES_SYSTEM && SUPPORT_MOUSE_GESTURES
    GestureEvent g = {.touchAction = action, .pointCount = 1};
    g.position[0] = GetMousePosition();
    g.position[0].x /= GetScreenWidth();
    g.position[0].y /= GetScreenHeight();
    ProcessGestureEvent(g);
#else
    (void)action;
#endif
}

void PollInputEvents(void)
{
#if SUPPORT_GESTURES_SYSTEM
    UpdateGestures();
#endif
    CORE.Input.Keyboard.keyPressedQueueCount = 0;
    CORE.Input.Keyboard.charPressedQueueCount = 0;
    for (int i = 0; i < MAX_KEYBOARD_KEYS; i++) {
        CORE.Input.Keyboard.previousKeyState[i] = CORE.Input.Keyboard.currentKeyState[i];
        CORE.Input.Keyboard.keyRepeatInFrame[i] = 0;
    }
    for (int i = 0; i < MAX_MOUSE_BUTTONS; i++)
        CORE.Input.Mouse.previousButtonState[i] = CORE.Input.Mouse.currentButtonState[i];
    for (int i = 0; i < MAX_TOUCH_POINTS; i++)
        CORE.Input.Touch.previousTouchState[i] = CORE.Input.Touch.currentTouchState[i];
    CORE.Input.Gamepad.lastButtonPressed = 0;
    CORE.Input.Mouse.previousPosition = CORE.Input.Mouse.currentPosition;
    CORE.Input.Mouse.previousWheelMove = CORE.Input.Mouse.currentWheelMove;
    CORE.Input.Mouse.currentWheelMove = (Vector2){0};
    CORE.Window.resizedLastFrame = false;
    if (CORE.Window.eventWaiting)
        term_wait(1000);

    double now = GetTime();
    for (int i = 0; i < MAX_KEYBOARD_KEYS; i++) {       // 離した
        if (hold[i].again) {
            hold[i].again = false;
            if (CORE.Input.Keyboard.currentKeyState[i])
                hold[i].again = true, CORE.Input.Keyboard.currentKeyState[i] = 0;
            else
                press_key(i, now);
        } else if (CORE.Input.Keyboard.currentKeyState[i] && hold[i].until < now) {
            CORE.Input.Keyboard.currentKeyState[i] = 0;
        }
    }
    TermEvent e;
    unsigned pressed = 0;                   // この回に押したボタン。同じ回に離したら、離したのは次の回に
    while (term_event(&e)) {
        switch (e.type) {
        case TERM_KEY:
            interrupted = false;
            if (e.shift)
                key_event(KEY_LEFT_SHIFT, now);
            if (e.ctrl)
                key_event(KEY_LEFT_CONTROL, now);
            if (e.alt)
                key_event(KEY_LEFT_ALT, now);
            if (e.key > 0 && e.key < MAX_KEYBOARD_KEYS)
                (e.exact ? exact_key : key_event)(e.key, now);
            if (e.ch && CORE.Input.Keyboard.charPressedQueueCount < MAX_CHAR_PRESSED_QUEUE)
                CORE.Input.Keyboard.charPressedQueue[CORE.Input.Keyboard.charPressedQueueCount++] = e.ch;
            break;
        case TERM_KEY_UP:
            if (e.key <= 0 || e.key >= MAX_KEYBOARD_KEYS)
                break;
            if (!CORE.Input.Keyboard.previousKeyState[e.key] && CORE.Input.Keyboard.currentKeyState[e.key]) {
                term_unget(&e);             // この回に押したキー。離したのは次の回に
                goto done;
            }
            CORE.Input.Keyboard.currentKeyState[e.key] = 0;
            break;
        case TERM_MOVE:
            CORE.Input.Mouse.currentPosition = CORE.Input.Touch.position[0] = (Vector2){e.x, e.y};
            CORE.Input.Mouse.cursorOnScreen = e.x >= 0 && e.y >= 0 && e.x < CORE.Window.screen.width && e.y < CORE.Window.screen.height;
            touch(TOUCH_ACTION_MOVE);
            break;
        case TERM_DOWN:
            pressed |= 1u << e.key;
            CORE.Input.Mouse.currentButtonState[e.key] = CORE.Input.Touch.currentTouchState[e.key] = 1;
            touch(TOUCH_ACTION_DOWN);
            break;
        case TERM_UP:
            if (pressed >> e.key & 1) {
                term_unget(&e);
                goto done;
            }
            CORE.Input.Mouse.currentButtonState[e.key] = CORE.Input.Touch.currentTouchState[e.key] = 0;
            touch(TOUCH_ACTION_UP);
            break;
        case TERM_WHEEL:
            CORE.Input.Mouse.currentWheelMove.x += e.x;
            CORE.Input.Mouse.currentWheelMove.y += e.y;
            break;
        case TERM_RESIZE:
            if (CORE.Window.flags & FLAG_WINDOW_RESIZABLE)
                SetWindowSize(GetMonitorWidth(0), GetMonitorHeight(0));
            break;
        case TERM_QUIT:                     // Ctrl-C。閉じないプログラムは、2 回目で終わらせる
            CORE.Window.shouldClose = true;
            if (interrupted) {
                term_close();
                exit(130);
            }
            interrupted = true;
            break;
        }
    }
done:;
}

const char *GetKeyName(int key)
{
    static char name[2];
    name[0] = key >= 'A' && key <= 'Z' ? key + 'a' - 'A' : key > ' ' && key < 127 ? key : 0;
    return name;
}

// ---- 知らせ（TraceLog）----
//
// 絵を出している間に書くと画面が崩れるので、ためておいて、閉じてから標準エラーに出す

static char *kept;
static size_t kept_len;

static void keep_log(int type, const char *text, va_list args)
{
    static const char *const names[] = {"", "TRACE: ", "DEBUG: ", "INFO: ", "WARNING: ", "ERROR: ", "FATAL: "};
    char line[512];
    int n = snprintf(line, sizeof(line), "%s", type >= 0 && type < 7 ? names[type] : "");
    vsnprintf(line + n, sizeof(line) - n - 1, text, args);
    n = strlen(line);
    line[n++] = '\n';
    char *p = kept_len < 65536 ? RL_REALLOC(kept, kept_len + n) : NULL;
    if (p) {
        memcpy(p + kept_len, line, n);
        kept = p;
        kept_len += n;
    }
    if (type == LOG_FATAL)
        exit(EXIT_FAILURE);
}

static void show_log(void)
{
    term_close();
    if (kept_len)
        fwrite(kept, 1, kept_len, stderr);
    RL_FREE(kept);
    kept = NULL;
    kept_len = 0;
}

// ---- 始めと終わり ----

int InitPlatform(void)
{
    if (!term_open()) {
        fprintf(stderr, "raylib: run this in a terminal\n");
        exit(EXIT_FAILURE);                 // 続けると、窓がないまま絵を読み込もうとして落ちるプログラムが多い
    }
    static bool registered;
    if (!registered) {
        registered = true;
        atexit(show_log);
    }
    if (!traceLog)
        traceLog = keep_log;
    int w, h;
    term_size(&w, &h);
    if (CORE.Window.screen.width == 0)
        CORE.Window.screen.width = w;
    if (CORE.Window.screen.height == 0)
        CORE.Window.screen.height = h;
    touched = RL_CALLOC(CORE.Window.screen.height, sizeof(*touched));
    if (!touched) {
        term_close();
        return -1;
    }
    CORE.Window.display = CORE.Window.render = CORE.Window.currentFbo = CORE.Window.screen;
    CORE.Window.ready = true;
    memset(hold, 0, sizeof(hold));
    interrupted = false;
    InitTimer();
    CORE.Storage.basePath = GetWorkingDirectory();
    return 0;
}

void ClosePlatform(void)
{
    if (traceLog == keep_log)
        traceLog = NULL;
    show_log();
    RL_FREE(touched);
    touched = NULL;
}
