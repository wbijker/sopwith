#include "game.h"
#include "rlgl.h"
#include <math.h>
#include <stdio.h>

/* ---------- palette: a low evening sun over olive country ---------- */
#define C_SKY_TOP   (Color){ 44, 58, 104, 255 }
#define C_SKY_LOW   (Color){ 244, 176, 128, 255 }
#define C_SUN       (Color){ 255, 226, 170, 255 }
#define C_FAR       (Color){ 126, 112, 138, 255 }
#define C_MID       (Color){ 96, 100, 110, 255 }
#define C_GRASS     (Color){ 126, 148, 78, 255 }
#define C_SOIL      (Color){ 78, 92, 62, 255 }
#define C_DEEP      (Color){ 54, 62, 52, 255 }
#define C_STRIP     (Color){ 196, 176, 136, 255 }
#define C_WATER     (Color){ 52, 92, 128, 255 }
#define C_WATER_LT  (Color){ 150, 190, 208, 255 }

#define C_TRIM_1    (Color){ 46, 122, 130, 255 }
#define C_TRIM_2    (Color){ 226, 132, 52, 255 }

/* each pilot's plane has trim of its own colour */
static Color Trim(int pilot) {
    static const Color trim[MAX_PILOTS] = { { 46, 122, 130, 255 }, { 226, 132, 52, 255 }, { 214, 96, 156, 255 }, { 168, 132, 226, 255 } };
    return trim[pilot];
}
static const char *trimName[MAX_PILOTS] = { "teal", "orange", "pink", "violet" };

static float camX, camY;                /* copied from the game at the start of each frame */

static Vector2 S(float wx, float wy) { return (Vector2){ wx - camX, VIEW_H - (wy - camY) }; }

static void Quad(Vector2 a, Vector2 b, Vector2 c, Vector2 d, Color col) {
    DrawTriangle(a, b, c, col);
    DrawTriangle(a, c, d, col);
}

/* A distant skyline that slides past more slowly than the ground. */
static void DrawBackdrop(float parallax, float base, float amp, float freq, float phase, Color col) {
    float off = camX * parallax, drop = camY * parallax * 0.6f;
    const int step = 16;
    for (int sx = 0; sx < SCREEN_W; sx += step) {
        float x0 = sx + off, x1 = x0 + step;
        float h0 = base + amp * (sinf(x0 * freq + phase) + 0.5f * sinf(x0 * freq * 2.7f + phase * 3));
        float h1 = base + amp * (sinf(x1 * freq + phase) + 0.5f * sinf(x1 * freq * 2.7f + phase * 3));
        float y0 = VIEW_H - h0 + drop, y1 = VIEW_H - h1 + drop;
        Quad((Vector2){ sx, y0 }, (Vector2){ sx, VIEW_H }, (Vector2){ sx + step, VIEW_H }, (Vector2){ sx + step, y1 }, col);
    }
}

static void DrawClouds(float time) {
    for (int i = 0; i < 16; i++) {
        float wx = i * 743.0f + (i * 37 % 11) * 40.0f + time * (6 + i % 3 * 3);
        float wy = 330 + (i * 53 % 7) * 85.0f;
        float span = WORLD_W * 0.55f + SCREEN_W + 400;
        float x = fmodf(wx - camX * 0.55f, span);
        if (x < 0) x += span;
        x -= 200;
        float y = VIEW_H - (wy - camY * 0.8f);
        float r = 22 + (i * 29 % 5) * 5;
        Color c = (Color){ 255, 232, 214, 150 };
        DrawEllipse((int)x, (int)y, r * 2.4f, r * 0.8f, c);
        DrawEllipse((int)(x - r), (int)(y - r * 0.4f), r * 1.2f, r * 0.8f, c);
        DrawEllipse((int)(x + r * 0.7f), (int)(y - r * 0.6f), r * 1.4f, r, c);
    }
}

static void DrawTerrain(const World *w) {
    int i0 = (int)(camX / TERRAIN_STEP) - 1, i1 = i0 + SCREEN_W / TERRAIN_STEP + 3;
    if (i0 < 0) i0 = 0;
    if (i1 > TERRAIN_N - 1) i1 = TERRAIN_N - 1;
    for (int i = i0; i < i1; i++) {
        float x0 = i * TERRAIN_STEP, x1 = x0 + TERRAIN_STEP;
        Vector2 a = S(x0, w->h[i]), b = S(x1, w->h[i + 1]);
        Vector2 a2 = { a.x, a.y + 34 }, b2 = { b.x, b.y + 34 };
        Quad(a, a2, b2, b, C_SOIL);
        Quad(a2, (Vector2){ a.x, VIEW_H + 2 }, (Vector2){ b.x, VIEW_H + 2 }, b2, C_DEEP);
        DrawLineEx(a, b, 5, C_GRASS);
    }
}

/* Lakes lie in their bowls: evening light on the surface, darker towards the bed. */
static void DrawWater(const World *w, float time) {
    for (int k = 0; k < w->numLakes; k++) {
        float x0 = w->lakeX[k] - w->lakeHalf[k], x1 = w->lakeX[k] + w->lakeHalf[k], level = w->lakeY[k];
        if (x1 < camX - 20 || x0 > camX + SCREEN_W + 20) continue;
        for (float x = x0; x < x1; x += TERRAIN_STEP) {
            int i = (int)(x / TERRAIN_STEP);
            float xa = i * TERRAIN_STEP, xb = xa + TERRAIN_STEP;
            float da = level - w->h[i], db = level - w->h[i + 1];       /* depth at each side of the column */
            if (da <= 0 && db <= 0) continue;
            if (da < 0) da = 0;
            if (db < 0) db = 0;
            Vector2 a = S(xa, level), b = S(xb, level);
            Quad(a, (Vector2){ a.x, a.y + da + 1 }, (Vector2){ b.x, b.y + db + 1 }, b, C_WATER);
            Quad(a, (Vector2){ a.x, a.y + fminf(da, 5) }, (Vector2){ b.x, b.y + fminf(db, 5) }, b, (Color){ 96, 136, 164, 255 });
        }
        for (float x = x0 + 14; x < x1 - 20; x += 46) {         /* glints sliding along the surface */
            float gx = x + 12 * sinf(time * 0.6f + x * 0.05f);
            if (world_water(w, gx) && world_water(w, gx + 16)) {
                Vector2 m = S(gx, level);
                DrawRectangle((int)m.x, (int)m.y + 2 + ((int)x / 46) % 2 * 3, 16, 1, C_WATER_LT);
            }
        }
    }
}

