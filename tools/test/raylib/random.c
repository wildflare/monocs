// 乱数で少しずつ描き変え、最後の絵を残す（random.c SEED FRAMES W H [photo|direct]）。端末に出ている絵と比べる
#include "raylib.h"
#include <stdlib.h>
#include "scribble.h"

int main(int argc, char **argv)
{
    int seed = atoi(argv[1]), frames = atoi(argv[2]), w = atoi(argv[3]), h = atoi(argv[4]);
    InitWindow(w, h, "random");
    w = GetScreenWidth(), h = GetScreenHeight();
    SetTargetFPS(60);
    SetRandomSeed(seed);
    RenderTexture2D paper = LoadRenderTexture(w, h);
    BeginTextureMode(paper);
    ClearBackground(BLACK);
    bool direct = argc > 5 && argv[5][0] == 'd';      // 画面に直接描く
    if (argc > 5 && !direct)
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                DrawPixel(x, y, (Color){x * 255 / w, y * 255 / h, (x + y) * 2 & 255, 255});
    EndTextureMode();
#define R(a, b) GetRandomValue(a, b)
    for (int i = 0; !WindowShouldClose(); i++) {
        if (i < frames && !direct) {
            BeginTextureMode(paper);
            for (int n = R(0, 4); n > 0; n--) {
                Color c = {R(0, 5) * 51, R(0, 5) * 51, R(0, 5) * 51, 255};
                switch (R(0, 4)) {
                case 0: DrawRectangle(R(-20, w), R(-20, h), R(1, 90), R(1, 60), c); break;
                case 1: DrawCircle(R(0, w), R(0, h), R(1, 50), c); break;
                case 2: DrawLine(R(0, w), R(0, h), R(0, w), R(0, h), c); break;
                case 3: DrawPixel(R(0, w - 1), R(0, h - 1), c); break;
                case 4: DrawText("word", R(0, w), R(0, h), R(10, 50), c); break;
                }
            }
            EndTextureMode();
        }
        BeginDrawing();
        if (direct && i <= frames)
            scribble(w, h);
        if (!direct)
            ClearBackground(BLACK);
        if (!direct)
            DrawTextureRec(paper.texture, (Rectangle){0, 0, w, -h}, (Vector2){0, 0}, WHITE);
        if (i == frames) {
            BeginMode2D((Camera2D){.zoom = 1});
            EndMode2D();
            Image a = LoadImageFromScreen();
            SaveFileData("last.raw", a.data, w * h * 4);
            UnloadImage(a);
        }
        EndDrawing();
    }
    CloseWindow();
}
