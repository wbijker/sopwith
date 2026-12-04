#include "game.h"
#include "rlgl.h"
#include <stdio.h>
#include <string.h>

/* The picture is drawn in 1280x720 units and scaled to fit the window, with bars on the spare sides. */
static Camera2D FitCamera(void) {
    float sx = GetScreenWidth() / (float)SCREEN_W, sy = GetScreenHeight() / (float)SCREEN_H;
    float s = sx < sy ? sx : sy;
    Camera2D cam = { 0 };
    cam.zoom = s;
    cam.offset = (Vector2){ (GetScreenWidth() - SCREEN_W * s) * 0.5f, (GetScreenHeight() - SCREEN_H * s) * 0.5f };
    return cam;
}

static void DrawBars(Camera2D cam) {
    int w = GetScreenWidth(), h = GetScreenHeight();
    int ox = (int)cam.offset.x, oy = (int)cam.offset.y;
    if (ox > 0) { DrawRectangle(0, 0, ox, h, BLACK); DrawRectangle(w - ox - 1, 0, ox + 1, h, BLACK); }
    if (oy > 0) { DrawRectangle(0, 0, w, oy, BLACK); DrawRectangle(0, h - oy - 1, w, oy + 1, BLACK); }
}

int main(int argc, char **argv) {
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
    InitWindow(SCREEN_W, SCREEN_H, "Canvas Wings");
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);
    rlDisableBackfaceCulling();         /* shapes get mirrored when a plane flips over */

    while (!WindowShouldClose()) {
        if (IsKeyPressed(KEY_ESCAPE)) break;
        Camera2D cam = FitCamera();
        BeginDrawing();
        ClearBackground(BLACK);
        BeginMode2D(cam);
        DrawRectangle(0, 0, SCREEN_W, SCREEN_H, (Color){ 28, 38, 66, 255 });
        DrawText("CANVAS WINGS", 80, 80, 60, RAYWHITE);
        EndMode2D();
        DrawBars(cam);
        EndDrawing();
    }
    CloseWindow();
    return 0;
}