/* Boulders strewn along the rocky stretches, each a lump of its own size sitting on the grass. */
static void DrawRocks(const World *w) {
    for (int k = 0; k < w->numRocks; k++) {
        float x0 = w->rockX[k] - w->rockHalf[k], x1 = w->rockX[k] + w->rockHalf[k];
        if (x1 < camX - 20 || x0 > camX + SCREEN_W + 20) continue;
        int n = 0;
        for (float x = x0 + 7; x < x1 - 6; x += 12 + (n * 7 + k * 3) % 9, n++) {
            float size = 6 + (n * 5 + k * 11) % 8, lean = ((n * 3 + k) % 5 - 2) * 1.2f;
            Vector2 b = S(x, world_height(w, x));
            Color col = (n + k) % 3 ? (Color){ 122, 120, 126, 255 } : (Color){ 96, 94, 104, 255 };
            DrawTriangle((Vector2){ b.x - size, b.y + 2 }, (Vector2){ b.x + size, b.y + 2 }, (Vector2){ b.x + lean, b.y - size * 1.1f }, col);
            DrawTriangle((Vector2){ b.x - size, b.y + 2 }, (Vector2){ b.x + lean, b.y - size * 1.1f }, (Vector2){ b.x - size * 0.7f, b.y - size * 0.6f }, (Color){ 150, 146, 148, 255 });
        }
    }
}

static void DrawBirds(const Game *g) {
    int n = bird_count(g);
    for (int i = 0; i < n; i++) {
        if (!(g->birds & (1u << i))) continue;
        float x, y, dir;
        bird_at(g, i, &x, &y, &dir);
        if (x < camX - 20 || x > camX + SCREEN_W + 20) continue;
        Vector2 c = S(x, y);
        float flap = sinf(g->time * 9 + i * 1.3f) * 4.5f;       /* wingtips up and down */
        Color col = (Color){ 34, 32, 44, 255 };
        DrawLineEx(c, (Vector2){ c.x - 6, c.y - flap }, 2, col);
        DrawLineEx(c, (Vector2){ c.x + 6, c.y - flap }, 2, col);
        DrawLineEx(c, (Vector2){ c.x + dir * 3, c.y + 0.5f }, 2.5f, col);
    }
}

static void DrawAirstrip(const World *w) {
    float x0 = w->homeX - w->stripHalf, x1 = w->homeX + w->stripHalf, y = w->homeY;
    /* hangar and windsock stand behind the runway */
    Vector2 hg = S(x0 + 26, y);
    DrawRectangle((int)hg.x, (int)hg.y - 34, 74, 34, (Color){ 112, 96, 84, 255 });
    DrawTriangle((Vector2){ hg.x - 6, hg.y - 34 }, (Vector2){ hg.x + 80, hg.y - 34 }, (Vector2){ hg.x + 37, hg.y - 54 }, (Color){ 150, 70, 58, 255 });
    DrawRectangle((int)hg.x + 20, (int)hg.y - 24, 34, 24, (Color){ 58, 50, 48, 255 });
    Vector2 ws = S(x1 - 24, y);
    DrawLineEx(ws, (Vector2){ ws.x, ws.y - 40 }, 2, (Color){ 230, 226, 214, 255 });
    DrawTriangle((Vector2){ ws.x, ws.y - 40 }, (Vector2){ ws.x, ws.y - 30 }, (Vector2){ ws.x + 22, ws.y - 34 }, (Color){ 232, 120, 60, 255 });
    /* the runway itself */
    Vector2 a = S(x0, y);
    DrawRectangle((int)a.x, (int)a.y - 3, (int)(x1 - x0), 7, C_STRIP);
    for (float x = x0 + 16; x < x1 - 20; x += 44) {
        Vector2 m = S(x, y);
        DrawRectangle((int)m.x, (int)m.y - 1, 20, 2, (Color){ 250, 244, 226, 255 });
    }
}

/* Planes are drawn in their own frame: x along the nose, y up through the top wing, z out along
   the wings towards the viewer. The plane is made of parts with a place in all three, turned
   about the nose by however far it has rolled and then looked at from the side: the right way up
   that is the plain side view, on its back the same upside down, and in between, while it is
   rolling over, the wings open out into the broad plates they are and the view passes over the
   top of the plane or under its belly. A point (y, z) lands at height y cos - z sin, and the
   parts nearest the viewer are drawn last. */
static Color Shade(Color c, float k) { return (Color){ (unsigned char)(c.r * k), (unsigned char)(c.g * k), (unsigned char)(c.b * k), c.a }; }

/* A flat plate lying across the plane, like a wing: from x0 to x1, at height y, reaching `half` out each side. */
static void Plate(float x0, float x1, float y, float half, float thick, float co, float si, Color col) {
    float h = 2 * half * fabsf(si) + thick * fabsf(co);
    if (fabsf(si) < 0.2f) DrawRectangleRec((Rectangle){ x0, y * co - h * 0.5f, x1 - x0, h }, col);
    else DrawRectangleRounded((Rectangle){ x0, y * co - h * 0.5f, x1 - x0, h }, 0.7f * fabsf(si), 6, col);      /* seen flat on, its tips are rounded */
}

/* A round marking painted on a wing, squashed by how far the wing is tilted away. */
static void Mark(float x, float y, float r, float squash, Color col) {
    rlPushMatrix();
    rlTranslatef(x, y, 0);
    rlScalef(1, squash, 1);
    DrawCircleV((Vector2){ 0, 0 }, r, col);
    rlPopMatrix();
}

