// 届いたキー・マウスを input.txt に書く
#include "raylib.h"
#include <stdio.h>

int main(void)
{
    SetConfigFlags(FLAG_WINDOW_RESIZABLE);
    InitWindow(400, 300, "input");
    SetExitKey(KEY_F10);
    SetTargetFPS(60);
    FILE *f = fopen("input.txt", "w");
    while (!WindowShouldClose()) {
        BeginDrawing();
        ClearBackground(BLACK);
        DrawRectangle(0, 0, 50, 50, RED);
        EndDrawing();
        for (int k; (k = GetKeyPressed());)
            fprintf(f, "key %d\n", k);
        for (int c; (c = GetCharPressed());)
            fprintf(f, "char %d\n", c);
        for (int k = 1; k < 400; k++) {
            if (IsKeyPressedRepeat(k))
                fprintf(f, "repeat %d\n", k);
            if (IsKeyReleased(k))
                fprintf(f, "released %d\n", k);
        }
        for (int b = 0; b < 3; b++) {
            if (IsMouseButtonPressed(b))
                fprintf(f, "down %d %d,%d\n", b, GetMouseX(), GetMouseY());
            if (IsMouseButtonReleased(b))
                fprintf(f, "up %d %d,%d\n", b, GetMouseX(), GetMouseY());
        }
        if (GetMouseWheelMove() != 0)
            fprintf(f, "wheel %g\n", GetMouseWheelMove());
        if (IsGestureDetected(GESTURE_TAP))
            fprintf(f, "tap\n");
        if (IsWindowResized())
            fprintf(f, "size %dx%d\n", GetScreenWidth(), GetScreenHeight());
        fflush(f);
    }
    fclose(f);
    CloseWindow();
}
