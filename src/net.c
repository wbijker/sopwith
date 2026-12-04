#define _DEFAULT_SOURCE                 /* the socket calls, under -std=c99 on Linux */
#include "game.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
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
   game: the first thing each sends is a hello that says how big its messages are. */

#define GAME_PORT   47800               /* TCP: the game itself */
#define FIND_PORT   47801               /* UDP: hosts announcing themselves */
#define MAGIC       0x31474E57u         /* "WNG1" */
#define BUF_SIZE    (256 * 1024)
#define MAX_FOUND   6

typedef struct { unsigned magic; int snapSize, inputSize; } Hello;
typedef struct { char ip[16]; double seen; } Found;

struct Net {
    int  listenFd, fd, udpFd;
    bool hosting, ready, dropped;
    bool connecting, failed;            /* a guest's attempt to join: under way, or given up */
    double lastCall, joinAt;
    Found found[MAX_FOUND];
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
    setsockopt(n->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);      /* send small messages at once */
    Hello h = { MAGIC, GAME_SNAP_SIZE, (int)sizeof(Input) };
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
        if (h.magic != MAGIC || h.snapSize != GAME_SNAP_SIZE || h.inputSize != (int)sizeof(Input)) { Drop(n); return; }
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
void net_send(Net *n, const void *data, int size, bool fresh) {
    if (!n->ready || (fresh && n->outLen > 0)) return;
    Queue(n, data, size);
    Pump(n);
}

/* Take one whole message of `size` bytes if it has arrived. */
bool net_recv(Net *n, void *data, int size) {
    if (!n->ready || n->inLen < size) return false;
    memcpy(data, n->in, size);
    n->inLen -= size;
    memmove(n->in, n->in + size, n->inLen);
    return true;
}

/* The host's side of a frame: the guest's controls. Held keys take their latest value; keys that
   act once when pressed are kept if any message since last time had them. */
void net_recv_input(Net *n, Input *in) {
    Input got;
    in->flip = in->bomb = in->home = false;
    while (net_recv(n, &got, sizeof got)) {
        got.flip |= in->flip;
        got.bomb |= in->bomb;
        got.home |= in->home;
        *in = got;
    }
}

/* The state of play, host to guest. The guest keeps the newest and all the sounds asked for. */
void net_send_state(Net *n, const Game *g) { net_send(n, (const char *)g + GAME_SNAP_BEGIN, GAME_SNAP_SIZE, true); }

bool net_recv_state(Net *n, Game *g) {
    unsigned sfx = g->sfx;
    bool any = false;
    while (net_recv(n, (char *)g + GAME_SNAP_BEGIN, GAME_SNAP_SIZE)) { sfx |= g->sfx; any = true; }
    g->sfx = sfx;
    return any;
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
