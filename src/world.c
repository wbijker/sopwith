#include "game.h"
#include <math.h>
#include <stddef.h>

/*                              hut  depot factory tank ship */
const float targetW[T_KINDS]     = { 50,  52,  84,  40,  96 };
const float targetH[T_KINDS]     = { 28,  24,  44,  18,  30 };
const int   targetHp[T_KINDS]    = {  6,   4,  14,   8,  12 };
const int   targetScore[T_KINDS] = { 100, 150, 300, 200, 250 };

#define PEAK 560.0f                     /* no hill stands higher: there has to be air left to fly over it */

static float Bump(float x, float centre, float width) {
    float d = (x - centre) / width;
    return expf(-d * d);
}

static float Smooth(float t) { return t * t * (3 - 2 * t); }

/* Level the ground around cx, easing back into the natural slope over `blend` units either side. */
static void Flatten(World *w, float cx, float half, float blend, float level) {
    for (int i = 0; i < TERRAIN_N; i++) {
        float d = fabsf(i * TERRAIN_STEP - cx);
        if (d < half) w->h[i] = level;
        else if (d < half + blend) {
            float s = Smooth((d - half) / blend);
            w->h[i] = level * (1 - s) + w->h[i] * s;
        }
    }
}

/* The same for something built on a hillside: the steeper the ground it is cut into, the further
   the cutting runs back, so it is a slope and not a wall. */
static void Pad(World *w, float cx, float half, float blend, float level) {
    int a = (int)((cx - half - blend) / TERRAIN_STEP), b = (int)((cx + half + blend) / TERRAIN_STEP);
    float diff = fmaxf(fabsf(w->h[a < 0 ? 0 : a] - level), fabsf(w->h[b >= TERRAIN_N ? TERRAIN_N - 1 : b] - level));
    Flatten(w, cx, half, blend + 0.9f * diff, level);
}

/* A lake: the ground is cut down to the lowest point across it, and a bowl dug out below that
   for the water to lie in. */
static void Lake(World *w, float cx, float half) {
    float level = 1e9f;
    for (int i = (int)((cx - half) / TERRAIN_STEP); i <= (int)((cx + half) / TERRAIN_STEP); i++)
        if (i >= 0 && i < TERRAIN_N && w->h[i] < level) level = w->h[i];
    Pad(w, cx, half + 8, 90, level + 3);
    for (int i = 0; i < TERRAIN_N; i++) {
        float d = fabsf(i * TERRAIN_STEP - cx) / half;
        if (d < 1) w->h[i] = level - 4 - 26 * (1 - d * d);
    }
    int k = w->numLakes++;
    w->lakeX[k] = cx;
    w->lakeHalf[k] = half;
    w->lakeY[k] = level;
}

/* The landscape for a round. Round one is rolling ground with three ridges to fly over. Every
   round after stands taller and steeper, with more and sharper ridges of its own and more lakes,
   up to the eighth; later ones are as hard as that but still each different. */
