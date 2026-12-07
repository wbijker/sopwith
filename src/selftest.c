#include "game.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------- headless rules test: ./wings --selftest ----------
   Runs the simulation with no window and checks the rules that are easy to break. */

static Game g;
static int fails;
#define DT (1 / 60.0f)
#define ME g.pilots[0]
static void Step(Input in) {            /* one frame with only the first player at the controls */
    Input ins[MAX_PILOTS] = { in };
    game_update(&g, ins, DT);
}
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void TestEnemiesStayAirborne(void) {
    for (int round = 4; round <= LEVELS; round += 2) {          /* over ever rougher country */
        game_new(&g, 1);
        game_start_round(&g, round);
        int lost = 0;
        for (int f = 0; f < 60 * 180; f++) {
            bool was[MAX_ENEMIES];
            for (int i = 0; i < g.numEnemies; i++) was[i] = g.enemies[i].alive;
            Step((Input){ 0 });
            for (int i = 0; i < g.numEnemies; i++) lost += was[i] && !g.enemies[i].alive;
        }
        CHECK(lost == 0, "round %d: %d patrolling enemies flew into the ground", round, lost);
    }
}

/* Set a plane down on the runway, stopped, as after a good landing. */
static void Park(Pilot *pl) {
    Plane *p = &pl->plane;
    p->grounded = true;
    p->stalled = p->flipped = false;
    p->x = g.world.homeX;
    p->y = g.world.homeY + WHEEL;
    p->angle = p->speed = p->throttle = 0;
}

static void Run(Input in, float secs) {
    for (int f = 0; f < (int)(secs * 60); f++) Step(in);
}

/* Start a quiet game with the player already in the air. */
static Plane *Airborne(float x, float above, float angle, float speed) {
    game_new(&g, 1);
    g.numEnemies = 0;
    Plane *p = &ME.plane;
    p->grounded = false;
    p->x = x;
    p->y = world_height(&g.world, x) + above;
    p->angle = angle;
    p->flipped = cosf(angle) < 0;
    p->speed = speed;
    p->throttle = speed / V_MAX;
    return p;
}

static void TestFlying(void) {
    /* open the throttle, pull back, and the plane leaves the runway */
    game_new(&g, 1);
    g.numEnemies = 0;
    Plane *p = &ME.plane;
    Run((Input){ .throttle = 1 }, 1.5f);
    CHECK(p->grounded && p->speed > 100, "plane should be rolling down the runway (speed %.0f)", p->speed);
    Run((Input){ .throttle = 1, .pitch = 1 }, 0.25f);
    Run((Input){ .throttle = 1 }, 1.5f);
    CHECK(p->alive && !p->grounded && p->y > g.world.homeY + 40, "plane should have taken off (y=%.0f)", p->y);

    /* a vertical climb runs out of speed, stalls, drops, and flies again once it has dived */
    p = Airborne(4000, 700, PI / 2, 130);
    float top = p->y;
    bool stalled = false, recovered = false;
    for (int f = 0; f < 60 * 4 && p->alive; f++) {
        Step((Input){ 0 });
        if (p->y > top) top = p->y;
        if (p->stalled) stalled = true;
        if (stalled && !p->stalled && !recovered) { recovered = true; CHECK(top - p->y > 60, "a stall should cost height (lost %.0f)", top - p->y); }
    }
    CHECK(stalled && recovered, "steep climb should stall and then recover (stalled=%d recovered=%d)", stalled, recovered);

    /* the same stall close to the ground is a crash */
    p = Airborne(4000, 90, PI / 2, 95);
    int lives = ME.lives;
    Run((Input){ 0 }, 4);
    CHECK(ME.lives == lives - 1, "a low stall should end in a crash");

    /* with the tank dry the engine stops and the plane comes down */
    p = Airborne(4000, 300, 0, 200);
    ME.fuel = 0;
    lives = ME.lives;
    Run((Input){ 0 }, 20);
    CHECK(ME.lives == lives - 1, "running out of fuel should cost a life");
}