static void DrawBiplane(const Plane *p, Color body, Color wing, Color trim) {
    Vector2 s = S(p->x, p->y);
    /* how far round it is: 0 the right way up, half a turn on its back. A flip carries on round
       the same way each time, so one shows the top of the plane and the next its belly. */
    float t = 1 - clampf(p->roll / ROLL_TIME, 0, 1);
    t = t * t * (3 - 2 * t);
    float turn = (p->flipped ? 0 : PI) + PI * t;
    float co = cosf(turn), si = sinf(turn);
    if (p->roll <= 0) { co = p->flipped ? -1 : 1; si = 0; }
    rlPushMatrix();
    rlTranslatef(s.x, s.y, 0);
    rlRotatef(-p->angle * RAD2DEG, 0, 0, 1);
    rlScalef(1.25f, -1.25f, 1);
    Color dark = (Color){ 40, 36, 40, 255 };
    Color under = Shade(wing, 1 - 0.22f * clampf(-si * 2.5f, 0, 1));   /* the underside of a wing is in shadow */
    const float span = 15;
    for (int k = 0; k < 8; k++) {
        switch (si >= 0 ? k : 7 - k) {                          /* from the wheels up, or seen from below, from the top wing down */
        case 0:                                                 /* undercarriage: a wheel each side, and the tail skid */
            for (int side = -1; side <= 1; side += 2) {
                float leg = -4 * co - side * 3 * si, wheel = -9 * co - side * 4 * si;
                DrawLineEx((Vector2){ 2, leg }, (Vector2){ 5, wheel }, 1.5f, dark);
                DrawLineEx((Vector2){ 9, leg }, (Vector2){ 5, wheel }, 1.5f, dark);
                DrawCircleV((Vector2){ 5, wheel }, 3.2f, dark);
            }
            DrawLineEx((Vector2){ -17, -1 * co }, (Vector2){ -19, -5 * co }, 1.5f, dark);
            break;
        case 1:                                                 /* lower wing; from below, its markings show */
            Plate(-3, 10, -4.5f, span, 3, co, si, si < 0 ? under : wing);
            if (si < -0.3f)
                for (int side = -1; side <= 1; side += 2) Mark(3.5f, -4.5f * co - side * 9 * si, 3.4f, -si, trim);
            break;
        case 2:                                                 /* fuselage, tapering to the tail: round, so the same from all sides */
            DrawTriangle((Vector2){ -19, 0 }, (Vector2){ -6, 4.25f + 0.25f * co }, (Vector2){ -6, -4.25f + 0.25f * co }, body);
            DrawRectangleRec((Rectangle){ -6, -4.25f + 0.25f * co, 18, 8.5f }, body);
            DrawRectangleRec((Rectangle){ 11, -3.75f + 0.25f * co, 4, 7.5f }, trim);
            break;
        case 3:                                                 /* tailplane */
            Plate(-20, -11, 1.5f, 6.5f, 2.5f, co, si, si < 0 ? under : wing);
            break;
        case 4:                                                 /* fin: upright, so edge on from above */
            DrawTriangle((Vector2){ -19, 1 * co }, (Vector2){ -11, 2 * co }, (Vector2){ -18, 11 * co }, trim);
            if (fabsf(co) < 0.35f) DrawLineEx((Vector2){ -19.5f, 5 * co }, (Vector2){ -11, 2 * co }, 1.6f, trim);
            break;
        case 5:
            DrawCircleV((Vector2){ -2, 5.5f * co }, 2.6f, dark);       /* the pilot */
            break;
        case 6:                                                 /* the struts between the wings, a pair each side */
            for (int side = -1; side <= 1; side += 2) {
                float off = -side * 8 * si;
                DrawLineEx((Vector2){ 0, -4 * co + off }, (Vector2){ 1.5f, 10 * co + off }, 1.3f, dark);
                DrawLineEx((Vector2){ 8, -4 * co + off }, (Vector2){ 9.5f, 10 * co + off }, 1.3f, dark);
            }
            break;
        case 7:                                                 /* upper wing; from above, its markings show */
            Plate(-2, 12, 10.5f, span, 3, co, si, si < 0 ? under : wing);
            if (si > 0.3f)
                for (int side = -1; side <= 1; side += 2) Mark(5, 10.5f * co - side * 9 * si, 3.4f, si, trim);
            break;
        }
    }
    /* propeller, seen edge on */
    float blade = 4 + 6 * fabsf(sinf(p->propPhase));
    DrawLineEx((Vector2){ 16, -blade }, (Vector2){ 16, blade }, 2, (Color){ 60, 44, 30, 220 });
    rlPopMatrix();
}

/* ---------- the enemy's buildings and tanks ---------- */
#define C_ENEMY     (Color){ 150, 62, 60, 255 }
#define C_STEEL     (Color){ 92, 96, 108, 255 }
#define C_STEEL_DK  (Color){ 58, 60, 72, 255 }