void world_init(World *w, int level) {
    if (level < 1) level = 1;
    int   hard = level > 8 ? 7 : level - 1;                      /* 0..7 */
    unsigned r = 12345u + 7919u * (unsigned)level;
    w->level = level;
    w->numLakes = 0;

    /* this round's own ridges, narrower and so steeper as the rounds go on */
    float ridgeX[8], ridgeH[8], ridgeW[8];
    for (int k = 0; k < hard; k++) {
        r = r * 1664525u + 1013904223u; ridgeX[k] = 1800 + (float)((r >> 8) % 7400);
        r = r * 1664525u + 1013904223u; ridgeH[k] = 70 + 16 * hard + (float)((r >> 8) % 40);
        r = r * 1664525u + 1013904223u; ridgeW[k] = 250 - 16 * hard + (float)((r >> 8) % 50);
    }
    float shift = (level - 1) * 1.7f, gain = 1 + 0.13f * hard;
    for (int i = 0; i < TERRAIN_N; i++) {
        float x = i * TERRAIN_STEP;
        float h = 120 + 55 * sinf(x * 0.0019f + 0.6f + shift) + 38 * sinf(x * 0.0047f + 2.1f + shift * 2.3f)
                + 16 * sinf(x * 0.0113f + 4.0f + shift * 0.7f) + (6 + 3 * hard) * sinf(x * 0.031f + 1.3f + shift);
        h += 150 * Bump(x, 3100 + 37 * shift, 420) + 110 * Bump(x, 6300 - 53 * shift, 520) + 90 * Bump(x, 8300, 300);
        /* the worst of it starts a little way out, leaving room to circle and come in to land */
        float wild = Smooth(clampf((x - 2000) / 900, 0, 1));
        for (int k = 0; k < hard; k++) h += ridgeH[k] * Bump(x, ridgeX[k], ridgeW[k]) * wild;
        h += 7 * hard * sinf(x * 0.03f + shift * 3) * wild;       /* and it is broken up more each round */
        /* the home airfield lies in a broad valley, so the hills are gentler near it, and it is
           the same valley every round */
        float d = Smooth(clampf((fabsf(x - 700) - 300) / 1200, 0, 1));
        float home = 120 + 55 * sinf(x * 0.0019f + 0.6f) + 38 * sinf(x * 0.0047f + 2.1f) + 16 * sinf(x * 0.0113f + 4.0f) + 6 * sinf(x * 0.031f + 1.3f);
        h = 70 + (home - 70) * 0.25f * (1 - d) + (h - 70) * (1 + (gain - 1) * wild) * d;
        /* nothing east of the runway stands in the way of a long, shallow approach to it */
        if (x > 900) h = fminf(h, 70 + 0.22f * (x - 900));
        w->h[i] = clampf(h, 36, PEAK);
    }
    w->homeX = 700;
    w->homeY = 70;
    w->stripHalf = 210;
    Flatten(w, w->homeX, w->stripHalf + 40, 180, w->homeY);

    /* sixteen targets strung out along the enemy's side of the map. Some are ships, each on a
       lake of its own; the rest stand on level pads. */
    static const int kinds[MAX_TARGETS] = { T_HUT, T_DEPOT, T_TANK, T_HUT, T_FACTORY, T_DEPOT, T_TANK, T_HUT,
                                            T_DEPOT, T_FACTORY, T_TANK, T_HUT, T_DEPOT, T_TANK, T_FACTORY, T_HUT };
    static const int shipAt[MAX_LAKES] = { 5, 11, 8, 3, 15 };
    int lakes = 2 + (level >= 2) + (level >= 4) + (level >= 6);
    r = 12345u + 104729u * (unsigned)(level - 1);
    w->numTargets = MAX_TARGETS;
    for (int k = 0; k < MAX_TARGETS; k++) {
        r = r * 1664525u + 1013904223u;
        w->targetX[k] = 1500 + k * 500 + (float)((r >> 10) % 240) - 120;
        w->targetKind[k] = kinds[k];
    }
    for (int k = 0; k < lakes; k++) {
        w->targetKind[shipAt[k]] = T_SHIP;
        Lake(w, w->targetX[shipAt[k]], 150);
    }
    for (int k = 0; k < MAX_TARGETS; k++) {
        int kind = w->targetKind[k];
        float x = w->targetX[k], half = kind == T_TANK ? 90 : targetW[kind] * 0.5f + 14;
        if (kind != T_SHIP) Pad(w, x, half, 60, world_height(w, x));
    }

    /* boulders on the open ground between them, more of it each round: nowhere near the runway,
       a target or a lake */
    w->numRocks = 0;
    int want = 8 + 2 * hard;
    for (int tries = 0; tries < 200 && w->numRocks < want; tries++) {
        r = r * 1664525u + 1013904223u; float x = 1250 + (float)((r >> 8) % 8200);
        r = r * 1664525u + 1013904223u; float half = 35 + (float)((r >> 8) % 60);
        bool clear = true;
        for (int k = 0; k < MAX_TARGETS; k++) if (fabsf(x - w->targetX[k]) < half + (w->targetKind[k] == T_SHIP ? 260 : 130)) clear = false;
        for (int k = 0; k < w->numRocks; k++) if (fabsf(x - w->rockX[k]) < half + w->rockHalf[k] + 40) clear = false;
        if (!clear) continue;
        w->rockX[w->numRocks] = x;
        w->rockHalf[w->numRocks++] = half;
    }
}

bool world_rocky(const World *w, float x) {
    for (int k = 0; k < w->numRocks; k++)
        if (fabsf(x - w->rockX[k]) < w->rockHalf[k]) return true;
    return false;
}

static const float *LakeOver(const World *w, float x) {      /* the level of the water at x, if there is any */
    for (int k = 0; k < w->numLakes; k++)
        if (fabsf(x - w->lakeX[k]) < w->lakeHalf[k]) return &w->lakeY[k];
    return NULL;
}

static float Bed(const World *w, float x) {
    if (x < 0) x = 0;
    if (x > WORLD_W - 0.01f) x = WORLD_W - 0.01f;
    float f = x / TERRAIN_STEP;
    int i = (int)f;
    float t = f - i;
    return w->h[i] * (1 - t) + w->h[i + 1] * t;
}

bool world_water(const World *w, float x) {
    const float *level = LakeOver(w, x);
    return level && Bed(w, x) < *level;
}

float world_height(const World *w, float x) {
    const float *level = LakeOver(w, x);
    float h = Bed(w, x);
    return level && h < *level ? *level : h;
}

/* The highest ground or water over the next `reach` units the way `dir` (+1 or -1) from x. */
float world_rise(const World *w, float x, float dir, float reach) {
    float top = world_height(w, x);
    for (float d = 50; d <= reach; d += 50) top = fmaxf(top, world_height(w, x + dir * d));
    return top;
}
