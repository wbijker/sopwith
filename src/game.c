#include "game.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define BOMB_G     320.0f
#define FADE_OUT   0.9f                 /* seconds for the view to go dark at the end of a round */
#define FADE_IN    1.3f                 /* and to come up again on the next */
#define BLAST_R    38.0f                /* how far to the side of a target a bomb can land and still wreck it */

/* ---------- small helpers ---------- */
static float Rnd(Game *g) {             /* 0..1; the game keeps its own generator so runs can be repeated */
    g->rng = g->rng * 1664525u + 1013904223u;
    return ((g->rng >> 8) & 0xFFFF) / 65535.0f;
}
float game_rnd(Game *g) { return Rnd(g); }
static float Rnd2(Game *g) { return Rnd(g) * 2 - 1; }

static void Emit(Game *g, int kind, float x, float y, float vx, float vy, float life, float size) {
    g->parts[g->nextPart] = (Particle){ x, y, vx, vy, life, life, size, kind };
    g->nextPart = (g->nextPart + 1) % MAX_PARTS;
}

void game_emit(Game *g, int kind, float x, float y, float vx, float vy, float life, float size) { Emit(g, kind, x, y, vx, vy, life, size); }

/* Something has gone into the water. */
static void Splash(Game *g, float x, float y, float size) {
    for (int i = 0; i < (int)(10 * size); i++)
        Emit(g, P_SPLASH, x + Rnd2(g) * 6 * size, y + 2, Rnd2(g) * 50 * size, (70 + Rnd(g) * 130) * sqrtf(size), 0.5f + Rnd(g) * 0.5f, 2 + Rnd(g) * 3 * size);
}

void game_explode(Game *g, float x, float y, float size) {
    for (int i = 0; i < (int)(16 * size); i++) {
        float a = Rnd(g) * 2 * PI, v = (30 + Rnd(g) * 110) * size;
        Emit(g, P_FIRE, x + Rnd2(g) * 8, y + Rnd2(g) * 8, cosf(a) * v, sinf(a) * v + 40, 0.3f + Rnd(g) * 0.5f, (7 + Rnd(g) * 8) * size);
    }
    for (int i = 0; i < (int)(8 * size); i++)
        Emit(g, P_SMOKE, x + Rnd2(g) * 14, y + Rnd2(g) * 10, Rnd2(g) * 30, 20 + Rnd(g) * 50, 1.0f + Rnd(g) * 1.2f, (8 + Rnd(g) * 8) * size);
    for (int i = 0; i < (int)(10 * size); i++)
        Emit(g, P_DEBRIS, x, y, Rnd2(g) * 160, 60 + Rnd(g) * 200, 0.8f + Rnd(g) * 0.8f, 2 + Rnd(g) * 2);
    if (g->shake < 0.25f * size) g->shake = 0.25f * size;
    g->sfx |= SFX_BOOM;
}

static void SpawnBullet(Game *g, float x, float y, float vx, float vy, bool hostile) {
    for (int i = 0; i < MAX_BULLETS; i++)
        if (!g->bullets[i].live) { g->bullets[i] = (Bullet){ x, y, vx, vy, true, hostile }; return; }
}

void game_fire_gun(Game *g, const Plane *p, bool hostile) {
    float c = cosf(p->angle), s = sinf(p->angle);
    float v = (hostile ? ENEMY_BULLET_V : BULLET_V) + p->speed;
    SpawnBullet(g, p->x + c * 26, p->y + s * 26, c * v, s * v, hostile);
    g->sfx |= SFX_GUN;
}

static void Say(Pilot *pl, const char *text, float secs) {
    snprintf(pl->msg, sizeof pl->msg, "%s", text);
    pl->msgTimer = secs;
}
static void SayAll(Game *g, const char *text, float secs) {
    for (int i = 0; i < MAX_PILOTS; i++) Say(&g->pilots[i], text, secs);
}

