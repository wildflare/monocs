// 回る立方体（run -lraylib cube.c）。3D もそのまま使える。矢印で見る向きを変え、+ - で近づく。ESC で終わる
#include "raylib.h"
#include <math.h>

int main(void)
{
    InitWindow(640, 400, "cube");
    SetTargetFPS(30);
    float angle = 0, height = 4, distance = 7;
    while (!WindowShouldClose()) {
        float t = GetFrameTime();
        angle += 0.6f * t;
        if (IsKeyDown(KEY_LEFT))
            angle -= 2.5f * t;
        if (IsKeyDown(KEY_RIGHT))
            angle += 2.5f * t;
        if (IsKeyDown(KEY_UP) && height < 10)
            height += 5 * t;
        if (IsKeyDown(KEY_DOWN) && height > 0.5f)
            height -= 5 * t;
        if (IsKeyDown(KEY_EQUAL) && distance > 3)
            distance -= 5 * t;
        if (IsKeyDown(KEY_MINUS) && distance < 20)
            distance += 5 * t;
        Camera3D camera = {
            .position = {sinf(angle) * distance, height, cosf(angle) * distance},
            .target = {0, 0.5f, 0}, .up = {0, 1, 0}, .fovy = 45, .projection = CAMERA_PERSPECTIVE,
        };

        BeginDrawing();
        ClearBackground(BLACK);
        BeginMode3D(camera);
        DrawGrid(10, 1);
        DrawCube((Vector3){0, 1, 0}, 2, 2, 2, MAROON);
        DrawCubeWires((Vector3){0, 1, 0}, 2, 2, 2, GOLD);
        DrawSphere((Vector3){2.5f, 0.6f, 1}, 0.6f, SKYBLUE);
        DrawCylinder((Vector3){-2.5f, 0, -1}, 0, 0.8f, 2, 16, LIME);
        EndMode3D();
        DrawText("arrows, + -", 10, 370, 20, GRAY);
        EndDrawing();
    }
    CloseWindow();
}
