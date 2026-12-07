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

/* ---------- several machines on one network ----------
   One player hosts and the others join, up to MAX_PILOTS in all. Guests gather on the host
   until the host starts the game; after that nobody else can come in. The host runs the whole
   game; each guest sends its controls and gets the state of play back, many times a second,
   over a TCP connection of its own. So a guest can find the game without typing an address,
   the host also calls out once a second on UDP to everyone on the local network while it is
   still taking pilots. All ends must be the same build of the game: the first thing each sends
   is a hello that says how big its messages are.

   Two things keep it from lagging. The state is sent packed, a few kilobytes at most and
   usually far less, and never queued behind an older one. And a guest does not wait for the
   host to show it what its own keys did: each time a state arrives it flies the game on from
   there itself, through the controls the host had not yet heard about (net_predict). */

#define GAME_PORT   47800               /* TCP: the game itself */
#define FIND_PORT   47801               /* UDP: hosts announcing themselves */
#define MAGIC       0x36474E57u         /* "WNG6" */
#define BUF_SIZE    (64 * 1024)
#define MAX_FOUND   6
#define MAX_GUESTS  (MAX_PILOTS - 1)
#define HISTORY     64                  /* how many of its own frames a guest can fly again */

static int gamePort = GAME_PORT, findPort = FIND_PORT;
void net_ports(int game, int find) { gamePort = game; findPort = find; }

typedef struct { unsigned magic; int snapSize, inputSize; } Hello;
typedef struct { char ip[16]; double seen; } Found;
typedef struct { unsigned seq; float dt, ping; Input in; } InputMsg;    /* guest to host, once a frame; ping is the delay it has measured */
/* What the host sends. Before the game starts it is this alone, to say who is waiting: which
   pilot the guest is, and how many there are. Once it has, the state follows, and the rest is
   the last of the guest's frames the host has flown, how far the host's clock has run ahead of
   those frames, and what every pilot is holding down. */
typedef struct { unsigned size, ack; float lead; int you, pilots; bool playing; Input held[MAX_PILOTS]; } SnapHead;
typedef struct { unsigned short x; short y, vx, vy; unsigned char life, span, size, kind; } PackedPart;

/* The state is the Game from `pilots` to `camX`. It is sent in three pieces: everything before
   the bullets whole; the bombs and the counters after the particles whole; and of the bullets and
   particles only the live ones, each with its place in the array. */
#define HEAD_SIZE   ((int)(offsetof(Game, bullets) - offsetof(Game, pilots)))
#define TAIL_SIZE   ((int)(offsetof(Game, camX) - offsetof(Game, nextPart)))
#define SNAP_MAX    ((int)(sizeof(SnapHead) + HEAD_SIZE + sizeof(((Game *)0)->bombs) + TAIL_SIZE + 4 \
                           + MAX_BULLETS * (2 + sizeof(Bullet)) + MAX_PARTS * (2 + sizeof(PackedPart))))

/* One connection: a guest's to the host, or one of the host's to a guest. */
typedef struct {
    int  fd;
    bool ready;                         /* the hellos have crossed */
    bool lost;                          /* host: this guest left a game under way, and nobody has been told yet */
    char ip[16];
    unsigned ack;                       /* the last of the guest's frames the host has flown */
    float lead;                         /* the host's clock less the guest frames it has flown */
    float ping;                         /* host: the delay this guest says it sees, in seconds; 0 if not known yet */
    unsigned sfxOwed;                   /* host: sounds made since the last state that went out */
    double told, since;                 /* host: when this guest was last told who is waiting; when it called */
    int  inLen, outLen;
    unsigned char in[BUF_SIZE], out[BUF_SIZE];
} Peer;

struct Net {
    int  listenFd, udpFd;
    bool hosting, started;              /* host: the game is under way, and nobody else can join */
    bool dropped;                       /* guest: was connected, now is not */
    bool connecting, failed;            /* a guest's attempt to join: under way, or given up */
    double lastCall, joinAt;
    Found found[MAX_FOUND];
    unsigned seq;                       /* guest: frames sent */
    float aim, usual;                   /* guest: how far ahead of its own frames it keeps the picture; the usual lead */
    bool  aimKnown;
    int   you, pilots;                  /* guest: which pilot it is, and how many there are, as last told */
    Input held[MAX_PILOTS];             /* guest: everyone's controls as last told */
    InputMsg past[HISTORY];             /* guest: its own recent frames */
    double sent[HISTORY];               /* guest: when each of them went */
    float ping;                         /* guest: there and back to the host, smoothed, in seconds; 0 if not known yet */
    Peer peers[MAX_GUESTS];             /* host: guest i flies pilot i + 1; a guest's one line to the host is peers[0] */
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
    if (!n) return NULL;
    n->listenFd = n->udpFd = -1;
    for (int i = 0; i < MAX_GUESTS; i++) n->peers[i].fd = -1;
    return n;
}