/* ---------- the players ---------- */
int game_max_hp(const Game *g) { (void)g; return 3; }            /* bullet hits a plane can take */

/* The nearest player still flying: what the enemy's pilots and gunners go for. With nobody
   alive it is the first player's wreck, which they ignore. */
const Plane *game_nearest_pilot(const Game *g, float x, float y) {
    const Plane *best = &g->pilots[0].plane;
    float bestD = 1e30f;
    for (int i = 0; i < MAX_PILOTS; i++) {
        const Plane *p = &g->pilots[i].plane;
        float d = hypotf(p->x - x, p->y - y);
        if (g->pilots[i].active && p->alive && d < bestD) { best = p; bestD = d; }
    }
    return best;
}

/* Put a player's plane back on the runway, engine idling, facing the enemy, fully loaded. */
static void ResetPilot(Game *g, Pilot *pl) {
    Plane *p = &pl->plane;
    memset(p, 0, sizeof *p);
    p->alive = true;
    p->grounded = true;
    /* nose to tail; more than two close up, to fit on the shortest runway with room to take off */
    p->x = g->world.homeX - g->world.stripHalf + (g->numPilots > 2 ? 40 + 60 * (int)(pl - g->pilots) : 60 + 80 * (int)(pl - g->pilots));
    p->y = g->world.homeY + WHEEL;
    p->hp = game_max_hp(g);
    pl->ammo = AMMO_MAX;
    pl->bombsLeft = BOMBS_MAX;
    pl->fuel = FUEL_MAX;
    pl->autopilot = false;
    /* flying alone, the sky is swept of enemy shot for a fresh start */
    if (g->numPilots == 1)
        for (int i = 0; i < MAX_BULLETS; i++) if (g->bullets[i].hostile) g->bullets[i].live = false;
}

static void KillPilot(Game *g, Pilot *pl, const char *why) {
    Plane *p = &pl->plane;
    if (!p->alive) return;
    game_explode(g, p->x, p->y, 1.3f);
    p->alive = false;
    pl->lives--;
    pl->autopilot = false;
    pl->deadTimer = 2.5f;
    Say(pl, why, 2.5f);
}

/* A bird has gone through the engine. */
void game_engine_hit(Game *g, Pilot *pl) {
    Plane *p = &pl->plane;
    if (pl->struck > 0) return;         /* one bird at a time, however thick the flock */
    pl->struck = 1.5f;
    if (p->engineHits < 3) p->engineHits++;
    Say(pl, p->engineHits >= 3 ? "BIRD STRIKE: ENGINE DEAD" : "BIRD STRIKE: ENGINE DAMAGED", 2.2f);
    for (int n = 0; n < 5; n++) Emit(g, P_SMOKE, p->x + Rnd2(g) * 6, p->y + Rnd2(g) * 6, Rnd2(g) * 30, 10 + Rnd(g) * 30, 0.8f, 5);
    g->sfx |= SFX_HIT;
}

void game_drop_pilot(Game *g, int who) {
    g->pilots[who].active = false;
    g->pilots[who].plane.alive = false;
}

/* Standing on the home strip, the ground crew refuels, rearms and patches the plane up. */
static void Service(Game *g, Pilot *pl, float dt) {
    Plane *p = &pl->plane;
    bool full = pl->fuel >= FUEL_MAX && pl->ammo >= AMMO_MAX && pl->bombsLeft >= BOMBS_MAX && p->hp >= game_max_hp(g) && p->engineHits == 0;
    if (full) return;
    pl->fuel = fminf(FUEL_MAX, pl->fuel + 45 * dt);
    p->bombCd -= dt;                    /* reused as the loading clock while parked */
    if (p->bombCd <= 0) {
        p->bombCd = 0.3f;
        if (pl->ammo < AMMO_MAX) pl->ammo = pl->ammo + 30 > AMMO_MAX ? AMMO_MAX : pl->ammo + 30;
        if (pl->bombsLeft < BOMBS_MAX) pl->bombsLeft++;
        if (p->hp < game_max_hp(g)) p->hp++;
        if (p->engineHits > 0) p->engineHits--;
    }
    if (pl->fuel >= FUEL_MAX && pl->ammo >= AMMO_MAX && pl->bombsLeft >= BOMBS_MAX && p->hp >= game_max_hp(g) && p->engineHits == 0)
        Say(pl, "REFUELLED AND REARMED", 1.6f);
}

