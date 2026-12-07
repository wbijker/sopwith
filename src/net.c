#define _DEFAULT_SOURCE                 /* the socket calls, under -std=c99 on Linux */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN             /* keep Windows' own Rectangle, CloseWindow and so on out of raylib's way */
#define NOGDI
#define NOUSER
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#endif
#include "game.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---------- several machines on one network ----------
   One player hosts and the others join, up to MAX_PILOTS in all. Guests gather on the host
   until the host starts the game; after that nobody else can come in. The host runs the whole
   game; each guest sends its controls and gets the state of play back, many times a second.
   So a guest can find the game without typing an address, the host also calls out once a second
   to everyone on the local network while it is still taking pilots. All ends must be the same
   build of the game: the first thing each sends is a hello that says how big its messages are.

   There are two lines to each guest. A TCP connection carries the hello and the word of who is
   waiting, and shows at once when someone leaves. The game itself goes in UDP packets, one each
   way a frame: a packet that goes astray is simply made up for by the next, where on TCP
   everything behind it would wait for it to be sent again, and the game would stutter.

   Three things keep it quick. The packets are small, a few hundred bytes as a rule: of the state
   only what has changed since a state the guest is known to have, of the smoke and sparks only
   those made since then (each end moves them on by itself), and the shots squeezed into a few
   bytes each. Every packet of controls repeats the last few frames', so a lost one costs
   nothing. And a guest does not wait for the host to show it what its own keys did: each time a
   state arrives it flies the game on from there itself, through the controls the host had not
   yet heard about (net_predict). */

#define GAME_PORT   47800               /* TCP for the gathering, UDP for the game itself */
#define FIND_PORT   47801               /* UDP: hosts announcing themselves */
#define MAGIC       0x37474E57u         /* "WNG7" */
#define BUF_SIZE    2048                /* the TCP line carries only a few small messages */
#define MAX_FOUND   6
#define MAX_GUESTS  (MAX_PILOTS - 1)
#define HISTORY     64                  /* how many of its own frames a guest can fly again */
#define REPEAT      8                   /* how many frames of controls go in each packet */
#define RING        32                  /* how many past states are kept to send changes against */
#define SILENCE     10.0                /* seconds without a packet before the other end is given up for gone */

static int gamePort = GAME_PORT, findPort = FIND_PORT;
void net_ports(int game, int find) { gamePort = game; findPort = find; }

typedef struct { unsigned magic; int snapSize, inputSize; } Hello;
typedef struct { char ip[16]; double seen; } Found;
typedef struct { unsigned seq; float dt; Input in; } InputMsg;      /* one frame of a guest's controls */
/* What the host says on the TCP line while the guests gather: which pilot this guest is, how
   many there are, and the number it must put on its packets so the host knows them for its own. */
typedef struct { int you, pilots; unsigned key; } Lobby;
typedef struct { unsigned short x; short y, vx, vy; unsigned char life, span, size, kind; } PackedPart;
typedef struct { unsigned short x; short y, vx, vy; unsigned char flags; signed char owner; } PackedShot;

/* The state is the Game from `pilots` to `camX`. The bullets and particles in the middle of it
   go separately; the rest, FIXED bytes, is sent as its changes from an earlier state. */
#define HEAD_SIZE   ((int)(offsetof(Game, bullets) - offsetof(Game, pilots)))
#define BOMBS_SIZE  ((int)sizeof(((Game *)0)->bombs))
#define TAIL_SIZE   ((int)(offsetof(Game, camX) - offsetof(Game, nextPart)))
#define FIXED       (HEAD_SIZE + BOMBS_SIZE + TAIL_SIZE)
#define SFX_AT      (HEAD_SIZE + BOMBS_SIZE + (int)(offsetof(Game, sfx) - offsetof(Game, nextPart)))
#define WIRE_INPUT  7                   /* dt, pitch, throttle, keys */
#define UP_MAX      (19 + REPEAT * WIRE_INPUT)
#define DOWN_MAX    (64 + 3 * MAX_PILOTS + 2 * FIXED + MAX_BULLETS * (1 + (int)sizeof(PackedShot)) + MAX_PARTS * (2 + (int)sizeof(PackedPart)))

/* One guest as the host sees it; a guest's own line to the host is the first of these. */
typedef struct {
    int  fd;                            /* the TCP line */
    bool ready;                         /* the hellos have crossed */
    bool lost;                          /* host: this guest left a game under way, and nobody has been told yet */
    char ip[16];
    unsigned key;                       /* host: the number this guest's packets carry */
    struct sockaddr_in addr;            /* host: where its packets come from, and so where the states go */
    bool hasAddr;
    unsigned ack;                       /* the last of the guest's frames the host has flown */
    float lead;                         /* the host's clock less the guest frames it has flown */
    float flown;                        /* host: guest time in the frames that have come since the last look */
    Input cur;                          /* host: the guest's controls as last heard */
    bool flipOwed, bombOwed;            /* host: keys pressed since the last look */
    unsigned have;                      /* host: the newest state the guest says it has */
    float ping;                         /* host: the delay this guest says it sees, in seconds; 0 if not known yet */
    double told, since, heard;          /* host: when it was last told who is waiting; when it called; when its last packet came */
    int  inLen, outLen;
    unsigned char in[BUF_SIZE], out[BUF_SIZE];
} Peer;