static void DrawTarget(const Target *t, float time) {
    Vector2 b = S(t->x, t->y);          /* centre of the base */
    float w = targetW[t->kind], h = targetH[t->kind];
    if (!t->alive && t->kind == T_SHIP) {                       /* the stern, going down */
        Quad((Vector2){ b.x - 20, b.y }, (Vector2){ b.x + 16, b.y }, (Vector2){ b.x + 8, b.y - 20 }, (Vector2){ b.x - 2, b.y - 24 }, C_STEEL_DK);
        DrawRectangle((int)b.x - 26, (int)b.y - 1, 50, 2, C_WATER_LT);
        return;
    }
    if (!t->alive) {                    /* a scorched heap where it stood */
        DrawEllipse((int)b.x, (int)b.y, w * 0.55f, 5, (Color){ 30, 28, 30, 255 });
        DrawTriangle((Vector2){ b.x - w * 0.3f, b.y }, (Vector2){ b.x + w * 0.1f, b.y }, (Vector2){ b.x - w * 0.15f, b.y - 9 }, (Color){ 44, 40, 42, 255 });
        DrawTriangle((Vector2){ b.x, b.y }, (Vector2){ b.x + w * 0.35f, b.y }, (Vector2){ b.x + w * 0.2f, b.y - 6 }, (Color){ 52, 46, 46, 255 });
        return;
    }
    float x = b.x - w * 0.5f, y = b.y - h;
    switch (t->kind) {
    case T_HUT:                         /* barracks with a flag */
        DrawRectangleRec((Rectangle){ x, y + 10, w, h - 10 }, (Color){ 138, 128, 112, 255 });
        Quad((Vector2){ x - 4, y + 10 }, (Vector2){ x + w + 4, y + 10 }, (Vector2){ x + w - 6, y }, (Vector2){ x + 6, y }, C_STEEL_DK);
        DrawRectangleRec((Rectangle){ x + 8, y + 16, 8, 12 }, (Color){ 60, 52, 48, 255 });
        DrawRectangleRec((Rectangle){ x + 24, y + 15, 7, 6 }, (Color){ 250, 214, 130, 255 });
        DrawRectangleRec((Rectangle){ x + 36, y + 15, 7, 6 }, (Color){ 250, 214, 130, 255 });
        DrawLineEx((Vector2){ x + w - 4, y }, (Vector2){ x + w - 4, y - 18 }, 1.5f, C_STEEL_DK);
        DrawRectangleRec((Rectangle){ x + w - 4, y - 18, 11 + sinf(time * 5 + t->x) * 1.5f, 7 }, C_ENEMY);
        break;
    case T_DEPOT:                       /* two fuel tanks side by side */
        for (int i = 0; i < 2; i++) {
            Rectangle r = { x + i * 27, y + 2, 24, h - 2 };
            DrawRectangleRounded(r, 0.5f, 6, i ? (Color){ 176, 86, 60, 255 } : C_ENEMY);
            DrawRectangleRec((Rectangle){ r.x, r.y + 9, r.width, 3 }, (Color){ 236, 208, 150, 255 });
        }
        DrawRectangleRec((Rectangle){ x + 22, y + 14, 8, 3 }, C_STEEL_DK);
        break;
    case T_FACTORY: {                   /* saw-tooth roof and a smoking chimney */
        DrawRectangleRec((Rectangle){ x + w - 16, y - 16, 10, 34 }, (Color){ 112, 74, 66, 255 });
        for (int i = 0; i < 4; i++) {
            float k = fmodf(time * 0.5f + i * 0.25f, 1.0f);
            DrawCircleV((Vector2){ x + w - 11 + k * 16, y - 20 - k * 34 }, 4 + k * 7, (Color){ 70, 66, 78, (unsigned char)(150 * (1 - k)) });
        }
        DrawRectangleRec((Rectangle){ x, y + 18, w, h - 18 }, C_STEEL);
        for (int i = 0; i < 3; i++) {
            float rx = x + i * 22;
            DrawTriangle((Vector2){ rx, y + 18 }, (Vector2){ rx + 22, y + 18 }, (Vector2){ rx, y + 4 }, C_STEEL_DK);
            DrawRectangleRec((Rectangle){ rx + 5, y + 26, 12, 8 }, (Color){ 250, 200, 120, 255 });
        }
        DrawRectangleRec((Rectangle){ x, y + h - 5, w, 5 }, C_STEEL_DK);
        break;
    }
    case T_SHIP: {                      /* a gunboat riding the swell, funnel smoking */
        float bob = sinf(time * 1.3f + t->x) * 1.5f;
        y += bob;
        float deck = y + h - 12, keel = b.y + 5 + bob;
        Vector2 piv = { b.x - 22, deck - 6 };
        DrawLineEx(piv, (Vector2){ piv.x + cosf(t->aim) * 20, piv.y - sinf(t->aim) * 20 }, 3, C_STEEL_DK);
        DrawRectangleRounded((Rectangle){ piv.x - 7, deck - 9, 14, 9 }, 0.6f, 5, C_STEEL);
        for (int i = 0; i < 3; i++) {
            float k = fmodf(time * 0.45f + i * 0.33f, 1.0f);
            DrawCircleV((Vector2){ b.x + 17 + k * 14, y - 4 - k * 26 }, 3 + k * 6, (Color){ 70, 66, 78, (unsigned char)(140 * (1 - k)) });
        }
        DrawRectangleRec((Rectangle){ b.x + 12, y, 9, deck - y }, (Color){ 112, 74, 66, 255 });           /* funnel */
        DrawRectangleRec((Rectangle){ b.x + 12, y + 3, 9, 3 }, C_ENEMY);
        DrawRectangleRec((Rectangle){ b.x - 8, deck - 11, 34, 11 }, (Color){ 138, 128, 112, 255 });      /* deckhouse */
        for (int i = 0; i < 3; i++) DrawRectangleRec((Rectangle){ b.x - 4 + i * 10, deck - 8, 5, 4 }, (Color){ 250, 214, 130, 255 });
        Quad((Vector2){ x, deck }, (Vector2){ x + 12, keel }, (Vector2){ x + w - 16, keel }, (Vector2){ x + w, deck }, C_STEEL_DK);
        DrawRectangleRec((Rectangle){ x + 2, deck, w - 4, 3 }, C_ENEMY);
        DrawLineEx((Vector2){ x + w - 10, deck }, (Vector2){ x + w - 10, deck - 16 }, 1.5f, C_STEEL_DK);
        DrawRectangleRec((Rectangle){ x + w - 10, deck - 16, 9 + sinf(time * 5 + t->x) * 1.5f, 6 }, C_ENEMY);
        break;
    }
    case T_TANK: {                      /* the gun follows whatever it is aiming at */
        Vector2 piv = { b.x, y + 5 };
        DrawLineEx(piv, (Vector2){ piv.x + cosf(t->aim) * 22, piv.y - sinf(t->aim) * 22 }, 3, C_STEEL_DK);
        DrawRectangleRounded((Rectangle){ b.x - 9, y, 18, 9 }, 0.6f, 5, (Color){ 104, 112, 86, 255 });
        Quad((Vector2){ x + 3, y + 8 }, (Vector2){ x + w - 3, y + 8 }, (Vector2){ x + w, y + 13 }, (Vector2){ x, y + 13 }, (Color){ 122, 130, 96, 255 });
        DrawRectangleRounded((Rectangle){ x, y + 12, w, 6 }, 1, 5, C_STEEL_DK);
        for (int i = 0; i < 4; i++) DrawCircleV((Vector2){ x + 6 + i * 9.3f, y + 15 }, 2, C_STEEL);
        break;
    }
    }
    if (t->flash > 0) DrawRectangleRec((Rectangle){ x, y, w, h }, (Color){ 255, 255, 255, 150 });
}

