#ifndef GAME_H
#define GAME_H

#include "raylib.h"
#include <stdbool.h>
#include <stddef.h>

/* Everything is laid out for a 1280x720 picture and scaled to fit the window. */
#define SCREEN_W 1280
#define SCREEN_H 720
#define HUD_H    110                    /* gauges and mini-map strip along the bottom */
#define VIEW_H   (SCREEN_H - HUD_H)     /* the part of the picture that shows the world */

/* ---------- the world ----------
   World units are pixels; x runs left to right, y is height above sea level (up is positive). */
#define WORLD_W      9600.0f
#define CEILING      1000.0f            /* the air gets too thin to fly much above this */
#define TERRAIN_STEP 8
#define TERRAIN_N    (9600 / TERRAIN_STEP + 1)

/* ---------- things to destroy ---------- */
enum { T_HUT, T_DEPOT, T_FACTORY, T_TANK, T_SHIP, T_KINDS };       /* a ship lies on a lake */
#define MAX_TARGETS 16
extern const float targetW[T_KINDS], targetH[T_KINDS];
extern const int   targetHp[T_KINDS], targetScore[T_KINDS];

typedef struct {
    int   kind;
    float x0, x, y;                     /* x0 is where it was placed; tanks trundle about around it */
    int   hp;
    bool  alive;
    float cd, flash;                    /* gun cooldown (tanks and ships); white flash when hit */
    float aim;                          /* gun elevation, radians */
} Target;

#define MAX_LAKES 5
#define MAX_ROCKS 24
typedef struct {
    int   level;                        /* the round this landscape was made for: each is harder than the last */
    float h[TERRAIN_N];                 /* ground height every TERRAIN_STEP units; under a lake, its bed */
    float homeX, homeY, stripHalf;      /* the home airstrip: centre, level, half its length */
    int   numTargets;                   /* where the enemy's targets stand */
    float targetX[MAX_TARGETS];
    int   targetKind[MAX_TARGETS];
    int   numRocks;                     /* stretches of open ground strewn with boulders */
    float rockX[MAX_ROCKS], rockHalf[MAX_ROCKS];
    int   numLakes;
    float lakeX[MAX_LAKES], lakeHalf[MAX_LAKES], lakeY[MAX_LAKES];     /* centre, half its width, water level */
} World;

void  world_init(World *w, int level);                  /* a whole new landscape for each level, the same every time it is made */
float world_height(const World *w, float x);            /* the top of whatever is there: ground, or water */
bool  world_water(const World *w, float x);
bool  world_rocky(const World *w, float x);
bool  world_field(const World *w, float x);             /* on the home airfield: ground a plane can land and roll on */
float world_rise(const World *w, float x, float dir, float reach);

/* ---------- planes ---------- */
#define V_MAX  270.0f                   /* level speed at full throttle */
#define ROLL_TIME 0.4f                  /* how long a plane takes to be seen to roll over */
#define WHEEL  15.0f                    /* how far the wheels hang below a plane's centre */

typedef struct {
    float x, y;
    float angle;                        /* heading in radians, 0 = flying right, counter-clockwise positive */
    float speed, throttle;              /* throttle is 0..1 */
    bool  flipped;                      /* rolled over; facing left a plane must be flipped to be wheels-down */
    bool  grounded, stalled, alive, isEnemy;
    int   hp;
    int   engineHits;                   /* birds through the engine: each costs power, the third stops it */
    float fireCd, bombCd, propPhase;
    float wobble;                       /* thrown about by rocks: the nose swings and the stick is heavy for this long */
    float hop;                          /* just bounced off the runway: the nose settles by itself for this long */
    float roll;                         /* just flipped: it is still rolling over, for this much longer (only for show) */
} Plane;

typedef struct { float pitch, throttle; bool flip; } PlaneCtl;     /* pitch +1 = counter-clockwise */
void  plane_flip(Plane *p, bool flipped);                /* roll it over, or back */
enum { EV_NONE, EV_CRASH, EV_LAND, EV_BOUNCE, EV_ROCKS };