static void TestLanding(void) {
    const World *w = &g.world;
    /* shallow, slow and level: down safely */
    Plane *p = Airborne(600, 0, -0.08f, 130);
    p->y = w->homeY + WHEEL + 6;
    int lives = ME.lives;
    Run((Input){ .throttle = -1 }, 4);
    CHECK(ME.lives == lives && p->grounded && p->speed < 1, "a gentle approach should land and stop");
    /* then the ground crew fill it up */
    ME.fuel = 10; ME.ammo = 0; ME.bombsLeft = 0;
    Run((Input){ 0 }, 6);
    CHECK(ME.fuel >= FUEL_MAX && ME.ammo == AMMO_MAX && ME.bombsLeft == BOMBS_MAX, "parked at home should refuel and rearm");

    /* nose well down but slow: a firm arrival, still down safely */
    p = Airborne(600, 0, -0.38f, 125);
    p->y = w->homeY + WHEEL + 6;
    lives = ME.lives;
    Run((Input){ .throttle = -1 }, 4);
    CHECK(ME.lives == lives && p->grounded && p->speed < 1, "a firm but slow arrival should land");
    /* too fast: the wheels bounce it back into the air, slower, and it settles further along */
    p = Airborne(500, 0, -0.08f, 250);
    p->y = w->homeY + WHEEL + 6;
    lives = ME.lives;
    bool bounced = false;
    float top = 0, from = 0;
    for (int f = 0; f < 60 * 5; f++) {
        Step((Input){ .throttle = -1 });
        if (p->hop > 0 && !bounced) { bounced = true; from = p->x; CHECK(p->speed < 210, "a bounce should cost speed (%.0f)", p->speed); }
        if (bounced && !p->grounded) top = fmaxf(top, p->y - w->homeY - WHEEL);
    }
    CHECK(bounced && top > 4, "landing too fast should bounce (rose %.1f)", top);
    CHECK(ME.lives == lives && p->grounded && p->speed < 1, "after a bounce with the throttle closed it should settle and stop (x=%.0f, bounced at %.0f)", p->x, from);
    /* running out of speed a little above the runway is no disaster: it drops onto its wheels */
    p = Airborne(600, 0, 0, 90);
    p->y = w->homeY + WHEEL + 10;
    lives = ME.lives;
    bool stalled = false;
    for (int f = 0; f < 60 * 4; f++) { Step((Input){ .throttle = -1 }); stalled |= p->stalled; }
    CHECK(stalled && ME.lives == lives && p->grounded && !p->stalled, "a stall just above the runway should sit the plane down (%s)", ME.msg);
    /* nor is touching down on the level ground just short of it */
    p = Airborne(w->homeX + w->stripHalf + 25, 0, PI + 0.08f, 130);
    p->y = w->homeY + WHEEL + 4;
    lives = ME.lives;
    Run((Input){ .throttle = -1 }, 4);
    CHECK(ME.lives == lives && p->grounded && p->speed < 1, "touching down just short of the runway should land (%s)", ME.msg);
    /* and rolling slowly off the end of the airfield just stops the plane */
    p = Airborne(w->homeX + w->stripHalf - 30, 0, -0.05f, 110);
    p->y = w->homeY + WHEEL + 2;
    lives = ME.lives;
    Run((Input){ .throttle = -1 }, 4);
    CHECK(ME.lives == lives && p->grounded && p->speed < 1, "rolling gently off the end should stop, not crash (%s)", ME.msg);
    /* far too hard, though, is still a crash */
    p = Airborne(600, 0, -0.62f, 260);
    p->y = w->homeY + WHEEL + 6;
    lives = ME.lives;
    Run((Input){ 0 }, 1);
    CHECK(ME.lives == lives - 1, "diving onto the runway should crash");
    /* the wheels stand a drop of half the plane's height and no more: coming down faster than that is a crash, however flat the nose */
    p = Airborne(600, 0, -0.36f, 200);
    p->y = w->homeY + WHEEL + 6;
    lives = ME.lives;
    Run((Input){ 0 }, 1);
    CHECK(ME.lives == lives - 1, "sinking onto the runway faster than a half-height drop should crash");
    /* a firm arrival inside that only bounces */
    p = Airborne(600, 0, -0.30f, 170);
    p->y = w->homeY + WHEEL + 4;
    lives = ME.lives;
    Run((Input){ 0 }, 0.3f);
    CHECK(ME.lives == lives && p->alive && !p->grounded && strcmp(ME.msg, "BOUNCED") == 0, "a firm touch inside that should bounce (%s)", ME.msg);
    /* and a gentle one lands */
    p = Airborne(600, 0, -0.15f, 150);
    p->y = w->homeY + WHEEL + 3;
    Run((Input){ .throttle = -1 }, 0.3f);
    CHECK(p->alive && p->grounded, "a gentle touch should land (%s)", ME.msg);
    /* too steep */
    p = Airborne(600, 0, -0.7f, 130);
    p->y = w->homeY + WHEEL + 20;
    lives = ME.lives;
    Run((Input){ 0 }, 1);
    CHECK(ME.lives == lives - 1, "landing too steeply should crash");
    /* upside down */
    p = Airborne(600, 0, -0.08f, 130);
    p->y = w->homeY + WHEEL + 6;
    p->flipped = true;
    lives = ME.lives;
    Run((Input){ 0 }, 1);
    CHECK(ME.lives == lives - 1, "landing upside down should crash");
    /* anywhere but the runway */
    p = Airborne(1900, 6, -0.08f, 130);
    lives = ME.lives;
    Run((Input){ 0 }, 1);
    CHECK(ME.lives == lives - 1, "landing off the runway should crash");
    /* but brushing open ground at flying speed, wheels down, bounces off it: level ground, then a hillside either way */
    static const float spots[][2] = { { 1900, 0 }, { 3000, 0 }, { 3000, PI }, { 5200, 0 }, { 5200, PI }, { 7400, 0 } };
    for (int i = 0; i < (int)(sizeof spots / sizeof spots[0]); i++) {
        float x = spots[i][0], face = spots[i][1], dir = cosf(face);
        float lie = atan2f(world_height(w, x + 8) - world_height(w, x - 8), 16);
        p = Airborne(x, 8, face - dir * (0.12f - dir * lie), 230);      /* 0.12 down onto the ground as it lies there */
        for (int k = 0; k < MAX_TARGETS; k++) g.targets[k].alive = false;   /* nothing standing there to fly into */
        lives = ME.lives;
        bool hit = false;
        for (int f = 0; f < 90; f++) { Step((Input){ 0 }); if (strcmp(ME.msg, "BOUNCED") == 0) hit = true; }
        CHECK(hit && ME.lives == lives && p->alive && !p->grounded && p->y - WHEEL > world_height(w, p->x) + 5,
              "a touch on open ground at x=%.0f facing %s should bounce and fly on (%s)", x, dir > 0 ? "right" : "left", hit ? ME.msg : "never touched");
    }
    /* each such bounce costs one armour, and the one that takes the last destroys the plane */
    p = Airborne(1900, 8, -0.12f, 230);
    for (int k = 0; k < MAX_TARGETS; k++) g.targets[k].alive = false;
    lives = ME.lives;
    Run((Input){ 0 }, 0.5f);
    CHECK(p->alive && p->hp == game_max_hp(&g) - 1, "a bounce off open ground should cost one armour (%d left)", p->hp);
    p = Airborne(1900, 8, -0.12f, 230);
    for (int k = 0; k < MAX_TARGETS; k++) g.targets[k].alive = false;
    p->hp = 1;
    lives = ME.lives;
    Run((Input){ 0 }, 0.5f);
    CHECK(ME.lives == lives - 1 && !p->alive, "a bounce with one armour left should destroy the plane (%s)", ME.msg);
    /* but a bounce on the runway costs nothing */
    p = Airborne(500, 0, -0.08f, 250);
    p->y = w->homeY + WHEEL + 6;
    Run((Input){ .throttle = -1 }, 5);
    CHECK(p->grounded && p->hp == game_max_hp(&g), "bouncing on the runway should not cost armour (%d left)", p->hp);
    /* a dive into it is still a crash */
    p = Airborne(3000, 20, -0.7f, 230);
    lives = ME.lives;
    Run((Input){ 0 }, 1);
    CHECK(ME.lives == lives - 1, "diving into open ground should crash");
}

