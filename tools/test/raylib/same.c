// いろいろ描いて、描けた絵を scenes.raw（RGBA）、大きさと指紋を OUT に残す（same.c OUT）。無改造の raylib と、パッチを当てたものとで比べる。Monocs でも動かす
#include "raylib.h"
#include <stdio.h>

#include "scribble.h"

static FILE *out, *raw;

static void keep_image(const char *name, Image a)
{
    unsigned sum = 2166136261u;
    for (int i = 0; i < a.width * a.height * 4; i++)
        sum = (sum ^ ((unsigned char *)a.data)[i]) * 16777619u;
    fprintf(out, "%s %dx%d %08x\n", name, a.width, a.height, sum);
    fwrite(a.data, 4, a.width * a.height, raw);
    UnloadImage(a);
}

static Image screen(void)
{
    Image a = LoadImageFromScreen();
#ifdef UPSIDE_DOWN                      // 無改造の raylib は、CPU で描くとき上下が逆の絵を返す
    ImageFlipVertical(&a);
#endif
    return a;
}

static void keep(const char *name) { keep_image(name, screen()); }

int main(int argc, char **argv)
{
    out = fopen(argc > 1 ? argv[1] : "same.txt", "w");
    raw = fopen("scenes.raw", "wb");
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(320, 240, "same");
    Image im = GenImageChecked(32, 32, 8, 8, RED, (Color){0, 200, 255, 120});
    Texture2D tex = LoadTextureFromImage(im);
#define SCENE(name, ...) do { BeginDrawing(); ClearBackground(DARKGREEN); __VA_ARGS__; EndDrawing(); BeginDrawing(); ClearBackground(DARKGREEN); __VA_ARGS__; rlFlush(); keep(name); EndDrawing(); } while (0)
#define rlFlush() BeginMode2D((Camera2D){.zoom = 1}); EndMode2D()
    SCENE("shapes", for (int i = 0; i < 9; i++) {
        DrawRectangle(i * 35 - 10, i * 20 - 5, 30, 17, (Color){i * 28, 255 - i * 20, 90, 255});
        DrawRectangle(i * 35, 120, 40, 20, Fade(YELLOW, i / 8.0f));
        DrawRectangleRec((Rectangle){i * 33.3f, 200.5f, 20.7f, 9.4f}, SKYBLUE);
        DrawCircle(i * 40, 170, i * 3 + 1, Fade(PINK, 0.8f));
    } DrawRectangle(300, 220, 100, 100, WHITE); DrawRectangle(-50, -50, 60, 60, GOLD));
    SCENE("lines", for (int i = 0; i < 20; i++) DrawLine(0, i * 12, 319, 239 - i * 12, RED); DrawLineEx((Vector2){10, 10}, (Vector2){300, 100}, 7, BLUE);
        DrawRectangleLines(20, 20, 100, 60, WHITE); DrawRectangleLinesEx((Rectangle){150, 30, 90, 50}, 4, GOLD); DrawCircleLines(200, 170, 40, LIME));
    SCENE("round", DrawRectangleRounded((Rectangle){20, 20, 120, 60}, 0.5f, 6, RED); DrawEllipse(230, 60, 60, 30, BLUE); DrawRing((Vector2){80, 160}, 20, 45, 30, 300, 24, GOLD);
        DrawPoly((Vector2){230, 170}, 5, 50, 20, PURPLE); DrawTriangle((Vector2){160, 100}, (Vector2){130, 150}, (Vector2){190, 150}, WHITE));
    SCENE("gradient", DrawRectangleGradientV(0, 0, 160, 120, RED, BLUE); DrawRectangleGradientH(160, 0, 160, 120, BLACK, WHITE); DrawCircleGradient((Vector2){160, 180}, 55, YELLOW, BLANK));
    SCENE("text", DrawText("Hello, raylib! 0123456789", 5, 5, 10, WHITE); DrawText("The quick brown fox", 5, 30, 20, GOLD); DrawText("size 33\ntwo lines", 5, 70, 33, Fade(RED, 0.6f));
        DrawTextEx(GetFontDefault(), "float", (Vector2){5.5f, 180.25f}, 41.5f, 3, SKYBLUE));
    SCENE("texture", DrawTexture(tex, 10, 10, WHITE); DrawTextureEx(tex, (Vector2){80, 20}, 0, 3, GOLD); DrawTextureEx(tex, (Vector2){250, 40}, 30, 2, WHITE);
        DrawTexturePro(tex, (Rectangle){8, 8, -16, 16}, (Rectangle){30, 140, 80, 60}, (Vector2){0, 0}, 0, Fade(WHITE, 0.5f)));
    SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
    SCENE("bilinear", DrawTextureEx(tex, (Vector2){20, 20}, 0, 5, WHITE));
    SCENE("blend", BeginBlendMode(BLEND_ADDITIVE); for (int i = 0; i < 5; i++) DrawRectangle(40 + i * 30, 40 + i * 10, 80, 80, (Color){60, 30, 90, 255}); EndBlendMode();
        BeginBlendMode(BLEND_MULTIPLIED); DrawRectangle(20, 100, 280, 50, GRAY); EndBlendMode());
    SCENE("camera", BeginMode2D((Camera2D){{160, 120}, {50, 50}, 25, 1.7f}); DrawRectangle(0, 0, 100, 100, RED); DrawCircle(50, 50, 30, GOLD); DrawText("turn", 20, 40, 20, BLACK); EndMode2D());
    SCENE("scissor", BeginScissorMode(50, 40, 120, 90); ClearBackground(MAROON); DrawRectangle(0, 0, 320, 100, WHITE); DrawCircle(160, 100, 50, BLUE); EndScissorMode());
    RenderTexture2D rt = LoadRenderTexture(100, 80);
    BeginTextureMode(rt); ClearBackground(BLANK); DrawRectangle(10, 10, 50, 40, ORANGE); DrawCircle(60, 50, 25, Fade(BLUE, 0.5f)); EndTextureMode();
    SCENE("target", DrawTextureRec(rt.texture, (Rectangle){0, 0, 100, -80}, (Vector2){30, 30}, WHITE); DrawTextureEx(rt.texture, (Vector2){150, 60}, 0, 1.5f, WHITE));
    keep_image("texture to image", LoadImageFromTexture(rt.texture));
    Camera3D cam = {{5, 4, 6}, {0, 0.5f, 0}, {0, 1, 0}, 45, CAMERA_PERSPECTIVE};
    SCENE("three", BeginMode3D(cam); DrawGrid(8, 1); DrawCube((Vector3){0, 1, 0}, 2, 2, 2, RED); DrawCubeWires((Vector3){0, 1, 0}, 2, 2, 2, WHITE); DrawSphere((Vector3){2, 0.5f, 1}, 0.8f, SKYBLUE);
        DrawPlane((Vector3){-2, 0, 0}, (Vector2){2, 2}, LIME); EndMode3D(); DrawText("3D", 5, 5, 20, WHITE));
    SetRandomSeed(5);
    unsigned sum = 2166136261u;             // 何コマも続けて（前のコマの消し残しがないか）
    for (int i = 0; i < 400; i++) {
        BeginDrawing();
        scribble(320, 240);
        rlFlush();
        Image a = screen();
        for (int k = 0; k < 320 * 240; k++)
            sum = (sum ^ (((unsigned *)a.data)[k] & 0xFFFFFF)) * 16777619u;
        if (i % 100 == 99)
            keep("frames");
        UnloadImage(a);
        EndDrawing();
    }
    fprintf(out, "all frames 0x0 %08x\n", sum);
    CloseWindow();
    fclose(out);
    fclose(raw);
}
