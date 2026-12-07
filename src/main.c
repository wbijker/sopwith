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

enum { SCR_MENU, SCR_HOST, SCR_JOIN, SCR_WAIT, SCR_PLAY };
static int screen = SCR_MENU;
static bool paused;

/* A game is flown alone, or by several over the network: the host gathers the others, starts the
   game, runs it and flies the first plane; each guest sends its controls across and is shown what
   the host says happened. */
enum { SOLO, HOST, GUEST };
static int role = SOLO;
static Net *net;
static Input remote[MAX_PILOTS];        /* the guests' controls, as last heard by the host, each in its pilot's place */
static const char *notice = "";         /* why the last network game ended, shown on the menu */
static char typed[16];                  /* an address typed on the join screen */
static int joinSel;

static void Hangup(void) {
    net_close(net);
    net = NULL;
    role = SOLO;
}

static void ToMenu(const char *why) {
    Hangup();
    game_new(&game, 1);
    screen = SCR_MENU;
    paused = false;
    notice = why;
}

/* The best score and the choice of controls are kept in small files: on a Mac in the user's
   Application Support folder (an app bundle must not be written into), elsewhere beside the program. */
static int best;
static const char *DataPath(const char *name) {
#ifdef __APPLE__
    const char *home = getenv("HOME");
    if (home) {
        const char *dir = TextFormat("%s/Library/Application Support/Canvas Wings", home);
        if (DirectoryExists(dir) || MakeDirectory(dir) == 0) return TextFormat("%s/%s", dir, name);
    }
#endif
    return TextFormat("%s%s", GetApplicationDirectory(), name);
}
static const char *BestPath(void) { return DataPath("highscore.dat"); }

/* Two ways the nose keys can work, chosen on the menu with C and remembered. Easy: comma always
   turns the nose counter-clockwise and slash clockwise, whichever way up the plane is. Advanced:
   comma pulls the nose towards the top wing, as a stick does, so with the plane flipped over the
   two keys turn it the other way. Each player has their own choice: it only changes what their
   keys ask for. */
static bool advanced = true;
static void LoadControls(void) {
    FILE *f = fopen(DataPath("controls.dat"), "r");
    int v = 0;
    if (!f) return;
    if (fscanf(f, "%d", &v) == 1) advanced = v != 0;
    fclose(f);
}
static void SaveControls(void) {
    FILE *f = fopen(DataPath("controls.dat"), "w");
    if (!f) return;
    fprintf(f, "%d\n", advanced ? 1 : 0);
    fclose(f);
}
static void LoadBest(void) {
    FILE *f = fopen(BestPath(), "r");
    if (!f) return;
    if (fscanf(f, "%d", &best) != 1) best = 0;
    fclose(f);
}
static void NoteScore(void) {            /* only games flown alone count */
    if (game.numPilots != 1 || game.score <= best) return;
    best = game.score;
    FILE *f = fopen(BestPath(), "w");
    if (!f) return;
    fprintf(f, "%d\n", best);
    fclose(f);
}

/* comma and slash rotate the nose, X and Z work the throttle; the arrow keys do the same.
   `mine` is the player's own plane, for the advanced controls to know which way up it is. */
static Input ReadInput(const Plane *mine) {
    Input in = { 0 };
    in.pitch = ((IsKeyDown(KEY_COMMA) || IsKeyDown(KEY_LEFT)) ? 1 : 0) - ((IsKeyDown(KEY_SLASH) || IsKeyDown(KEY_RIGHT)) ? 1 : 0);
    if (advanced && mine->flipped) in.pitch = -in.pitch;
    in.throttle = ((IsKeyDown(KEY_X) || IsKeyDown(KEY_UP)) ? 1 : 0) - ((IsKeyDown(KEY_Z) || IsKeyDown(KEY_DOWN)) ? 1 : 0);
    in.flip = IsKeyPressed(KEY_PERIOD);
    in.fire = IsKeyDown(KEY_SPACE);
    in.bomb = IsKeyPressed(KEY_B);
    return in;
}

/* --shot flies a simple script so the picture has something in it: take off, hold a low
   height over the ground, and shoot and bomb along the way */
