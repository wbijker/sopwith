#include "game.h"
#include <math.h>
#include <stdio.h>

/* ---------- headless rules test: ./wings --selftest ----------
   Runs the simulation with no window and checks the rules that are easy to break. */

static Game g;
static int fails;
#define DT (1 / 60.0f)
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void TestEnemiesStayAirborne(void) {
    game_new(&g);
    g.round = 5;
    enemies_setup(&g);
    int lost = 0;
    for (int f = 0; f < 60 * 180; f++) {
        bool was[MAX_ENEMIES];
        for (int i = 0; i < g.numEnemies; i++) was[i] = g.enemies[i].alive;
        game_update(&g, (Input){ 0 }, DT);
        for (int i = 0; i < g.numEnemies; i++) lost += was[i] && !g.enemies[i].alive;
    }
    CHECK(lost == 0, "%d patrolling enemies flew into the ground", lost);
}

/* The autopilot must get the plane down in one piece from anywhere, facing any way. */
static void TestAutopilot(void) {
    static const float starts[][4] = {      /* x, height above ground, heading, speed */
        { 3000, 400, 0, 220 }, { 3000, 250, PI, 220 }, { 120, 300, 0, 200 }, { 120, 300, PI, 200 },
        { 700, 420, 0, 200 },  { 700, 150, PI, 160 },  { 1000, 120, PI, 150 }, { 400, 120, 0, 150 },
        { 9400, 500, 0, 250 }, { 1300, 200, 1.2f, 180 }, { 560, 60, 0, 130 },  { 5000, 300, -0.5f, 250 },
    };
    for (int i = 0; i < (int)(sizeof starts / sizeof starts[0]); i++) {
        game_new(&g);
        g.numEnemies = 0;
        Plane *p = &g.player;
        p->grounded = false;
        p->x = starts[i][0];
        p->y = world_height(&g.world, p->x) + starts[i][1];
        p->angle = starts[i][2];
        p->flipped = cosf(p->angle) < 0;
        p->speed = starts[i][3];
        p->throttle = 0.8f;
        int lives = g.lives, f;
        for (f = 0; f < 60 * 120; f++) {
            g.fuel = FUEL_MAX;
            game_update(&g, (Input){ .home = f == 0 }, DT);
            if (g.lives < lives || (p->grounded && p->speed < 1)) break;
        }
        CHECK(g.lives == lives && p->grounded && p->speed < 1, "autopilot case %d: %s at x=%.0f after %.1fs",
              i, g.lives < lives ? g.msg : "never landed", p->x, f / 60.0f);
    }
}

static void Run(Input in, float secs) {
    for (int f = 0; f < (int)(secs * 60); f++) game_update(&g, in, DT);
}

/* Start a quiet game with the player already in the air. */
static Plane *Airborne(float x, float above, float angle, float speed) {
    game_new(&g);
    g.numEnemies = 0;
    Plane *p = &g.player;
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
    game_new(&g);
    g.numEnemies = 0;
    Plane *p = &g.player;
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
        game_update(&g, (Input){ 0 }, DT);
        if (p->y > top) top = p->y;
        if (p->stalled) stalled = true;
        if (stalled && !p->stalled && !recovered) { recovered = true; CHECK(top - p->y > 60, "a stall should cost height (lost %.0f)", top - p->y); }
    }
    CHECK(stalled && recovered, "steep climb should stall and then recover (stalled=%d recovered=%d)", stalled, recovered);

    /* the same stall close to the ground is a crash */
    p = Airborne(4000, 90, PI / 2, 95);
    int lives = g.lives;
    Run((Input){ 0 }, 4);
    CHECK(g.lives == lives - 1, "a low stall should end in a crash");

    /* with the tank dry the engine stops and the plane comes down */
    p = Airborne(4000, 300, 0, 200);
    g.fuel = 0;
    lives = g.lives;
    Run((Input){ 0 }, 20);
    CHECK(g.lives == lives - 1, "running out of fuel should cost a life");
}

