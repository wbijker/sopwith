#include "game.h"
#include <math.h>

/* ---------- how a plane flies ----------
   A plane has a heading and a speed and always moves the way its nose points. The pilot only
   rotates the nose and sets the throttle. Climbing trades speed for height and diving gives it
   back; let the speed fall under V_STALL and the nose drops until the dive has rebuilt enough
   speed to pull out. */
#define V_STALL    85.0f
#define V_RECOVER  150.0f
#define TURN_RATE  2.3f                 /* radians a second */
#define GRAVITY    150.0f
#define ACCEL      90.0f
#define DRAG       50.0f
#define V_TAKEOFF  105.0f
#define LAND_NOSE  0.40f                /* sine of the steepest nose angle the wheels will take */
#define LAND_SPEED 200.0f               /* faster than this, or sinking faster than LAND_SINK, it bounces */
#define LAND_SINK  35.0f
/* The undercarriage stands a drop of half the plane's own height, about 15 units, and no more:
   that is hitting the ground at sqrt(2 x GRAVITY x 15). Sinking faster than this nothing saves it. */
#define HARD_SINK  67.0f
#define ROLL_OFF   90.0f                /* rolling off the airfield slower than this, it just stops */
#define ROCKS_KEEP 0.62f                /* and what rocks leave */
#define BOUNCE_KEEP 0.8f                /* the share of its speed a bounce leaves */

float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

/* Shortest signed turn from angle `from` to angle `to`. */
float angdiff(float to, float from) {
    float d = fmodf(to - from, 2 * PI);
    if (d > PI) d -= 2 * PI;
    if (d < -PI) d += 2 * PI;
    return d;
}

/* Wheels are under the plane when it is the right way up for the way it faces. */
bool plane_upright(const Plane *p) { return cosf(p->angle) * (p->flipped ? -1 : 1) > 0; }

void plane_flip(Plane *p, bool flipped) {
    if (p->flipped == flipped) return;
    p->flipped = flipped;
    p->roll = ROLL_TIME - p->roll;      /* one flipped back half way over rolls back from there */
}