static void Drop(Net *n, Peer *p) {
    if (p->fd >= 0) close(p->fd);
    p->fd = -1;
    if (n->hosting) p->lost = p->ready && n->started;      /* before the start their place is simply free again */
    else n->dropped = p->ready;         /* only a line that was up counts as lost */
    p->ready = false;
    p->inLen = p->outLen = 0;
}

static void Queue(Peer *p, const void *data, int size) {
    if (p->fd < 0 || p->outLen + size > BUF_SIZE) return;
    memcpy(p->out + p->outLen, data, size);
    p->outLen += size;
}

static void Greet(Net *n, Peer *p) {
    int one = 1;
    NonBlocking(p->fd);
    int room = 48 * 1024;               /* a short queue in the system, so a slow line shows up here and stale states get skipped */
    setsockopt(p->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);      /* send small messages at once */
    setsockopt(p->fd, SOL_SOCKET, SO_SNDBUF, &room, sizeof room);
    p->ack = p->sfxOwed = 0;
    p->lead = p->ping = 0;
    p->told = 0;
    p->ready = p->lost = false;
    p->inLen = p->outLen = 0;
    n->seq = 0;
    n->aimKnown = false;
    Hello h = { MAGIC, GAME_SNAP_SIZE, (int)sizeof(InputMsg) };
    Queue(p, &h, sizeof h);
}

