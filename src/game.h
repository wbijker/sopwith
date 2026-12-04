#ifndef GAME_H
#define GAME_H

#include "raylib.h"
#include <stdbool.h>

/* Everything is laid out for a 1280x720 picture and scaled to fit the window. */
#define SCREEN_W 1280
#define SCREEN_H 720
#define HUD_H    110                    /* gauges and mini-map strip along the bottom */
#define VIEW_H   (SCREEN_H - HUD_H)     /* the part of the picture that shows the world */

/* ---------- the world ----------
   World units are pixels; x runs left to right, y is height above sea level (up is positive). */
#define WORLD_W      9600.0f
#define CEILING      1000.0f            /* the air gets too thin to fly much above this */
#define TERRAIN_STEP 8
#define TERRAIN_N    (9600 / TERRAIN_STEP + 1)

typedef struct {
    float h[TERRAIN_N];                 /* ground height every TERRAIN_STEP units */
    float homeX, homeY, stripHalf;      /* the home airstrip: centre, level, half its length */
} World;

void  world_init(World *w);
float world_height(const World *w, float x);

/* ---------- planes ---------- */
#define V_MAX  270.0f                   /* level speed at full throttle */
#define WHEEL  15.0f                    /* how far the wheels hang below a plane's centre */

typedef struct {
    float x, y;
    float angle;                        /* heading in radians, 0 = flying right, counter-clockwise positive */
    float speed, throttle;              /* throttle is 0..1 */
    bool  flipped;                      /* rolled over; facing left a plane must be flipped to be wheels-down */
    bool  grounded, stalled, alive, isEnemy;
    int   hp;
    float fireCd, bombCd, respawn, propPhase;
} Plane;

typedef struct { float pitch, throttle; bool flip; } PlaneCtl;     /* pitch +1 = counter-clockwise */
enum { EV_NONE, EV_CRASH, EV_LAND };

float clampf(float v, float lo, float hi);
float angdiff(float to, float from);
bool  plane_upright(const Plane *p);
int   plane_step(Plane *p, const World *w, PlaneCtl c, bool engine, float dt);

/* What the player is asking for this frame. */
typedef struct {
    float pitch, throttle;              /* held: -1..1 */
    bool  flip, bomb, home;             /* pressed this frame */
    bool  fire;                         /* held */
} Input;

/* ---------- the game ---------- */
typedef struct {
    World world;
    Plane player;
    bool  expert;
    float camX, camY;                   /* world position of the view's bottom-left corner */
    float time;
} Game;

void game_new(Game *g, bool expert);
void game_update(Game *g, Input in, float dt);

/* ---------- drawing ---------- */
void render_world(const Game *g);

#endif
