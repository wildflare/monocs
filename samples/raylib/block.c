// ブロック崩し（run -lraylib block.c）。板は左右の矢印かマウスで動かす。スペースかクリックで始め、M で音楽、ESC で終わる
// BASIC の見本 block.bas と同じゲーム。広さは窓に合わせる。段ごとに違う高さの音が鳴る（Windows Terminal・postty で。
// 音楽は postty で。Windows Terminal は音が鳴り終わるまで画面を変えないので、カクカクする）
#include "raylib.h"
#include <math.h>
#include <stdio.h>

enum { COLS = 12, ROWS = 6 };
enum { READY, PLAYING, LOST, CLEARED, OVER } state;

static bool block[ROWS][COLS];
static int blocks, score, high, lives, level;
static float W, H, bw, bh, top, bar_x, bar_w, bar_y, r, wait;     // 1 つのブロックは bw × bh、玉の半径は r
static Vector2 ball, speed;

// 端末に音を鳴らしてもらう（DECPS: ESC [ 音量 0〜7 ; 長さ（1/32 秒ごと） ; 音… , ~。音は 1〜25 が C5〜C7）。
// 送るだけで、鳴り終わるのは待たない。端末は一度に 1 音で、続けて送った音は前の音の後に鳴る
static double sound_end;                            // 送った音が鳴り終わる時刻

static void send_sound(int volume, int length, const char *notes, int count)
{
    printf("\033[%d;%d;%s,~", volume, length, notes);
    fflush(stdout);
    sound_end = fmax(sound_end, GetTime()) + length * count / 32.0;
}

static void play(int length, const char *notes)     // 音の並びは「;」で区切る
{
    int count = 1;
    for (const char *p = notes; *p; p++)
        count += *p == ';';
    send_sound(4, length, notes, count);
}

// 音楽。1 コマに 1 回呼ばれ、次の音の時間になっていたら 1 音だけ送って戻る（だからスレッドは要らない）
static bool music;

static void play_music(void)
{
    enum { STEP = 4, NOTE = 2 };                    // 1/32 秒ごと: 1 音ごとの間と、鳴らす長さ
    static const char tune[] = {                    // 0 は休み
        10, 13, 17, 13, 22, 17, 13, 17,   6, 10, 13, 10, 18, 13, 10, 13,
         5,  8, 13,  8, 17, 13,  8, 13,   8, 12, 15, 12, 20, 15, 12, 15,
        10,  0, 10, 13, 17,  0, 15, 13,  10,  0,  6, 10, 13,  0, 12, 10,
         8,  0,  8, 12, 15,  0, 17, 15,  13,  0, 12,  0, 10,  0,  0,  0,
    };
    static int last;
    int step = GetTime() * 32 / STEP;               // 時計から決めるので、コマが遅れても曲はずれない
    if (step == last)
        return;
    last = step;
    int note = tune[step % (int)sizeof(tune)];
    if (music && state == PLAYING && note && sound_end < GetTime() + 0.02)      // 当たった音が鳴っていれば譲る
        send_sound(2, NOTE, TextFormat("%d", note), 1);
}

static float ball_speed(void) { return fminf(H * (0.7f + 0.1f * level), H * 1.4f); }       // 1 秒に進む点の数

static void new_level(void)
{
    level++;
    blocks = ROWS * COLS;
    for (int i = 0; i < blocks; i++)
        block[i / COLS][i % COLS] = true;
    bar_x = (W - bar_w) / 2;
    state = READY;
}

static void new_game(void)
{
    score = level = 0;
    lives = 3;
    new_level();
}

// 点 (x, y) にブロックがあれば壊す
static bool hit(float x, float y)
{
    static const char *const notes[ROWS] = {"25", "24", "22", "20", "17", "13"};       // 上の段ほど高い
    int col = x / bw, row = floorf((y - top) / bh);
    if (x < 0 || col >= COLS || row < 0 || row >= ROWS || !block[row][col])
        return false;
    block[row][col] = false;
    blocks--;
    score += (ROWS - row) * 10;
    play(1, notes[row]);
    return true;
}

