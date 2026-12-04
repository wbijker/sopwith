#include "game.h"
#include "rlgl.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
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

/* comma and slash rotate the nose, X and Z work the throttle; the arrow keys do the same */
static Input ReadInput(void) {
    Input in = { 0 };
    in.pitch = ((IsKeyDown(KEY_COMMA) || IsKeyDown(KEY_LEFT)) ? 1 : 0) - ((IsKeyDown(KEY_SLASH) || IsKeyDown(KEY_RIGHT)) ? 1 : 0);
    in.throttle = ((IsKeyDown(KEY_X) || IsKeyDown(KEY_UP)) ? 1 : 0) - ((IsKeyDown(KEY_Z) || IsKeyDown(KEY_DOWN)) ? 1 : 0);
    in.flip = IsKeyPressed(KEY_PERIOD);
    in.fire = IsKeyDown(KEY_SPACE);
    in.bomb = IsKeyPressed(KEY_B);
    in.home = IsKeyPressed(KEY_H);
    return in;
}

/* --shot flies a simple script so the picture has something in it: take off, hold a low
   height over the ground, and shoot and bomb along the way */
static Input DemoInput(int frame) {
    Input in = { 0 };
    const Plane *p = &game.player;
    in.throttle = 1;
    if (p->grounded) { in.pitch = 1; return in; }
    float want = world_height(&game.world, p->x + 150) + 170;
    float des = atan2f(want - p->y, 220);
    in.pitch = clampf(angdiff(des, p->angle) * 4, -1, 1);
    in.fire = frame % 50 < 14;
    in.bomb = frame % 70 == 0;
    return in;
}

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--selftest") == 0) return selftest();
    int shotFrames = argc > 3 ? atoi(argv[3]) : 300;
    const char *shot = argc > 2 && strcmp(argv[1], "--shot") == 0 ? argv[2] : NULL;   /* save a picture and quit */
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
    InitWindow(SCREEN_W, SCREEN_H, "Canvas Wings");
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);
    rlDisableBackfaceCulling();         /* shapes get mirrored when a plane flips over */

    game_new(&game, false);
    int frame = 0;
    while (!WindowShouldClose()) {
        if (IsKeyPressed(KEY_ESCAPE)) break;
        float dt = GetFrameTime();
        if (dt > 0.05f) dt = 0.05f;
        Input in = ReadInput();
        if (shot) { dt = 1 / 60.0f; in = DemoInput(frame); }
        game_update(&game, in, dt);
        game.sfx = 0;
        if (game.state == ST_OVER && IsKeyPressed(KEY_ENTER)) game_new(&game, game.expert);
        Camera2D cam = FitCamera();
        BeginDrawing();
        ClearBackground(BLACK);
        BeginMode2D(cam);
        render_world(&game);
        render_hud(&game, 0);
        EndMode2D();
        DrawBars(cam);
        EndDrawing();
        if (shot && ++frame == shotFrames) { TakeScreenshot(shot); break; }
    }
    CloseWindow();
    return 0;
}