/* ---------- targets ---------- */
static void SetupTargets(Game *g) {
    const World *w = &g->world;
    for (int i = 0; i < w->numTargets; i++) {
        Target *t = &g->targets[i];
        memset(t, 0, sizeof *t);
        t->kind = w->targetKind[i];
        t->x0 = t->x = w->targetX[i];
        t->y = world_height(w, t->x);
        t->hp = targetHp[t->kind];
        t->alive = true;
        t->aim = PI * 0.75f;
    }
    g->targetsLeft = w->numTargets;
}

static bool InTarget(const Target *t, float x, float y, float pad) {
    return t->alive && fabsf(x - t->x) < targetW[t->kind] * 0.5f + pad && y > t->y - pad && y < t->y + targetH[t->kind] + pad;
}

static void DamageTarget(Game *g, Target *t, int dmg) {
    t->hp -= dmg;
    t->flash = 0.12f;
    if (t->hp > 0) { g->sfx |= SFX_HIT; return; }
    t->alive = false;
    g->targetsLeft--;
    g->score += targetScore[t->kind];
    game_explode(g, t->x, t->y + targetH[t->kind] * 0.5f, t->kind == T_DEPOT ? 2.0f : t->kind == T_FACTORY ? 1.7f : 1.2f);
}

/* A tank or a ship tracks the nearest player with its gun and lobs a shell whenever they stray
   into range. A ship's gun is the slower of the two. */
static void TankGun(Game *g, Target *t, float dt) {
    float gx = t->x, gy = t->y + targetH[t->kind] - 5;
    const Plane *p = game_nearest_pilot(g, gx, gy);
    float dx = p->x - gx, dy = p->y - gy, dist = hypotf(dx, dy);
    const float range = 560;
    const float shellV = 330;
    t->cd -= dt;
    float want = PI * 0.75f;
    bool inRange = p->alive && !p->grounded && dy > 30 && dist < range;
    if (inRange) {
        /* aim where the player will be, and above it by as much as the shell will have fallen */
        float lead = dist / shellV, ax = dx, ay = dy;
        for (int n = 0; n < 3; n++) {
            ax = dx + cosf(p->angle) * p->speed * lead;
            ay = dy + sinf(p->angle) * p->speed * lead + 0.5f * SHOT_G * lead * lead;
            lead = fminf(hypotf(ax, ay) / shellV, 2.5f);
        }
        want = atan2f(ay, ax);
        want = clampf(want, 0.15f, PI - 0.15f);
    }
    t->aim += clampf(angdiff(want, t->aim), -1.6f * dt, 1.6f * dt);
    if (inRange && t->cd <= 0 && fabsf(angdiff(want, t->aim)) < 0.08f) {
        SpawnBullet(g, gx + cosf(t->aim) * 22, gy + sinf(t->aim) * 22, cosf(t->aim) * shellV, sinf(t->aim) * shellV, true);
        Emit(g, P_SMOKE, gx + cosf(t->aim) * 24, gy + sinf(t->aim) * 24, 0, 10, 0.5f, 5);
        t->cd = fmaxf(0.9f, 1.5f - 0.1f * (g->round - 1)) * (t->kind == T_SHIP ? 1.6f : 1);
        g->sfx |= SFX_SHELL;
    }
}

