#include "game.h"
#include <math.h>
#include <string.h>

/* ---------- enemy pilots ----------
   Enemy planes obey the same flight rules as the player. Each one patrols its own side of the
   map at a comfortable height and turns on the player when they come within sight. Later rounds
   give them sharper turns, longer sight and a faster trigger. */

/* The first two rounds are flown against ground fire alone. One enemy plane turns up in round
   three and a second in round five; there are never more than two. */
int enemy_count(const Game *g) {
    return g->round >= 5 ? 2 : g->round >= 3 ? 1 : 0;
}

static float Skill(const Game *g) { return clampf(0.75f + 0.08f * (g->round - 1), 0, 1); }

static void Spawn(Game *g, Plane *e, float x) {
    memset(e, 0, sizeof *e);
    e->alive = e->isEnemy = true;
    e->x = x;
    e->y = world_height(&g->world, x) + 300 + game_rnd(g) * 160;
    e->angle = PI;
    e->flipped = true;
    e->speed = 190;
    e->throttle = 0.75f;
    e->hp = 2;
    e->fireCd = 1;
}

/* Called at the start of every round, with numEnemies saying how many are already in the air:
   those stay, reinforcements join. */
void enemies_setup(Game *g) {
    int n = enemy_count(g);
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Plane *e = &g->enemies[i];
        if (i >= n) e->alive = false;
        else if (i >= g->numEnemies) Spawn(g, e, clampf(WORLD_W * 0.55f + i * 800, 0, WORLD_W - 150));
    }
    g->numEnemies = n;
}

void enemy_kill(Game *g, Plane *e, bool byPlayer) {
    if (!e->alive) return;
    game_explode(g, e->x, e->y, 1.1f);
    e->alive = false;
    e->respawn = 5;
    if (byPlayer) g->score += 250;
}

static PlaneCtl Think(Game *g, Plane *e, int index, float dt) {
    const World *w = &g->world;
    const Plane *pl = game_nearest_pilot(g, e->x, e->y);
    float skill = Skill(g);
    float dx = pl->x - e->x, dy = pl->y - e->y, dist = hypotf(dx, dy);
    float sight = 1000 + 80 * (g->round - 1);
    /* they do not follow the player home or strafe the runway */
    bool hunt = pl->alive && !pl->grounded && dist < sight && pl->x > w->homeX + w->stripHalf + 250;
    float facing = cosf(e->angle) >= 0 ? 1 : -1, side = facing, des;

    if (hunt) {
        float lead = dist / (ENEMY_BULLET_V + e->speed) * skill;           /* aim where the player will be */
        float fall = dist / (ENEMY_BULLET_V + e->speed);                    /* and a little high: the shot drops on the way */
        float ax = pl->x + cosf(pl->angle) * pl->speed * lead, ay = pl->y + sinf(pl->angle) * pl->speed * lead + 0.5f * SHOT_G * fall * fall;
        des = atan2f(ay - e->y, ax - e->x);
        side = ax >= e->x ? 1 : -1;
        e->throttle = 0.75f + 0.2f * skill;
        if (fabsf(angdiff(des, e->angle)) < 0.12f && dist < 420 && e->fireCd <= 0) {
            game_fire_gun(g, e, true);
            e->fireCd = 0.8f * fmaxf(0.6f, 1 - 0.06f * (g->round - 1));      /* single shots, a little quicker each round */
        }
    } else {
        if (e->x < 1500) side = 1;
        if (e->x > WORLD_W - 350) side = -1;
        /* over the highest ground coming up, so a tall ridge is climbed in good time */
        float want = world_rise(w, e->x, side, 600) + 300 + 60 * sinf(g->time * 0.5f + index * 2);
        des = atan2f(want - e->y, side * 300);
        e->throttle = 0.7f;
    }
    if (hunt && dist < 220 && fabsf(angdiff(atan2f(dy, dx), e->angle)) < 0.5f) des = facing > 0 ? 0.9f : PI - 0.9f;        /* too close: break away upwards */
    /* turn round over the top rather than through the ground */
    if (facing * side < 0 && e->y - world_height(w, e->x) < 420) des = side > 0 ? 1.0f : PI - 1.0f;
    /* pull up for rising ground, ease off under the ceiling, and dive a little when slow */
    float ahead = world_rise(w, e->x, facing, 400);
    if (e->y + sinf(e->angle) * 170 - ahead < 70 || e->y - world_height(w, e->x) < 60) {
        des = facing > 0 ? 0.6f : PI - 0.6f;
        e->throttle = 1;                /* and with everything the engine has */
    }
    else if (e->speed < 125 && sinf(des) > 0.1f) des = facing > 0 ? -0.15f : PI + 0.15f;
    if (e->y > CEILING - 100 && sinf(des) > 0) des = facing > 0 ? -0.2f : PI + 0.2f;

    e->flipped = cosf(e->angle) < 0;                            /* they always fly wheels down */
    e->fireCd -= dt;
    return (PlaneCtl){ clampf(angdiff(des, e->angle) * 4, -1, 1) * skill, 0, false };
}

void enemies_update(Game *g, float dt) {
    for (int i = 0; i < g->numEnemies; i++) {
        Plane *e = &g->enemies[i];
        if (!e->alive) {
            if ((e->respawn -= dt) <= 0 && g->state != ST_OVER) Spawn(g, e, WORLD_W - 150);
            continue;
        }
        PlaneCtl c = Think(g, e, i, dt);
        if (plane_step(e, &g->world, c, true, dt) == EV_CRASH) enemy_kill(g, e, false);
    }
}