struct Net {
    int  listenFd, udpFd;               /* host: udpFd is where the guests' packets come in; guest: where hosts are heard calling */
    int  gameFd;                        /* guest: its packets to and from the host */
    bool hosting, started;              /* host: the game is under way, and nobody else can join */
    bool dropped;                       /* guest: was connected, now is not */
    bool connecting, failed;            /* a guest's attempt to join: under way, or given up */
    double lastCall, joinAt;
    Found found[MAX_FOUND];
    unsigned long sent;                 /* bytes of game packets sent */

    /* the host's record of the states it has sent */
    unsigned stateSeq;                  /* how many */
    unsigned char fixed[RING][FIXED];   /* the last RING of them, each in the place its number gives */
    unsigned fixedSeq[RING];
    unsigned madeAt[RING];              /* how many particles had been made by then */
    unsigned char sfxOf[RING];          /* the sounds that frame asked for */
    unsigned made;
    int  lastNext;

    /* a guest's side */
    unsigned seq;                       /* frames of controls sent */
    unsigned key;
    double lastUp, lastState;           /* when it last sent a packet; when a state last came */
    bool  playing;                      /* a state has come: the game is on */
    unsigned have;                      /* the newest state it has */
    unsigned char got[RING][FIXED];     /* the states it has had, for the next to be told as changes from */
    unsigned gotSeq[RING];
    Particle auth[MAX_PARTS];           /* the particles as the host has them, moved on here between states */
    float authTime;
    float aim, usual;                   /* how far ahead of its own frames it keeps the picture; the usual lead */
    bool  aimKnown;
    int   you, pilots;                  /* which pilot it is, and how many there are, as last told */
    Input held[MAX_PILOTS];             /* everyone's controls as last told */
    InputMsg past[HISTORY];             /* its own recent frames */
    double sentAt[HISTORY];             /* when each of them went */
    float ping;                         /* there and back to the host, smoothed, in seconds; 0 if not known yet */

    Peer peers[MAX_GUESTS];             /* host: guest i flies pilot i + 1; a guest's one line to the host is peers[0] */
};

/* ---------- what differs between Windows and the rest ---------- */
#ifdef _WIN32
static double Now(void) {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
static void NonBlocking(int fd) { u_long on = 1; ioctlsocket(fd, FIONBIO, &on); }
static void Shut(int fd) { closesocket(fd); }
static bool Again(void) { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINTR; }
static bool Underway(void) { return WSAGetLastError() == WSAEWOULDBLOCK; }
static bool Writable(int fd) { WSAPOLLFD q = { fd, POLLOUT, 0 }; return WSAPoll(&q, 1, 0) > 0; }
static void Startup(void) { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); }

/* Every network this machine is on: its own address there and the one that reaches everybody. */
static int Networks(struct in_addr own[], struct in_addr all[], int max) {
    INTERFACE_INFO info[16];
    DWORD size = 0;
    int count = 0;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) return 0;
    if (WSAIoctl(s, SIO_GET_INTERFACE_LIST, NULL, 0, info, sizeof info, &size, NULL, NULL) != 0) size = 0;
    closesocket(s);
    for (int i = 0; i < (int)(size / sizeof info[0]) && count < max; i++) {
        unsigned long ip = info[i].iiAddress.AddressIn.sin_addr.s_addr, mask = info[i].iiNetmask.AddressIn.sin_addr.s_addr;
        if (!(info[i].iiFlags & IFF_UP) || (info[i].iiFlags & IFF_LOOPBACK) || ip == 0) continue;
        own[count].s_addr = ip;
        all[count++].s_addr = ip | ~mask;
    }
    return count;
}
#else
static double Now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
static void NonBlocking(int fd) { fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK); }
static void Shut(int fd) { close(fd); }
static bool Again(void) { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
static bool Underway(void) { return errno == EINPROGRESS; }
static bool Writable(int fd) { struct pollfd q = { fd, POLLOUT, 0 }; return poll(&q, 1, 0) > 0; }
static void Startup(void) { signal(SIGPIPE, SIG_IGN); }         /* a vanished peer must not kill the game */

static int Networks(struct in_addr own[], struct in_addr all[], int max) {
    struct ifaddrs *list = NULL;
    int count = 0;
    if (getifaddrs(&list) != 0) return 0;
    for (struct ifaddrs *i = list; i && count < max; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP)) continue;
        if (!(i->ifa_flags & IFF_BROADCAST) || !i->ifa_broadaddr) continue;
        own[count] = ((struct sockaddr_in *)i->ifa_addr)->sin_addr;
        all[count++] = ((struct sockaddr_in *)i->ifa_broadaddr)->sin_addr;
    }
    freeifaddrs(list);
    return count;
}
#endif