static void TestWeapons(void) {
    /* a bomb keeps the plane's forward speed, so it lands well ahead of where it was let go */
    Plane *p = Airborne(4000, 500, 0, 220);
    float dropX = p->x;
    Step((Input){ .bomb = true });
    CHECK(ME.bombsLeft == BOMBS_MAX - 1 && g.bombs[0].live, "B should drop a bomb");
    Run((Input){ 0 }, 0.5f);
    CHECK(g.bombs[0].x - dropX > 90, "a bomb should carry forward (moved %.0f)", g.bombs[0].x - dropX);

    /* dropped early from a level run, one bomb wrecks a hut */
    Target *hut = &g.targets[0];
    float fall = 200, lead = 220 * sqrtf(2 * fall / 320);
    p = Airborne(hut->x - lead - 220 * DT, 0, 0, 220);
    p->y = hut->y + fall + WHEEL;
    Step((Input){ .bomb = true, .pitch = 1 });
    Run((Input){ .pitch = 0.3f }, 2);
    CHECK(!hut->alive && g.score == targetScore[T_HUT], "a well-timed bomb should destroy the hut");

    /* the gun wears a target down and uses ammunition */
    Target *depot = &g.targets[1];
    p = Airborne(depot->x - 150, 0, -PI / 4, 150);                  /* diving on it */
    p->y = depot->y + 12 + 150;
    Run((Input){ .fire = true }, 0.5f);
    CHECK(!depot->alive && ME.ammo < AMMO_MAX, "gunfire should destroy the fuel depot");

    /* a shot that hits nothing keeps going until it leaves the world */
    p = Airborne(4000, 800, 0, 200);
    Step((Input){ .fire = true });
    int shot = -1;
    for (int i = 0; i < MAX_BULLETS; i++) if (g.bullets[i].live) shot = i;
    p->angle = PI;                                                  /* fly the other way, out of its path */
    p->flipped = true;
    Run((Input){ 0 }, 5);
    CHECK(shot >= 0 && g.bullets[shot].live && g.bullets[shot].x > 7500, "a bullet should still be flying after 5 seconds");
    Run((Input){ 0 }, 3);
    CHECK(shot >= 0 && !g.bullets[shot].live, "a bullet should stop once it is out of bounds");

    /* an enemy's shot falls as it flies, and comes down long before the edge of the world */
    p = Airborne(1000, 900, 0, 200);                                /* well out of the way */
    for (int k = 0; k < MAX_TARGETS; k++) g.targets[k].alive = false;       /* no guns to put shells of their own in the air */
    memset(g.bullets, 0, sizeof g.bullets);
    float by = world_height(&g.world, 4000) + 600;
    g.bullets[0] = (Bullet){ 4000, by, ENEMY_BULLET_V, 0, true, true };
    Run((Input){ .pitch = 0.2f }, 1);
    CHECK(g.bullets[0].live && g.bullets[0].y < by - 50 && g.bullets[0].vy < -100, "an enemy bullet should be falling after a second");
    Run((Input){ .pitch = 0.2f }, 5);
    CHECK(!g.bullets[0].live, "an enemy bullet should have come down within six seconds");

    /* a tank's shell is slower than a plane's shot but falls less, so it still reaches a plane at the edge of the gun's range */
    {
        p = Airborne(1000, 900, 0, 200);
        memset(g.bullets, 0, sizeof g.bullets);
        Target *tank = NULL;
        for (int k = 0; k < g.world.numTargets; k++) { if (g.targets[k].kind == T_TANK && !tank) tank = &g.targets[k]; else g.targets[k].alive = false; }
        bool fired = false, near = false;
        float fast = 0;
        for (int f = 0; f < 60 * 8 && tank; f++) {
            p->x = tank->x + 480; p->y = tank->y + 470; p->angle = 0; p->speed = 0.01f; p->stalled = false; p->hp = 99;     /* held still, 670 away */
            ME.fuel = FUEL_MAX; g.birds = 0;
            Input none[MAX_PILOTS] = { { 0 } };
            float px = p->x, py = p->y;
            game_update(&g, none, DT);
            for (int i = 0; i < MAX_BULLETS; i++) {
                const Bullet *b = &g.bullets[i];
                if (!b->live) continue;
                fired = true;
                fast = fmaxf(fast, hypotf(b->vx, b->vy));
                if (hypotf(b->x - px, b->y - py) < 40) near = true;
            }
            if (p->hp < 99) near = true;
        }
        CHECK(tank && fired && fast < ENEMY_BULLET_V && fast > 200, "a tank's shell should be slower than a plane's shot (%.0f)", fast);
        CHECK(near, "and still carry to a plane near the edge of its range");
    }

    /* clearing every target wins the round, but the next waits until the plane is home and stopped */
    p = Airborne(3000, 400, PI, 200);
    static World before;
    before = g.world;
    for (int i = 0; i < g.world.numTargets; i++) g.targets[i].alive = false;
    g.targetsLeft = 0;
    for (int f = 0; f < 60 * 8; f++) { ME.fuel = FUEL_MAX; g.birds = 0; Step((Input){ 0 }); }
    CHECK(g.round == 1 && g.cleared && g.score == 500 && p->alive, "the round should not move on with the plane still up (round=%d score=%d)", g.round, g.score);
    Park(&ME);
    float dark = 0;
    for (int f = 0; f < 60 * 90 && g.round == 1; f++) { ME.fuel = FUEL_MAX; g.birds = 0; dark = g.fade; Step((Input){ 0 }); }
    CHECK(dark > 0.95f && g.fade == 1, "the view should have faded right out before the landscape changed (%.2f, %.2f)", dark, g.fade);
    Run((Input){ 0 }, 2);
    CHECK(g.fade == 0, "and faded in again on the new one (%.2f)", g.fade);
    CHECK(g.round == 2 && p->alive && p->grounded && g.targetsLeft == g.world.numTargets && g.numEnemies == 0 && g.score == 500 && !g.cleared,
          "landing should start the next round (round=%d targets=%d enemies=%d score=%d)", g.round, g.targetsLeft, g.numEnemies, g.score);
    CHECK(g.world.level == 2 && memcmp(before.h, g.world.h, sizeof before.h) != 0, "the next round should have a landscape of its own");
    CHECK(p->y == g.world.homeY + WHEEL && fabsf(p->x - g.world.homeX) < g.world.stripHalf, "the plane should still be standing on the runway");

    /* clearing the last round and landing wins the game */
    game_new(&g, 1);
    game_start_round(&g, LEVELS);
    for (int i = 0; i < g.world.numTargets; i++) g.targets[i].alive = false;
    g.targetsLeft = 0;
    g.numEnemies = 0;
    Run((Input){ 0 }, 4);
    CHECK(g.state == ST_OVER && g.won && g.round == LEVELS && ME.lives == 3, "landing after the last round should win the game (state %d, round %d)", g.state, g.round);

    /* each landscape stands higher than the one before, is rougher, has more water and a shorter
       runway, and comes out the same every time it is made */
    static World a, b;
    float slope[9], peak[9], water[9], strip[9];
    for (int level = 1; level <= 8; level++) {
        world_init(&a, level);
        world_init(&b, level);
        CHECK(memcmp(&a, &b, sizeof a) == 0, "level %d should come out the same every time", level);
        slope[level] = peak[level] = water[level] = 0;
        strip[level] = a.stripHalf;
        for (int i = 0; i < TERRAIN_N - 1; i++) slope[level] += fabsf(a.h[i + 1] - a.h[i]);
        for (int i = 0; i < TERRAIN_N; i++) peak[level] = fmaxf(peak[level], a.h[i]);
        for (int k = 0; k < a.numLakes; k++) water[level] += 2 * a.lakeHalf[k];
        if (level > 1) {
            CHECK(peak[level] > peak[level - 1] + 20, "level %d should stand higher than level %d (%.0f against %.0f)", level, level - 1, peak[level], peak[level - 1]);
            CHECK(water[level] > water[level - 1], "level %d should have more water than level %d (%.0f against %.0f)", level, level - 1, water[level], water[level - 1]);
            CHECK(strip[level] < strip[level - 1], "level %d should have a shorter runway than level %d", level, level - 1);
            CHECK(memcmp(a.h, before.h, sizeof a.h) != 0 && a.homeX != before.homeX, "level %d should not be level one over again", level);
        }
        /* how broken the ground is depends on the hills a level is dealt, so that is looked at two levels apart */
        if (level > 2) CHECK(slope[level] > slope[level - 2], "level %d should be rougher than level %d (%.0f against %.0f)", level, level - 2, slope[level], slope[level - 2]);
        CHECK(peak[level] < CEILING - 250, "level %d should leave air to fly over its peaks (%.0f)", level, peak[level]);
        int ships = 0;
        for (int k = 0; k < a.numTargets; k++) {
            bool wet = world_water(&a, a.targetX[k]);
            ships += a.targetKind[k] == T_SHIP;
            CHECK(wet == (a.targetKind[k] == T_SHIP), "level %d: ships, and only ships, should be on the water (target %d)", level, k);
        }
        CHECK(ships == a.numLakes && ships >= 2, "level %d should have a ship on each lake", level);
        CHECK(!world_water(&a, a.homeX) && a.h[(int)(a.homeX / TERRAIN_STEP)] == a.homeY, "level %d should keep the home runway", level);
    }

    /* no enemy planes at first; one from round three, two from round five, never more */
    static const int want[] = { 0, 0, 1, 1, 2, 2, 2, 2 };
    for (int r = 1; r <= 8; r++) {
        g.round = r;
        enemies_setup(&g);
        int flying = 0;
        for (int i = 0; i < MAX_ENEMIES; i++) flying += g.enemies[i].alive;
        CHECK(g.numEnemies == want[r - 1] && flying == want[r - 1], "round %d should have %d enemy planes, has %d", r, want[r - 1], flying);
    }
}