float clampf(float v, float lo, float hi);
float angdiff(float to, float from);
bool  plane_upright(const Plane *p);
int   plane_step(Plane *p, const World *w, PlaneCtl c, bool engine, float dt);

/* What the player is asking for this frame. */
typedef struct {
    float pitch, throttle;              /* held: -1..1; pitch +1 turns the nose counter-clockwise */
    bool  flip, bomb;                   /* pressed this frame */
    bool  fire;                         /* held */
} Input;

/* ---------- shots and effects ---------- */
#define BULLET_V       640.0f           /* how fast a player's shot leaves the gun */
#define ENEMY_BULLET_V 440.0f           /* an enemy plane's is slower: there is time to see it coming */
#define SHOT_G         150.0f           /* enemy shot and shell fall as they fly, and come down in the end */
#define ENEMY_FIRE_GAP 3.0f             /* seconds an enemy plane waits between one shot and the next */
#define SHELL_G        70.0f            /* a tank's or a ship's shell is slow but heavy: it falls less, and so carries further */
#define SHELL          (-2)             /* what a shell has for an owner */
#define MAX_BULLETS 256                 /* a player's shots fly until they hit something or leave the world */
#define MAX_BOMBS   8
#define MAX_PARTS   600
#define AMMO_MAX    240
#define BOMBS_MAX   5
#define FUEL_MAX    100.0f
#define MAX_ENEMIES 2

typedef struct { float x, y, vx, vy; bool live, hostile; signed char owner; } Bullet;     /* owner: the player who fired it, -1 an enemy plane, SHELL a tank or ship */
typedef struct { float x, y, vx, vy; bool live; } Bomb;
enum { P_FIRE, P_SMOKE, P_DEBRIS, P_SPARK, P_SPLASH, P_FEATHER };
typedef struct { float x, y, vx, vy, life, span, size; int kind; } Particle;

/* Sounds the simulation asks for; the main loop plays them and clears the bits. */
enum { SFX_GUN = 1, SFX_DROP = 2, SFX_BOOM = 4, SFX_HIT = 8, SFX_LAND = 16, SFX_CLEAR = 32, SFX_SHELL = 64 };

/* ---------- the game ---------- */
enum { ST_PLAY, ST_OVER };
#define LEVELS 8                        /* rounds in a game, each with its own fixed landscape; clear the last to win */
#define MAX_PILOTS 4                    /* one flying alone, or up to four over the network on the same side */

/* A player: their plane and everything that belongs to them alone. */
typedef struct {
    Plane plane;
    bool  active;                       /* taking part in this game */
    int   ammo, bombsLeft, lives;
    float fuel;
    float deadTimer;                    /* counts down to the respawn after a death */
    float struck;                       /* just hit a bird: the rest of the flock can do no more harm for this long */
    char  msg[48];                      /* banner across this player's view */
    float msgTimer;
} Pilot;

/* Everything from `pilots` up to `camX` is the state of play. In a network game the host owns it
   and sends it to the other players many times a second; the landscape before it is the same
   on both machines and the camera after it is each player's own. */
typedef struct {
    World world;
    Pilot pilots[MAX_PILOTS];
    int   numPilots;
    Plane enemies[MAX_ENEMIES];
    int   numEnemies;
    Target   targets[MAX_TARGETS];
    int      targetsLeft;
    unsigned birds;                     /* one bit for each bird still flying; where they are follows from the time */
    Bullet   bullets[MAX_BULLETS];
    Bomb     bombs[MAX_BOMBS];
    Particle parts[MAX_PARTS];
    int      nextPart;
    int      score, round;
    int      state;                     /* ST_... */
    bool     cleared;                   /* every target is gone: the round ends once everyone has landed */
    float    roundTimer;                /* then counts down to the next round */
    bool     won;                       /* the last round is cleared and everyone is home: the game is over, and won */
    float    fade;                      /* 0..1: the view goes dark on the old landscape and comes up on the new */
    float    shake;                     /* screen shake after a blast, fading */
    unsigned sfx, rng;
    float time;
    float camX, camY;                   /* world position of the view's bottom-left corner */
} Game;

