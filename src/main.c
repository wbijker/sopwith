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

enum { SCR_MENU, SCR_PLAY };
static int screen = SCR_MENU;
static bool paused;

/* The best score, kept in a small file: on a Mac in the user's Application Support folder (an
   app bundle must not be written into), elsewhere beside the program. */
static int best;
static const char *BestPath(void) {
#ifdef __APPLE__
    const char *home = getenv("HOME");
    if (home) {
        const char *dir = TextFormat("%s/Library/Application Support/Canvas Wings", home);
        if (DirectoryExists(dir) || MakeDirectory(dir) == 0) return TextFormat("%s/highscore.dat", dir);
    }
#endif
    return TextFormat("%shighscore.dat", GetApplicationDirectory());
}
static void LoadBest(void) {
    FILE *f = fopen(BestPath(), "r");
    if (!f) return;
    if (fscanf(f, "%d", &best) != 1) best = 0;
    fclose(f);
}
static void NoteScore(void) {
    if (game.score <= best) return;
    best = game.score;
    FILE *f = fopen(BestPath(), "w");
    if (!f) return;
    fprintf(f, "%d\n", best);
    fclose(f);
}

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
    const Plane *p = &game.pilots[0].plane;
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
    bool iconMode = argc > 2 && strcmp(argv[1], "--icon") == 0;    /* draw the app icon and quit */
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT | (iconMode ? FLAG_WINDOW_HIDDEN : 0));
    InitWindow(SCREEN_W, SCREEN_H, "Canvas Wings");
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);
    rlDisableBackfaceCulling();         /* shapes get mirrored when a plane flips over */

    if (iconMode) { render_icon(argv[2]); CloseWindow(); return 0; }
    if (!shot) sound_init();
    LoadBest();
    game_new(&game, 1);
    if (shot && shotFrames > 5) screen = SCR_PLAY;      /* five frames or fewer pictures the menu */
    int frame = 0;
    bool quit = false;
    while (!WindowShouldClose() && !quit) {
        float dt = GetFrameTime();
        if (dt > 0.05f) dt = 0.05f;

        if (IsKeyPressed(KEY_S)) sound_toggle();
        if (screen == SCR_MENU) {
            /* the menu sits over a slow pan along the landscape */
            game.time += dt;
            game.camX = (WORLD_W - SCREEN_W) * (0.5f - 0.5f * cosf(game.time * 0.05f));
            game.camY = 0;
            if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE)) { game_new(&game, 1); screen = SCR_PLAY; paused = false; }
            if (IsKeyPressed(KEY_ESCAPE)) quit = true;
        } else {
            if (IsKeyPressed(KEY_P) && game.state != ST_OVER) paused = !paused;
            if (IsKeyPressed(KEY_ESCAPE)) { NoteScore(); game_new(&game, 1); screen = SCR_MENU; }
            else if (game.state == ST_OVER) {
                NoteScore();
                if (IsKeyPressed(KEY_ENTER)) game_new(&game, 1);
            } else if (!paused) {
                Input in = ReadInput();
                if (shot) { dt = 1 / 60.0f; in = DemoInput(frame); }
                Input ins[MAX_PILOTS] = { in };
                game_update(&game, ins, dt);
                game_camera(&game, 0, dt);
            }
        }
        sound_frame(&game, 0, screen == SCR_PLAY && !paused && game.state != ST_OVER);
        game.sfx = 0;

        Camera2D cam = FitCamera();
        BeginDrawing();
        ClearBackground(BLACK);
        BeginMode2D(cam);
        render_world(&game);
        if (screen == SCR_MENU) render_menu(best);
        else {
            render_hud(&game, 0, best);
            if (game.state == ST_OVER) render_overlay("GAME OVER", TextFormat("score %d    Enter to fly again, Esc for the menu", game.score));
            else if (paused) render_overlay("PAUSED", "P to carry on, Esc for the menu");
        }
        if (!sound_on()) DrawText("SOUND OFF", SCREEN_W - 96, 14, 10, RAYWHITE);
        EndMode2D();
        DrawBars(cam);
        EndDrawing();
        if (shot && ++frame == shotFrames) { TakeScreenshot(shot); break; }
    }
    if (!shot) NoteScore();             /* the scripted demo's score is not a real one */
    sound_close();
    CloseWindow();
    return 0;
}
