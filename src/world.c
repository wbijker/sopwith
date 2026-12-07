#include "game.h"
#include <math.h>
#include <stddef.h>

/*                              hut  depot factory tank ship */
const float targetW[T_KINDS]     = { 50,  52,  84,  40,  96 };
const float targetH[T_KINDS]     = { 28,  24,  44,  18,  30 };
const int   targetHp[T_KINDS]    = {  6,   4,  14,   8,  12 };
const int   targetScore[T_KINDS] = { 100, 150, 300, 200, 250 };

#define PEAK  760.0f                    /* no hill stands higher: there has to be air left to fly over it */
#define APRON 40.0f                     /* level ground off each end of the runway */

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

static unsigned Roll(unsigned *r, unsigned n) {      /* the next of this level's own numbers, 0..n-1 */
    *r = *r * 1664525u + 1013904223u;
    return (*r >> 8) % n;
}

/* The landscape for a level, made afresh from end to end. Level one is rolling ground with three
   hills to fly over. Every level after has its hills, lakes and airfield somewhere else, and is
   harder: higher peaks and more of them, steeper and more broken ground, wider water, and a
   shorter runway in a tighter valley. There are eight, and nothing in the making of them is left
   to chance: a level is the same map every time it is played. */
static void Build(World *w, int level, float scale, float chop) {
    int   hard = level - 1;                                     /* 0..7 */
    bool  first = level == 1;
    unsigned r = 12345u + 7919u * (unsigned)level;
    for (int k = 0; k < 4; k++) { r ^= r >> 15; r *= 0x2C1B3C6Du; }      /* so that neighbouring levels are nothing alike */
    w->level = level;
    w->numLakes = 0;

    /* the airfield moves about a little, and its runway gets shorter */
    float hx = first ? 700 : 600 + (float)Roll(&r, 220);
    float hy = first ? 70 : 60 + (float)Roll(&r, 40);
    w->homeX = hx;
    w->homeY = hy;
    w->stripHalf = 300 - 9 * hard;                              /* room for five planes to land and stand, even on the last */

    /* three big hills, somewhere new each level */
    float hillX[3] = { 3100, 6300, 8300 }, hillH[3] = { 150, 110, 90 }, hillW[3] = { 420, 520, 300 };
    if (!first)
        for (int k = 0; k < 3; k++) {
            hillX[k] = 2500 + 2300 * k + (float)Roll(&r, 1900);
            hillH[k] = 90 + (float)Roll(&r, 80);
            hillW[k] = 300 + (float)Roll(&r, 240);
        }
    /* and the level's own ridges: more of them, taller and narrower as the levels go on */
    int   ridges = hard + (hard > 0);
    float ridgeX[8], ridgeH[8], ridgeW[8];
    for (int k = 0; k < ridges; k++) {
        ridgeX[k] = 1800 + (float)Roll(&r, 7400);
        ridgeH[k] = 70 + 16 * hard + (float)Roll(&r, 40);
        ridgeW[k] = 250 - 16 * hard + (float)Roll(&r, 50);
    }
    float shift = first ? 0 : (level - 1) * 1.7f + (float)Roll(&r, 628) * 0.01f, gain = 1 + 0.13f * hard;
    float valley = 1200 - 70 * hard;                            /* how far out from the airfield the hills stay gentle */
    for (int i = 0; i < TERRAIN_N; i++) {
        float x = i * TERRAIN_STEP;
        float h = 120 + 55 * sinf(x * 0.0019f + 0.6f + shift) + 38 * sinf(x * 0.0047f + 2.1f + shift * 2.3f)
                + 16 * sinf(x * 0.0113f + 4.0f + shift * 0.7f) + (6 + 3 * hard) * sinf(x * 0.031f + 1.3f + shift);
        for (int k = 0; k < 3; k++) h += hillH[k] * Bump(x, hillX[k], hillW[k]);
        /* the worst of it starts a little way out, leaving room to circle and come in to land */
        float wild = Smooth(clampf((x - 2000) / 900, 0, 1));
        for (int k = 0; k < ridges; k++) h += ridgeH[k] * Bump(x, ridgeX[k], ridgeW[k]) * wild;
        h += chop * sinf(x * 0.03f + shift * 3) * wild;           /* and it is broken up more each level */
        /* the airfield lies in a valley, so the hills are gentler near it */
        float d = Smooth(clampf((fabsf(x - hx) - 300) / valley, 0, 1));
        float home = 120 + 55 * sinf(x * 0.0019f + 0.6f) + 38 * sinf(x * 0.0047f + 2.1f) + 16 * sinf(x * 0.0113f + 4.0f) + 6 * sinf(x * 0.031f + 1.3f);
        h = hy + (home - 70) * 0.25f * (1 - d) + (h - 70) * (1 + (gain - 1) * wild) * scale * d;
        /* nothing east of the runway stands in the way of a shallow approach to it, though it
           has to be a steeper one each level */
        if (x > hx + 200) h = fminf(h, hy + (0.22f + 0.01f * hard) * (x - hx - 200));
        w->h[i] = clampf(h, 36, PEAK);
    }
    Flatten(w, w->homeX, w->stripHalf + APRON, 180, w->homeY);

    /* sixteen targets strung out along the enemy's side of the map. Some are ships, each on a
       lake of its own; the rest stand on level pads. The lakes get wider each level, as wide as
       the targets either side leave room for. */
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
        int   at = shipAt[k];
        float x = w->targetX[at], room = fminf(x - 40, WORLD_W - 40 - x);
        if (at > 0) room = fminf(room, x - w->targetX[at - 1] - 110);
        if (at < MAX_TARGETS - 1) room = fminf(room, w->targetX[at + 1] - x - 110);
        w->targetKind[at] = T_SHIP;
        Lake(w, x, fminf(150 + 22 * hard, room));
    }
    for (int k = 0; k < MAX_TARGETS; k++) {
        int kind = w->targetKind[k];
        float x = w->targetX[k], half = kind == T_TANK ? 90 : targetW[kind] * 0.5f + 14;
        if (kind != T_SHIP) Pad(w, x, half, 60, world_height(w, x));
    }

    /* boulders on the open ground between them, more of it each level: nowhere near the airfield,
       a target or a lake */
    w->numRocks = 0;
    int want = 8 + 2 * hard;
    for (int tries = 0; tries < 600 && w->numRocks < want; tries++) {
        float x = 1250 + (float)Roll(&r, 8200);
        float half = 35 + (float)Roll(&r, 60);
        bool clear = fabsf(x - hx) > w->stripHalf + half + 420;
        for (int k = 0; k < MAX_TARGETS; k++) if (fabsf(x - w->targetX[k]) < half + 130) clear = false;
        for (int k = 0; k < w->numLakes; k++) if (fabsf(x - w->lakeX[k]) < half + w->lakeHalf[k] + 70) clear = false;
        for (int k = 0; k < w->numRocks; k++) if (fabsf(x - w->rockX[k]) < half + w->rockHalf[k] + 40) clear = false;
        if (!clear) continue;
        w->rockX[w->numRocks] = x;
        w->rockHalf[w->numRocks++] = half;
    }
}