static void UpdateTargets(Game *g, float dt) {
    for (int i = 0; i < g->world.numTargets; i++) {
        Target *t = &g->targets[i];
        if (t->flash > 0) t->flash -= dt;
        if (!t->alive) continue;
        if (t->kind == T_TANK) {        /* tanks patrol their pad */
            t->x = t->x0 + 60 * sinf(g->time * 0.25f + i);
            t->y = world_height(&g->world, t->x);
            TankGun(g, t, dt);
        }
        if (t->kind == T_SHIP) TankGun(g, t, dt);
    }
}

/* ---------- shots ---------- */
static void UpdateBullets(Game *g, float dt) {
    for (int i = 0; i < MAX_BULLETS; i++) {
        Bullet *b = &g->bullets[i];
        if (!b->live) continue;
        if (b->hostile) b->vy -= SHOT_G * dt;       /* enemy shot arcs over and comes back to earth */
        b->x += b->vx * dt;
        b->y += b->vy * dt;
        /* a player's shot never runs out of puff: it goes on until it hits something or leaves the world */
        if (b->x < 0 || b->x > WORLD_W || b->y > CEILING + 120) { b->live = false; continue; }
        if (b->y < world_height(&g->world, b->x)) {
            if (world_water(&g->world, b->x)) Splash(g, b->x, world_height(&g->world, b->x), 0.3f);
            else Emit(g, P_SMOKE, b->x, b->y + 2, 0, 20, 0.35f, 3);
            b->live = false;
            continue;
        }
        if (b->hostile) {
            for (int k = 0; k < MAX_PILOTS && b->live; k++) {
                Plane *p = &g->pilots[k].plane;
                if (p->alive && hypotf(b->x - p->x, b->y - p->y) < 14) {
                    b->live = false;
                    for (int n = 0; n < 4; n++) Emit(g, P_SPARK, b->x, b->y, Rnd2(g) * 90, Rnd2(g) * 90, 0.3f, 2);
                    g->sfx |= SFX_HIT;
                    if (--p->hp <= 0) KillPilot(g, &g->pilots[k], "SHOT DOWN");
                }
            }
            continue;
        }
        for (int k = 0; k < g->numEnemies && b->live; k++) {
            Plane *e = &g->enemies[k];
            if (e->alive && hypotf(b->x - e->x, b->y - e->y) < 15) {
                b->live = false;
                for (int n = 0; n < 4; n++) Emit(g, P_SPARK, b->x, b->y, Rnd2(g) * 90, Rnd2(g) * 90, 0.3f, 2);
                g->sfx |= SFX_HIT;
                if (--e->hp <= 0) enemy_kill(g, e, true);
            }
        }
        if (!b->live) continue;
        for (int k = 0; k < g->world.numTargets; k++)
            if (InTarget(&g->targets[k], b->x, b->y, 2)) {
                for (int n = 0; n < 3; n++) Emit(g, P_SPARK, b->x, b->y, Rnd2(g) * 90, 40 + Rnd(g) * 90, 0.3f, 2);
                DamageTarget(g, &g->targets[k], 1);
                b->live = false;
                break;
            }
    }
}

static void Blast(Game *g, float x, float y) {
    game_explode(g, x, y, 1.0f);
    for (int k = 0; k < g->world.numTargets; k++) {
        Target *t = &g->targets[k];
        if (InTarget(t, x, y, BLAST_R)) DamageTarget(g, t, 10);
    }
    for (int k = 0; k < g->numEnemies; k++)
        if (g->enemies[k].alive && hypotf(g->enemies[k].x - x, g->enemies[k].y - y) < BLAST_R + 10) enemy_kill(g, &g->enemies[k], true);
    for (int k = 0; k < MAX_PILOTS; k++) {                      /* too low, too slow: anyone's bomb will do it */
        Plane *p = &g->pilots[k].plane;
        if (p->alive && hypotf(p->x - x, p->y - y) < BLAST_R + 6) KillPilot(g, &g->pilots[k], "CAUGHT IN THE BLAST");
    }
}