static void Option(int fd, int level, int name) {
    int one = 1;
    setsockopt(fd, level, name, (const char *)&one, sizeof one);
}

static Net *NewNet(void) {
    Startup();
    Net *n = calloc(1, sizeof *n);
    if (!n) return NULL;
    n->listenFd = n->udpFd = n->gameFd = -1;
    for (int i = 0; i < MAX_GUESTS; i++) n->peers[i].fd = -1;
    return n;
}

static void Drop(Net *n, Peer *p) {
    if (p->fd >= 0) Shut(p->fd);
    p->fd = -1;
    if (n->hosting) p->lost = p->ready && n->started;      /* before the start their place is simply free again */
    else {
        n->dropped = p->ready;          /* only a line that was up counts as lost */
        if (n->gameFd >= 0) Shut(n->gameFd);
        n->gameFd = -1;
    }
    p->ready = p->hasAddr = false;
    p->inLen = p->outLen = 0;
}

static void Queue(Peer *p, const void *data, int size) {
    if (p->fd < 0 || p->outLen + size > BUF_SIZE) return;
    memcpy(p->out + p->outLen, data, size);
    p->outLen += size;
}

static void Greet(Net *n, Peer *p) {
    NonBlocking(p->fd);
    Option(p->fd, IPPROTO_TCP, TCP_NODELAY);            /* send small messages at once */
    p->ack = p->have = 0;
    p->lead = p->ping = p->flown = 0;
    p->cur = (Input){ 0 };
    p->flipOwed = p->bombOwed = false;
    p->told = 0;
    p->heard = Now();
    p->ready = p->lost = p->hasAddr = false;
    p->inLen = p->outLen = 0;
    if (!n->hosting) {
        n->seq = n->have = n->key = 0;
        n->ping = 0;
        n->aimKnown = n->playing = false;
        memset(n->gotSeq, 0, sizeof n->gotSeq);
        memset(n->auth, 0, sizeof n->auth);
    }
    Hello h = { MAGIC, GAME_SNAP_SIZE, (int)sizeof(InputMsg) };
    Queue(p, &h, sizeof h);
}