int plane_step(Plane *p, const World *w, PlaneCtl c, bool engine, float dt) {
    if (p->roll > 0) p->roll = fmaxf(0, p->roll - dt);
    p->throttle = clampf(p->throttle + c.throttle * 0.8f * dt, 0, 1);
    static const float power[4] = { 1, 0.72f, 0.48f, 0 };       /* what is left of the engine after each bird */
    float target = engine ? p->throttle * V_MAX * power[p->engineHits < 3 ? p->engineHits : 3] : 0;
    p->propPhase += (engine ? 12 + p->throttle * 40 : 3) * dt;

    if (p->grounded) {
        float dir = cosf(p->angle) >= 0 ? 1 : -1;
        if (p->speed < target) p->speed += ACCEL * dt;
        else p->speed -= 120 * dt;      /* wheel brakes */
        if (p->speed < 0) p->speed = 0;
        if (c.flip && p->speed < 15) dir = -dir;                /* standing still: turn round */
        p->angle = dir > 0 ? 0 : PI;
        p->flipped = dir < 0;
        float nx = p->x + dir * p->speed * dt;
        bool  off = !world_field(w, nx);                        /* the airfield ends here */
        if (!off || p->speed > ROLL_OFF) p->x = nx;
        p->y = world_height(w, p->x) + WHEEL;
        if (off) {
            if (p->speed > ROLL_OFF) return EV_CRASH;
            p->speed = 0;
            return EV_NONE;
        }
        if (p->speed >= V_TAKEOFF && c.pitch * dir > 0) {       /* pull back to lift off */
            p->grounded = false;
            p->angle += dir * 0.1f;
            p->y += 2;
        }
        return EV_NONE;
    }

    if (c.flip) plane_flip(p, !p->flipped);
    if (p->stalled) {
        float d = angdiff(-PI / 2, p->angle);                   /* the nose falls */
        p->angle += clampf(d, -1.8f * dt, 1.8f * dt);
        p->y -= 60 * dt;
        if (p->speed > V_RECOVER) p->stalled = false;
    } else {
        if (p->wobble > 0) {            /* thrown by rocks: the nose swings about and answers the stick slowly */
            p->wobble -= dt;
            p->angle += (c.pitch * 0.35f * TURN_RATE + sinf(p->wobble * 17) * 2.6f) * dt;
        } else p->angle += c.pitch * TURN_RATE * dt;
        if (p->hop > 0) {               /* after a bounce the nose comes back down, hands off, for another go */
            p->hop -= dt;
            float des = cosf(p->angle) >= 0 ? -0.10f : PI + 0.10f;
            if (c.pitch == 0) p->angle += clampf(angdiff(des, p->angle), -0.45f * dt, 0.45f * dt);
        }
    }
    p->angle = angdiff(p->angle, 0);

    if (p->y > CEILING) target *= 0.3f;                         /* thin air */
    if (p->speed < target) p->speed += ACCEL * dt;
    else p->speed -= DRAG * dt;
    p->speed -= GRAVITY * sinf(p->angle) * dt;
    p->speed = clampf(p->speed, 0, V_MAX * 1.5f);
    if (p->speed < V_STALL) p->stalled = true;

    p->x += cosf(p->angle) * p->speed * dt;
    p->y += sinf(p->angle) * p->speed * dt;

    /* the edges of the map turn a plane back the way it came */
    if ((p->x < 30 && cosf(p->angle) < 0) || (p->x > WORLD_W - 30 && cosf(p->angle) > 0)) {
        p->angle = angdiff(PI - p->angle, 0);
        p->flipped = !p->flipped;
    }
    p->x = clampf(p->x, 30, WORLD_W - 30);

    float ground = world_height(w, p->x);
    if (p->y - WHEEL <= ground) {
        /* Wheels down and not too steep, a plane gets away with touching the ground. On its own
           airfield it lands, or coming in too fast or too hard it bounces back into the air a little
           slower. A stall there is forgiven too if it came so low that the nose has hardly begun to
           drop: the plane just sits down. Anywhere else there is no landing, but with speed enough
           to stay flying it bounces off just the same. Steepness is against the lie of the ground,
           so a hillside counts as it slopes. */
        bool onStrip = fabsf(p->x - w->homeX) < w->stripHalf, field = world_field(w, p->x);
        float dir = cosf(p->angle) >= 0 ? 1 : -1;
        float slope = onStrip ? 0 : atan2f(world_height(w, p->x + 8) - world_height(w, p->x - 8), 16);
        float into = -sinf(p->angle - slope);                   /* sine of the angle it meets the ground at */
        float sink = into * p->speed;                           /* how fast it is coming down onto it */
        bool flyable = p->speed * BOUNCE_KEEP > V_TAKEOFF && !p->stalled;
        p->y = ground + WHEEL;
        if (world_water(w, p->x)) return EV_CRASH;              /* there is no bouncing off a lake */
        if (p->isEnemy || !plane_upright(p) || into > LAND_NOSE || sink > HARD_SINK || (!field && !flyable))
            return EV_CRASH;
        if (!field && world_rocky(w, p->x)) {                   /* boulders: flung up nose-high, a lot slower, and all over the place */
            if (p->speed * ROCKS_KEEP < V_STALL + 10) return EV_CRASH;
            p->angle = angdiff(dir > 0 ? slope + 0.5f : PI + slope - 0.5f, 0);
            p->speed *= ROCKS_KEEP;
            p->y += 2;
            p->wobble = 1.6f;
            return EV_ROCKS;
        }
        if (!field || ((p->speed > LAND_SPEED || sink > LAND_SINK) && flyable)) {
            float up = clampf(0.10f + into * 0.5f, 0.12f, 0.30f);
            p->angle = angdiff(dir > 0 ? slope + up : PI + slope - up, 0);
            p->speed *= BOUNCE_KEEP;
            p->y += 1;
            p->hop = field ? 2 : 0;     /* over the airfield the nose settles for another go; elsewhere the pilot flies it off */
            return EV_BOUNCE;
        }
        p->stalled = false;
        p->grounded = true;
        p->hop = 0;
        p->angle = dir > 0 ? 0 : PI;
        return EV_LAND;
    }
    return EV_NONE;
}