/* How high the country stands, and how much up and down there is in it from end to end. */
static void Measure(const World *w, float *top, float *rough) {
    *top = *rough = 0;
    for (int i = 0; i < TERRAIN_N; i++) {
        if (w->h[i] > *top) *top = w->h[i];
        if (i) *rough += fabsf(w->h[i] - w->h[i - 1]);
    }
}

/* Level one is as it comes. Every level after is made a few times over, stretched taller and
   broken up more or less each time, until its highest peak and its roughness are what that
   level calls for: both climb steadily, whatever hills the level happened to be dealt. */
void world_init(World *w, int level) {
    level = level < 1 ? 1 : level > LEVELS ? LEVELS : level;
    int   hard = level - 1;
    float scale = 1, chop = 7 * hard, top, rough;
    for (int pass = 0; pass < 12 && level > 1; pass++) {
        Build(w, level, scale, chop);
        Measure(w, &top, &rough);
        scale *= clampf((300 + 60 * hard - w->homeY) / (top - w->homeY), 0.6f, 1.6f);
        chop = clampf(chop + (1750 + 310 * hard - rough) / 14, 3 * hard, 60);
    }
    Build(w, level, scale, chop);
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

/* The airfield: the runway, the level ground off each end of it, and whatever lies beside that
   all but level with it. A plane can put its wheels down and roll anywhere on it. */
bool world_field(const World *w, float x) {
    float d = fabsf(x - w->homeX);
    return d < w->stripHalf + APRON || (d < w->stripHalf + 240 && fabsf(Bed(w, x) - w->homeY) < 12);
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
