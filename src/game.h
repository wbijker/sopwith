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

typedef struct {
    World world;
    float camX, camY;                   /* world position of the view's bottom-left corner */
    float time;
} Game;

/* ---------- drawing ---------- */
void render_world(const Game *g);

#endif