static Input DemoInput(int frame, int me) {
    Input in = { 0 };
    const Plane *p = &game.pilots[me].plane;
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
    /* --shot name.png [frames] saves a picture and quits; --host and --join <address> go straight
       to a network game's host and join screens without the menu */
    int shotFrames = 300;
    const char *shot = NULL, *joinTo = NULL;
    bool hostNow = false, netlog = false;       /* --netlog prints the network traffic once a second */
    double logAt = 0;
    unsigned long logSent = 0;
    int logStates = 0, logFrames = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--shot") == 0 && i + 1 < argc) {
            shot = argv[++i];
            if (i + 1 < argc && atoi(argv[i + 1]) > 0) shotFrames = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--host") == 0) hostNow = true;
        else if (strcmp(argv[i], "--netlog") == 0) netlog = true;
        else if (strcmp(argv[i], "--join") == 0 && i + 1 < argc) joinTo = argv[++i];
    }
    bool iconMode = argc > 2 && strcmp(argv[1], "--icon") == 0;    /* draw the app icon and quit */
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT | (iconMode ? FLAG_WINDOW_HIDDEN : 0));
    InitWindow(SCREEN_W, SCREEN_H, "Canvas Wings");
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);
    rlDisableBackfaceCulling();         /* shapes get mirrored when a plane flips over */

    if (iconMode) { render_icon(argv[2]); CloseWindow(); return 0; }
    if (!shot) screen_toggle();                  /* start full screen; F switches; pictures keep the 1280x720 window */
    if (!shot) sound_init();
    LoadBest();
    LoadControls();
    game_new(&game, 1);
    if (hostNow) { net = net_host(); screen = SCR_HOST; }
    else if (joinTo) {
        net = net_guest();
        screen = SCR_JOIN;
        snprintf(typed, sizeof typed, "%s", joinTo);
        if (net) net_join(net, typed);
    } else if (shot && shotFrames > 5) screen = SCR_PLAY;       /* five frames or fewer pictures the menu */
    int frame = 0;
    bool quit = false;
    while (!WindowShouldClose() && !quit) {
        float dt = GetFrameTime();
        if (dt > 0.05f) dt = 0.05f;

        if (IsKeyPressed(KEY_S)) sound_toggle();
        if (IsKeyPressed(KEY_F) && !shot) screen_toggle();
        screen_tend();
        char found[4][16], guests[MAX_PILOTS][16];
        int numFound = 0, numGuests = 0;
        const char *status = "";
        if (net) net_poll(net);

        if (screen != SCR_PLAY) {       /* menu and lobby sit over a slow pan along the landscape */
            game.time += dt;
            game.camX = (WORLD_W - SCREEN_W) * (0.5f - 0.5f * cosf(game.time * 0.05f));
            game.camY = 0;
        }
        if (screen == SCR_MENU) {
            if (IsKeyPressed(KEY_ONE) || IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE)) { game_new(&game, 1); screen = SCR_PLAY; notice = ""; }
            else if (IsKeyPressed(KEY_TWO)) { net = net_host(); screen = SCR_HOST; notice = ""; }
            else if (IsKeyPressed(KEY_THREE)) { net = net_guest(); screen = SCR_JOIN; notice = ""; typed[0] = 0; joinSel = 0; }
            else if (IsKeyPressed(KEY_C)) { advanced = !advanced; SaveControls(); }
            else if (IsKeyPressed(KEY_ESCAPE)) quit = true;
        } else if (screen == SCR_HOST) {
            if (IsKeyPressed(KEY_ESCAPE)) ToMenu("");
            else if (net) {                                     /* the others gather here until the host says go */
                numGuests = net_guest_ips(net, guests, MAX_PILOTS);
                if (numGuests > 0 && (IsKeyPressed(KEY_ENTER) || shot)) {
                    role = HOST;
                    memset(remote, 0, sizeof remote);
                    game_new(&game, net_start(net));
                    screen = SCR_PLAY;
                }
            }
        } else if (screen == SCR_JOIN) {
            numFound = net ? net_found(net, found, 4) : 0;
            if (joinSel >= numFound) joinSel = numFound ? numFound - 1 : 0;
            if (IsKeyPressed(KEY_DOWN) && joinSel < numFound - 1) joinSel++;
            if (IsKeyPressed(KEY_UP) && joinSel > 0) joinSel--;
            for (int c; (c = GetCharPressed()) != 0;)           /* an address is digits and dots */
                if (((c >= '0' && c <= '9') || c == '.') && strlen(typed) < 15) { int n = (int)strlen(typed); typed[n] = (char)c; typed[n + 1] = 0; }
            if (IsKeyPressed(KEY_BACKSPACE) && typed[0]) typed[strlen(typed) - 1] = 0;
            if (IsKeyPressed(KEY_ESCAPE)) ToMenu("");
            else if (net && net_ready(net)) screen = SCR_WAIT;
            else if (net && IsKeyPressed(KEY_ENTER) && !net_joining(net)) {
                const char *ip = typed[0] ? typed : numFound ? found[joinSel] : NULL;
                if (ip) net_join(net, ip);
            }
            if (net) status = net_joining(net) ? "connecting..." : net_failed(net) ? "no answer" : "";
        } else if (screen == SCR_WAIT) {                        /* in, and waiting for the host to start */
            if (net_dropped(net)) ToMenu("The host has left the game.");
            else if (IsKeyPressed(KEY_ESCAPE)) ToMenu("");
            else if (net_recv_state(net, &game)) {              /* the first state of play: the game is on */
                role = GUEST;
                game.camX = game.camY = 0;
                screen = SCR_PLAY;
            }
        } else if (role == GUEST) {
            /* the host flies the game: send the controls over, take what comes back, and fly on from
               there through the frames the host has yet to hear about */
            Input in = shot ? DemoInput(frame, net_me(net)) : ReadInput(&game.pilots[net_me(net)].plane);
            net_send_input(net, &in, dt);
            bool fresh = net_recv_state(net, &game);
            logStates += fresh;
            net_predict(net, &game, fresh);
            game_camera(&game, net_me(net), dt);
            if (net_dropped(net)) ToMenu("The host has left the game.");
            else if (IsKeyPressed(KEY_ESCAPE)) ToMenu("");
        } else {
            if (net) {                                          /* a guest has gone: carry on without them */
                for (int who; (who = net_lost(net)) > 0;) game_drop_pilot(&game, who);
                if (net_guests(net) == 0) Hangup();             /* all of them: carry on alone */
            }
            bool alone = game.numPilots == 1;
            Input ins[MAX_PILOTS] = { { 0 } };
            if (IsKeyPressed(KEY_P) && alone && game.state != ST_OVER) paused = !paused;
            if (IsKeyPressed(KEY_ESCAPE)) { NoteScore(); ToMenu(""); }
            else if (game.state == ST_OVER) {
                NoteScore();
                if (IsKeyPressed(KEY_ENTER)) { game_new(&game, net ? net_start(net) : 1); if (!net) role = SOLO; }
            } else if (!paused) {
                if (net) { net_recv_input(net, remote, dt); memcpy(ins, remote, sizeof ins); }
                ins[0] = ReadInput(&game.pilots[0].plane);
                if (shot) { dt = 1 / 60.0f; ins[0] = DemoInput(frame, 0); }
                game_update(&game, ins, dt);
                game_camera(&game, 0, dt);
            }
            if (net) net_send_state(net, &game, ins);           /* every frame, so the guests see a game over too */
        }
        logFrames++;
        if (netlog && net && GetTime() - logAt >= 1) {
            printf("%s: %d frames, %d states in, %lu bytes out, delay %d ms\n", role == GUEST ? "guest" : "host", logFrames, logStates, net_sent(net) - logSent, net_ping(net));
            fflush(stdout);
            logAt = GetTime();
            logSent = net_sent(net);
            logStates = logFrames = 0;
        }
        int me = role == GUEST && net ? net_me(net) : 0;
        sound_frame(&game, me, screen == SCR_PLAY && !paused && game.state != ST_OVER);
        game.sfx = 0;

        Camera2D cam = FitCamera();
        BeginDrawing();
        ClearBackground(BLACK);
        BeginMode2D(cam);
        render_world(&game);
        if (screen == SCR_MENU) render_menu(best, notice, advanced);
        else if (screen == SCR_HOST) render_host(net_local_ip(), net == NULL, guests, numGuests);
        else if (screen == SCR_WAIT) render_wait(net_me(net), net_pilots(net));
        else if (screen == SCR_JOIN) render_join(found, numFound, joinSel, typed, status);
        else {
            render_hud(&game, me, best);
            render_stats(GetFPS(), net ? net_ping(net) : -1);
            if (game.state == ST_OVER)
                render_overlay(game.won ? "VICTORY" : "GAME OVER", role == GUEST ? TextFormat("score %d    waiting for the host to start again, Esc to leave", game.score)
                                                          : TextFormat("score %d    Enter to fly again, Esc for the menu", game.score));
            else if (paused) render_overlay("PAUSED", "P to carry on, Esc for the menu");
        }
        if (!sound_on()) DrawText("SOUND OFF", SCREEN_W - 96, 14, 10, RAYWHITE);
        EndMode2D();
        DrawBars(cam);
        EndDrawing();
        if (shot && ++frame == shotFrames) { TakeScreenshot(shot); break; }
    }
    if (!shot) NoteScore();             /* the scripted demo's score is not a real one */
    net_close(net);
    sound_close();
    CloseWindow();
    return 0;
}