static void UpdateBombs(Game *g, float dt) {
    for (int i = 0; i < MAX_BOMBS; i++) {
        Bomb *b = &g->bombs[i];
        if (!b->live) continue;
        b->vy -= BOMB_G * dt;
        b->x += b->vx * dt;
        b->y += b->vy * dt;
        bool hit = b->y <= world_height(&g->world, b->x) || b->x < 0 || b->x > WORLD_W;
        for (int k = 0; k < g->world.numTargets && !hit; k++) hit = InTarget(&g->targets[k], b->x, b->y, 3);
        if (hit) {
            b->live = false;
            Blast(g, b->x, b->y);
            if (world_water(&g->world, b->x)) Splash(g, b->x, world_height(&g->world, b->x), 2);
        }
    }
}

static void UpdateParticles(Game *g, float dt) {
    for (int i = 0; i < MAX_PARTS; i++) {
        Particle *p = &g->parts[i];
        if (p->life <= 0) continue;
        p->life -= dt;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        if (p->kind == P_DEBRIS || p->kind == P_SPARK || p->kind == P_SPLASH) p->vy -= 320 * dt;
        else if (p->kind == P_FEATHER) { p->vx *= 1 - 3 * dt; p->vy += (-22 - p->vy) * 3 * dt; }     /* drifting down */
        else { p->vx *= 1 - 2 * dt; p->vy *= 1 - 2 * dt; if (p->kind == P_SMOKE) p->vy += 40 * dt; }
    }
}

/* ---------- flying home on H ----------
   The autopilot heads for the strip above the ground, comes down a steady slope to a point
   near the runway's near end, and holds the wheels just off it until they touch. There is a
   hill hard against the left end of the strip, so unless the plane is already low on that side
   it lands from the right: if it is too high, too fast or on the wrong side it first flies out
   to the right, turns round over the top and comes back in. */
static PlaneCtl Autopilot(Game *g, Pilot *pl, float dt) {
    Plane *p = &pl->plane;
    const World *w = &g->world;
    PlaneCtl c = { 0 };
    if (p->grounded) {
        p->throttle = 0;
        if (p->speed < 1) pl->autopilot = false;
        return c;
    }
    float level = w->homeY + WHEEL, dir, alt, want;
    const float look = 110;
    if (pl->apDir == 0) {                                        /* just switched on: pick an approach */
        pl->apDir = p->x < w->homeX - w->stripHalf ? 1 : -1;
        pl->apOut = false;
    }
    float touchX = w->homeX - pl->apDir * (w->stripHalf - 70);
    float dist = (touchX - p->x) * pl->apDir;                    /* still to go before the wheels should touch */
    if (!pl->apOut) {
        bool tooHigh = dist < 1400 && p->y - level > fmaxf(dist, 0) * 0.30f + 40;
        bool tooFast = dist < 200 && p->speed > 185;
        bool past = dist < -(2 * w->stripHalf - 130);
        if (tooHigh || tooFast || past) pl->apOut = true;
    }
    /* far enough out, and low enough for the height the turn will add: turn back and land
       leftwards. Over high ground it flies on until the way down from there is shallow enough. */
    float back = p->x - (w->homeX + w->stripHalf - 70);
    if (pl->apOut && p->x > w->homeX + w->stripHalf + 1200 && (p->y + 230 - level < back * 0.30f + 40 || p->x > WORLD_W - 700)) {
        pl->apOut = false;
        pl->apDir = -1;
        touchX = w->homeX + w->stripHalf - 70;
        dist = p->x - touchX;
    }
    if (pl->apOut) {
        dir = 1;
        alt = fmaxf(level + 190, world_rise(w, p->x, 1, 450) + 90);
        want = 0.9f;
    } else {
        dir = pl->apDir;
        float aimD = dist - look;
        alt = level + (aimD > 0 ? fminf(aimD * 0.16f, 380) : -8);
        if (aimD > 80) alt = fmaxf(alt, world_rise(w, p->x, dir, clampf(aimD, look, 450)) + 75);
        want = dist > 1600 ? 0.9f : 0.48f;
    }
    float pitch = clampf(atan2f(alt - p->y, look), -0.45f, 0.6f);
    float des = dir > 0 ? pitch : PI - pitch;
    if (cosf(p->angle) * dir < 0) {                             /* facing the wrong way: turn round over the top */
        des = dir > 0 ? 0.9f : PI - 0.9f;
        want = 0.9f;
    } else p->flipped = dir < 0;
    if (p->speed < 115 && want < 0.7f) want = 0.7f;
    p->throttle += clampf(want - p->throttle, -1.2f * dt, 1.2f * dt);
    c.pitch = clampf(angdiff(des, p->angle) * 5, -1, 1);
    return c;
}

