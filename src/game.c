#include "game.h"
#include <math.h>
#include <string.h>

/* Put the player's plane back on the runway, engine idling, facing the enemy. */
static void ResetPlayer(Game *g) {
    Plane *p = &g->player;
    memset(p, 0, sizeof *p);
    p->alive = true;
    p->grounded = true;
    p->x = g->world.homeX - g->world.stripHalf + 60;
    p->y = g->world.homeY + WHEEL;
}

void game_new(Game *g, bool expert) {
    memset(g, 0, sizeof *g);
    world_init(&g->world);
    g->expert = expert;
    ResetPlayer(g);
    g->camX = 0;
    g->camY = 0;
}

static void FollowCamera(Game *g, float dt) {
    const Plane *p = &g->player;
    float tx = p->x - SCREEN_W * 0.5f + cosf(p->angle) * p->speed * 0.7f;   /* look ahead of the nose */
    float ty = p->y - VIEW_H * 0.45f;
    float k = clampf(4 * dt, 0, 1);
    g->camX += (tx - g->camX) * k;
    g->camY += (ty - g->camY) * k;
    g->camX = clampf(g->camX, 0, WORLD_W - SCREEN_W);
    g->camY = clampf(g->camY, 0, CEILING + 120 - VIEW_H);
}

void game_update(Game *g, Input in, float dt) {
    g->time += dt;
    Plane *p = &g->player;
    if (p->alive) {
        PlaneCtl c = { in.pitch, in.throttle, in.flip };
        if (plane_step(p, &g->world, c, true, dt) == EV_CRASH) ResetPlayer(g);
    }
    FollowCamera(g, dt);
}