/* A downed enemy plane is gone for the rest of the round, and a live one fires at most once
   every three seconds however good its aim. */
static void TestEnemyLimits(void) {
    game_new(&g, 1);
    game_start_round(&g, 5);
    CHECK(g.numEnemies == 2, "round 5 should have two enemy planes");
    enemy_kill(&g, &g.enemies[0], true);
    for (int f = 0; f < 60 * 30; f++) Step((Input){ 0 });
    CHECK(!g.enemies[0].alive, "an enemy plane that was shot down should stay down");
    game_start_round(&g, 6);
    CHECK(g.enemies[0].alive && g.enemies[1].alive, "the next round should bring its enemy planes afresh");

    enemy_kill(&g, &g.enemies[1], false);
    Plane *e = &g.enemies[0], *p = &g.pilots[0].plane;
    float x = g.world.homeX + 2500, y = world_height(&g.world, x) + 900, last = -100, gap = 100;
    int shots = 0;
    for (int f = 0; f < 60 * 20; f++) {
        /* held nose to tail, the enemy dead astern and in range */
        e->x = x; e->y = y; e->angle = 0; e->speed = 190; e->hp = 2;
        p->x = x + 300; p->y = y; p->angle = 0; p->speed = 0; p->grounded = false; p->alive = true; p->hp = 5;
        g.pilots[0].fuel = 100;
        float cd = e->fireCd;
        Step((Input){ 0 });
        if (!e->alive || g.state != ST_PLAY) break;
        if (e->fireCd > cd) {
            if (shots++ && f / 60.0f - last < gap) gap = f / 60.0f - last;
            last = f / 60.0f;
        }
    }
    CHECK(shots >= 4 && shots <= 7, "an enemy with a clear shot for 20 seconds should fire about six times, fired %d", shots);
    CHECK(gap > 2.95f, "enemy shots should be three seconds apart, were %.2f", gap);
}