static void DrawShots(const Game *g) {
    for (int i = 0; i < MAX_BULLETS; i++) {
        const Bullet *b = &g->bullets[i];
        if (!b->live) continue;
        Vector2 a = S(b->x, b->y);
        if (b->hostile) { DrawCircleV(a, 3.5f, (Color){ 255, 150, 70, 255 }); DrawCircleV(a, 1.8f, (Color){ 255, 236, 190, 255 }); }
        else DrawLineEx(a, S(b->x - b->vx * 0.014f, b->y - b->vy * 0.014f), 2, (Color){ 255, 240, 170, 255 });
    }
    for (int i = 0; i < MAX_BOMBS; i++) {
        const Bomb *b = &g->bombs[i];
        if (!b->live) continue;
        float a = atan2f(b->vy, b->vx), c = cosf(a), s = sinf(a);
        DrawLineEx(S(b->x - c * 7, b->y - s * 7), S(b->x + c * 5, b->y + s * 5), 5, (Color){ 36, 36, 44, 255 });
        DrawLineEx(S(b->x - c * 10, b->y - s * 10), S(b->x - c * 6, b->y - s * 6), 7, (Color){ 150, 62, 60, 255 });
    }
}

static void DrawParticles(const Game *g) {
    for (int i = 0; i < MAX_PARTS; i++) {
        const Particle *p = &g->parts[i];
        if (p->life <= 0) continue;
        float k = p->life / p->span;    /* 1 when new, 0 when spent */
        Vector2 a = S(p->x, p->y);
        switch (p->kind) {
        case P_FIRE:
            DrawCircleV(a, p->size * (0.4f + 0.6f * k), (Color){ 255, (unsigned char)(90 + 150 * k), (unsigned char)(40 + 120 * k * k), (unsigned char)(255 * (k < 0.3f ? k / 0.3f : 1)) });
            break;
        case P_SMOKE:
            DrawCircleV(a, p->size * (1.8f - k), (Color){ 62, 58, 66, (unsigned char)(140 * k) });
            break;
        case P_DEBRIS:
            DrawRectangleRec((Rectangle){ a.x - p->size * 0.5f, a.y - p->size * 0.5f, p->size, p->size }, (Color){ 40, 36, 38, 255 });
            break;
        case P_SPLASH:
            DrawCircleV(a, p->size * (0.5f + 0.5f * k), (Color){ 206, 228, 236, (unsigned char)(230 * k) });
            break;
        case P_FEATHER:
            DrawRectangleRec((Rectangle){ a.x - 2, a.y - 0.5f, 4, 1.5f }, (Color){ 34, 32, 44, (unsigned char)(255 * k) });
            break;
        default:
            DrawRectangleRec((Rectangle){ a.x - 1, a.y - 1, 2, 2 }, (Color){ 255, 230, 140, 255 });
        }
    }
}

void render_world(const Game *g) {
    camX = g->camX;
    camY = g->camY;
    if (g->shake > 0) {                 /* a blast rattles the view */
        camX += sinf(g->time * 71) * g->shake * 14;
        camY += cosf(g->time * 83) * g->shake * 10;
    }
    DrawRectangleGradientV(0, 0, SCREEN_W, VIEW_H, C_SKY_TOP, C_SKY_LOW);
    float sunY = VIEW_H - 150 + camY * 0.25f;
    DrawCircle((int)(900 - camX * 0.02f), (int)sunY, 64, (Color){ 255, 214, 160, 60 });
    DrawCircle((int)(900 - camX * 0.02f), (int)sunY, 44, C_SUN);
    DrawBackdrop(0.12f, 190, 60, 0.0041f, 1.0f, C_FAR);
    DrawClouds(g->time);
    DrawBackdrop(0.3f, 90, 34, 0.0073f, 2.4f, C_MID);
    DrawTerrain(&g->world);
    DrawWater(&g->world, g->time);
    DrawRocks(&g->world);
    DrawAirstrip(&g->world);
    for (int i = 0; i < g->world.numTargets; i++) DrawTarget(&g->targets[i], g->time);
    DrawBirds(g);
    DrawShots(g);
    for (int i = 0; i < g->numEnemies; i++)
        if (g->enemies[i].alive)
            DrawBiplane(&g->enemies[i], (Color){ 150, 62, 60, 255 }, (Color){ 70, 66, 78, 255 }, (Color){ 36, 34, 44, 255 });
    for (int i = 0; i < MAX_PILOTS; i++)
        if (g->pilots[i].active && g->pilots[i].plane.alive)
            DrawBiplane(&g->pilots[i].plane, (Color){ 232, 220, 190, 255 }, (Color){ 244, 238, 220, 255 }, Trim(i));
    DrawParticles(g);
    if (g->fade > 0) {                  /* between rounds the view goes dark and comes back on the new landscape */
        float f = clampf(g->fade, 0, 1);
        DrawRectangle(0, 0, SCREEN_W, SCREEN_H, Fade(BLACK, f * f * (3 - 2 * f)));
    }
}

/* ---------- the instrument strip ---------- */
#define C_PANEL   (Color){ 30, 32, 42, 255 }
#define C_PANEL_2 (Color){ 20, 22, 30, 255 }
#define C_INK     (Color){ 232, 224, 204, 255 }
#define C_DIM     (Color){ 132, 130, 138, 255 }
#define C_TEAL    (Color){ 70, 170, 172, 255 }
#define C_WARN    (Color){ 236, 110, 70, 255 }

