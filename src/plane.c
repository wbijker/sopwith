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
        bool onStrip = fabsf(p->x - w->homeX) < w->stripHalf;
        float sink = sinf(p->angle) * p->speed;
        if (!p->isEnemy && onStrip && plane_upright(p) && !p->stalled
            && fabsf(sinf(p->angle)) < 0.30f && sink > -75 && p->speed < 200) {
            p->grounded = true;
            p->y = ground + WHEEL;
            p->angle = cosf(p->angle) >= 0 ? 0 : PI;
            return EV_LAND;
        }
        p->y = ground + WHEEL;
        return EV_CRASH;
    }
    return EV_NONE;
}