static void TestHazards(void) {
    /* a lake is not a place to land, however gently */
    game_new(&g, 1);
    float lake = g.world.lakeX[0];
    Plane *p = Airborne(lake - 60, 0, -0.06f, 130);
    for (int k = 0; k < MAX_TARGETS; k++) g.targets[k].alive = false;   /* the ship moored there would get in the way */
    g.targetsLeft = 1;
    p->y = g.world.lakeY[0] + WHEEL + 4;
    int lives = ME.lives;
    Run((Input){ 0 }, 1);
    CHECK(ME.lives == lives - 1 && strcmp(ME.msg, "DITCHED IN THE LAKE") == 0, "touching the water should be the end of the plane (%s)", ME.msg);

    /* rocks throw a plane that would have bounced cleanly off grass */
    game_new(&g, 1);
    CHECK(g.world.numRocks >= 8, "round one should have rocky ground (%d stretches)", g.world.numRocks);
    for (int k = 0; k < g.world.numRocks; k++) {
        float x = g.world.rockX[k], half = g.world.rockHalf[k];
        bool bad = world_water(&g.world, x - half) || world_water(&g.world, x + half) || fabsf(x - g.world.homeX) < g.world.stripHalf + half + 200;
        for (int t = 0; t < g.world.numTargets; t++) if (fabsf(x - g.world.targetX[t]) < half + 100) bad = true;
        CHECK(!bad, "the rocks at x=%.0f should be clear of the runway, the lakes and the targets", x);
    }
    float rx = g.world.rockX[0];
    p = Airborne(rx - 10, 0, 0, 230);
    p->angle = atan2f(world_height(&g.world, rx + 8) - world_height(&g.world, rx - 8), 16) - 0.12f;
    p->y = world_height(&g.world, p->x) + WHEEL + 3;
    for (int k = 0; k < MAX_TARGETS; k++) g.targets[k].alive = false;
    lives = ME.lives;
    Run((Input){ 0 }, 0.2f);
    CHECK(ME.lives == lives && strcmp(ME.msg, "HIT THE ROCKS") == 0 && p->wobble > 1 && p->speed < 160 && sinf(p->angle) > 0.2f,
          "touching rocky ground should throw the plane about (%s, speed %.0f)", ME.msg, p->speed);
    float swing = 0, was = p->angle;
    for (int f = 0; f < 60; f++) { Step((Input){ .throttle = 1 }); swing += fabsf(angdiff(p->angle, was)); was = p->angle; }
    CHECK(swing > 0.8f, "and leave its nose swinging (%.2f)", swing);
    /* too slow, and the rocks finish it */
    p = Airborne(rx - 10, 0, 0, 140);
    p->angle = atan2f(world_height(&g.world, rx + 8) - world_height(&g.world, rx - 8), 16) - 0.12f;
    p->y = world_height(&g.world, p->x) + WHEEL + 3;
    for (int k = 0; k < MAX_TARGETS; k++) g.targets[k].alive = false;
    lives = ME.lives;
    Run((Input){ 0 }, 0.5f);
    CHECK(ME.lives == lives - 1, "slow onto the rocks should be a crash");

    /* a bomb sinks the ship */
    game_new(&g, 1);
    Target *ship = NULL;
    for (int k = 0; k < g.world.numTargets; k++) if (g.targets[k].kind == T_SHIP && !ship) ship = &g.targets[k];
    CHECK(ship != NULL, "round one should have a ship");
    if (ship) {
        g.bombs[0] = (Bomb){ ship->x, ship->y + 60, 0, -50, true };
        g.bombs[1] = (Bomb){ ship->x, ship->y + 160, 0, -50, true };
        Run((Input){ 0 }, 2);
        CHECK(!ship->alive && g.score == targetScore[T_SHIP], "two bombs should sink the ship (hp %d)", ship->hp);
    }

    /* flying through a bird costs the bird and some of the engine; the third stops it */
    p = Airborne(4000, 600, 0, 250);
    g.numEnemies = 0;
    CHECK(g.birds != 0 && bird_count(&g) >= 2 * FLOCK, "there should be birds about");
    float x, y, dir, fast[4] = { 0 };
    for (int hit = 1; hit <= 3; hit++) {
        unsigned before = g.birds;
        int which = 0;
        while (!(g.birds & (1u << which))) which++;
        bird_at(&g, which, &x, &y, &dir);
        p->x = x - 3; p->y = y; p->angle = 0; p->stalled = false; p->speed = 200;
        ME.struck = 0;
        Step((Input){ 0 });
        CHECK(p->engineHits == hit && g.birds != before, "bird strike %d should damage the engine (hits %d)", hit, p->engineHits);
        p->x = 300; p->y = 800;                                 /* off to clear air, to see what the engine has left */
        p->throttle = 1;
        for (int f = 0; f < 60 * 6; f++) { p->angle = 0; p->y = 800; p->stalled = false; ME.fuel = FUEL_MAX; Step((Input){ .throttle = 1 }); }
        fast[hit] = p->speed;
    }
    CHECK(fast[1] < V_MAX - 40 && fast[2] < fast[1] - 30 && fast[2] > 100 && fast[3] < 60,
          "each strike should cost power and the third stop the engine (top speeds %.0f %.0f %.0f)", fast[1], fast[2], fast[3]);
    /* and the ground crew put it right */
    game_new(&g, 1);
    ME.plane.engineHits = 2;
    Run((Input){ 0 }, 3);
    CHECK(ME.plane.engineHits == 0, "parked at home, the engine should be mended");
    /* a bird can be shot */
    p = Airborne(4000, 600, 0, 200);
    bird_at(&g, 0, &x, &y, &dir);
    unsigned before = g.birds;
    g.bullets[0] = (Bullet){ x - 6, y, 100, 0, true, false };
    Run((Input){ 0 }, 0.2f);
    CHECK(g.birds == (before & ~1u) && p->engineHits == 0, "a bullet should bring a bird down");
}

