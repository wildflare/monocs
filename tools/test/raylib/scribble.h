// 1 コマ分を乱数で描く（same.c・random.c）。消してから少しだけ描く。色を変える・一部だけ消す・消さないこともある
static void scribble(int w, int h)
{
#define R(a, b) GetRandomValue(a, b)
    static Color back = {20, 40, 60, 255};
    Color c = {R(0, 5) * 51, R(0, 5) * 51, R(0, 5) * 51, R(0, 3) ? 255 : 120};
    if (R(0, 9) == 0)
        back = (Color){R(0, 5) * 51, R(0, 5) * 51, 60, 255};
    if (R(0, 9))
        ClearBackground(back);
    if (R(0, 9) == 0) {
        BeginScissorMode(R(-20, w), R(-20, h), R(1, 200), R(1, 100));
        ClearBackground(c);
        DrawCircle(w / 2, h / 2, 90, RED);
        EndScissorMode();
    }
    for (int n = R(0, 4); n > 0; n--) {
        c.r = R(0, 5) * 51;
        switch (R(0, 7)) {
        case 0: DrawRectangle(R(-20, w), R(-20, h), R(1, 90), R(1, 60), c); break;
        case 1: DrawCircle(R(0, w), R(0, h), R(1, 50), c); break;
        case 2: DrawLine(R(0, w), R(0, h), R(0, w), R(0, h), c); break;
        case 3: DrawPixel(R(0, w - 1), R(0, h - 1), c); break;
        case 4: DrawText("word 12", R(-20, w), R(-10, h), R(10, 50), c); break;
        case 5: DrawTriangle((Vector2){R(0, w), 0}, (Vector2){0, R(0, h)}, (Vector2){R(1, w), h}, c); break;
        case 6: DrawLineEx((Vector2){R(0, w), R(0, h)}, (Vector2){R(0, w), R(0, h)}, R(1, 9), c); break;
        case 7:
            BeginMode3D((Camera3D){{R(3, 8), 4, 6}, {0, 0, 0}, {0, 1, 0}, 45, CAMERA_PERSPECTIVE});
            DrawCube((Vector3){R(-2, 2), 0, 0}, 1, 2, 1, c);
            DrawSphere((Vector3){0, 0, R(-1, 1)}, 0.8f, SKYBLUE);
            DrawCubeWires((Vector3){0, 0, 0}, 3, 1, 1, WHITE);
            EndMode3D();
            break;
        }
    }
#undef R
}
