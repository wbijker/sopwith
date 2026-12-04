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
#define LAND_NOSE  0.45f                /* sine of the steepest nose angle the wheels will take */
#define LAND_SPEED 200.0f               /* faster than this, or sinking faster than LAND_SINK, it bounces */
#define LAND_SINK  95.0f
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

int plane_step(Plane *p, const World *w, PlaneCtl c, bool engine, float dt) {
    p->throttle = clampf(p->throttle + c.throttle * 0.8f * dt, 0, 1);
    float target = engine ? p->throttle * V_MAX : 0;
    p->propPhase += (engine ? 12 + p->throttle * 40 : 3) * dt;

    if (p->grounded) {
        float dir = cosf(p->angle) >= 0 ? 1 : -1;
        if (p->speed < target) p->speed += ACCEL * dt;
        else p->speed -= 120 * dt;      /* wheel brakes */
        if (p->speed < 0) p->speed = 0;
        if (c.flip && p->speed < 15) dir = -dir;                /* standing still: turn round */
        p->angle = dir > 0 ? 0 : PI;
        p->flipped = dir < 0;
        p->x += dir * p->speed * dt;
        p->y = world_height(w, p->x) + WHEEL;
        if (p->speed >= V_TAKEOFF && c.pitch * dir > 0) {       /* pull back to lift off */
            p->grounded = false;
            p->angle += dir * 0.1f;
            p->y += 2;
            return EV_NONE;
        }
        if (fabsf(p->x - w->homeX) > w->stripHalf) {            /* ran off the end of the runway */
            if (p->speed > 70) return EV_CRASH;
            p->x = clampf(p->x, w->homeX - w->stripHalf, w->homeX + w->stripHalf);
            p->speed = 0;
        }
        return EV_NONE;
    }

    if (c.flip) p->flipped = !p->flipped;
    if (p->stalled) {
        float d = angdiff(-PI / 2, p->angle);                   /* the nose falls */
        p->angle += clampf(d, -1.8f * dt, 1.8f * dt);
        p->y -= 60 * dt;
        if (p->speed > V_RECOVER) p->stalled = false;
    } else {
        p->angle += c.pitch * TURN_RATE * dt;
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
        /* On its own runway, wheels down and not too steep, a plane gets away with it: it lands,
           or coming in too fast or too hard it bounces back into the air a little slower. */
        bool onStrip = fabsf(p->x - w->homeX) < w->stripHalf;
        float dir = cosf(p->angle) >= 0 ? 1 : -1;
        float sink = -sinf(p->angle) * p->speed;                /* how fast it is coming down */
        p->y = ground + WHEEL;
        if (p->isEnemy || !onStrip || !plane_upright(p) || p->stalled || fabsf(sinf(p->angle)) > LAND_NOSE || sink > LAND_SINK * 1.5f)
            return EV_CRASH;
        if ((p->speed > LAND_SPEED || sink > LAND_SINK) && p->speed * BOUNCE_KEEP > V_TAKEOFF) {
            float up = clampf(0.10f + sink / p->speed * 0.5f, 0.12f, 0.30f);
            p->angle = dir > 0 ? up : PI - up;
            p->speed *= BOUNCE_KEEP;
            p->y += 1;
            p->hop = 2;
            return EV_BOUNCE;
        }
        p->grounded = true;
        p->hop = 0;
        p->angle = dir > 0 ? 0 : PI;
        return EV_LAND;
    }
    return EV_NONE;
}
