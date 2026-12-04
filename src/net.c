#define _DEFAULT_SOURCE                 /* the socket calls, under -std=c99 on Linux */
#include "game.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

/* ---------- two machines on one network ----------
   One player hosts and the other joins. The host runs the whole game; the guest sends its
   controls and gets the state of play back, many times a second, over one TCP connection.
   So the guest can find the game without typing an address, the host also calls out once a
   second on UDP to everyone on the local network. Both ends must be the same build of the
   game: the first thing each sends is a hello that says how big its messages are.

   Two things keep it from lagging. The state is sent packed, a few kilobytes at most and
   usually far less, and never queued behind an older one. And the guest does not wait for the
   host to show it what its own keys did: each time a state arrives it flies the game on from
   there itself, through the controls the host had not yet heard about (net_predict). */

#define GAME_PORT   47800               /* TCP: the game itself */
#define FIND_PORT   47801               /* UDP: hosts announcing themselves */
#define MAGIC       0x34474E57u         /* "WNG4" */
#define BUF_SIZE    (64 * 1024)
#define MAX_FOUND   6
#define HISTORY     64                  /* how many of its own frames a guest can fly again */

typedef struct { unsigned magic; int snapSize, inputSize; } Hello;
typedef struct { char ip[16]; double seen; } Found;
typedef struct { unsigned seq; float dt; Input in; } InputMsg;      /* guest to host, once a frame */
/* What goes in front of the state: the last of the guest's frames the host has flown, how far
   the host's clock has run ahead of those frames, and the host's own controls. */
typedef struct { unsigned size, ack; float lead; Input hostIn; } SnapHead;
typedef struct { unsigned short x; short y, vx, vy; unsigned char life, span, size, kind; } PackedPart;

/* The state is the Game from `pilots` to `camX`. It is sent in three pieces: everything before
   the bullets whole; the bombs and the counters after the particles whole; and of the bullets and
   particles only the live ones, each with its place in the array. */
#define HEAD_SIZE   ((int)(offsetof(Game, bullets) - offsetof(Game, pilots)))
#define TAIL_SIZE   ((int)(offsetof(Game, camX) - offsetof(Game, nextPart)))
#define SNAP_MAX    ((int)(sizeof(SnapHead) + HEAD_SIZE + sizeof(((Game *)0)->bombs) + TAIL_SIZE + 4 \
                           + MAX_BULLETS * (2 + sizeof(Bullet)) + MAX_PARTS * (2 + sizeof(PackedPart))))

struct Net {
    int  listenFd, fd, udpFd;
    bool hosting, ready, dropped;
    bool connecting, failed;            /* a guest's attempt to join: under way, or given up */
    double lastCall, joinAt;
    Found found[MAX_FOUND];
    unsigned seq, ack;                  /* guest: frames sent, and the last one the host has flown; host: the last flown */
    float lead;                         /* the host's clock less the guest frames it has flown */
    float aim, usual;                   /* guest: how far ahead of its own frames it keeps the picture; the usual lead */
    bool  aimKnown;
    unsigned sfxOwed;                   /* host: sounds made since the last state that went out */
    Input hostIn;                       /* guest: the host's controls as last told */
    InputMsg past[HISTORY];             /* guest: its own recent frames */
    int  inLen, outLen;
    unsigned char in[BUF_SIZE], out[BUF_SIZE];
};

static double Now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static void NonBlocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }

static Net *NewNet(void) {
    signal(SIGPIPE, SIG_IGN);           /* a vanished peer must not kill the game */
    Net *n = calloc(1, sizeof *n);
    if (n) n->listenFd = n->fd = n->udpFd = -1;
    return n;
}

static void Drop(Net *n) {
    if (n->fd >= 0) close(n->fd);
    n->fd = -1;
    n->dropped = n->ready;              /* only a game that had started counts as lost */
    n->ready = false;
    n->inLen = n->outLen = 0;
}

static void Queue(Net *n, const void *data, int size) {
    if (n->fd < 0 || n->outLen + size > BUF_SIZE) return;
    memcpy(n->out + n->outLen, data, size);
    n->outLen += size;
}

