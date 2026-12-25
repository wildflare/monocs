// お絵かき（run -lraylib paint.c）。左ボタンで描く、右ボタンで消す、ホイールで太さ、数字で色、S で paint.png に。ESC で終わる
#include "raylib.h"

int main(void)
{
    static const Color colors[] = {BLACK, RED, ORANGE, GOLD, GREEN, SKYBLUE, BLUE, PURPLE, BROWN};
    enum { N = sizeof(colors) / sizeof(colors[0]) };
    InitWindow(640, 400, "paint");
    SetTargetFPS(30);
    RenderTexture2D paper = LoadRenderTexture(640, 400);    // 描いたものを残しておく紙
    BeginTextureMode(paper);
    ClearBackground(RAYWHITE);
    EndTextureMode();
    int color = 0;
    float size = 6;
    Vector2 p = {0};
    while (!WindowShouldClose()) {
        Vector2 before = p;
        p = GetMousePosition();
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT))
            before = p;
        size += GetMouseWheelMove();
        size = size < 1 ? 1 : size > 40 ? 40 : size;
        for (int i = 0; i < N; i++)
            if (IsKeyPressed(KEY_ONE + i) || (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && CheckCollisionPointRec(p, (Rectangle){i * 30, 0, 30, 24})))
                color = i;
        bool erase = IsMouseButtonDown(MOUSE_BUTTON_RIGHT);
        if ((erase || IsMouseButtonDown(MOUSE_BUTTON_LEFT)) && p.y > 24) {
            BeginTextureMode(paper);
            DrawLineEx(before, p, size * 2, erase ? RAYWHITE : colors[color]);
            DrawCircleV(p, size, erase ? RAYWHITE : colors[color]);
            EndTextureMode();
        }
        if (IsKeyPressed(KEY_S)) {
            Image image = LoadImageFromTexture(paper.texture);
            ImageFlipVertical(&image);                      // 紙の絵は上下が逆に入っている
            ExportImage(image, "paint.png");
            UnloadImage(image);
        }

        BeginDrawing();
        DrawTextureRec(paper.texture, (Rectangle){0, 0, 640, -400}, (Vector2){0, 0}, WHITE);
        for (int i = 0; i < N; i++)
            DrawRectangle(i * 30, 0, 30, 24, colors[i]);
        DrawRectangleLinesEx((Rectangle){color * 30, 0, 30, 24}, 3, WHITE);
        DrawText("1-9 color   wheel size   S save", 290, 3, 20, GRAY);
        DrawCircleLinesV(p, size, GRAY);
        EndDrawing();
    }
    UnloadRenderTexture(paper);
    CloseWindow();
}