/* ---------- one step of a player ---------- */
static void UpdatePilot(Game *g, Pilot *pl, Input in, float dt) {
    Plane *p = &pl->plane;
    if (pl->msgTimer > 0) pl->msgTimer -= dt;
    if (pl->struck > 0) pl->struck -= dt;
    if (!pl->active) return;
    if (!p->alive) {                    /* shot down: back on the runway after a pause, if there is a life left */
        if (pl->lives > 0 && g->state == ST_PLAY && (pl->deadTimer -= dt) <= 0) ResetPilot(g, pl);
        return;
    }
    PlaneCtl c = { in.pitch, in.throttle, in.flip };
    if (in.home) { pl->autopilot = !pl->autopilot; pl->apDir = 0; }
    if (in.pitch != 0 || in.throttle != 0 || in.flip) pl->autopilot = false;     /* touching the controls takes over */
    if (pl->autopilot) c = Autopilot(g, pl, dt);
    bool wasStalled = p->stalled;
    int ev = plane_step(p, &g->world, c, pl->fuel > 0 && p->engineHits < 3, dt);
    if (ev == EV_CRASH) {
        bool wet = world_water(&g->world, p->x);
        if (wet) Splash(g, p->x, world_height(&g->world, p->x), 2.5f);
        KillPilot(g, pl, wet ? "DITCHED IN THE LAKE" : pl->fuel <= 0 ? "OUT OF FUEL" : wasStalled ? "STALLED AND CRASHED" : "CRASHED");
        return;
    }
    if (ev == EV_LAND || ev == EV_BOUNCE) g->sfx |= SFX_LAND;
    if (ev == EV_BOUNCE) Say(pl, "BOUNCED", 1.0f);
    if (ev == EV_ROCKS) {
        Say(pl, "HIT THE ROCKS", 1.6f);
        for (int n = 0; n < 8; n++) Emit(g, P_DEBRIS, p->x, p->y - WHEEL, Rnd2(g) * 120, 60 + Rnd(g) * 140, 0.6f + Rnd(g) * 0.5f, 2 + Rnd(g) * 2);
        if (g->shake < 0.2f) g->shake = 0.2f;
        g->sfx |= SFX_HIT | SFX_LAND;
    }
    /* open ground is hard on the undercarriage: every bounce off it, grass or rocks, costs one
       armour, and the one that takes the last is the end of the plane. The airfield is kinder. */
    if ((ev == EV_BOUNCE || ev == EV_ROCKS) && !world_field(&g->world, p->x) && --p->hp <= 0) {
        KillPilot(g, pl, "SHAKEN TO PIECES");
        return;
    }
    if (!p->grounded || p->speed > 1 || p->throttle > 0)
        pl->fuel = fmaxf(0, pl->fuel - (0.3f + 0.7f * p->throttle) * 0.9f * dt);
    if (p->grounded && p->speed < 5 && p->throttle < 0.05f) Service(g, pl, dt);

    p->fireCd -= dt;
    p->bombCd -= dt;
    if (in.fire && p->fireCd <= 0 && pl->ammo > 0) {
        game_fire_gun(g, p, false);
        pl->ammo--;
        p->fireCd = 0.1f;
    }
    if (in.bomb && p->bombCd <= 0 && pl->bombsLeft > 0 && !p->grounded) {
        for (int i = 0; i < MAX_BOMBS; i++)
            if (!g->bombs[i].live) {
                float up = p->flipped ? -1 : 1;                 /* bombs leave from the belly */
                g->bombs[i] = (Bomb){ p->x + sinf(p->angle) * 12 * up, p->y - cosf(p->angle) * 12 * up,
                                      cosf(p->angle) * p->speed, sinf(p->angle) * p->speed, true };
                pl->bombsLeft--;
                p->bombCd = 0.4f;
                g->sfx |= SFX_DROP;
                break;
            }
    }
    for (int k = 0; k < g->numEnemies; k++) {                   /* mid-air collision */
        Plane *e = &g->enemies[k];
        if (e->alive && hypotf(e->x - p->x, e->y - p->y) < 22) {
            enemy_kill(g, e, true);
            KillPilot(g, pl, "COLLISION");
            return;
        }
    }
    for (int k = 0; k < g->world.numTargets; k++)               /* flying into a building */
        if (InTarget(&g->targets[k], p->x, p->y, 8)) {
            DamageTarget(g, &g->targets[k], 6);
            KillPilot(g, pl, "CRASHED");
            return;
        }
}

