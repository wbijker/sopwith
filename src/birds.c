#include "game.h"
#include <math.h>

/* ---------- birds ----------
   Flocks of birds beat up and down their own stretch of the enemy's country, low enough to be in
   the way of a bombing run. Fly into one and it goes through the engine: each strike costs power
   and the third stops it, until the ground crew have had the plane back. They can be shot.
   Where a bird is follows from the time alone, so all the game has to keep is which are left. */

static int Flocks(const Game *g) {      /* two to begin with, more as the rounds go on */
    int n = 2 + g->round / 2;
    return n > MAX_FLOCKS ? MAX_FLOCKS : n;
}

int bird_count(const Game *g) { return Flocks(g) * FLOCK; }

void bird_at(const Game *g, int i, float *x, float *y, float *dir) {
    const World *w = &g->world;
    int f = i / FLOCK, m = i % FLOCK, n = Flocks(g);
    const float span = 1500, speed = 46;
    float start = 2500 + f * (WORLD_W - 2700 - span) / (n > 1 ? n - 1 : 1);     /* clear of the circuit round the home airfield */
    float along = fmodf(g->time * speed + f * 730 + g->round * 310, 2 * span);
    float d = along < span ? 1 : -1;
    float cx = start + (along < span ? along : 2 * span - along);
    /* over the highest ground near by, so a flock clears a ridge instead of meeting it */
    float ground = fmaxf(world_height(w, cx), fmaxf(world_height(w, cx - 170), world_height(w, cx + 170)));
    float cy = ground + 110 + 55 * ((f * 7 + g->round * 3) % 4) + 18 * sinf(g->time * 0.4f + f * 2);
    int rank = (m + 1) / 2;                                     /* a V behind the leader */
    *x = cx - d * rank * 13;
    *y = cy + (m % 2 ? 1 : -1) * rank * 7 + 2.5f * sinf(g->time * 7 + i);
    *dir = d;
}

void birds_update(Game *g) {
    int n = bird_count(g);
    for (int i = 0; i < n; i++) {
        if (!(g->birds & (1u << i))) continue;
        float x, y, dir;
        bool gone = false;
        bird_at(g, i, &x, &y, &dir);
        for (int k = 0; k < MAX_PILOTS && !gone; k++) {
            Pilot *pl = &g->pilots[k];
            if (!pl->active || !pl->plane.alive || pl->plane.grounded || hypotf(pl->plane.x - x, pl->plane.y - y) > 15) continue;
            game_engine_hit(g, pl);
            gone = true;
        }
        for (int k = 0; k < MAX_BULLETS && !gone; k++) {
            Bullet *b = &g->bullets[k];
            if (!b->live || hypotf(b->x - x, b->y - y) > 9) continue;
            b->live = false;
            gone = true;
        }
        if (!gone) continue;
        g->birds &= ~(1u << i);
        for (int k = 0; k < 6; k++)
            game_emit(g, P_FEATHER, x, y, dir * 30 + (game_rnd(g) * 2 - 1) * 60, (game_rnd(g) * 2 - 1) * 60, 0.9f + game_rnd(g) * 0.8f, 2);
    }
}
