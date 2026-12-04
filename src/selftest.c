#include "game.h"
#include <math.h>
#include <stdio.h>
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
    game_new(&g, 1);
    g.round = 5;
    enemies_setup(&g);
    int lost = 0;
    for (int f = 0; f < 60 * 180; f++) {
        bool was[MAX_ENEMIES];
        for (int i = 0; i < g.numEnemies; i++) was[i] = g.enemies[i].alive;
        Step((Input){ 0 });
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
        game_new(&g, 1);
        g.numEnemies = 0;
        Plane *p = &ME.plane;
        p->grounded = false;
        p->x = starts[i][0];
        p->y = world_height(&g.world, p->x) + starts[i][1];
        p->angle = starts[i][2];
        p->flipped = cosf(p->angle) < 0;
        p->speed = starts[i][3];
        p->throttle = 0.8f;
        int lives = ME.lives, f;
        for (f = 0; f < 60 * 120; f++) {
            ME.fuel = FUEL_MAX;
            Step((Input){ .home = f == 0 });
            if (ME.lives < lives || (p->grounded && p->speed < 1)) break;
        }
        CHECK(ME.lives == lives && p->grounded && p->speed < 1, "autopilot case %d: %s at x=%.0f after %.1fs",
              i, ME.lives < lives ? ME.msg : "never landed", p->x, f / 60.0f);
    }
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
    /* far too hard, though, is still a crash */
    p = Airborne(600, 0, -0.5f, 260);
    p->y = w->homeY + WHEEL + 6;
    lives = ME.lives;
    Run((Input){ 0 }, 1);
    CHECK(ME.lives == lives - 1, "diving onto the runway should crash");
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

    /* clearing every target ends the round and starts a harder one on the same ground */
    game_new(&g, 1);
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

/* Two players share the sky: each has their own plane, stores and lives. */
static void TestTwoPilots(void) {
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
}

/* A whole network game inside one program: a host and a guest talking over this machine's own
   loopback address. The guest's controls must fly the second plane on the host, and the guest's
   copy of the game must end up the same as the host's. */
static void TestNetwork(void) {
    static Game seen;                   /* the game as the guest sees it */
    Net *host = net_host(), *guest = net_guest();
    CHECK(host && guest, "could not open the network ports (is another copy running?)");
    if (!host || !guest) { net_close(host); net_close(guest); return; }

    char ips[4][16];
    int found = 0;
    for (int i = 0; i < 250 && !found; i++) { net_poll(host); net_poll(guest); found = net_found(guest, ips, 4); usleep(10000); }
    CHECK(found > 0, "the guest should hear the host announcing its game");

    CHECK(net_join(guest, "127.0.0.1"), "joining should start");
    for (int i = 0; i < 300 && !(net_ready(host) && net_ready(guest)); i++) { net_poll(host); net_poll(guest); usleep(5000); }
    CHECK(net_ready(host) && net_ready(guest), "host and guest should connect");

    game_new(&g, 2);
    game_new(&seen, 2);
    static Game ahead;                  /* the same, flown on by the guest through what the host has yet to hear */
    game_new(&ahead, 2);
    Input ins[MAX_PILOTS] = { { 0 }, { 0 } };
    int got = 0;
    float off = 0;
    /* The guest always works from a state one frame old, as it would with a real line between
       them, so its own flying-on is what has to keep its plane where the host will put it. */
    for (int f = 0; f < 300; f++) {
        Input mine = { .throttle = 1, .fire = true, .pitch = f > 100 && f < 120, .bomb = f == 280 };
        net_poll(guest);
        net_send_input(guest, &mine, DT);
        bool fresh = net_recv_state(guest, &seen);
        got += fresh;
        if (fresh) ahead = seen;
        net_predict(guest, &ahead, fresh);
        usleep(500);
        net_poll(host);
        net_recv_input(host, &ins[1], DT);
        game_update(&g, ins, DT);
        net_send_state(host, &g, &ins[0]);
        g.sfx = 0;
        off = fmaxf(off, hypotf(ahead.pilots[1].plane.x - g.pilots[1].plane.x, ahead.pilots[1].plane.y - g.pilots[1].plane.y));
        usleep(500);
    }
    for (int i = 0; i < 20; i++) { net_poll(host); net_poll(guest); net_recv_state(guest, &seen); usleep(1000); }
    CHECK(got > 250, "the guest should get the state nearly every frame (got %d of 300)", got);
    CHECK(g.pilots[1].plane.speed > 100 && !g.pilots[1].plane.grounded && g.pilots[1].ammo < AMMO_MAX && g.pilots[1].bombsLeft < BOMBS_MAX,
          "the guest's controls should fly the second plane on the host");
    CHECK(g.pilots[0].plane.speed == 0, "the host's own plane should not have moved");
    CHECK(off < 1, "flying on from an old state, the guest should have its plane where the host does (%.1f out)", off);
    int live[2] = { 0, 0 };
    for (int i = 0; i < MAX_PARTS; i++) { live[0] += g.parts[i].life > 0; live[1] += seen.parts[i].life > 0; }
    bool same = memcmp(g.pilots, seen.pilots, offsetof(Game, bullets) - offsetof(Game, pilots)) == 0 && memcmp(g.bombs, seen.bombs, sizeof g.bombs) == 0;
    int shots = 0;
    for (int i = 0; i < MAX_BULLETS; i++) {                     /* only the shots in the air are sent */
        const Bullet *a = &g.bullets[i], *b = &seen.bullets[i];
        if (a->live != b->live || (a->live && memcmp(a, b, sizeof *a) != 0)) same = false;
        shots += a->live;
    }
    CHECK(same && shots > 0 && seen.time == g.time && seen.rng == g.rng && seen.score == g.score && live[0] == live[1],
          "the guest's copy of the game should match the host's");
    CHECK(seen.sfx & SFX_GUN, "sounds should reach the guest");

    net_close(guest);
    for (int i = 0; i < 100 && !net_dropped(host); i++) { net_poll(host); usleep(2000); }
    CHECK(net_dropped(host), "the host should notice the guest leaving");
    net_close(host);

    /* a guest with nobody to join gives up rather than hanging */
    guest = net_guest();
    net_join(guest, "127.0.0.1");
    for (int i = 0; i < 400 && !net_failed(guest); i++) { net_poll(guest); usleep(10000); }
    CHECK(net_failed(guest) && !net_ready(guest), "joining with no host should fail cleanly");
    net_close(guest);
}

int selftest(void) {
    TestNetwork();
    TestTwoPilots();
    TestFlying();
    TestLanding();
    TestWeapons();
    TestAutopilot();
    TestEnemiesStayAirborne();
    if (fails) { printf("selftest: %d FAILED\n", fails); return 1; }
    printf("selftest OK: flight, landing, weapons, rounds, autopilot, enemy patrols, two pilots, network\n");
    return 0;
}