/* Two players share the sky: each has their own plane, stores and lives. */
static void TestTwoPilots(void) {
    Input idle0[MAX_PILOTS] = { { 0 } };
    game_new(&g, 2);
    Pilot *a = &g.pilots[0], *b = &g.pilots[1];
    CHECK(a->active && b->active && fabsf(a->plane.x - b->plane.x) > 40, "two pilots should start apart on the runway");
    Input ins[MAX_PILOTS] = { { 0 }, { .throttle = 1, .fire = true } };
    for (int f = 0; f < 90; f++) game_update(&g, ins, DT);
    CHECK(a->plane.speed == 0 && b->plane.speed > 100, "each pilot should answer only to their own controls");
    CHECK(a->ammo == AMMO_MAX && b->ammo < AMMO_MAX, "each pilot should have their own ammunition");

    /* one going down for good leaves the other flying; the game ends only when both are out */
    a->lives = 1;
    a->plane.grounded = false;
    a->plane.y = g.world.homeY + WHEEL + 3;
    a->plane.angle = -1.2f;
    a->plane.speed = 200;
    ins[1] = (Input){ .throttle = -1 };
    for (int f = 0; f < 60 * 5; f++) game_update(&g, ins, DT);
    CHECK(!a->plane.alive && a->lives == 0 && g.state == ST_PLAY, "the game should go on while one pilot is left");
    game_drop_pilot(&g, 1);
    for (int f = 0; f < 60; f++) game_update(&g, ins, DT);
    CHECK(g.state == ST_OVER, "the game should end when nobody is left");

    /* four fit on the runway, even the shortest, and all get off it */
    for (int level = 1; level <= LEVELS; level += LEVELS - 1) {
        game_new(&g, MAX_PILOTS);
        if (level > 1) {
            for (int i = 0; i < g.world.numTargets; i++) g.targets[i].alive = false;
            g.targetsLeft = 0;
            g.round = level - 1;
            Input none[MAX_PILOTS] = { { 0 } };
            for (int f = 0; f < 60 * 10 && g.round < level; f++) game_update(&g, none, DT);
        }
        bool fit = g.round == level;
        for (int i = 0; i < MAX_PILOTS; i++) {
            const Plane *q = &g.pilots[i].plane;
            if (!g.pilots[i].active || !q->grounded || fabsf(q->x - g.world.homeX) > g.world.stripHalf) fit = false;
            if (i && q->x - g.pilots[i - 1].plane.x < 50) fit = false;
        }
        CHECK(fit, "four pilots should start in a row on round %d's runway", level);
        Input go[MAX_PILOTS];
        for (int i = 0; i < MAX_PILOTS; i++) go[i] = (Input){ .throttle = 1, .pitch = 1 };
        for (int f = 0; f < 60 * 3; f++) { if (f == 100) for (int i = 0; i < MAX_PILOTS; i++) go[i].pitch = 0; game_update(&g, go, DT); }
        int up = 0;
        for (int i = 0; i < MAX_PILOTS; i++) up += g.pilots[i].plane.alive && !g.pilots[i].plane.grounded && g.pilots[i].lives == 3;
        CHECK(up == MAX_PILOTS, "all four should take off from round %d's runway (%d did)", level, up);
    }

    /* players can shoot each other down, and fly into each other; a plane on the ground is safe from both */
    game_new(&g, 2);
    a = &g.pilots[0]; b = &g.pilots[1];
    Input fire[MAX_PILOTS] = { { .fire = true } };
    for (int k = 0; k < 2; k++) {       /* the second in front of the first's gun: in the air, then both standing on the runway */
        Plane *q = &a->plane;
        int lives = b->lives;
        if (k == 0) { q->grounded = false; q->x = 3000; q->y = 700; q->angle = 0; q->speed = 200; q->throttle = 0.8f; b->plane = *q; }
        else { Park(a); Park(b); q->x -= 100; }
        for (int f = 0; f < 50; f++) {
            g.birds = 0;
            if (k == 0) { b->plane.x = q->x + 150; b->plane.y = q->y; }
            game_update(&g, fire, DT);
        }
        if (k == 0) CHECK(!b->plane.alive && b->lives == lives - 1 && a->plane.alive && a->plane.hp == game_max_hp(&g), "a player's gun should shoot another player down, and not the one firing");
        else CHECK(a->ammo < AMMO_MAX && b->plane.alive && b->plane.hp == game_max_hp(&g) && b->lives == lives, "a plane on the ground should be safe from its own side's guns");
        game_new(&g, 2);
    }
    for (int k = 0; k < 2; k++) {       /* one flying into the other: in the air, then low over it on the runway */
        Plane *q = &a->plane;
        if (k == 0) { q->grounded = false; q->x = 3000; q->y = 700; q->angle = 0; q->speed = 200; q->throttle = 0.8f; b->plane = *q; b->plane.x += 10; }
        else { Park(b); q->grounded = false; q->x = b->plane.x - 8; q->y = b->plane.y + 12; q->angle = 0; q->speed = 200; q->throttle = 0.8f; }
        game_update(&g, idle0, DT);
        if (k == 0) CHECK(!a->plane.alive && !b->plane.alive && a->lives == 2 && b->lives == 2 && strcmp(a->msg, "COLLISION") == 0, "two players meeting in the air should both be lost");
        else CHECK(a->plane.alive && !a->plane.grounded && b->plane.alive, "a plane on the ground should not be collided with");
        game_new(&g, 2);
    }

    /* the nose answers the same way whichever way up the plane is (swapping the keys when flipped is the keyboard's business); and a flip is seen to take a moment */
    game_new(&g, 1);
    for (int k = 0; k < 2; k++) {
        Plane *q = &a->plane;
        q->grounded = false; q->x = 3000; q->y = 700; q->angle = 0; q->speed = 200; q->throttle = 0.8f; q->flipped = k == 1; q->roll = 0;
        Input up[MAX_PILOTS] = { { .pitch = 1 } };
        for (int f = 0; f < 10; f++) game_update(&g, up, DT);
        CHECK(q->angle > 0.2f, "pitch should turn a plane counter-clockwise %s (%.2f)", k ? "flipped" : "the right way up", q->angle);
    }
    Input flip[MAX_PILOTS] = { { .flip = true } };
    bool was = a->plane.flipped;
    game_update(&g, flip, DT);
    CHECK(a->plane.flipped != was && a->plane.roll > ROLL_TIME * 0.8f, "a flip should take hold at once and start the plane rolling over");
    for (int f = 0; f < 30; f++) game_update(&g, idle0, DT);
    CHECK(a->plane.flipped != was && a->plane.roll == 0, "and the roll should be over in half a second");

    /* five planes can stand on the shortest runway with room to spare */
    for (int level = 1; level <= LEVELS; level++) {
        static World w;
        world_init(&w, level);
        CHECK(w.stripHalf * 2 >= 5 * 60 + 150 && w.homeX - w.stripHalf > 100, "round %d's runway should take five planes (%.0f long)", level, w.stripHalf * 2);
    }

    /* with the round won, it takes both of them on the ground to start the next */
    game_new(&g, 2);
    for (int i = 0; i < g.world.numTargets; i++) g.targets[i].alive = false;
    g.targetsLeft = 0;
    g.pilots[1].plane.grounded = false;
    g.pilots[1].plane.x = 3000; g.pilots[1].plane.y = 700; g.pilots[1].plane.speed = 200; g.pilots[1].plane.throttle = 0.8f;
    Input idle[MAX_PILOTS] = { { 0 }, { 0 } };
    for (int f = 0; f < 60 * 6; f++) { g.birds = 0; g.pilots[1].fuel = FUEL_MAX; game_update(&g, idle, DT); }
    CHECK(g.round == 1 && strcmp(g.pilots[0].msg, "WAITING FOR YOUR WINGMAN TO LAND") == 0 && strcmp(g.pilots[1].msg, "LAND TO START THE NEXT ROUND") == 0,
          "one pilot down is not enough to start the next round (round %d, '%s', '%s')", g.round, g.pilots[0].msg, g.pilots[1].msg);
    Park(&g.pilots[1]);
    for (int f = 0; f < 60 * 90 && g.round == 1; f++) { g.birds = 0; g.pilots[1].fuel = FUEL_MAX; game_update(&g, idle, DT); }
    CHECK(g.round == 2 && g.pilots[1].plane.grounded && g.pilots[1].plane.alive, "both down should start it (round %d)", g.round);
}

