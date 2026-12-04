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
    for (int expert = 0; expert < 2; expert++) {
        game_new(&g, expert);
        g.round = 4;
        enemies_setup(&g);
        int lost = 0;
        for (int f = 0; f < 60 * 180; f++) {
            bool was[MAX_ENEMIES];
            for (int i = 0; i < g.numEnemies; i++) was[i] = g.enemies[i].alive;
            game_update(&g, (Input){ 0 }, DT);
            for (int i = 0; i < g.numEnemies; i++) lost += was[i] && !g.enemies[i].alive;
        }
        CHECK(lost == 0, "%d patrolling enemies flew into the ground (expert=%d)", lost, expert);
    }
}

/* The autopilot must get the plane down in one piece from anywhere, facing any way. */
static void TestAutopilot(void) {
    static const float starts[][4] = {      /* x, height above ground, heading, speed */
        { 3000, 400, 0, 220 }, { 3000, 250, PI, 220 }, { 120, 300, 0, 200 }, { 120, 300, PI, 200 },
        { 700, 420, 0, 200 },  { 700, 150, PI, 160 },  { 1000, 120, PI, 150 }, { 400, 120, 0, 150 },
        { 9400, 500, 0, 250 }, { 1300, 200, 1.2f, 180 }, { 560, 60, 0, 130 },  { 5000, 300, -0.5f, 250 },
    };
    for (int i = 0; i < (int)(sizeof starts / sizeof starts[0]); i++) {
        game_new(&g, false);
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

int selftest(void) {
    TestAutopilot();
    TestEnemiesStayAirborne();
    if (fails) { printf("selftest: %d FAILED\n", fails); return 1; }
    printf("selftest OK\n");
    return 0;
}
