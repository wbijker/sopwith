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

int selftest(void) {
    TestEnemiesStayAirborne();
    if (fails) { printf("selftest: %d FAILED\n", fails); return 1; }
    printf("selftest OK\n");
    return 0;
}