/* A whole network game inside one program: a host and two guests talking over this machine's
   own loopback address. The guests wait until the host starts; then each one's controls must
   fly its own plane on the host, and each one's copy of the game must end up the same as the
   host's. */
static void TestNetwork(void) {
    static Game seen[2];                /* the game as each guest sees it */
    net_ports(47810, 47811);            /* not the game's own, so the test runs while a real game is on */
    Net *host = net_host(), *guest[2] = { net_guest(), NULL };
    CHECK(host && guest[0], "could not open the network ports (is another test running?)");
    if (!host || !guest[0]) { net_close(host); net_close(guest[0]); return; }

    char ips[4][16];
    int found = 0;
    for (int i = 0; i < 250 && !found; i++) { net_poll(host); net_poll(guest[0]); found = net_found(guest[0], ips, 4); usleep(10000); }
    CHECK(found > 0, "a guest should hear the host announcing its game");

    /* the guests come in one after the other and wait: nothing starts until the host says so */
    guest[1] = net_guest();
    game_new(&g, 1);
    for (int k = 0; k < 2; k++) {
        CHECK(net_join(guest[k], "127.0.0.1"), "joining should start");
        for (int i = 0; i < 300 && !(net_guests(host) == k + 1 && net_me(guest[k]) == k + 1 && net_pilots(guest[0]) == k + 2); i++) {
            net_poll(host);
            for (int j = 0; j <= k; j++) { net_poll(guest[j]); CHECK(!net_recv_state(guest[j], &seen[j]), "no state should come before the host starts"); }
            usleep(5000);
        }
        CHECK(net_guests(host) == k + 1 && net_ready(guest[k]), "guest %d should connect", k + 1);
        CHECK(net_me(guest[k]) == k + 1 && net_pilots(guest[0]) == k + 2, "the guests should be told who is waiting (pilot %d, %d there)", net_me(guest[k]), net_pilots(guest[0]));
    }
    net_send_state(host, &g, (Input[MAX_PILOTS]){ { 0 } });
    for (int i = 0; i < 20; i++) { net_poll(host); net_poll(guest[0]); usleep(1000); }
    CHECK(!net_recv_state(guest[0], &seen[0]), "the host should send no state until it has started the game");

    /* one who thinks better of it before the start leaves a place, and the next closes up into it */
    Net *extra = net_guest();
    net_join(extra, "127.0.0.1");
    for (int i = 0; i < 300 && net_guests(host) < 3; i++) { net_poll(host); net_poll(extra); usleep(5000); }
    CHECK(net_guests(host) == 3, "a third guest should fit");
    net_close(guest[0]);
    guest[0] = guest[1];
    guest[1] = extra;
    for (int i = 0; i < 300 && !(net_guests(host) == 2 && net_me(guest[0]) == 1 && net_me(guest[1]) == 2); i++) {
        net_poll(host);
        for (int j = 0; j < 2; j++) { net_poll(guest[j]); net_recv_state(guest[j], &seen[j]); }
        usleep(5000);
    }
    CHECK(net_guests(host) == 2 && net_me(guest[0]) == 1 && net_me(guest[1]) == 2, "the guests left should close up (%d there, pilots %d and %d)",
          net_guests(host), net_me(guest[0]), net_me(guest[1]));

    int pilots = net_start(host);
    CHECK(pilots == 3, "the host should start with three pilots (%d)", pilots);
    game_new(&g, pilots);
    game_new(&seen[0], 1);
    game_new(&seen[1], 1);
    static Game ahead[2];               /* the same, flown on by each guest through what the host has yet to hear */
    Input ins[MAX_PILOTS] = { { 0 } };
    int got[2] = { 0, 0 };
    float off = 0, offOther = 0;
    /* A guest always works from a state one frame old, as it would with a real line between
       them, so its own flying-on is what has to keep its plane where the host will put it. */
    unsigned long sentBefore = net_sent(host), upBefore = net_sent(guest[0]);
    for (int f = 0; f < 300; f++) {
        for (int k = 0; k < 2; k++) {   /* the first climbs away shooting; the second only opens the throttle a little later */
            Input mine = { .throttle = 1, .fire = k == 0, .pitch = k == 0 && f > 100 && f < 120, .bomb = k == 0 && f == 280 };
            if (k == 1 && f < 180) mine = (Input){ 0 };
            net_poll(guest[k]);
            net_send_input(guest[k], &mine, DT);
            bool fresh = net_recv_state(guest[k], &seen[k]);
            got[k] += fresh;
            if (fresh) ahead[k] = seen[k];
            if (got[k]) net_predict(guest[k], &ahead[k], fresh);
        }
        usleep(500);
        net_poll(host);
        net_recv_input(host, ins, DT);
        game_update(&g, ins, DT);
        if (f == 150 || f == 270) game_explode(&g, g.pilots[1].plane.x, g.pilots[1].plane.y + 200, 1);       /* smoke and sparks to send */
        net_send_state(host, &g, ins);
        g.sfx = 0;
        for (int k = 0; k < 2 && got[k]; k++)
            for (int i = 1; i <= 2; i++) {                      /* its own plane, and the other guest's too */
                float d = hypotf(ahead[k].pilots[i].plane.x - g.pilots[i].plane.x, ahead[k].pilots[i].plane.y - g.pilots[i].plane.y);
                if (i == k + 1) off = fmaxf(off, d); else offOther = fmaxf(offOther, d);
            }
        usleep(500);
    }
    for (int i = 0; i < 20; i++) { net_poll(host); for (int k = 0; k < 2; k++) { net_poll(guest[k]); net_recv_state(guest[k], &seen[k]); } usleep(1000); }
    float down = (net_sent(host) - sentBefore) / 600.0f, up = (net_sent(guest[0]) - upBefore) / 300.0f;
    printf("network: %.0f bytes a state to each guest, %.0f bytes a frame of controls\n", down, up);
    CHECK(down < 500 && up < 100, "the packets should stay small (%.0f bytes down, %.0f up)", down, up);
    CHECK(got[0] > 250 && got[1] > 250, "the guests should get the state nearly every frame (got %d and %d of 300)", got[0], got[1]);
    CHECK(g.pilots[1].plane.speed > 100 && !g.pilots[1].plane.grounded && g.pilots[1].ammo < AMMO_MAX && g.pilots[1].bombsLeft < BOMBS_MAX,
          "the first guest's controls should fly the second plane on the host");
    CHECK(g.pilots[2].plane.speed > 60 && g.pilots[2].plane.grounded && g.pilots[2].plane.alive && g.pilots[2].ammo == AMMO_MAX && g.pilots[2].plane.x < g.pilots[1].plane.x,
          "the second guest's controls should work the third plane, and only that (speed %.0f, grounded %d, alive %d, ammo %d, x %.0f against %.0f, '%s')",
          g.pilots[2].plane.speed, g.pilots[2].plane.grounded, g.pilots[2].plane.alive, g.pilots[2].ammo, g.pilots[2].plane.x, g.pilots[1].plane.x, g.pilots[2].msg);
    CHECK(g.pilots[0].plane.speed == 0 && !g.pilots[3].active, "the host's own plane should not have moved, and there is no fourth");
    CHECK(off < 1, "flying on from an old state, a guest should have its plane where the host does (%.1f out)", off);
    /* the other guest's it can only guess at, from what they were holding when the state was sent */
    CHECK(offOther < 5, "and the other guest's plane close to it (%.1f out)", offOther);
    CHECK(net_ping(guest[0]) >= 0 && net_ping(guest[0]) < 500 && net_ping(host) >= net_ping(guest[0]) - 50 && net_ping(host) < 500,
          "both ends should know the delay on the line (guest %d ms, host %d ms)", net_ping(guest[0]), net_ping(host));
    for (int k = 0; k < 2; k++) {
        int live[2] = { 0, 0 };
        for (int i = 0; i < MAX_PARTS; i++) { live[0] += g.parts[i].life > 0; live[1] += seen[k].parts[i].life > 0; }
        bool same = memcmp(g.pilots, seen[k].pilots, offsetof(Game, bullets) - offsetof(Game, pilots)) == 0 && memcmp(g.bombs, seen[k].bombs, sizeof g.bombs) == 0;
        int shots = 0;
        float out = 0;
        for (int i = 0; i < MAX_BULLETS; i++) {                 /* only the shots in the air are sent, and those rounded off */
            const Bullet *a = &g.bullets[i], *b = &seen[k].bullets[i];
            if (a->live != b->live || (a->live && (a->hostile != b->hostile || a->owner != b->owner))) same = false;
            if (a->live && b->live) out = fmaxf(out, fmaxf(hypotf(a->x - b->x, a->y - b->y), hypotf(a->vx - b->vx, a->vy - b->vy)));
            shots += a->live;
        }
        CHECK(same && shots > 0 && out < 0.3f && seen[k].time == g.time && seen[k].rng == g.rng && seen[k].score == g.score,
              "guest %d's copy of the game should match the host's (shots %d, %.2f out)", k + 1, shots, out);
        /* the smoke and sparks are sent once and moved on at each end */
        CHECK(live[0] > 0 && abs(live[0] - live[1]) <= 3 + live[0] / 10, "guest %d should have the host's particles (%d against %d)", k + 1, live[1], live[0]);
        CHECK(seen[k].sfx & SFX_GUN, "sounds should reach guest %d", k + 1);
        CHECK(net_me(guest[k]) == k + 1, "guest %d should know which pilot it is (%d)", k + 1, net_me(guest[k]));
    }

    /* nobody can come in once the game is on */
    Net *late = net_guest();
    net_join(late, "127.0.0.1");
    for (int i = 0; i < 400 && !net_failed(late); i++) { net_poll(host); net_poll(late); usleep(10000); }
    CHECK(net_failed(late) && net_guests(host) == 2, "a game under way should take no more pilots");
    net_close(late);

    /* the first guest leaves: the host hears which pilot that was, and the other keeps its place */
    net_close(guest[0]);
    int who = 0;
    for (int i = 0; i < 100 && !who; i++) { net_poll(host); who = net_lost(host); usleep(2000); }
    CHECK(who == 1 && net_lost(host) == 0 && net_guests(host) == 1, "the host should notice which guest left (pilot %d, %d still there)", who, net_guests(host));
    net_recv_input(host, ins, DT);
    net_send_state(host, &g, ins);
    for (int i = 0; i < 20; i++) { net_poll(host); net_poll(guest[1]); net_recv_state(guest[1], &seen[1]); usleep(1000); }
    CHECK(net_me(guest[1]) == 2 && !net_dropped(guest[1]), "the guest who stayed should still be the third pilot");
    /* starting again, those left close up */
    CHECK(net_start(host) == 2, "starting again should count the pilots left");
    net_send_state(host, &g, ins);
    for (int i = 0; i < 20; i++) { net_poll(host); net_poll(guest[1]); net_recv_state(guest[1], &seen[1]); usleep(1000); }
    CHECK(net_me(guest[1]) == 1, "and move the guest who stayed up a place (pilot %d)", net_me(guest[1]));
    net_close(host);
    for (int i = 0; i < 100 && !net_dropped(guest[1]); i++) { net_poll(guest[1]); usleep(2000); }
    CHECK(net_dropped(guest[1]), "a guest should notice the host leaving");
    net_close(guest[1]);

    /* a guest with nobody to join gives up rather than hanging */
    Net *alone = net_guest();
    net_join(alone, "127.0.0.1");
    for (int i = 0; i < 400 && !net_failed(alone); i++) { net_poll(alone); usleep(10000); }
    CHECK(net_failed(alone) && !net_ready(alone), "joining with no host should fail cleanly");
    net_close(alone);
    net_ports(47800, 47801);
}

int selftest(void) {
    TestNetwork();
    TestTwoPilots();
    TestFlying();
    TestLanding();
    TestWeapons();
    TestHazards();
    TestEnemiesStayAirborne();
    TestEnemyLimits();
    if (fails) { printf("selftest: %d FAILED\n", fails); return 1; }
    printf("selftest OK: flight, landing, weapons, rounds, lakes, ships, rocks, birds, enemy patrols, two pilots, network\n");
    return 0;
}