/* A plane that has taken hits trails smoke. */
static void TrailSmoke(Game *g, const Plane *p, bool hurt, float dt) {
    if (p->alive && hurt && Rnd(g) < 14 * dt)
        Emit(g, P_SMOKE, p->x - cosf(p->angle) * 14, p->y - sinf(p->angle) * 14, Rnd2(g) * 8, 6, 0.9f, 4.5f);
}

/* Each player's view follows their own plane, looking a little ahead of the nose. */
void game_camera(Game *g, int me, float dt) {
    const Plane *p = &g->pilots[me].plane;
    if (!p->alive) return;
    float tx = p->x - SCREEN_W * 0.5f + cosf(p->angle) * p->speed * 0.7f;
    float ty = p->y - VIEW_H * 0.45f;
    float k = g->fade > 0.85f ? 1 : clampf(4 * dt, 0, 1);       /* in the dark between rounds it goes straight there */
    g->camX += (tx - g->camX) * k;
    g->camY += (ty - g->camY) * k;
    g->camX = clampf(g->camX, 0, WORLD_W - SCREEN_W);
    g->camY = clampf(g->camY, 0, CEILING + 120 - VIEW_H);
}

/* Set up a round: its own landscape, the enemy's targets and planes, the birds. Anything still
   in the air from the round before would be flying through new hills, so it goes. */
void game_start_round(Game *g, int round) {
    g->round = round;
    g->cleared = false;
    g->roundTimer = 0;
    world_init(&g->world, round);
    memset(g->bullets, 0, sizeof g->bullets);
    memset(g->bombs, 0, sizeof g->bombs);
    g->numEnemies = 0;                  /* so the enemy's planes all start afresh */
    SetupTargets(g);
    enemies_setup(g);
    g->birds = bird_count(g) >= 32 ? ~0u : (1u << bird_count(g)) - 1;
}

void game_new(Game *g, int pilots) {
    memset(g, 0, sizeof *g);
    g->rng = 2024;
    g->numPilots = pilots;
    game_start_round(g, 1);
    for (int i = 0; i < pilots; i++) {
        g->pilots[i].active = true;
        g->pilots[i].lives = 3;
        ResetPilot(g, &g->pilots[i]);
    }
}

/* A round is won when every target is gone, but the next does not start until everyone still
   in the game is back on the runway and standing still. Then the view fades out, the next
   round's landscape is made while it is dark, and it fades in again. */