void game_new(Game *g, int pilots);
void game_start_round(Game *g, int round);                      /* new landscape, targets, enemies and birds */
void game_update(Game *g, const Input in[MAX_PILOTS], float dt);
void game_camera(Game *g, int me, float dt);                    /* follow pilot `me` */
void game_drop_pilot(Game *g, int who);                         /* they have left the game */
const Plane *game_nearest_pilot(const Game *g, float x, float y);
float game_rnd(Game *g);
void game_fire_gun(Game *g, const Plane *p, bool hostile);
int  game_max_hp(const Game *g);
void game_explode(Game *g, float x, float y, float size);
void game_step_parts(Particle *parts, float dt);

/* ---------- birds (birds.c) ---------- */
#define MAX_FLOCKS 5
#define FLOCK      6
int  bird_count(const Game *g);
void bird_at(const Game *g, int i, float *x, float *y, float *dir);
void birds_update(Game *g);
void game_emit(Game *g, int kind, float x, float y, float vx, float vy, float life, float size);
void game_engine_hit(Game *g, Pilot *pl);

int  enemy_count(const Game *g);
void enemies_setup(Game *g);
void enemies_update(Game *g, float dt);
void enemy_kill(Game *g, Plane *e, bool byPlayer);

/* ---------- several players over the local network (net.c) ---------- */
#define GAME_SNAP_BEGIN offsetof(Game, pilots)
#define GAME_SNAP_SIZE  ((int)(offsetof(Game, camX) - offsetof(Game, pilots)))

typedef struct Net Net;
Net  *net_host(void);                                   /* open a game for others to join; NULL if the port is taken */
int   net_guests(const Net *n);                         /* host: how many have joined */
int   net_guest_ips(const Net *n, char ips[][16], int max);
int   net_start(Net *n);                                /* host: shut the door and start (or start again); how many pilots */
int   net_lost(Net *n);                                 /* host: a pilot whose guest has left the game, 0 for none */
Net  *net_guest(void);                                  /* start listening for hosts */
int   net_found(Net *n, char ips[][16], int max);
bool  net_join(Net *n, const char *ip);
void  net_poll(Net *n);
bool  net_ready(const Net *n);                          /* guest: connected and talking */
int   net_me(const Net *n);                             /* guest: which pilot it is */
unsigned long net_sent(const Net *n);                   /* bytes of game packets sent so far */
int   net_ping(const Net *n);                           /* milliseconds there and back, or -1 if not known */
int   net_pilots(const Net *n);                         /* guest: how many pilots the host has, itself included */
bool  net_failed(const Net *n);
bool  net_joining(const Net *n);
bool  net_dropped(const Net *n);                        /* guest: was connected, now is not */
void  net_send_input(Net *n, const Input *in, float dt);         /* guest, once a frame */
void  net_recv_input(Net *n, Input ins[MAX_PILOTS], float dt);   /* host, once a frame */
void  net_send_state(Net *n, const Game *g, const Input ins[MAX_PILOTS]);
bool  net_recv_state(Net *n, Game *g);
void  net_predict(Net *n, Game *g, bool fresh);                  /* guest: fly on from the host's last word */
void  net_close(Net *n);
const char *net_local_ip(void);
void  net_ports(int game, int find);                     /* other ports than the usual, for the tests */

/* ---------- drawing ---------- */
void render_world(const Game *g);
void render_hud(const Game *g, int me, int highScore);
void render_stats(int fps, int ping);                    /* ping in milliseconds, or -1 for none */
void render_menu(int best, const char *notice, bool advanced);
void render_host(const char *ip, bool failed, char guests[][16], int count);
void render_wait(int me, int pilots);
void render_join(char ips[][16], int count, int sel, const char *typed, const char *status);
void render_icon(const char *path);
void render_overlay(const char *title, const char *hint);

/* ---------- full screen (screen.c) ---------- */
void screen_toggle(void);
void screen_tend(void);                                 /* once a frame */

/* ---------- sound ---------- */
void sound_init(void);
void sound_close(void);
void sound_toggle(void);
bool sound_on(void);
void sound_frame(const Game *g, int me, bool flying);

int selftest(void);

#endif