static void Gauge(const char *label, int row, float frac, Color col, bool warn, float time) {
    int x = 22, y = VIEW_H + 12 + row * 23;
    DrawText(label, x, y + 2, 10, C_DIM);
    DrawRectangle(x + 58, y, 204, 14, C_PANEL_2);
    if (warn && fmodf(time, 0.5f) < 0.25f) col = C_WARN;
    DrawRectangle(x + 60, y + 2, (int)(200 * clampf(frac, 0, 1)), 10, col);
}

static void TextCentred(const char *text, int y, int size, Color col) {
    int w = MeasureText(text, size);
    DrawText(text, (SCREEN_W - w) / 2 + 2, y + 2, size, (Color){ 20, 18, 30, 180 });
    DrawText(text, (SCREEN_W - w) / 2, y, size, col);
}

static void DrawMiniMap(const Game *g, int me) {
    const int x0 = 320, y0 = VIEW_H + 10, w = 640, h = 90;
    const float sx = w / WORLD_W, sy = (h - 6) / (CEILING + 100);
    DrawRectangle(x0, y0, w, h, C_PANEL_2);
    for (int px = 0; px < w; px += 2) {
        int gh = (int)(world_height(&g->world, px / sx) * sy) + 2;
        DrawRectangle(x0 + px, y0 + h - gh, 2, gh, (Color){ 74, 92, 62, 255 });
        if (world_water(&g->world, px / sx)) DrawRectangle(x0 + px, y0 + h - gh, 2, 2, (Color){ 96, 150, 190, 255 });
    }
#define MX(wx) (x0 + (wx) * sx)
#define MY(wy) (y0 + h - 2 - (wy) * sy)
    DrawRectangle((int)MX(g->world.homeX - g->world.stripHalf), (int)MY(g->world.homeY) - 1, (int)(g->world.stripHalf * 2 * sx), 2, C_TEAL);
    for (int i = 0; i < g->world.numTargets; i++) {
        const Target *t = &g->targets[i];
        if (t->alive) DrawRectangle((int)MX(t->x) - 2, (int)MY(t->y) - 4, 4, 4, (Color){ 224, 84, 76, 255 });
    }
    for (int i = 0; i < g->numEnemies; i++)
        if (g->enemies[i].alive) DrawRectangle((int)MX(g->enemies[i].x) - 2, (int)MY(g->enemies[i].y) - 2, 4, 4, (Color){ 250, 170, 70, 255 });
    /* the part of the world on screen */
    DrawRectangleLines((int)MX(g->camX), y0, (int)(SCREEN_W * sx), h, (Color){ 255, 255, 255, 50 });
    for (int i = 0; i < MAX_PILOTS; i++) {                      /* you blink white; the others are steady, in their colours */
        const Plane *p = &g->pilots[i].plane;
        if (!g->pilots[i].active || !p->alive) continue;
        if (i != me) DrawRectangle((int)MX(p->x) - 2, (int)MY(p->y) - 2, 4, 4, i ? Trim(i) : C_TEAL);
        else if (fmodf(g->time, 0.4f) < 0.3f) DrawRectangle((int)MX(p->x) - 2, (int)MY(p->y) - 2, 5, 5, WHITE);
    }
#undef MX
#undef MY
    DrawRectangleLines(x0, y0, w, h, (Color){ 70, 72, 86, 255 });
}

void render_hud(const Game *g, int me, int highScore) {
    const Pilot *pl = &g->pilots[me];
    const Plane *p = &pl->plane;
    DrawRectangle(0, VIEW_H, SCREEN_W, HUD_H, C_PANEL);
    DrawRectangle(0, VIEW_H, SCREEN_W, 2, (Color){ 70, 72, 86, 255 });

    Gauge("FUEL", 0, pl->fuel / FUEL_MAX, (Color){ 226, 182, 84, 255 }, pl->fuel < FUEL_MAX * 0.2f, g->time);
    Gauge("AMMO", 1, pl->ammo / (float)AMMO_MAX, C_INK, pl->ammo == 0, g->time);
    DrawText("BOMBS", 22, VIEW_H + 12 + 46 + 2, 10, C_DIM);
    for (int i = 0; i < BOMBS_MAX; i++) {
        Rectangle r = { 82 + i * 22, VIEW_H + 12 + 46 + 1, 16, 12 };
        DrawRectangleRounded(r, 1, 5, i < pl->bombsLeft ? (Color){ 224, 84, 76, 255 } : C_PANEL_2);
    }
    Gauge("SPEED", 3, p->speed / (V_MAX * 1.5f), C_TEAL, p->stalled, g->time);
    DrawRectangle(82 + (int)(200 * 85 / (V_MAX * 1.5f)), VIEW_H + 12 + 69 - 2, 2, 18, C_WARN);     /* stall speed */

    DrawMiniMap(g, me);

    int x = 990;
    DrawText("SCORE", x, VIEW_H + 14, 10, C_DIM);
    DrawText(TextFormat("%06d", g->score), x, VIEW_H + 26, 30, C_INK);
    DrawText(TextFormat("BEST %06d", highScore > g->score ? highScore : g->score), x, VIEW_H + 60, 10, C_DIM);
    DrawText(TextFormat("ROUND %d OF %d", g->round, LEVELS), x, VIEW_H + 76, 10, C_DIM);
    DrawText("LIVES", x + 150, VIEW_H + 14, 10, C_DIM);
    for (int i = 0; i < pl->lives; i++) {                        /* little planes */
        float lx = x + 152 + i * 26, ly = VIEW_H + 36;
        DrawRectangleRec((Rectangle){ lx, ly, 18, 4 }, C_INK);
        DrawRectangleRec((Rectangle){ lx + 7, ly - 5, 5, 14 }, C_TEAL);
        DrawRectangleRec((Rectangle){ lx, ly - 4, 3, 5 }, C_TEAL);
    }
    if (g->numPilots == 2) {                                    /* how your wingman is doing */
        const Pilot *other = &g->pilots[1 - me];
        DrawText(!other->active ? "WINGMAN GONE" : TextFormat("WINGMAN %d", other->lives), x, VIEW_H + 92, 10, me ? C_TEAL : C_TRIM_2);
    } else if (g->numPilots > 2) {                              /* or all of them: the lives each has left, in their colours */
        DrawText("WINGMEN", x, VIEW_H + 92, 10, C_DIM);
        for (int i = 0, at = x + 58; i < g->numPilots; i++) {
            if (i == me) continue;
            DrawRectangle(at, VIEW_H + 93, 8, 8, i ? Trim(i) : C_TEAL);
            DrawText(g->pilots[i].active ? TextFormat("%d", g->pilots[i].lives) : "-", at + 12, VIEW_H + 92, 10, C_INK);
            at += 30;
        }
    }
    DrawText("ARMOUR", x + 150, VIEW_H + 60, 10, C_DIM);
    for (int i = 0; i < game_max_hp(g); i++)
        DrawRectangle(x + 152 + i * 14, VIEW_H + 74, 10, 10, i < p->hp ? C_TEAL : C_PANEL_2);
    DrawText("ENGINE", x + 210, VIEW_H + 60, 10, p->engineHits ? C_WARN : C_DIM);       /* three birds stop it */
    for (int i = 0; i < 3; i++)
        DrawRectangle(x + 212 + i * 14, VIEW_H + 74, 10, 10, i < 3 - p->engineHits ? (p->engineHits ? C_WARN : C_TEAL) : C_PANEL_2);

    /* words over the view */
    if (pl->msgTimer > 0) TextCentred(pl->msg, 150, 40, C_INK);
    if (p->alive && p->stalled && fmodf(g->time, 0.3f) < 0.18f) TextCentred("STALL", 210, 30, C_WARN);
    else if (p->alive && pl->fuel <= 0 && !p->grounded) TextCentred("NO FUEL", 210, 30, C_WARN);
    else if (p->alive && p->engineHits >= 3 && !p->grounded) TextCentred("ENGINE DEAD", 210, 30, C_WARN);
    if (p->alive && p->grounded && g->time < 12 && g->round == 1 && g->score == 0)
        TextCentred("X to open the throttle, then  ,  to lift the nose", 250, 20, C_INK);
}