/* Move whatever the socket will take: send what is queued, read what has arrived. */
static void Pump(Net *n, Peer *p) {
    if (p->fd < 0) return;
    while (p->outLen > 0) {
        ssize_t k = send(p->fd, p->out, p->outLen, 0);
        if (k > 0) { memmove(p->out, p->out + k, p->outLen - k); p->outLen -= (int)k; }
        else if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
        else { Drop(n, p); return; }
    }
    while (p->inLen < BUF_SIZE) {
        ssize_t k = recv(p->fd, p->in + p->inLen, BUF_SIZE - p->inLen, 0);
        if (k > 0) p->inLen += (int)k;
        else if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
        else { Drop(n, p); return; }    /* closed at the other end, or broken */
    }
    if (!p->ready && p->inLen >= (int)sizeof(Hello)) {
        Hello h;
        memcpy(&h, p->in, sizeof h);
        if (h.magic != MAGIC || h.snapSize != GAME_SNAP_SIZE || h.inputSize != (int)sizeof(InputMsg)) { Drop(n, p); return; }
        p->inLen -= sizeof h;
        memmove(p->in, p->in + sizeof h, p->inLen);
        p->ready = true;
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
    a.sin_port = htons(gamePort);
    n->listenFd = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(n->listenFd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (n->listenFd < 0 || bind(n->listenFd, (struct sockaddr *)&a, sizeof a) < 0 || listen(n->listenFd, MAX_GUESTS) < 0) {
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
    to.sin_port = htons(findPort);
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
    a.sin_port = htons(findPort);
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

/* Start connecting to a host. The line is up once net_ready says so; net_failed says it did not work. */
bool net_join(Net *n, const char *ip) {
    Peer *p = &n->peers[0];
    n->failed = true;
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_port = htons(gamePort);
    if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) return false;
    if (p->fd >= 0) close(p->fd);
    p->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (p->fd < 0) return false;
    p->ready = n->dropped = false;
    p->inLen = p->outLen = 0;
    n->you = n->pilots = 0;
    NonBlocking(p->fd);
    if (connect(p->fd, (struct sockaddr *)&a, sizeof a) < 0 && errno != EINPROGRESS) { Drop(n, p); return false; }
    n->connecting = true;
    n->failed = false;
    n->joinAt = Now();
    return true;
}

/* See how a guest's attempt to join is getting on; it is given three seconds. */
static void Joining(Net *n) {
    Peer *p = &n->peers[0];
    if (n->connecting) {
        struct pollfd q = { p->fd, POLLOUT, 0 };
        int err = 0;
        socklen_t len = sizeof err;
        if (poll(&q, 1, 0) > 0) {
            if (getsockopt(p->fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err != 0) { Drop(n, p); n->failed = true; }
            else Greet(n, p);
            n->connecting = false;
        }
    }
    if (p->fd >= 0 && !p->ready && Now() - n->joinAt > 3) { Drop(n, p); n->connecting = false; n->failed = true; }
    else if (p->fd < 0 && n->joinAt > 0 && !p->ready && !n->dropped) n->failed = true;      /* refused the hello */
}

/* ---------- the host's guests ---------- */
/* Queue a message. A `fresh` one is only worth sending if the last has gone: when the line is
   backed up it is skipped, and the next will be newer anyway. */
static bool Send(Net *n, Peer *p, const void *data, int size, bool fresh) {
    if (!p->ready || (fresh && p->outLen > 0) || p->outLen + size > BUF_SIZE) return false;
    Queue(p, data, size);
    Pump(n, p);
    return true;
}

/* Close the ranks: the guests still here take the first places, in the order they came. */
static int Muster(Net *n) {
    int count = 0;
    for (int i = 0; i < MAX_GUESTS; i++) {
        Peer *p = &n->peers[i];
        if (p->fd < 0) continue;
        if (i != count) { n->peers[count] = *p; p->fd = -1; p->ready = false; }
        count++;
    }
    for (int i = count; i < MAX_GUESTS; i++) n->peers[i].lost = false;
    return count;
}

/* Before the start: take callers while there is room, announce the game, and tell everyone
   waiting which pilot they are and how many have come. */
static void Gather(Net *n) {
    int count = Muster(n);
    if (count < MAX_GUESTS && n->listenFd >= 0) {
        struct sockaddr_in from;
        socklen_t len = sizeof from;
        Peer *p = &n->peers[count];
        p->fd = accept(n->listenFd, (struct sockaddr *)&from, &len);
        if (p->fd >= 0) {
            inet_ntop(AF_INET, &from.sin_addr, p->ip, sizeof p->ip);
            Greet(n, p);
            p->since = Now();
            count++;
        }
    }
    if (count < MAX_GUESTS && n->udpFd >= 0 && Now() - n->lastCall > 1) { n->lastCall = Now(); CallOut(n); }
    for (int i = 0; i < count; i++) {
        Peer *p = &n->peers[i];
        if (!p->ready && Now() - p->since > 3) Drop(n, p);       /* a caller with nothing to say */
        if (!p->ready || Now() - p->told < 0.2) continue;
        SnapHead h = { 0 };
        h.size = sizeof h;
        h.you = i + 1;
        h.pilots = count + 1;
        if (Send(n, p, &h, sizeof h, true)) p->told = Now();
    }
}

/* How many guests are in and talking. */
int net_guests(const Net *n) {
    int count = 0;
    for (int i = 0; i < MAX_GUESTS; i++) count += n->hosting && n->peers[i].ready;
    return count;
}

/* Their addresses, in pilot order, for the host's screen. */
int net_guest_ips(const Net *n, char ips[][16], int max) {
    int count = 0;
    for (int i = 0; i < MAX_GUESTS && count < max; i++)
        if (n->hosting && n->peers[i].ready) strcpy(ips[count++], n->peers[i].ip);
    return count;
}

/* The host starts the game, or starts it again: the door shuts, the guests still here close
   ranks, and from now on guest i flies pilot i + 1. Says how many pilots that makes. */
int net_start(Net *n) {
    if (n->listenFd >= 0) close(n->listenFd);
    n->listenFd = -1;
    n->started = false;                 /* so that anyone going now just leaves a free place */
    for (int i = 0; i < MAX_GUESTS; i++) {
        Peer *p = &n->peers[i];
        if (p->fd >= 0 && !p->ready) Drop(n, p);                 /* still on the doorstep */
        if (p->fd >= 0) Pump(n, p);
    }
    int count = Muster(n);
    n->started = true;
    return count + 1;
}

/* A guest has left the game under way: which pilot that was, each told once; 0 when there is no more news. */
int net_lost(Net *n) {
    for (int i = 0; i < MAX_GUESTS; i++)
        if (n->peers[i].lost) { n->peers[i].lost = false; return i + 1; }
    return 0;
}

/* ---------- both ends ---------- */
/* Once a frame: take callers, announce the game, look for hosts, and move the data. */
void net_poll(Net *n) {
    if (n->hosting) {
        if (!n->started) Gather(n);
        for (int i = 0; i < MAX_GUESTS; i++) Pump(n, &n->peers[i]);
    } else {
        Peer *p = &n->peers[0];
        if (n->udpFd >= 0 && p->fd < 0) Listen(n);
        if (!p->ready) Joining(n);
        if (!n->connecting) Pump(n, p);
    }
}

bool net_ready(const Net *n) { return !n->hosting && n->peers[0].ready; }
bool net_failed(const Net *n) { return n->failed; }
bool net_joining(const Net *n) { return !n->hosting && n->peers[0].fd >= 0 && !n->peers[0].ready; }
bool net_dropped(const Net *n) { return n->dropped; }
int  net_me(const Net *n) { return n->you; }
int  net_pilots(const Net *n) { return n->pilots; }

/* The delay on the line in milliseconds, or -1 if it is not known yet: for a guest the time its
   controls take to reach the host and show in the state that comes back, and for the host the
   worst that any guest reports. */
int net_ping(const Net *n) {
    float worst = n->hosting ? 0 : n->ping;
    for (int i = 0; n->hosting && i < MAX_GUESTS; i++)
        if (n->peers[i].ready && n->peers[i].ping > worst) worst = n->peers[i].ping;
    return worst > 0 ? (int)(worst * 1000 + 0.5f) : -1;
}

static void Eat(Peer *p, int size) {
    p->inLen -= size;
    memmove(p->in, p->in + size, p->inLen);
}

/* ---------- the guests' controls ---------- */
/* A guest's side of a frame: send the controls, and remember them to fly again later. */
void net_send_input(Net *n, const Input *in, float dt) {
    InputMsg m = { ++n->seq, dt, n->ping, *in };
    n->past[m.seq % HISTORY] = m;
    n->sent[m.seq % HISTORY] = Now();
    Send(n, &n->peers[0], &m, sizeof m, false);
}

/* The host's side of a frame of `dt` seconds: every guest's controls, each into its pilot's
   place in `ins`. Held keys take their latest value; keys that act once when pressed are kept
   if any message since last time had them. Someone who has gone holds nothing. */
void net_recv_input(Net *n, Input ins[MAX_PILOTS], float dt) {
    for (int i = 0; i < MAX_GUESTS; i++) {
        Peer *p = &n->peers[i];
        Input *in = &ins[i + 1];
        InputMsg got;
        if (!p->ready) { *in = (Input){ 0 }; continue; }
        in->flip = in->bomb = false;
        p->lead += dt;
        while (p->inLen >= (int)sizeof got) {
            memcpy(&got, p->in, sizeof got);
            Eat(p, sizeof got);
            got.in.flip |= in->flip;
            got.in.bomb |= in->bomb;
            *in = got.in;
            p->ack = got.seq;
            p->ping = got.ping;
            p->lead -= clampf(got.dt, 0, 0.05f);
        }
        if (fabsf(p->lead) > 1) p->lead = 0;                     /* one side stood still for a while */
    }
}

/* ---------- the state of play, host to guests ---------- */
static short Pack16(float v, float scale) { return (short)clampf(v * scale, -32767, 32767); }

/* `ins` is what every pilot is doing, for the guests to carry on with. The state is packed
   once and goes to each guest under a heading of its own. */
void net_send_state(Net *n, const Game *g, const Input ins[MAX_PILOTS]) {
    static unsigned char buf[SNAP_MAX];
    bool anyone = false;
    for (int i = 0; i < MAX_GUESTS; i++) {
        n->peers[i].sfxOwed |= g->sfx;
        if (n->peers[i].ready && n->peers[i].outLen == 0) anyone = true;
    }
    if (!n->started || !anyone) return;                         /* not worth packing: it would be skipped */
    unsigned char *p = buf + sizeof(SnapHead);
    memcpy(p, (const char *)g + offsetof(Game, pilots), HEAD_SIZE);     p += HEAD_SIZE;
    memcpy(p, g->bombs, sizeof g->bombs);                               p += sizeof g->bombs;
    memcpy(p, (const char *)g + offsetof(Game, nextPart), TAIL_SIZE);
    unsigned char *sfxAt = p + offsetof(Game, sfx) - offsetof(Game, nextPart);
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
    SnapHead h = { 0 };
    h.size = (unsigned)(p - buf);
    h.pilots = g->numPilots;
    h.playing = true;
    for (int i = 0; i < MAX_PILOTS; i++) {
        h.held[i] = ins[i];
        h.held[i].flip = h.held[i].bomb = false;       /* a key press is not something to carry on with */
    }
    for (int i = 0; i < MAX_GUESTS; i++) {
        Peer *to = &n->peers[i];
        if (!to->ready || to->outLen > 0) continue;
        h.ack = to->ack;
        h.lead = to->lead;
        h.you = i + 1;
        memcpy(buf, &h, sizeof h);
        memcpy(sfxAt, &to->sfxOwed, sizeof to->sfxOwed);
        if (Send(n, to, buf, (int)h.size, true)) to->sfxOwed = 0;
    }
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
    if (h->ack != n->peers[0].ack && n->seq - h->ack < HISTORY) {       /* a frame of ours has been there and back */
        float took = (float)(Now() - n->sent[h->ack % HISTORY]);
        n->ping = n->ping > 0 ? n->ping + (took - n->ping) * 0.1f : took;
    }
    n->peers[0].ack = h->ack;
    n->peers[0].lead = h->lead;
    memcpy(n->held, h->held, sizeof n->held);
}

/* A guest takes what the host has sent. While it waits for the start that is only word of who
   is there; once the game is on it keeps the newest state and all the sounds asked for. True if
   a state came. */
bool net_recv_state(Net *n, Game *g) {
    Peer *p = &n->peers[0];
    unsigned sfx = g->sfx;
    bool any = false;
    SnapHead h;
    while (p->ready && p->inLen >= (int)sizeof h) {
        memcpy(&h, p->in, sizeof h);
        if (h.size < sizeof h || h.size > SNAP_MAX || h.you < 1 || h.you >= MAX_PILOTS) { Drop(n, p); break; }
        if (p->inLen < (int)h.size) break;
        n->you = h.you;
        n->pilots = h.pilots;
        if (h.playing) {
            Unpack(n, g, p->in + sizeof h, &h);
            sfx |= g->sfx;
            any = true;
        }
        Eat(p, (int)h.size);
    }
    g->sfx = sfx;
    return any;
}

/* The state the guest has is a moment old, and older still by the time the host hears what the
   guest is doing now. So the guest flies the game on itself, as the host will: from a state just
   in, through the frames of its own the host had not flown yet; with nothing new in, through
   the latest frame alone. `fresh` is whether a state came this frame. The other pilots are
   taken to go on holding what they held.
   States and controls cross in ones, twos and none, so counting frames alone would have the
   guest's picture lurch a frame back and forth. Instead it is held a steady time ahead of the
   controls sent. The host says how far its clock has run past the guest frames it has flown:
   the usual figure is where the picture is aimed, so that the guest sees its controls take
   hold at once, and that figure less the time still unflown is how far this state is ahead of
   the guest. Each state is flown on to the aim, and one already past it moves the aim out. */
void net_predict(Net *n, Game *g, bool fresh) {
    if (g->state == ST_OVER || n->seq == 0 || n->you < 1) return;
    unsigned ack = n->peers[0].ack;
    float lead = n->peers[0].lead;
    unsigned sfx = g->sfx, from = fresh ? ack + 1 : n->seq;
    if (n->seq - ack > HISTORY / 2) from = n->seq;               /* far behind: no use guessing that far */
    float skip = 0;                     /* time at the start of those frames not to fly; under zero, more to fly after them */
    if (fresh) {
        float unflown = 0;
        for (unsigned s = from; (int)(n->seq - s) >= 0; s++) unflown += clampf(n->past[s % HISTORY].dt, 0, 0.05f);
        float ahead = lead - unflown;
        if (!n->aimKnown || fabsf(lead - n->usual) > 0.25f) n->aim = n->usual = lead;
        n->aimKnown = true;
        n->usual += (lead - n->usual) * 0.03f;
        n->aim -= (n->aim - n->usual) * 0.003f;                 /* ease back once the line has settled */
        if (ahead > n->aim) n->aim = ahead;
        skip = unflown - (n->aim - ahead);
    }
    Input ins[MAX_PILOTS];
    memcpy(ins, n->held, sizeof ins);
    Input *mine = &ins[n->you];
    *mine = n->past[n->seq % HISTORY].in;
    for (unsigned s = from; (int)(n->seq - s) >= 0; s++) {
        const InputMsg *m = &n->past[s % HISTORY];
        float dt = clampf(m->dt, 0, 0.05f), cut = clampf(skip, 0, dt);
        skip -= cut;
        *mine = m->in;
        if (dt > cut) game_update(g, ins, dt - cut);
    }
    mine->flip = mine->bomb = false;
    for (; skip < -0.0005f; skip += 0.02f) game_update(g, ins, fminf(-skip, 0.02f));     /* further, on the same controls */
    g->sfx = sfx;                       /* the sounds are the host's to call */
}

void net_close(Net *n) {
    if (!n) return;
    for (int i = 0; i < MAX_GUESTS; i++) if (n->peers[i].fd >= 0) close(n->peers[i].fd);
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
