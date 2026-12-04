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

static Game game;

int main(int argc, char **argv) {
    const char *shot = argc > 2 && strcmp(argv[1], "--shot") == 0 ? argv[2] : NULL;   /* save a picture and quit */
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
    InitWindow(SCREEN_W, SCREEN_H, "Canvas Wings");
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);
    rlDisableBackfaceCulling();         /* shapes get mirrored when a plane flips over */

    world_init(&game.world);
    int frame = 0;
    while (!WindowShouldClose()) {
        if (IsKeyPressed(KEY_ESCAPE)) break;
        float dt = GetFrameTime();
        if (dt > 0.05f) dt = 0.05f;
        game.time += dt;
        /* for now the arrow keys just slide the view over the landscape */
        game.camX += ((IsKeyDown(KEY_RIGHT) ? 1 : 0) - (IsKeyDown(KEY_LEFT) ? 1 : 0)) * 900 * dt;
        game.camY += ((IsKeyDown(KEY_UP) ? 1 : 0) - (IsKeyDown(KEY_DOWN) ? 1 : 0)) * 500 * dt;
        if (game.camX < 0) game.camX = 0;
        if (game.camX > WORLD_W - SCREEN_W) game.camX = WORLD_W - SCREEN_W;
        if (game.camY < 0) game.camY = 0;
        if (game.camY > CEILING + 80 - VIEW_H) game.camY = CEILING + 80 - VIEW_H;
        Camera2D cam = FitCamera();
        BeginDrawing();
        ClearBackground(BLACK);
        BeginMode2D(cam);
        render_world(&game);
        DrawRectangle(0, VIEW_H, SCREEN_W, HUD_H, (Color){ 30, 32, 40, 255 });
        EndMode2D();
        DrawBars(cam);
        EndDrawing();
        if (shot && ++frame == 5) { TakeScreenshot(shot); break; }
    }
    CloseWindow();
    return 0;
}