/* Move whatever the TCP line will take: send what is queued, read what has arrived. */
static void Pump(Net *n, Peer *p) {
    if (p->fd < 0) return;
    while (p->outLen > 0) {
        int k = (int)send(p->fd, (const char *)p->out, p->outLen, 0);
        if (k > 0) { memmove(p->out, p->out + k, p->outLen - k); p->outLen -= k; }
        else if (k < 0 && Again()) break;
        else { Drop(n, p); return; }
    }
    while (p->inLen < BUF_SIZE) {
        int k = (int)recv(p->fd, (char *)p->in + p->inLen, BUF_SIZE - p->inLen, 0);
        if (k > 0) p->inLen += k;
        else if (k < 0 && Again()) break;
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

/* Packets are put together and taken apart a field at a time. */
static void Put(unsigned char **p, const void *v, int size) { memcpy(*p, v, size); *p += size; }
static bool Take(const unsigned char **p, const unsigned char *end, void *v, int size) {
    if (end - *p < size) return false;
    memcpy(v, *p, size);
    *p += size;
    return true;
}

/* ---------- hosting ---------- */
Net *net_host(void) {
    Net *n = NewNet();
    if (!n) return NULL;
    n->hosting = true;
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(gamePort);
    n->listenFd = (int)socket(AF_INET, SOCK_STREAM, 0);
    n->udpFd = (int)socket(AF_INET, SOCK_DGRAM, 0);
    if (n->listenFd >= 0) Option(n->listenFd, SOL_SOCKET, SO_REUSEADDR);
    if (n->listenFd < 0 || n->udpFd < 0 || bind(n->listenFd, (struct sockaddr *)&a, sizeof a) < 0 || listen(n->listenFd, MAX_GUESTS) < 0
        || bind(n->udpFd, (struct sockaddr *)&a, sizeof a) < 0) {
        net_close(n);
        return NULL;
    }
    NonBlocking(n->listenFd);
    NonBlocking(n->udpFd);
    Option(n->udpFd, SOL_SOCKET, SO_BROADCAST);
    return n;
}

/* Call out on every network this machine is on, and on the machine itself. */
static void CallOut(Net *n) {
    unsigned magic = MAGIC;
    struct in_addr own[8], all[8];
    int count = Networks(own, all, 8);
    struct sockaddr_in to = { 0 };
    to.sin_family = AF_INET;
    to.sin_port = htons(findPort);
    for (int i = -1; i < count; i++) {
        if (i < 0) to.sin_addr.s_addr = htonl(INADDR_LOOPBACK); else to.sin_addr = all[i];
        sendto(n->udpFd, (const char *)&magic, sizeof magic, 0, (struct sockaddr *)&to, sizeof to);
    }
}

/* ---------- joining ---------- */
Net *net_guest(void) {
    Net *n = NewNet();
    if (!n) return NULL;
    struct sockaddr_in a = { 0 };
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(findPort);
    n->udpFd = (int)socket(AF_INET, SOCK_DGRAM, 0);
    if (n->udpFd >= 0) {
        Option(n->udpFd, SOL_SOCKET, SO_REUSEADDR);
#ifdef SO_REUSEPORT
        Option(n->udpFd, SOL_SOCKET, SO_REUSEPORT);
#endif
        if (bind(n->udpFd, (struct sockaddr *)&a, sizeof a) == 0) NonBlocking(n->udpFd);
        else { Shut(n->udpFd); n->udpFd = -1; }                 /* no listening for hosts; typing an address still works */
    }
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
        if (recvfrom(n->udpFd, (char *)&magic, sizeof magic, 0, (struct sockaddr *)&from, &len) != sizeof magic) break;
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
    if (p->fd >= 0) Shut(p->fd);
    if (n->gameFd >= 0) Shut(n->gameFd);
    p->fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    n->gameFd = (int)socket(AF_INET, SOCK_DGRAM, 0);
    p->ready = n->dropped = false;
    if (p->fd < 0 || n->gameFd < 0) { Drop(n, p); return false; }
    p->inLen = p->outLen = 0;
    n->you = n->pilots = 0;
    NonBlocking(p->fd);
    NonBlocking(n->gameFd);
    connect(n->gameFd, (struct sockaddr *)&a, sizeof a);        /* only says where its packets go */
    if (connect(p->fd, (struct sockaddr *)&a, sizeof a) < 0 && !Underway()) { Drop(n, p); return false; }
    n->connecting = true;
    n->failed = false;
    n->joinAt = Now();
    return true;
}

/* See how a guest's attempt to join is getting on; it is given three seconds. */
static void Joining(Net *n) {
    Peer *p = &n->peers[0];
    if (n->connecting && Writable(p->fd)) {
        int err = 0;
        socklen_t len = sizeof err;
        if (getsockopt(p->fd, SOL_SOCKET, SO_ERROR, (char *)&err, &len) < 0 || err != 0) { Drop(n, p); n->failed = true; }
        else Greet(n, p);
        n->connecting = false;
    }
    if (p->fd >= 0 && !p->ready && Now() - n->joinAt > 3) { Drop(n, p); n->connecting = false; n->failed = true; }
    else if (p->fd < 0 && n->joinAt > 0 && !p->ready && !n->dropped) n->failed = true;      /* refused the hello */
}

/* ---------- the host's guests ---------- */
/* Close the ranks: the guests still here take the first places, in the order they came. */
static int Muster(Net *n) {
    int count = 0;
    for (int i = 0; i < MAX_GUESTS; i++) {
        Peer *p = &n->peers[i];
        if (p->fd < 0) continue;
        if (i != count) { n->peers[count] = *p; p->fd = -1; p->ready = p->hasAddr = false; }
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
        p->fd = (int)accept(n->listenFd, (struct sockaddr *)&from, &len);
        if (p->fd >= 0) {
            inet_ntop(AF_INET, &from.sin_addr, p->ip, sizeof p->ip);
            Greet(n, p);
            p->since = Now();
            p->key = (unsigned)(Now() * 1e6) * 2654435761u + (unsigned)rand() + (unsigned)count;
            if (p->key == 0) p->key = 1;
            count++;
        }
    }
    if (count < MAX_GUESTS && Now() - n->lastCall > 1) { n->lastCall = Now(); CallOut(n); }
    for (int i = 0; i < count; i++) {
        Peer *p = &n->peers[i];
        if (!p->ready && Now() - p->since > 3) Drop(n, p);       /* a caller with nothing to say */
        if (!p->ready || Now() - p->told < 0.2 || p->outLen > 0) continue;
        Lobby m = { i + 1, count + 1, p->key };
        Queue(p, &m, sizeof m);
        p->told = Now();
    }
}

/* The guests' packets: each says which state the guest has, how long its controls take to come
   back, and the last few frames of its controls, newest first. Frames already flown are passed
   over; ones that never came are allowed for in the time. */
static void HearGuests(Net *n) {
    unsigned char buf[UP_MAX + 16];
    for (;;) {
        struct sockaddr_in from;
        socklen_t len = sizeof from;
        int size = (int)recvfrom(n->udpFd, (char *)buf, sizeof buf, 0, (struct sockaddr *)&from, &len);
        if (size < 0) { if (Again()) break; continue; }         /* an error here is only word that some packet of ours found nobody */
        const unsigned char *at = buf, *end = buf + size;
        unsigned magic, key, seq, have;
        unsigned short ping;
        unsigned char count;
        if (!Take(&at, end, &magic, 4) || magic != MAGIC || !Take(&at, end, &key, 4) || !Take(&at, end, &seq, 4) || !Take(&at, end, &have, 4)
            || !Take(&at, end, &ping, 2) || !Take(&at, end, &count, 1) || count > REPEAT || end - at < count * WIRE_INPUT) continue;
        Peer *p = NULL;
        for (int i = 0; i < MAX_GUESTS; i++) if (n->peers[i].ready && n->peers[i].key == key) p = &n->peers[i];
        if (!p) continue;
        p->addr = from;
        p->hasAddr = true;
        p->heard = Now();
        if ((int)(seq - p->ack) < 0) continue;                  /* an old packet, overtaken on the way */
        if ((int)(have - p->have) > 0) p->have = have;
        p->ping = ping / 1000.0f;
        for (int j = count - 1; j >= 0; j--) {                  /* oldest first */
            const unsigned char *w = at + j * WIRE_INPUT;
            unsigned s = seq - (unsigned)j;
            int gap = (int)(s - p->ack);
            if (gap <= 0) continue;
            float dt;
            memcpy(&dt, w, 4);
            dt = clampf(dt, 0, 0.05f);
            p->cur.pitch = (signed char)w[4] / 127.0f;
            p->cur.throttle = (signed char)w[5] / 127.0f;
            p->cur.fire = (w[6] & 4) != 0;
            p->flipOwed |= (w[6] & 1) != 0;
            p->bombOwed |= (w[6] & 2) != 0;
            p->flown += dt * (gap > REPEAT ? REPEAT : gap);
            p->ack = s;
        }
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
    if (n->listenFd >= 0) Shut(n->listenFd);
    n->listenFd = -1;
    n->started = false;                 /* so that anyone going now just leaves a free place */
    for (int i = 0; i < MAX_GUESTS; i++) {
        Peer *p = &n->peers[i];
        if (p->fd >= 0 && !p->ready) Drop(n, p);                 /* still on the doorstep */
        if (p->fd >= 0) Pump(n, p);
        p->heard = Now();
        p->flown = 0;
    }
    int count = Muster(n);
    for (int i = 0; i < count; i++) {   /* a last word on who is who, in case anyone has yet to hear */
        Lobby m = { i + 1, count + 1, n->peers[i].key };
        Queue(&n->peers[i], &m, sizeof m);
        Pump(n, &n->peers[i]);
    }
    n->started = true;
    return count + 1;
}

/* A guest has left the game under way: which pilot that was, each told once; 0 when there is no more news. */
int net_lost(Net *n) {
    for (int i = 0; i < MAX_GUESTS; i++)
        if (n->peers[i].lost) { n->peers[i].lost = false; return i + 1; }
    return 0;
}

/* ---------- the guests' controls ---------- */
static signed char Stick(float v) { return (signed char)(clampf(v, -1, 1) * 127); }

/* A guest's packet to the host. Before the game starts it carries no controls, and only shows
   the host where to send the states. */
static void SendUp(Net *n) {
    if (n->gameFd < 0 || !n->key) return;
    unsigned char buf[UP_MAX], *p = buf;
    unsigned magic = MAGIC;
    unsigned short ping = (unsigned short)clampf(n->ping * 1000 + 0.5f, 0, 65535);
    unsigned char count = (unsigned char)(n->seq < REPEAT ? n->seq : REPEAT);
    Put(&p, &magic, 4);
    Put(&p, &n->key, 4);
    Put(&p, &n->seq, 4);
    Put(&p, &n->have, 4);
    Put(&p, &ping, 2);
    Put(&p, &count, 1);
    for (unsigned j = 0; j < count; j++) {
        const InputMsg *m = &n->past[(n->seq - j) % HISTORY];
        signed char stick[2] = { Stick(m->in.pitch), Stick(m->in.throttle) };
        unsigned char keys = (unsigned char)((m->in.flip ? 1 : 0) | (m->in.bomb ? 2 : 0) | (m->in.fire ? 4 : 0));
        Put(&p, &m->dt, 4);
        Put(&p, stick, 2);
        Put(&p, &keys, 1);
    }
    send(n->gameFd, (const char *)buf, (int)(p - buf), 0);
    n->sent += (unsigned long)(p - buf);
    n->lastUp = Now();
}

/* A guest's side of a frame: send the controls, and remember them to fly again later. */
void net_send_input(Net *n, const Input *in, float dt) {
    InputMsg m = { ++n->seq, dt, *in };
    m.in.pitch = Stick(in->pitch) / 127.0f;             /* as the host will have them */
    m.in.throttle = Stick(in->throttle) / 127.0f;
    n->past[m.seq % HISTORY] = m;
    n->sentAt[m.seq % HISTORY] = Now();
    SendUp(n);
}

/* The host's side of a frame of `dt` seconds: every guest's controls, each into its pilot's
   place in `ins`. Held keys take their latest value; keys that act once when pressed are kept
   if any frame since last time had them. Someone who has gone holds nothing. */
void net_recv_input(Net *n, Input ins[MAX_PILOTS], float dt) {
    for (int i = 0; i < MAX_GUESTS; i++) {
        Peer *p = &n->peers[i];
        if (!p->ready) { ins[i + 1] = (Input){ 0 }; continue; }
        ins[i + 1] = p->cur;
        ins[i + 1].flip = p->flipOwed;
        ins[i + 1].bomb = p->bombOwed;
        p->flipOwed = p->bombOwed = false;
        p->lead += dt - p->flown;
        p->flown = 0;
        if (fabsf(p->lead) > 1) p->lead = 0;                     /* one side stood still for a while */
    }
}

/* ---------- both ends ---------- */
/* Once a frame: take callers, announce the game, look for hosts, and move the data. */
void net_poll(Net *n) {
    if (n->hosting) {
        if (!n->started) Gather(n);
        HearGuests(n);
        for (int i = 0; i < MAX_GUESTS; i++) {
            Peer *p = &n->peers[i];
            Pump(n, p);
            if (n->started && p->ready && Now() - p->heard > SILENCE) Drop(n, p);
        }
    } else {
        Peer *p = &n->peers[0];
        if (n->udpFd >= 0 && p->fd < 0) Listen(n);
        if (!p->ready) Joining(n);
        if (!n->connecting) Pump(n, p);
        Lobby m;
        while (p->ready && p->inLen >= (int)sizeof m) {
            memcpy(&m, p->in, sizeof m);
            p->inLen -= sizeof m;
            memmove(p->in, p->in + sizeof m, p->inLen);
            if (m.you < 1 || m.you >= MAX_PILOTS) { Drop(n, p); break; }
            if (!n->playing) { n->you = m.you; n->pilots = m.pilots; }
            n->key = m.key;
        }
        if (p->ready && Now() - n->lastUp > 0.1) SendUp(n);     /* so the host knows where this guest is before the start */
        if (p->ready && n->playing && Now() - n->lastState > SILENCE) Drop(n, p);
    }
}

bool net_ready(const Net *n) { return !n->hosting && n->peers[0].ready; }
bool net_failed(const Net *n) { return n->failed; }
bool net_joining(const Net *n) { return !n->hosting && n->peers[0].fd >= 0 && !n->peers[0].ready; }
bool net_dropped(const Net *n) { return n->dropped; }
int  net_me(const Net *n) { return n->you; }
int  net_pilots(const Net *n) { return n->pilots; }
unsigned long net_sent(const Net *n) { return n->sent; }

/* The delay on the line in milliseconds, or -1 if it is not known yet: for a guest the time its
   controls take to reach the host and show in the state that comes back, and for the host the
   worst that any guest reports. */
int net_ping(const Net *n) {
    float worst = n->hosting ? 0 : n->ping;
    for (int i = 0; n->hosting && i < MAX_GUESTS; i++)
        if (n->peers[i].ready && n->peers[i].ping > worst) worst = n->peers[i].ping;
    return worst > 0 ? (int)(worst * 1000 + 0.5f) : -1;
}

/* ---------- the state of play, host to guests ---------- */
static short Pack16(float v, float scale) { return (short)clampf(v * scale, -32767, 32767); }

/* The fixed part of a state as its changes from `base` (or from nothing): most of it is the same
   from one frame to the next, so the bytes that differ are sent, and the stretches that do not
   only counted. It goes as pairs of counts, so many bytes the same and so many that follow. */
static int Squeeze(const unsigned char *cur, const unsigned char *base, unsigned char *out) {
#define DIFF(k) ((unsigned char)(cur[k] ^ (base ? base[k] : 0)))
    int o = 0, i = 0;
    while (i < FIXED) {
        int same = 0, diff = 0;
        while (i + same < FIXED && same < 255 && DIFF(i + same) == 0) same++;
        i += same;
        while (i + diff < FIXED && diff < 255) {        /* a byte or two the same is not worth breaking off for */
            if (DIFF(i + diff) == 0 && i + diff + 2 < FIXED && DIFF(i + diff + 1) == 0 && DIFF(i + diff + 2) == 0) break;
            diff++;
        }
        out[o++] = (unsigned char)same;
        out[o++] = (unsigned char)diff;
        for (int k = 0; k < diff; k++) out[o++] = DIFF(i + k);
        i += diff;
    }
    return o;
#undef DIFF
}

/* And back again: `cur` comes in as the base and goes out as the state. False if it does not fit. */
static bool Unsqueeze(unsigned char *cur, const unsigned char *in, int size) {
    int i = 0, at = 0;
    while (at + 2 <= size) {
        int same = in[at], diff = in[at + 1];
        at += 2;
        i += same;
        if (i + diff > FIXED || at + diff > size) return false;
        for (int k = 0; k < diff; k++) cur[i + k] ^= in[at + k];
        i += diff;
        at += diff;
    }
    return i == FIXED && at == size;
}

/* `ins` is what every pilot is doing, for the guests to carry on with. Each guest is sent the
   state as its changes from the newest one it says it has, the shots in the air, and the
   particles made since that state. */
void net_send_state(Net *n, const Game *g, const Input ins[MAX_PILOTS]) {
    static unsigned char buf[DOWN_MAX];
    bool anyone = false;
    for (int i = 0; i < MAX_GUESTS; i++) anyone |= n->peers[i].ready && n->peers[i].hasAddr;
    if (!n->started || !anyone) return;
    unsigned seq = ++n->stateSeq;
    unsigned char *cur = n->fixed[seq % RING];
    memcpy(cur, (const char *)g + offsetof(Game, pilots), HEAD_SIZE);
    memcpy(cur + HEAD_SIZE, g->bombs, BOMBS_SIZE);
    memcpy(cur + HEAD_SIZE + BOMBS_SIZE, (const char *)g + offsetof(Game, nextPart), TAIL_SIZE);
    memset(cur + SFX_AT, 0, sizeof g->sfx);                     /* the sounds go in the heading */
    n->made += (unsigned)((g->nextPart - n->lastNext + MAX_PARTS) % MAX_PARTS);
    n->lastNext = g->nextPart;
    n->fixedSeq[seq % RING] = seq;
    n->madeAt[seq % RING] = n->made;
    n->sfxOf[seq % RING] = (unsigned char)g->sfx;

    for (int i = 0; i < MAX_GUESTS; i++) {
        Peer *to = &n->peers[i];
        if (!to->ready || !to->hasAddr) continue;
        unsigned base = to->have && seq - to->have < RING && n->fixedSeq[to->have % RING] == to->have ? to->have : 0;
        unsigned fresh = base ? n->made - n->madeAt[base % RING] : MAX_PARTS;       /* particles the guest has not seen */
        if (fresh > MAX_PARTS) fresh = MAX_PARTS;
        unsigned magic = MAGIC;
        unsigned char who[3] = { (unsigned char)(i + 1), (unsigned char)g->numPilots, fresh == MAX_PARTS };
        unsigned char *p = buf;
        Put(&p, &magic, 4);
        Put(&p, &seq, 4);
        Put(&p, &base, 4);
        Put(&p, &to->ack, 4);
        Put(&p, &to->lead, 4);
        Put(&p, who, 3);
        for (unsigned k = 0; k < 8; k++) *p++ = seq - k >= 1 && n->fixedSeq[(seq - k) % RING] == seq - k ? n->sfxOf[(seq - k) % RING] : 0;
        for (int k = 0; k < MAX_PILOTS; k++) {                  /* a key press is not something to carry on with */
            unsigned char held[3] = { (unsigned char)Stick(ins[k].pitch), (unsigned char)Stick(ins[k].throttle), ins[k].fire };
            Put(&p, held, 3);
        }
        unsigned short size = (unsigned short)Squeeze(cur, base ? n->fixed[base % RING] : NULL, p + 2);
        Put(&p, &size, 2);
        p += size;

        unsigned short count = 0;
        unsigned char *at = p;                                  /* the count is filled in after the list */
        p += 2;
        for (int k = 0; k < MAX_BULLETS; k++) {
            const Bullet *b = &g->bullets[k];
            if (!b->live) continue;
            PackedShot s = { (unsigned short)clampf(b->x * 6, 0, 65535), Pack16(b->y, 16), Pack16(b->vx, 32), Pack16(b->vy, 32),
                             (unsigned char)(b->hostile ? 1 : 0), b->owner };
            *p++ = (unsigned char)k;
            Put(&p, &s, sizeof s);
            count++;
        }
        memcpy(at, &count, 2);

        count = 0;
        at = p;
        p += 2;
        for (unsigned k = 1; k <= fresh; k++) {
            unsigned short slot = (unsigned short)((g->nextPart - (int)k + 2 * MAX_PARTS) % MAX_PARTS);
            const Particle *q = &g->parts[slot];
            if (q->life <= 0) continue;
            PackedPart k2 = { (unsigned short)clampf(q->x * 6, 0, 65535), Pack16(q->y, 16), Pack16(q->vx, 32), Pack16(q->vy, 32),
                              (unsigned char)clampf(q->life * 100 + 1, 1, 255), (unsigned char)clampf(q->span * 100 + 1, 1, 255),
                              (unsigned char)clampf(q->size * 4, 0, 255), (unsigned char)q->kind };
            Put(&p, &slot, 2);
            Put(&p, &k2, sizeof k2);
            count++;
        }
        memcpy(at, &count, 2);
        sendto(n->udpFd, (const char *)buf, (int)(p - buf), 0, (struct sockaddr *)&to->addr, sizeof to->addr);
        n->sent += (unsigned long)(p - buf);
    }
}

/* One state packet, taken into the guest's game. False if it is stale or cannot be read: a later
   one will do instead. */
static bool Unpack(Net *n, Game *g, const unsigned char *p, const unsigned char *end) {
    unsigned magic, seq, base, ack;
    float lead;
    unsigned char who[3], sfx[8], held[3 * MAX_PILOTS];
    unsigned short size, count;
    if (!Take(&p, end, &magic, 4) || magic != MAGIC || !Take(&p, end, &seq, 4) || !Take(&p, end, &base, 4) || !Take(&p, end, &ack, 4)
        || !Take(&p, end, &lead, 4) || !Take(&p, end, who, 3) || !Take(&p, end, sfx, 8) || !Take(&p, end, held, sizeof held)
        || !Take(&p, end, &size, 2) || end - p < size) return false;
    if (who[0] < 1 || who[0] >= MAX_PILOTS) return false;
    if (n->have && (int)(seq - n->have) <= 0) return false;             /* overtaken on the way */
    if (base && n->gotSeq[base % RING] != base) return false;           /* told as changes from a state that never came */
    static unsigned char cur[FIXED];
    if (base) memcpy(cur, n->got[base % RING], FIXED); else memset(cur, 0, FIXED);
    if (!Unsqueeze(cur, p, size)) return false;
    p += size;
    memcpy(n->got[seq % RING], cur, FIXED);
    n->gotSeq[seq % RING] = seq;

    memcpy((char *)g + offsetof(Game, pilots), cur, HEAD_SIZE);
    memcpy(g->bombs, cur + HEAD_SIZE, BOMBS_SIZE);
    memcpy((char *)g + offsetof(Game, nextPart), cur + HEAD_SIZE + BOMBS_SIZE, TAIL_SIZE);
    if (g->world.level != g->round) world_init(&g->world, g->round);    /* the landscape is not sent: each round's is made the same at both ends */
    for (unsigned k = 0; k < 8; k++) if (!n->have || k < seq - n->have) g->sfx |= sfx[k];       /* the sounds of the frames since the last state */

    memset(g->bullets, 0, sizeof g->bullets);
    if (!Take(&p, end, &count, 2)) count = 0;
    for (int k = 0; k < count && end - p >= 1 + (int)sizeof(PackedShot); k++) {
        PackedShot s;
        unsigned char slot = *p++;
        Take(&p, end, &s, sizeof s);
        g->bullets[slot] = (Bullet){ s.x / 6.0f, s.y / 16.0f, s.vx / 32.0f, s.vy / 32.0f, true, (s.flags & 1) != 0, s.owner };
    }

    /* The particles here are moved on by the time that has passed at the host, and the new ones added. */
    float passed = g->time - n->authTime;
    if (who[2] || passed < 0 || passed > 1) memset(n->auth, 0, sizeof n->auth);      /* sent whole, or a new game */
    else for (; passed > 0.0005f; passed -= 0.02f) game_step_parts(n->auth, fminf(passed, 0.02f));
    n->authTime = g->time;
    if (!Take(&p, end, &count, 2)) count = 0;
    for (int k = 0; k < count && end - p >= 2 + (int)sizeof(PackedPart); k++) {
        PackedPart q;
        unsigned short slot;
        Take(&p, end, &slot, 2);
        Take(&p, end, &q, sizeof q);
        if (slot < MAX_PARTS)
            n->auth[slot] = (Particle){ q.x / 6.0f, q.y / 16.0f, q.vx / 32.0f, q.vy / 32.0f, q.life / 100.0f, q.span / 100.0f, q.size / 4.0f, q.kind };
    }
    memcpy(g->parts, n->auth, sizeof g->parts);

    if (ack != n->peers[0].ack && n->seq - ack < HISTORY) {     /* a frame of ours has been there and back */
        float took = (float)(Now() - n->sentAt[ack % HISTORY]);
        n->ping = n->ping > 0 ? n->ping + (took - n->ping) * 0.1f : took;
    }
    n->have = seq;
    n->you = who[0];
    n->pilots = who[1];
    n->peers[0].ack = ack;
    n->peers[0].lead = lead;
    for (int k = 0; k < MAX_PILOTS; k++)
        n->held[k] = (Input){ (signed char)held[3 * k] / 127.0f, (signed char)held[3 * k + 1] / 127.0f, false, false, held[3 * k + 2] != 0 };
    return true;
}

/* A guest takes what the host has sent: the newest state, and all the sounds asked for. True if
   a state came; the first one means the host has started the game. */
bool net_recv_state(Net *n, Game *g) {
    static unsigned char buf[DOWN_MAX];
    unsigned sfx = g->sfx;
    bool any = false;
    while (n->peers[0].ready && n->gameFd >= 0) {
        int size = (int)recv(n->gameFd, (char *)buf, sizeof buf, 0);
        if (size < 0) { if (Again()) break; continue; }
        g->sfx = 0;
        if (Unpack(n, g, buf, buf + size)) {
            sfx |= g->sfx;
            any = true;
            n->playing = true;
            n->lastState = Now();
        }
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
    for (int i = 0; i < MAX_GUESTS; i++) if (n->peers[i].fd >= 0) Shut(n->peers[i].fd);
    if (n->listenFd >= 0) Shut(n->listenFd);
    if (n->udpFd >= 0) Shut(n->udpFd);
    if (n->gameFd >= 0) Shut(n->gameFd);
    free(n);
}

/* This machine's address on the local network, for the host to read out to the other players. */
const char *net_local_ip(void) {
    static char ip[16];
    struct in_addr own[8], all[8];
    Startup();
    strcpy(ip, "unknown");
    if (Networks(own, all, 8) > 0) inet_ntop(AF_INET, &own[0], ip, sizeof ip);
    return ip;
}