// 玉を t 秒進める。横と縦を別々に動かし、進む側の 2 つの角がブロックに入るなら、壊して跳ね返る
static void move_ball(float t)
{
    float x = ball.x + speed.x * t, edge = x + copysignf(r, speed.x);
    bool wall = edge < 0 || edge >= W;
    if (wall)
        play(1, "8");
    if (wall || hit(edge, ball.y - r) | hit(edge, ball.y + r))
        speed.x = -speed.x;
    else
        ball.x = x;

    float y = ball.y + speed.y * t;
    edge = y + copysignf(r, speed.y);
    wall = edge < bh * 1.5f;
    if (wall)
        play(1, "8");
    if (wall || hit(ball.x - r, edge) | hit(ball.x + r, edge)) {
        speed.y = -speed.y;
        return;
    }
    if (speed.y > 0 && edge >= bar_y && ball.y + r <= bar_y + 1 && ball.x + r >= bar_x && ball.x - r <= bar_x + bar_w) {
        speed.y = -ball_speed();                    // 板で受ける。端に当たるほど、斜めに飛ぶ
        speed.x = (ball.x - bar_x - bar_w / 2) / (bar_w / 2) * ball_speed() * 1.2f;
        play(1, "1");
        return;
    }
    ball.y = y;
}

static void update(float t)
{
    if (IsKeyPressed(KEY_M))
        music = !music;
    play_music();
    bool start = IsKeyPressed(KEY_SPACE) || IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    if (state != OVER) {
        bar_x += (IsKeyDown(KEY_RIGHT) - IsKeyDown(KEY_LEFT)) * W * 0.9f * t;
        if (GetMouseDelta().x != 0)                 // マウスを動かしたときだけ、板をその場所へ
            bar_x = GetMouseX() - bar_w / 2;
        bar_x = fminf(fmaxf(bar_x, 0), W - bar_w);
    }
    switch (state) {
    case READY:
        ball = (Vector2){bar_x + bar_w / 2, bar_y - r - 1};
        if (start) {
            speed = (Vector2){ball_speed() * GetRandomValue(-50, 50) / 100, -ball_speed()};
            state = PLAYING;
        }
        break;
    case PLAYING: {
        int steps = ceilf(ball_speed() * 1.3f * t / r);     // 1 度に半径より多く進めない（通り抜けないように）
        for (int i = 0; i < steps && blocks; i++)
            move_ball(t / steps);
        if (!blocks) {
            state = CLEARED;
            wait = 1.2f;
            play(3, "1;5;8;13;17;20;17;20;25;25;25");
        } else if (ball.y - r > H) {
            state = --lives ? LOST : OVER;
            wait = 0.8f;
            high = score > high ? score : high;
            play(3, "20;17;13;8;5;1");
        }
        break;
    }
    case LOST:
    case CLEARED:
        if ((wait -= t) <= 0)
            state == LOST ? (void)(state = READY) : new_level();
        break;
    case OVER:
        if (start)
            new_game();
    }
}

static void draw_center(const char *s, int size)
{
    DrawText(s, (W - MeasureText(s, size)) / 2, H * 0.6f, size, YELLOW);
}

static void draw(void)
{
    static const Color colors[ROWS] = {BLUE, RED, MAGENTA, GREEN, SKYBLUE, YELLOW};
    int size = bh * 0.9f;
    BeginDrawing();
    ClearBackground(BLACK);
    DrawText(TextFormat("SCORE %05d", score), 8, 2, size, RAYWHITE);
    DrawText(TextFormat("LEVEL %d", level), W * 0.3f, 2, size, RAYWHITE);
    DrawText(TextFormat("BALLS %d", lives), W * 0.52f, 2, size, RAYWHITE);
    DrawText(TextFormat("BEST %05d", high), W * 0.75f, 2, size, RAYWHITE);
    DrawRectangle(0, bh * 1.5f - 2, W, 2, GRAY);
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++)
            if (block[y][x])
                DrawRectangle(x * bw + 1, top + y * bh + 1, bw - 2, bh - 2, colors[y]);
    DrawRectangleRounded((Rectangle){bar_x, bar_y, bar_w, bh / 2}, 1, 4, RAYWHITE);
    if (state != CLEARED)
        DrawCircleV(ball, r, RAYWHITE);
    if (state == READY)
        draw_center(TextFormat("space or click: start   M: music %s", music ? "off" : "on"), size);
    if (state == CLEARED)
        draw_center("CLEAR!", size * 2);
    if (state == OVER)
        draw_center("GAME OVER   space or click: again   ESC: quit", size);
    EndDrawing();
}

int main(void)
{
    InitWindow(0, 0, "block");                      // 窓いっぱい
    SetTargetFPS(60);
    W = GetScreenWidth();
    H = GetScreenHeight();
    bw = W / COLS;
    bh = floorf(H / 25);
    top = bh * 3;
    bar_w = W / 6;
    bar_y = H - bh * 2.5f;
    r = H / 70;
    new_game();
    while (!WindowShouldClose()) {
        update(fminf(GetFrameTime(), 0.05f));
        draw();
    }
    CloseWindow();
}