static void EndOfRound(Game *g, float dt) {
    if (!g->cleared) {
        g->cleared = true;
        g->roundTimer = 1.5f;
        g->score += 500 * g->round;
        g->sfx |= SFX_CLEAR;
        char text[48];
        snprintf(text, sizeof text, "ROUND %d CLEARED  +%d", g->round, 500 * g->round);
        SayAll(g, text, 3);
    }
    bool down[MAX_PILOTS], all = true;
    int flying = 0;
    for (int i = 0; i < MAX_PILOTS; i++) {
        const Pilot *pl = &g->pilots[i];
        const Plane *p = &pl->plane;
        /* someone shot down with a life left will be back on the runway shortly: wait for them */
        down[i] = !pl->active || (p->alive ? p->grounded && p->speed < 5 : pl->lives == 0);
        if (!down[i]) { all = false; flying++; }
    }
    for (int i = 0; i < MAX_PILOTS; i++) {
        Pilot *pl = &g->pilots[i];
        if (!pl->active || !pl->plane.alive || pl->msgTimer > 0.3f) continue;
        Say(pl, !down[i] ? (g->round >= LEVELS ? "LAND TO FINISH THE JOB" : "LAND TO START THE NEXT ROUND") : g->round >= LEVELS ? "" : all ? "GET READY" : flying > 1 ? "WAITING FOR THE OTHERS TO LAND" : "WAITING FOR YOUR WINGMAN TO LAND", 0.8f);
    }
    if (!all) {                         /* someone has taken off again: the view comes back */
        g->roundTimer = 1.5f;
        g->fade = fmaxf(0, g->fade - dt / FADE_IN);
    } else if ((g->roundTimer -= dt) > 0) {
    } else if (g->round >= LEVELS) {    /* that was the last of them */
        g->won = true;
        g->state = ST_OVER;
        SayAll(g, "", 0);
    } else if ((g->fade += dt / FADE_OUT) >= 1) {
        /* dark: put the new landscape in place, and everyone on its runway */
        g->fade = 1;
        game_start_round(g, g->round + 1);
        for (int i = 0; i < MAX_PILOTS; i++)
            if (g->pilots[i].active && g->pilots[i].plane.alive) ResetPilot(g, &g->pilots[i]);
        char text[48];
        snprintf(text, sizeof text, "ROUND %d", g->round);
        SayAll(g, text, 3);
    }
}

void game_update(Game *g, const Input in[MAX_PILOTS], float dt) {
    g->time += dt;
    if (g->shake > 0) g->shake -= dt;
    /* the game is over once nobody still in it has a plane or a life left */
    bool anyLeft = false;
    for (int i = 0; i < MAX_PILOTS; i++) {
        const Pilot *pl = &g->pilots[i];
        if (pl->active && (pl->plane.alive || pl->lives > 0 || pl->deadTimer > 0)) anyLeft = true;
    }
    if (!anyLeft && g->state == ST_PLAY) { g->state = ST_OVER; SayAll(g, "GAME OVER", 1e9f); }
    if (g->targetsLeft == 0 && g->state != ST_OVER) EndOfRound(g, dt);
    else if (g->fade > 0) g->fade = fmaxf(0, g->fade - dt / FADE_IN);
    for (int i = 0; i < MAX_PILOTS; i++) {
        Pilot *pl = &g->pilots[i];
        if (!pl->plane.alive && pl->deadTimer > 0 && pl->lives == 0) pl->deadTimer -= dt;     /* the last wreck burns out */
        UpdatePilot(g, pl, in[i], dt);
        TrailSmoke(g, &pl->plane, pl->plane.hp * 2 <= game_max_hp(g) || pl->plane.engineHits > 0, dt);
    }
    enemies_update(g, dt);
    for (int i = 0; i < g->numEnemies; i++) TrailSmoke(g, &g->enemies[i], g->enemies[i].hp < 2, dt);
    UpdateTargets(g, dt);
    birds_update(g);
    UpdateBullets(g, dt);
    UpdateBombs(g, dt);
    UpdateParticles(g, dt);
}
