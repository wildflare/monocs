// raylib の最初の 1 本（run -lraylib hello.c）。Sixel の出る端末で。ESC で終わる
#include "raylib.h"

int main(void)
{
    InitWindow(640, 400, "hello");
    SetTargetFPS(30);
    Vector2 ball = {320, 200}, speed = {180, 140};
    while (!WindowShouldClose()) {
        float t = GetFrameTime();
        ball.x += speed.x * t;
        ball.y += speed.y * t;
        if ((ball.x < 20 && speed.x < 0) || (ball.x > 620 && speed.x > 0))
            speed.x = -speed.x;
        if ((ball.y < 20 && speed.y < 0) || (ball.y > 380 && speed.y > 0))
            speed.y = -speed.y;

        BeginDrawing();
        ClearBackground(DARKBLUE);
        DrawText("Hello, Monocs!", 150, 170, 48, RAYWHITE);
        DrawCircleV(ball, 20, GOLD);
        DrawFPS(10, 10);
        EndDrawing();
    }
    CloseWindow();
}