/* A dimmed view with a title and a line under it: pause and game over. */
void render_overlay(const char *title, const char *hint) {
    DrawRectangle(0, 0, SCREEN_W, VIEW_H, (Color){ 16, 16, 28, 150 });
    TextCentred(title, 220, 70, C_INK);
    TextCentred(hint, 310, 20, C_INK);
}

static void Choice(int x, int key, const char *name, const char *note) {
    DrawRectangle(x, 226, 210, 78, (Color){ 30, 32, 42, 215 });
    DrawRectangleLines(x, 226, 210, 78, (Color){ 70, 72, 86, 255 });
    DrawText(TextFormat("%d", key), x + 14, 238, 30, (Color){ 250, 214, 150, 255 });
    DrawText(name, x + 44, 240, 20, C_INK);
    DrawText(note, x + 14, 280, 10, C_INK);
}

/* A small counter in the corner of the view: frames a second and, in a network game, the delay. */
void render_stats(int fps, int ping) {
    const char *t = ping >= 0 ? TextFormat("%d FPS   %d ms", fps, ping) : TextFormat("%d FPS", fps);
    int w = MeasureText(t, 10);
    DrawRectangle(SCREEN_W - w - 14, 4, w + 10, 16, (Color){ 0, 0, 0, 90 });
    DrawText(t, SCREEN_W - w - 9, 7, 10, (Color){ 255, 255, 255, 210 });
}

void render_menu(int best, const char *notice, bool advanced) {
    DrawRectangle(0, 0, SCREEN_W, SCREEN_H, (Color){ 16, 16, 28, 120 });
    TextCentred("CANVAS WINGS", 70, 90, C_INK);
    TextCentred("bomb the enemy's works, mind your fuel, get home in one piece", 168, 20, (Color){ 250, 214, 150, 255 });
    Choice(SCREEN_W / 2 - 330, 1, "FLY ALONE", TextFormat("best %06d", best));
    Choice(SCREEN_W / 2 - 105, 2, "HOST A GAME", "open a game for up to three others");
    Choice(SCREEN_W / 2 + 120, 3, "JOIN A GAME", "fly with someone who is hosting");
    if (notice[0]) TextCentred(notice, 328, 20, C_WARN);
    else TextCentred("press 1, 2 or 3", 328, 20, C_INK);

    const char *keys[][2] = {
        { ",  or  Left", advanced ? "pull the nose towards the top wing" : "nose up (rotate counter-clockwise)" },
        { "/  or  Right", advanced ? "push the nose the other way" : "nose down (rotate clockwise)" },
        { ".", "flip over; on the ground, turn round" },         { "X  or  Up", "more throttle" },
        { "Z  or  Down", "less throttle" },                       { "Space", "machine gun" },
        { "B", "drop a bomb" },                                   { "S", "sound on or off" },
        { "P / Esc", "pause / back to this menu" },               { "F", "full screen or a window" },
        { "C", advanced ? "controls: ADVANCED (press C for easy)" : "controls: EASY (press C for advanced)" },
    };
    DrawRectangle(SCREEN_W / 2 - 330, 384, 660, 176, (Color){ 30, 32, 42, 215 });
    for (int i = 0; i < 11; i++) {
        int x = SCREEN_W / 2 - 312 + (i % 2) * 330, y = 398 + (i / 2) * 26;
        DrawText(keys[i][0], x, y, 10, (Color){ 250, 214, 150, 255 });
        DrawText(keys[i][1], x + 92, y, 10, C_INK);
    }
    TextCentred("Stop on your own runway with the throttle closed to refuel, rearm and repair.", 578, 10, C_INK);
}

