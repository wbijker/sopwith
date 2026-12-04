#include "game.h"
#include <math.h>

/*                              hut  depot factory tank */
const float targetW[T_KINDS]     = { 50,  52,  84,  40 };
const float targetH[T_KINDS]     = { 28,  24,  44,  18 };
const int   targetHp[T_KINDS]    = {  6,   4,  14,   8 };
const int   targetScore[T_KINDS] = { 100, 150, 300, 200 };

static float Bump(float x, float centre, float width) {
    float d = (x - centre) / width;
    return expf(-d * d);
}

/* Level the ground around cx, easing back into the natural slope over `blend` units either side. */
static void Flatten(World *w, float cx, float half, float blend, float level) {
    for (int i = 0; i < TERRAIN_N; i++) {
        float d = fabsf(i * TERRAIN_STEP - cx);
        if (d < half) w->h[i] = level;
        else if (d < half + blend) {
            float t = (d - half) / blend, s = t * t * (3 - 2 * t);
            w->h[i] = level * (1 - s) + w->h[i] * s;
        }
    }
}

/* The landscape is the same every game: rolling ground with three ridges to fly over. */
void world_init(World *w) {
    for (int i = 0; i < TERRAIN_N; i++) {
        float x = i * TERRAIN_STEP;
        float h = 120 + 55 * sinf(x * 0.0019f + 0.6f) + 38 * sinf(x * 0.0047f + 2.1f)
                + 16 * sinf(x * 0.0113f + 4.0f) + 6 * sinf(x * 0.031f + 1.3f);
        h += 150 * Bump(x, 3100, 420) + 110 * Bump(x, 6300, 520) + 90 * Bump(x, 8300, 300);
        /* the home airfield lies in a broad valley, so the hills are gentler near it */
        float d = clampf((fabsf(x - 700) - 300) / 1200, 0, 1);
        h = 70 + (h - 70) * (0.25f + 0.75f * d * d * (3 - 2 * d));
        w->h[i] = h < 36 ? 36 : h;
    }
    w->homeX = 700;
    w->homeY = 70;
    w->stripHalf = 210;
    Flatten(w, w->homeX, w->stripHalf + 40, 180, w->homeY);

    /* sixteen targets strung out along the enemy's side of the map, each on its own level pad */
    static const int kinds[MAX_TARGETS] = { T_HUT, T_DEPOT, T_TANK, T_HUT, T_FACTORY, T_DEPOT, T_TANK, T_HUT,
                                            T_DEPOT, T_FACTORY, T_TANK, T_HUT, T_DEPOT, T_TANK, T_FACTORY, T_HUT };
    unsigned r = 12345;
    w->numTargets = MAX_TARGETS;
    for (int k = 0; k < MAX_TARGETS; k++) {
        r = r * 1664525u + 1013904223u;
        float x = 1500 + k * 500 + (float)((r >> 10) % 240) - 120;
        w->targetX[k] = x;
        w->targetKind[k] = kinds[k];
        float half = kinds[k] == T_TANK ? 90 : targetW[kinds[k]] * 0.5f + 14;
        Flatten(w, x, half, 60, world_height(w, x));
    }
}

float world_height(const World *w, float x) {
    if (x < 0) x = 0;
    if (x > WORLD_W - 0.01f) x = WORLD_W - 0.01f;
    float f = x / TERRAIN_STEP;
    int i = (int)f;
    float t = f - i;
    return w->h[i] * (1 - t) + w->h[i + 1] * t;
}
