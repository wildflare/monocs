// ブロックくずし（run -lraylib bricks.c）。矢印かマウスで動かし、スペースかクリックで始める。ESC で終わる
#include "raylib.h"

#define W 640
#define H 400
#define COLS 10
#define ROWS 5

static bool brick[ROWS][COLS];
static int left, lives = 3, score;
static float paddle = W / 2;
static Vector2 ball, speed;
static bool moving;

static void new_wall(void)
{
    left = ROWS * COLS;
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++)
            brick[y][x] = true;
}

static Rectangle brick_rec(int x, int y) { return (Rectangle){x * 64 + 2, y * 22 + 42, 60, 18}; }

static void hit_bricks(void)
{
    for (int y = 0; y < ROWS; y++) {
        for (int x = 0; x < COLS; x++) {
            Rectangle r = brick_rec(x, y);
            if (!brick[y][x] || !CheckCollisionCircleRec(ball, 6, r))
                continue;
            brick[y][x] = false;
            score += (ROWS - y) * 10;
            if (ball.x < r.x || ball.x > r.x + r.width)
                speed.x = -speed.x;
            else
                speed.y = -speed.y;
            if (--left == 0) {
                new_wall();
                moving = false;
            }
            return;
        }
    }
}

static void update(float t)
{
    if (IsKeyDown(KEY_LEFT))
        paddle -= 500 * t;
    if (IsKeyDown(KEY_RIGHT))
        paddle += 500 * t;
    if (GetMouseDelta().x != 0)
        paddle = GetMouseX();
    paddle = paddle < 45 ? 45 : paddle > W - 45 ? W - 45 : paddle;

    bool start = IsKeyPressed(KEY_SPACE) || IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
    if (!moving) {
        ball = (Vector2){paddle, H - 32};
        if (start && lives == 0) {
            lives = 3;
            score = 0;
            new_wall();
        } else if (start) {
            moving = true;
            speed = (Vector2){GetRandomValue(-120, 120), -260};
        }
        return;
    }
    ball.x += speed.x * t;
    ball.y += speed.y * t;
    if ((ball.x < 6 && speed.x < 0) || (ball.x > W - 6 && speed.x > 0))
        speed.x = -speed.x;
    if (ball.y < 36 && speed.y < 0)
        speed.y = -speed.y;
    if (speed.y > 0 && CheckCollisionCircleRec(ball, 6, (Rectangle){paddle - 45, H - 24, 90, 10})) {
        speed.y = -speed.y * 1.02f;
        speed.x = (ball.x - paddle) * 6;            // 当たった場所で、返る向きが変わる
    }
    if (ball.y > H) {
        moving = false;
        lives--;
    }
    hit_bricks();
}

int main(void)
{
    static const Color colors[ROWS] = {RED, ORANGE, GOLD, GREEN, SKYBLUE};
    InitWindow(W, H, "bricks");
    SetTargetFPS(60);
    new_wall();
    while (!WindowShouldClose()) {
        update(GetFrameTime());

        BeginDrawing();
        ClearBackground(BLACK);
        DrawText(TextFormat("SCORE %d", score), 10, 6, 20, RAYWHITE);
        DrawText(TextFormat("BALLS %d", lives), W - 110, 6, 20, RAYWHITE);
        DrawLine(0, 30, W, 30, DARKGRAY);
        for (int y = 0; y < ROWS; y++)
            for (int x = 0; x < COLS; x++)
                if (brick[y][x])
                    DrawRectangleRec(brick_rec(x, y), colors[y]);
        DrawRectangleRounded((Rectangle){paddle - 45, H - 24, 90, 10}, 1, 4, RAYWHITE);
        DrawCircleV(ball, 6, YELLOW);
        const char *s = lives == 0 ? "GAME OVER   space: again" : "space: start";
        if (!moving)
            DrawText(s, (W - MeasureText(s, 20)) / 2, 230, 20, GRAY);
        EndDrawing();
    }
    CloseWindow();
}