/* ---------- app icon: ./wings --icon out.png draws a 1024x1024 PNG ---------- */
void render_icon(const char *path) {
    const int N = 1024;
    RenderTexture2D rt = LoadRenderTexture(N, N);
    Rectangle tile = { 100, 100, 824, 824 };               /* macOS icon grid: 824px tile on a 1024 canvas */
    BeginTextureMode(rt);
    ClearBackground(BLANK);
    DrawRectangleRounded(tile, 0.45f, 32, C_SOIL);
    BeginScissorMode(0, 0, N, 760);
    DrawRectangleRounded(tile, 0.45f, 32, C_GRASS);
    EndScissorMode();
    BeginScissorMode(0, 0, N, 720);
    DrawRectangleRounded(tile, 0.45f, 32, C_SKY_LOW);
    EndScissorMode();
    BeginScissorMode(0, 0, N, 430);
    DrawRectangleRounded(tile, 0.45f, 32, (Color){ 104, 98, 140, 255 });
    EndScissorMode();
    BeginScissorMode(0, 0, N, 720);
    DrawCircle(690, 700, 190, (Color){ 255, 214, 160, 90 });
    DrawCircle(690, 700, 130, C_SUN);
    EndScissorMode();
    /* the plane, climbing across the sun */
    Plane p = { 0 };
    p.y = VIEW_H;
    p.angle = 0.3f;
    p.propPhase = 1.2f;
    camX = camY = 0;
    rlPushMatrix();
    rlTranslatef(520, 480, 0);
    rlScalef(12, 12, 1);
    DrawBiplane(&p, (Color){ 232, 220, 190, 255 }, (Color){ 244, 238, 220, 255 }, (Color){ 46, 122, 130, 255 });
    rlPopMatrix();
    EndTextureMode();
    Image img = LoadImageFromTexture(rt.texture);
    ImageFlipVertical(&img);
    ExportImage(img, path);
    UnloadImage(img);
    UnloadRenderTexture(rt);
}

/* ---------- setting up a network game ---------- */
static void Panel(const char *title) {
    DrawRectangle(0, 0, SCREEN_W, SCREEN_H, (Color){ 16, 16, 28, 150 });
    DrawRectangle(SCREEN_W / 2 - 330, 150, 660, 360, (Color){ 30, 32, 42, 235 });
    DrawRectangleLines(SCREEN_W / 2 - 330, 150, 660, 360, (Color){ 70, 72, 86, 255 });
    TextCentred(title, 172, 40, C_INK);
}

void render_host(const char *ip, bool failed, char guests[][16], int count) {
    Panel("HOST A GAME");
    if (failed) {
        TextCentred("Could not open the game's network port.", 270, 20, C_WARN);
        TextCentred("Is another copy of the game already hosting on this machine?", 304, 20, C_INK);
    } else {
        /* everyone who is in, in the order and the colours they will fly in */
        int x = SCREEN_W / 2 - 290;
        DrawText(TextFormat("PILOTS  %d OF %d", count + 1, MAX_PILOTS), x, 236, 10, C_DIM);
        for (int i = 0; i <= count; i++) {
            DrawRectangle(x, 260 + i * 30, 16, 16, Trim(i));
            DrawText(i ? guests[i - 1] : "you", x + 28, 258 + i * 30, 20, C_INK);
        }
        if (count < MAX_PILOTS - 1) DrawText(TextFormat("waiting for more%.*s", (int)(GetTime() * 2) % 4, "..."), x + 28, 258 + (count + 1) * 30, 20, C_DIM);
        int rx = SCREEN_W / 2 + 40;
        DrawText("OTHERS CHOOSE JOIN A GAME ON THIS", rx, 236, 10, C_DIM);
        DrawText("NETWORK, OR TYPE THIS ADDRESS:", rx, 250, 10, C_DIM);
        DrawText(ip, rx, 274, 30, (Color){ 250, 214, 150, 255 });
        if (count > 0) TextCentred("Press Enter to start the game", 410, 20, (Color){ 250, 214, 150, 255 });
        else TextCentred("You can start once someone has joined.", 410, 20, C_DIM);
    }
    TextCentred(!failed && count > 0 ? "Enter to start, Esc to go back" : "Esc to go back", 470, 20, C_DIM);
}

/* A guest who is in, until the host starts the game. */
void render_wait(int me, int pilots) {
    Panel("JOIN A GAME");
    if (me < 1 || me >= MAX_PILOTS) TextCentred("You are in.", 250, 20, C_INK);
    else {
        TextCentred(TextFormat("You are in: pilot %d of %d so far.", me + 1, pilots), 250, 20, C_INK);
        const char *text = TextFormat("You fly the plane with %s trim", trimName[me]);
        int w = MeasureText(text, 20);
        DrawRectangle((SCREEN_W - w) / 2 - 28, 302, 16, 16, Trim(me));
        TextCentred(text, 300, 20, C_INK);
    }
    TextCentred(TextFormat("Waiting for the host to start the game%.*s", (int)(GetTime() * 2) % 4, "..."), 370, 20, (Color){ 250, 214, 150, 255 });
    TextCentred("Esc to leave", 470, 20, C_DIM);
}

void render_join(char ips[][16], int count, int sel, const char *typed, const char *status) {
    Panel("JOIN A GAME");
    int x = SCREEN_W / 2 - 290;
    DrawText("GAMES ON THIS NETWORK", x, 236, 10, C_DIM);
    if (count == 0) DrawText(TextFormat("looking%.*s", (int)(GetTime() * 2) % 4, "..."), x, 258, 20, C_INK);
    for (int i = 0; i < count; i++) {
        bool on = i == sel && !typed[0];
        if (on) DrawRectangle(x - 8, 254 + i * 30, 300, 28, C_TRIM_1);
        DrawText(ips[i], x, 258 + i * 30, 20, C_INK);
    }
    DrawText("OR TYPE THE HOST'S ADDRESS", x, 384, 10, C_DIM);
    DrawRectangle(x - 8, 402, 300, 32, C_PANEL_2);
    DrawText(TextFormat("%s%s", typed, fmodf((float)GetTime(), 1.0f) < 0.5f ? "_" : ""), x, 408, 20, (Color){ 250, 214, 150, 255 });
    if (status[0]) DrawText(status, x + 320, 408, 20, C_WARN);
    TextCentred(count > 1 ? "Up and Down to choose, Enter to join, Esc to go back" : "Enter to join, Esc to go back", 470, 20, C_DIM);
}