static void TestLanding(void) {
    const World *w = &g.world;
    /* shallow, slow and level: down safely */
    Plane *p = Airborne(600, 0, -0.08f, 130);
    p->y = w->homeY + WHEEL + 6;
    int lives = g.lives;
    Run((Input){ .throttle = -1 }, 4);
    CHECK(g.lives == lives && p->grounded && p->speed < 1, "a gentle approach should land and stop");
    /* then the ground crew fill it up */
    g.fuel = 10; g.ammo = 0; g.bombsLeft = 0;
    Run((Input){ 0 }, 6);
    CHECK(g.fuel >= FUEL_MAX && g.ammo == AMMO_MAX && g.bombsLeft == BOMBS_MAX, "parked at home should refuel and rearm");

    /* too fast */
    p = Airborne(600, 0, -0.08f, 250);
    p->y = w->homeY + WHEEL + 6;
    lives = g.lives;
    Run((Input){ 0 }, 1);
    CHECK(g.lives == lives - 1, "landing too fast should crash");
    /* too steep */
    p = Airborne(600, 0, -0.7f, 130);
    p->y = w->homeY + WHEEL + 20;
    lives = g.lives;
    Run((Input){ 0 }, 1);
    CHECK(g.lives == lives - 1, "landing too steeply should crash");
    /* upside down */
    p = Airborne(600, 0, -0.08f, 130);
    p->y = w->homeY + WHEEL + 6;
    p->flipped = true;
    lives = g.lives;
    Run((Input){ 0 }, 1);
    CHECK(g.lives == lives - 1, "landing upside down should crash");
    /* anywhere but the runway */
    p = Airborne(1900, 6, -0.08f, 130);
    lives = g.lives;
    Run((Input){ 0 }, 1);
    CHECK(g.lives == lives - 1, "landing off the runway should crash");
}

static void TestWeapons(void) {
    /* a bomb keeps the plane's forward speed, so it lands well ahead of where it was let go */
    Plane *p = Airborne(4000, 500, 0, 220);
    float dropX = p->x;
    game_update(&g, (Input){ .bomb = true }, DT);
    CHECK(g.bombsLeft == BOMBS_MAX - 1 && g.bombs[0].live, "B should drop a bomb");
    Run((Input){ 0 }, 0.5f);
    CHECK(g.bombs[0].x - dropX > 90, "a bomb should carry forward (moved %.0f)", g.bombs[0].x - dropX);

    /* dropped early from a level run, one bomb wrecks a hut */
    Target *hut = &g.targets[0];
    float fall = 200, lead = 220 * sqrtf(2 * fall / 320);
    p = Airborne(hut->x - lead - 220 * DT, 0, 0, 220);
    p->y = hut->y + fall + WHEEL;
    game_update(&g, (Input){ .bomb = true, .pitch = 1 }, DT);
    Run((Input){ .pitch = 0.3f }, 2);
    CHECK(!hut->alive && g.score == targetScore[T_HUT], "a well-timed bomb should destroy the hut");

    /* the gun wears a target down and uses ammunition */
    Target *depot = &g.targets[1];
    p = Airborne(depot->x - 150, 0, -PI / 4, 150);                  /* diving on it */
    p->y = depot->y + 12 + 150;
    Run((Input){ .fire = true }, 0.5f);
    CHECK(!depot->alive && g.ammo < AMMO_MAX, "gunfire should destroy the fuel depot");

    /* a shot that hits nothing keeps going until it leaves the world */
    p = Airborne(4000, 800, 0, 200);
    game_update(&g, (Input){ .fire = true }, DT);
    int shot = -1;
    for (int i = 0; i < MAX_BULLETS; i++) if (g.bullets[i].live) shot = i;
    p->angle = PI;                                                  /* fly the other way, out of its path */
    p->flipped = true;
    Run((Input){ 0 }, 5);
    CHECK(shot >= 0 && g.bullets[shot].live && g.bullets[shot].x > 7500, "a bullet should still be flying after 5 seconds");
    Run((Input){ 0 }, 3);
    CHECK(shot >= 0 && !g.bullets[shot].live, "a bullet should stop once it is out of bounds");

    /* clearing every target ends the round and starts a harder one on the same ground */
    game_new(&g);
    for (int i = 0; i < g.world.numTargets; i++) g.targets[i].alive = false;
    g.targetsLeft = 0;
    Run((Input){ 0 }, 5);
    CHECK(g.round == 2 && g.targetsLeft == g.world.numTargets && g.numEnemies == 0 && g.score == 500,
          "round should roll over (round=%d targets=%d enemies=%d score=%d)", g.round, g.targetsLeft, g.numEnemies, g.score);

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

int selftest(void) {
    TestFlying();
    TestLanding();
    TestWeapons();
    TestAutopilot();
    TestEnemiesStayAirborne();
    if (fails) { printf("selftest: %d FAILED\n", fails); return 1; }
    printf("selftest OK: flight, landing, weapons, rounds, autopilot, enemy patrols\n");
    return 0;
}
