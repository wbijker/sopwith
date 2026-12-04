#include "game.h"
#include <math.h>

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
        w->h[i] = h < 36 ? 36 : h;
    }
    w->homeX = 700;
    w->homeY = 70;
    w->stripHalf = 210;
    Flatten(w, w->homeX, w->stripHalf + 40, 180, w->homeY);
}

float world_height(const World *w, float x) {
    if (x < 0) x = 0;
    if (x > WORLD_W - 0.01f) x = WORLD_W - 0.01f;
    float f = x / TERRAIN_STEP;
    int i = (int)f;
    float t = f - i;
    return w->h[i] * (1 - t) + w->h[i + 1] * t;
}