static void Greet(Net *n) {
    int one = 1;
    NonBlocking(n->fd);
    int room = 48 * 1024;               /* a short queue in the system, so a slow line shows up here and stale states get skipped */
    setsockopt(n->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);      /* send small messages at once */
    setsockopt(n->fd, SOL_SOCKET, SO_SNDBUF, &room, sizeof room);
    n->seq = n->ack = n->sfxOwed = 0;
    n->lead = 0;
    n->aimKnown = false;
    Hello h = { MAGIC, GAME_SNAP_SIZE, (int)sizeof(InputMsg) };
    Queue(n, &h, sizeof h);
}

/* Move whatever the sockets will take: send what is queued, read what has arrived. */
static void Pump(Net *n) {
    if (n->fd < 0) return;
    while (n->outLen > 0) {
        ssize_t k = send(n->fd, n->out, n->outLen, 0);
        if (k > 0) { memmove(n->out, n->out + k, n->outLen - k); n->outLen -= (int)k; }
        else if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
        else { Drop(n); return; }
    }
    while (n->inLen < BUF_SIZE) {
        ssize_t k = recv(n->fd, n->in + n->inLen, BUF_SIZE - n->inLen, 0);
        if (k > 0) n->inLen += (int)k;
        else if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
        else { Drop(n); return; }       /* closed at the other end, or broken */
    }
    if (!n->ready && n->inLen >= (int)sizeof(Hello)) {
        Hello h;
        memcpy(&h, n->in, sizeof h);
        if (h.magic != MAGIC || h.snapSize != GAME_SNAP_SIZE || h.inputSize != (int)sizeof(InputMsg)) { Drop(n); return; }
        n->inLen -= sizeof h;
        memmove(n->in, n->in + sizeof h, n->inLen);
        n->ready = true;
    }
}

/* ---------- hosting ---------- */
Net *net_host(void) {
    Net *n = NewNet();
    if (!n) return NULL;
    n->hosting = true;
    int one = 1;
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(GAME_PORT);
    n->listenFd = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(n->listenFd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (n->listenFd < 0 || bind(n->listenFd, (struct sockaddr *)&a, sizeof a) < 0 || listen(n->listenFd, 1) < 0) {
        net_close(n);
        return NULL;
    }
    NonBlocking(n->listenFd);
    n->udpFd = socket(AF_INET, SOCK_DGRAM, 0);
    if (n->udpFd >= 0) setsockopt(n->udpFd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    return n;
}

/* Call out on every network this machine is on, and on the machine itself. */
static void CallOut(Net *n) {
    unsigned magic = MAGIC;
    struct sockaddr_in to = { 0 };
    to.sin_family = AF_INET;
    to.sin_port = htons(FIND_PORT);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sendto(n->udpFd, &magic, sizeof magic, 0, (struct sockaddr *)&to, sizeof to);
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) return;
    for (struct ifaddrs *i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_BROADCAST) || !i->ifa_broadaddr) continue;
        to.sin_addr = ((struct sockaddr_in *)i->ifa_broadaddr)->sin_addr;
        sendto(n->udpFd, &magic, sizeof magic, 0, (struct sockaddr *)&to, sizeof to);
    }
    freeifaddrs(list);
}

/* ---------- joining ---------- */
Net *net_guest(void) {
    Net *n = NewNet();
    if (!n) return NULL;
    int one = 1;
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(FIND_PORT);
    n->udpFd = socket(AF_INET, SOCK_DGRAM, 0);
    setsockopt(n->udpFd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
#ifdef SO_REUSEPORT
    setsockopt(n->udpFd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);
#endif
    if (n->udpFd >= 0 && bind(n->udpFd, (struct sockaddr *)&a, sizeof a) == 0) NonBlocking(n->udpFd);
    else if (n->udpFd >= 0) { close(n->udpFd); n->udpFd = -1; }         /* no listening for hosts; typing an address still works */
    return n;
}

/* The hosts heard from in the last few seconds, most recent list of addresses in `ips`. */
int net_found(Net *n, char ips[][16], int max) {
    int count = 0;
    double now = Now();
    for (int i = 0; i < MAX_FOUND; i++)
        if (n->found[i].ip[0] && now - n->found[i].seen < 3.5 && count < max) strcpy(ips[count++], n->found[i].ip);
    return count;
}

static void Listen(Net *n) {
    for (;;) {
        unsigned magic = 0;
        struct sockaddr_in from;
        socklen_t len = sizeof from;
        if (recvfrom(n->udpFd, &magic, sizeof magic, 0, (struct sockaddr *)&from, &len) != sizeof magic) break;
        if (magic != MAGIC) continue;
        char ip[16];
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        int slot = -1;
        double now = Now();
        for (int i = 0; i < MAX_FOUND; i++) {
            if (strcmp(n->found[i].ip, ip) == 0) { slot = i; break; }
            if (slot < 0 && (!n->found[i].ip[0] || now - n->found[i].seen > 3.5)) slot = i;
        }
        if (slot < 0) continue;
        strcpy(n->found[slot].ip, ip);
        n->found[slot].seen = now;
    }
}

/* Start connecting to a host. The game is on once net_ready says so; net_failed says it did not work. */
bool net_join(Net *n, const char *ip) {
    n->failed = true;
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_port = htons(GAME_PORT);
    if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) return false;
    if (n->fd >= 0) close(n->fd);
    n->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (n->fd < 0) return false;
    n->ready = n->dropped = false;
    n->inLen = n->outLen = 0;
    NonBlocking(n->fd);
    if (connect(n->fd, (struct sockaddr *)&a, sizeof a) < 0 && errno != EINPROGRESS) { Drop(n); return false; }
    n->connecting = true;
    n->failed = false;
    n->joinAt = Now();
    return true;
}

/* See how a guest's attempt to join is getting on; it is given three seconds. */
static void Joining(Net *n) {
    if (n->connecting) {
        struct pollfd p = { n->fd, POLLOUT, 0 };
        int err = 0;
        socklen_t len = sizeof err;
        if (poll(&p, 1, 0) > 0) {
            if (getsockopt(n->fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err != 0) { Drop(n); n->failed = true; }
            else Greet(n);
            n->connecting = false;
        }
    }
    if (n->fd >= 0 && !n->ready && Now() - n->joinAt > 3) { Drop(n); n->connecting = false; n->failed = true; }
    else if (n->fd < 0 && n->joinAt > 0 && !n->ready && !n->dropped) n->failed = true;      /* refused the hello */
}

/* ---------- both ends ---------- */
/* Once a frame: take a caller, announce the game, look for hosts, and move the data. */
void net_poll(Net *n) {
    if (n->hosting) {
        if (n->fd < 0 && n->listenFd >= 0) {
            n->fd = accept(n->listenFd, NULL, NULL);
            if (n->fd >= 0) { n->dropped = false; Greet(n); }
        }
        if (n->fd < 0 && n->udpFd >= 0 && Now() - n->lastCall > 1) { n->lastCall = Now(); CallOut(n); }
    } else {
        if (n->udpFd >= 0 && n->fd < 0) Listen(n);
        if (!n->ready) Joining(n);
    }
    if (!n->connecting) Pump(n);
}

bool net_ready(const Net *n) { return n->ready; }
bool net_failed(const Net *n) { return n->failed; }
bool net_joining(const Net *n) { return !n->hosting && n->fd >= 0 && !n->ready; }
bool net_dropped(const Net *n) { return n->dropped; }

/* Queue a message. A `fresh` one is only worth sending if the last has gone: when the line is
   backed up it is skipped, and the next will be newer anyway. */
static bool Send(Net *n, const void *data, int size, bool fresh) {
    if (!n->ready || (fresh && n->outLen > 0) || n->outLen + size > BUF_SIZE) return false;
    Queue(n, data, size);
    Pump(n);
    return true;
}

static void Eat(Net *n, int size) {
    n->inLen -= size;
    memmove(n->in, n->in + size, n->inLen);
}

/* ---------- the guest's controls ---------- */
/* The guest's side of a frame: send the controls, and remember them to fly again later. */
void net_send_input(Net *n, const Input *in, float dt) {
    InputMsg m = { ++n->seq, dt, *in };
    n->past[m.seq % HISTORY] = m;
    Send(n, &m, sizeof m, false);
}

/* The host's side of a frame of `dt` seconds: the guest's controls. Held keys take their latest
   value; keys that act once when pressed are kept if any message since last time had them. */
void net_recv_input(Net *n, Input *in, float dt) {
    InputMsg got;
    in->flip = in->bomb = in->home = false;
    n->lead += dt;
    while (n->ready && n->inLen >= (int)sizeof got) {
        memcpy(&got, n->in, sizeof got);
        Eat(n, sizeof got);
        got.in.flip |= in->flip;
        got.in.bomb |= in->bomb;
        got.in.home |= in->home;
        *in = got.in;
        n->ack = got.seq;
        n->lead -= clampf(got.dt, 0, 0.05f);
    }
    if (fabsf(n->lead) > 1) n->lead = 0;                         /* one side stood still for a while */
}

/* ---------- the state of play, host to guest ---------- */
static short Pack16(float v, float scale) { return (short)clampf(v * scale, -32767, 32767); }

/* `mine` is what the host's own player is doing, for the guest to carry on with. */
void net_send_state(Net *n, const Game *g, const Input *mine) {
    static unsigned char buf[SNAP_MAX];
    n->sfxOwed |= g->sfx;
    if (!n->ready || n->outLen > 0) return;                     /* not worth packing: it would be skipped */
    unsigned char *p = buf + sizeof(SnapHead);
    memcpy(p, (const char *)g + offsetof(Game, pilots), HEAD_SIZE);     p += HEAD_SIZE;
    memcpy(p, g->bombs, sizeof g->bombs);                               p += sizeof g->bombs;
    memcpy(p, (const char *)g + offsetof(Game, nextPart), TAIL_SIZE);
    memcpy(p + offsetof(Game, sfx) - offsetof(Game, nextPart), &n->sfxOwed, sizeof n->sfxOwed);
    p += TAIL_SIZE;
    unsigned short count = 0;
    unsigned char *at = p;                                      /* the count is filled in after the list */
    p += 2;
    for (unsigned short i = 0; i < MAX_BULLETS; i++)
        if (g->bullets[i].live) { memcpy(p, &i, 2); memcpy(p + 2, &g->bullets[i], sizeof(Bullet)); p += 2 + sizeof(Bullet); count++; }
    memcpy(at, &count, 2);
    count = 0;
    at = p;
    p += 2;
    for (unsigned short i = 0; i < MAX_PARTS; i++) {
        const Particle *q = &g->parts[i];
        if (q->life <= 0) continue;
        PackedPart k = { (unsigned short)clampf(q->x * 6, 0, 65535), Pack16(q->y, 16), Pack16(q->vx, 32), Pack16(q->vy, 32),
                         (unsigned char)clampf(q->life * 100 + 1, 1, 255), (unsigned char)clampf(q->span * 100 + 1, 1, 255),
                         (unsigned char)clampf(q->size * 4, 0, 255), (unsigned char)q->kind };
        memcpy(p, &i, 2);
        memcpy(p + 2, &k, sizeof k);
        p += 2 + sizeof k;
        count++;
    }
    memcpy(at, &count, 2);
    SnapHead h = { (unsigned)(p - buf), n->ack, n->lead, *mine };
    h.hostIn.flip = h.hostIn.bomb = h.hostIn.home = false;      /* a key press is not something to carry on with */
    memcpy(buf, &h, sizeof h);
    if (Send(n, buf, (int)h.size, true)) n->sfxOwed = 0;
}

static void Unpack(Net *n, Game *g, const unsigned char *p, const SnapHead *h) {
    const unsigned char *end = p - sizeof *h + h->size;
    if (end - p < HEAD_SIZE + (int)sizeof g->bombs + TAIL_SIZE + 4) return;
    memcpy((char *)g + offsetof(Game, pilots), p, HEAD_SIZE);    p += HEAD_SIZE;
    memcpy(g->bombs, p, sizeof g->bombs);                        p += sizeof g->bombs;
    memcpy((char *)g + offsetof(Game, nextPart), p, TAIL_SIZE);  p += TAIL_SIZE;
    if (g->world.level != g->round) world_init(&g->world, g->round);    /* the landscape is not sent: each round's is made the same at both ends */
    unsigned short count, i;
    memset(g->bullets, 0, sizeof g->bullets);
    memcpy(&count, p, 2);
    p += 2;
    for (int k = 0; k < count && end - p >= 4 + (int)sizeof(Bullet); k++, p += 2 + sizeof(Bullet)) {
        memcpy(&i, p, 2);
        if (i < MAX_BULLETS) memcpy(&g->bullets[i], p + 2, sizeof(Bullet));
    }
    memset(g->parts, 0, sizeof g->parts);
    memcpy(&count, p, 2);
    p += 2;
    for (int k = 0; k < count && end - p >= 2 + (int)sizeof(PackedPart); k++, p += 2 + sizeof(PackedPart)) {
        PackedPart q;
        memcpy(&i, p, 2);
        memcpy(&q, p + 2, sizeof q);
        if (i < MAX_PARTS)
            g->parts[i] = (Particle){ q.x / 6.0f, q.y / 16.0f, q.vx / 32.0f, q.vy / 32.0f, q.life / 100.0f, q.span / 100.0f, q.size / 4.0f, q.kind };
    }
    n->ack = h->ack;
    n->hostIn = h->hostIn;
    n->lead = h->lead;
}

/* The guest keeps the newest state and all the sounds asked for. True if one came. */
bool net_recv_state(Net *n, Game *g) {
    unsigned sfx = g->sfx;
    bool any = false;
    SnapHead h;
    while (n->ready && n->inLen >= (int)sizeof h) {
        memcpy(&h, n->in, sizeof h);
        if (h.size < sizeof h || h.size > SNAP_MAX) { Drop(n); break; }
        if (n->inLen < (int)h.size) break;
        Unpack(n, g, n->in + sizeof h, &h);
        Eat(n, (int)h.size);
        sfx |= g->sfx;
        any = true;
    }
    g->sfx = sfx;
    return any;
}

/* The state the guest has is a moment old, and older still by the time the host hears what the
   guest is doing now. So the guest flies the game on itself, as the host will: from a state just
   in, through the frames of its own the host had not flown yet; with nothing new in, through
   the latest frame alone. `fresh` is whether a state came this frame.
   States and controls cross in ones, twos and none, so counting frames alone would have the
   guest's picture lurch a frame back and forth. Instead it is held a steady time ahead of the
   controls sent. The host says how far its clock has run past the guest frames it has flown:
   the usual figure is where the picture is aimed, so that the guest sees its controls take
   hold at once, and that figure less the time still unflown is how far this state is ahead of
   the guest. Each state is flown on to the aim, and one already past it moves the aim out. */
void net_predict(Net *n, Game *g, bool fresh) {
    if (g->state == ST_OVER || n->seq == 0) return;
    unsigned sfx = g->sfx, from = fresh ? n->ack + 1 : n->seq;
    if (n->seq - n->ack > HISTORY / 2) from = n->seq;            /* far behind: no use guessing that far */
    float skip = 0;                     /* time at the start of those frames not to fly; under zero, more to fly after them */
    if (fresh) {
        float unflown = 0;
        for (unsigned s = from; (int)(n->seq - s) >= 0; s++) unflown += clampf(n->past[s % HISTORY].dt, 0, 0.05f);
        float ahead = n->lead - unflown;
        if (!n->aimKnown || fabsf(n->lead - n->usual) > 0.25f) n->aim = n->usual = n->lead;
        n->aimKnown = true;
        n->usual += (n->lead - n->usual) * 0.03f;
        n->aim -= (n->aim - n->usual) * 0.003f;                 /* ease back once the line has settled */
        if (ahead > n->aim) n->aim = ahead;
        skip = unflown - (n->aim - ahead);
    }
    Input ins[MAX_PILOTS] = { n->hostIn, n->past[n->seq % HISTORY].in };
    for (unsigned s = from; (int)(n->seq - s) >= 0; s++) {
        const InputMsg *m = &n->past[s % HISTORY];
        float dt = clampf(m->dt, 0, 0.05f), cut = clampf(skip, 0, dt);
        skip -= cut;
        ins[1] = m->in;
        if (dt > cut) game_update(g, ins, dt - cut);
    }
    ins[1].flip = ins[1].bomb = ins[1].home = false;
    for (; skip < -0.0005f; skip += 0.02f) game_update(g, ins, fminf(-skip, 0.02f));     /* further, on the same controls */
    g->sfx = sfx;                       /* the sounds are the host's to call */
}

void net_close(Net *n) {
    if (!n) return;
    if (n->fd >= 0) close(n->fd);
    if (n->listenFd >= 0) close(n->listenFd);
    if (n->udpFd >= 0) close(n->udpFd);
    free(n);
}

/* This machine's address on the local network, for the host to read out to the other player. */
const char *net_local_ip(void) {
    static char ip[16];
    strcpy(ip, "unknown");
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) return ip;
    for (struct ifaddrs *i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP)) continue;
        inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, ip, sizeof ip);
        break;
    }
    freeifaddrs(list);
    return ip;
}
