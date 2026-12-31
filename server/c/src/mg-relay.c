/* Atari 2600 Miniature Golf netplay relay -- C implementation.
 *
 * A transliteration of ../../mg_relay_server.py, which stays the canonical
 * reference: its docstring is the protocol, and tools/server_diff.py holds the
 * two to the same bytes on the wire and the same journal. Function names
 * follow the Python's methods.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "lobby.h"

enum { T_HELLO = 0x01, T_START = 0x05 };
enum { WC_CHECK = 0x00, WC_TURN = 0x20, WC_SNAP = 0x40, WC_RESET = 0x80, WC_LEFT = 0xA0, WC_REQ = 0xC0 };
#define PROTO           1
#define TV_NTSC         0
#define SNAP_LEN        41
#define MAX_TX_BACKLOG  (64 * 1024)
#define MAX_CLIENTS     64
#define MAX_CONN_PER_IP 8
#define HELLO_TIMEOUT   60.0
#define STATS_INTERVAL  60.0
/* A console switched off says nothing: its FujiNet goes with it. */
#define KEEP_IDLE       5
#define KEEP_INTVL      2
#define KEEP_CNT        3
#define USER_TIMEOUT_MS 11000

/* ---- options ------------------------------------------------------------ */
static struct {
    const char *host;
    int port, lobby_appkey;
    const char *lobby_url, *lobby_serverurl, *lobby_client_url, *game_name,
               *server_name, *region;
} A = {
    "0.0.0.0", 9607, 30, "",
    "TCP://fujinet.online:9607/",
    "tnfs://apps.irata.online/ATARI-2600/FUJINET/MiniatureGolf.bin",
    "Miniature Golf", "Miniature Golf Netplay", "us",
};

/* ---- the log: the Python's "%H:%M:%S " and a line ------------------------- */
void relay_log(const char *level, const char *fmt, ...)
{
    char ts[16];
    time_t t = time(NULL);
    va_list ap;
    (void)level;
    strftime(ts, sizeof ts, "%H:%M:%S", localtime(&t));
    printf("%s ", ts);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
    fflush(stdout);
}
#define LOG(...) relay_log("INFO", __VA_ARGS__)

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* ---- clients, matches --------------------------------------------- */
struct match;

typedef struct client {
    int fd;
    char addr[64];
    int port;
    uint8_t rx[1024];
    size_t rxn;
    uint8_t *tx;
    size_t txn, txcap;
    char name[9];
    int named;
    struct match *match;
    int side;
    int need;                   /* bytes the item being received still wants */
    unsigned frames, turns, checks, reqs, snaps;
    double born;
    int dead;
} client;

typedef struct match { client *c[2]; } match;

static client *clients[MAX_CLIENTS];
static client *waiting[MAX_CLIENTS];
static int nwaiting;
static match *matches[MAX_CLIENTS];
static int nmatches;
static int epfd, lfd;
static unsigned st_matches;
static lobby_t *lobby;
static volatile sig_atomic_t stopping;

static void csend(client *c, const uint8_t *data, size_t n)
{
    if (c->dead) return;
    if (c->txn + n > c->txcap) {
        size_t cap = c->txcap ? c->txcap : 256;
        while (cap < c->txn + n) cap *= 2;
        uint8_t *p = realloc(c->tx, cap);
        if (!p) return;
        c->tx = p;
        c->txcap = cap;
    }
    memcpy(c->tx + c->txn, data, n);
    c->txn += n;
}

static void cframe(client *c, int type, const uint8_t *payload, size_t n)
{
    uint8_t buf[260];
    buf[0] = (uint8_t)(n + 1);
    buf[1] = (uint8_t)type;
    memcpy(buf + 2, payload, n);
    csend(c, buf, n + 2);
}

static const char *cname(const client *c)
{
    return c->named ? c->name : c->addr;
}

/* clean_name: upper case, A-Z0-9 only, 2-8 characters, or PLAYER. */
static void clean_name(const uint8_t *raw, size_t n, char *out)
{
    size_t k = 0;
    for (size_t i = 0; i < n && k < 8; i++) {
        int ch = raw[i];
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) out[k++] = (char)ch;
    }
    out[k] = 0;
    if (k < 2) strcpy(out, "PLAYER");
}

static void lobby_upd(void)
{
    int n = 0;
    if (!lobby) return;
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i] && !clients[i]->dead && clients[i]->named) n++;
    lobby_update(lobby, n);
}

/* ---- Match ----------------------------------------------------------------- */
static match *m_new(client *host, client *guest)
{
    match *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->c[0] = host;
    m->c[1] = guest;
    for (int i = 0; i < 2; i++) {
        uint8_t p[11] = { 0 };
        m->c[i]->match = m;
        m->c[i]->side = i;
        p[0] = (uint8_t)i;
        memcpy(p + 1, m->c[1 - i]->name, strlen(m->c[1 - i]->name));
        cframe(m->c[i], T_START, p, sizeof p);
    }
    LOG("match: %s (putts first) vs %s", host->name, guest->name);
    return m;
}

/* One console's bytes to the other, following the items. */
static void m_forward(match *m, client *c, const uint8_t *data, size_t n)
{
    uint8_t out[1024];
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t b = data[i];
        if (c->need) {
            c->need--;
            out[k++] = b;
            continue;
        }
        if (b & 0x0F) c->frames += (b >> 5) + 1u;
        else switch (b & 0xE0) {
        case WC_LEFT:
            continue;                       /* only the relay says so */
        case WC_CHECK:
            c->checks++;
            c->need = 1;
            break;
        case WC_TURN:
            c->turns++;
            c->need = 1;
            LOG("%s: turn %u done, %u frames so far", c->name, c->turns, c->frames);
            break;
        case WC_SNAP:
            c->snaps++;
            c->need = SNAP_LEN;
            break;
        case WC_REQ:
            c->reqs++;
            LOG("%s: states differ, asked for a snapshot", c->name);
            break;
        case WC_RESET:
            LOG("%s: a rematch", c->name);
            break;
        }
        out[k++] = b;
    }
    csend(m->c[1 - c->side], out, k);
}

/* ---- Server ---------------------------------------------------------------- */
static void end_match(match *m, const char *why)
{
    char part[2][128];
    for (int i = 0; i < nmatches; i++)
        if (matches[i] == m) { matches[i] = matches[--nmatches]; break; }
    for (int i = 0; i < 2; i++) {
        client *c = m->c[i];
        snprintf(part[i], sizeof part[i], "%s frames %u turns %u checks %u reqs %u snaps %u",
                 c->name, c->frames, c->turns, c->checks, c->reqs, c->snaps);
        c->match = NULL;
    }
    LOG("match over (%s): %s; %s", why, part[0], part[1]);
    free(m);
}

static void cdrop(client *c)
{
    if (c->dead) return;
    c->dead = 1;
    for (int i = 0; i < nwaiting; i++)
        if (waiting[i] == c) {
            memmove(waiting + i, waiting + i + 1, (size_t)(nwaiting - i - 1) * sizeof *waiting);
            nwaiting--;
            break;
        }
    match *m = c->match;
    if (m) {
        client *other = m->c[1 - c->side];
        uint8_t r[SNAP_LEN + 1] = { 0 };    /* fill out an item cut short */
        char why[64];
        r[c->need] = WC_LEFT;
        csend(other, r, (size_t)c->need + 1);
        snprintf(why, sizeof why, "%s left", c->named ? c->name : "?");
        end_match(m, why);
    }
    epoll_ctl(epfd, EPOLL_CTL_DEL, c->fd, NULL);
    close(c->fd);
    LOG("%s disconnected", cname(c));
    lobby_upd();
}

static void handle(client *c, int type, const uint8_t *p, size_t n)
{
    if (type != T_HELLO || c->named) return;
    if (n < 2 || p[0] != PROTO || p[1] != TV_NTSC) {
        char hex[64] = "";
        for (size_t i = 0; i < n && i < 24; i++) sprintf(hex + 2 * i, "%02x", p[i]);
        LOG("%s: HELLO %s refused (version %d, NTSC only)", c->addr, hex, PROTO);
        cdrop(c);
        return;
    }
    clean_name(p + 2, n - 2, c->name);
    c->named = 1;
    LOG("%s is %s", c->addr, c->name);
    waiting[nwaiting++] = c;
    while (nwaiting >= 2) {
        match *m = m_new(waiting[0], waiting[1]);
        nwaiting -= 2;
        memmove(waiting, waiting + 2, (size_t)nwaiting * sizeof *waiting);
        if (m) matches[nmatches++] = m;
        st_matches++;
    }
    lobby_upd();
}

static int is_waiting(const client *c)
{
    for (int i = 0; i < nwaiting; i++) if (waiting[i] == c) return 1;
    return 0;
}

static void service(client *c)
{
    if (!c->match && c->named && !is_waiting(c)) c->rxn = 0;    /* its match is over */
    while (c->rxn && !c->match && !c->dead) {
        size_t n = c->rx[0];
        if (n < 1 || n > 200) {
            LOG("%s: bad frame length %zu, dropping", cname(c), n);
            cdrop(c);
            return;
        }
        if (c->rxn < n + 1) return;
        uint8_t body[256];
        memcpy(body, c->rx + 1, n);
        memmove(c->rx, c->rx + n + 1, c->rxn - n - 1);
        c->rxn -= n + 1;
        handle(c, body[0], body + 1, n - 1);
    }
    if (c->rxn && c->match && !c->dead) {
        size_t n = c->rxn;
        c->rxn = 0;
        m_forward(c->match, c, c->rx, n);
    }
}

static void accept_one(void)
{
    struct sockaddr_in sa;
    socklen_t sl = sizeof sa;
    int fd = accept(lfd, (struct sockaddr *)&sa, &sl), slot = -1, same = 0;
    char addr[64];
    if (fd < 0) return;
    inet_ntop(AF_INET, &sa.sin_addr, addr, sizeof addr);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!clients[i]) { if (slot < 0) slot = i; continue; }
        if (!strcmp(clients[i]->addr, addr)) same++;
    }
    if (slot < 0 || same >= MAX_CONN_PER_IP) { close(fd); return; }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    /* Nagle off: a run held back waiting for company is a pause in the
     * watcher's picture. */
    static const struct { int level, name, value; } so[] = {
        { IPPROTO_TCP, TCP_NODELAY, 1 }, { SOL_SOCKET, SO_KEEPALIVE, 1 },
        { IPPROTO_TCP, TCP_KEEPIDLE, KEEP_IDLE }, { IPPROTO_TCP, TCP_KEEPINTVL, KEEP_INTVL },
        { IPPROTO_TCP, TCP_KEEPCNT, KEEP_CNT }, { IPPROTO_TCP, TCP_USER_TIMEOUT, USER_TIMEOUT_MS },
    };
    for (size_t i = 0; i < sizeof so / sizeof *so; i++)
        setsockopt(fd, so[i].level, so[i].name, &so[i].value, sizeof so[i].value);
    client *c = calloc(1, sizeof *c);
    if (!c) { close(fd); return; }
    c->fd = fd;
    strcpy(c->addr, addr);
    c->port = ntohs(sa.sin_port);
    c->born = now_s();
    clients[slot] = c;
    struct epoll_event ev = { .events = EPOLLIN, .data.ptr = c };
    epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev);
    LOG("%s:%d connected", addr, c->port);
}

static void cflush(client *c)
{
    if (c->dead || !c->txn) return;
    ssize_t k = send(c->fd, c->tx, c->txn, MSG_NOSIGNAL);
    if (k > 0) {
        memmove(c->tx, c->tx + k, c->txn - (size_t)k);
        c->txn -= (size_t)k;
    } else if (k < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        cdrop(c);
        return;
    }
    if (c->txn > MAX_TX_BACKLOG) {
        LOG("%s: %zu bytes backed up, dropping", c->named ? c->name : "?", c->txn);
        cdrop(c);
        return;
    }
    struct epoll_event ev = { .events = EPOLLIN | (c->txn ? EPOLLOUT : 0), .data.ptr = c };
    epoll_ctl(epfd, EPOLL_CTL_MOD, c->fd, &ev);
}

static void reap(void)
{
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i] && clients[i]->dead) {
            free(clients[i]->tx);
            free(clients[i]);
            clients[i] = NULL;
        }
}

static void on_term(int sig)
{
    (void)sig;
    stopping = 1;
}

static void usage(void)
{
    fprintf(stderr, "usage: mg-relay [--host H] [--port 9607]\n"
                    "       [--lobby-url http://...] [--lobby-appkey 30] [--lobby-serverurl U]\n"
                    "       [--lobby-client-url U] [--game-name N] [--server-name N] [--region R]\n");
    exit(2);
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        const char *o = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!v) usage();
        if (!strcmp(o, "--host")) A.host = v;
        else if (!strcmp(o, "--port")) A.port = atoi(v);
        else if (!strcmp(o, "--lobby-url")) A.lobby_url = v;
        else if (!strcmp(o, "--lobby-appkey")) A.lobby_appkey = atoi(v);
        else if (!strcmp(o, "--lobby-serverurl")) A.lobby_serverurl = v;
        else if (!strcmp(o, "--lobby-client-url")) A.lobby_client_url = v;
        else if (!strcmp(o, "--game-name")) A.game_name = v;
        else if (!strcmp(o, "--server-name")) A.server_name = v;
        else if (!strcmp(o, "--region")) A.region = v;
        else usage();
        i++;
    }
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa = { 0 };
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);

    lfd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sin = { .sin_family = AF_INET, .sin_port = htons((uint16_t)A.port) };
    inet_pton(AF_INET, A.host, &sin.sin_addr);
    if (bind(lfd, (struct sockaddr *)&sin, sizeof sin) < 0 || listen(lfd, 8) < 0) {
        perror("mg-relay: listen");
        return 1;
    }
    fcntl(lfd, F_SETFL, fcntl(lfd, F_GETFL) | O_NONBLOCK);
    epfd = epoll_create1(0);
    struct epoll_event lev = { .events = EPOLLIN, .data.ptr = NULL };
    epoll_ctl(epfd, EPOLL_CTL_ADD, lfd, &lev);
    LOG("listening on %s:%d", A.host, A.port);
    if (*A.lobby_url) {
        lobby = lobby_start(A.lobby_url, A.lobby_serverurl, A.lobby_client_url, A.lobby_appkey,
                            A.region, A.game_name, A.server_name, 2, 300.0);
        lobby_upd();
    }

    double last_sweep = now_s(), last_stats = now_s();
    while (!stopping) {
        struct epoll_event ev[32];
        int n = epoll_wait(epfd, ev, 32, 1000);
        for (int i = 0; i < n; i++) {
            client *c = ev[i].data.ptr;
            if (!c) { accept_one(); continue; }
            if (c->dead) continue;
            if (ev[i].events & (EPOLLIN | EPOLLHUP | EPOLLERR)) {
                ssize_t k = recv(c->fd, c->rx + c->rxn, sizeof c->rx - c->rxn, 0);
                if (k <= 0) {
                    if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
                    cdrop(c);
                    continue;
                }
                c->rxn += (size_t)k;
                service(c);
            }
        }
        double now = now_s();
        for (int i = 0; i < MAX_CLIENTS; i++)
            if (clients[i]) cflush(clients[i]);
        reap();
        if (now - last_sweep > 5.0) {
            for (int i = 0; i < MAX_CLIENTS; i++)
                if (clients[i] && !clients[i]->named && now - clients[i]->born > HELLO_TIMEOUT)
                    cdrop(clients[i]);
            reap();
            last_sweep = now;
        }
        if (now - last_stats > STATS_INTERVAL) {
            LOG("stats {'matches': %u}", st_matches);
            last_stats = now;
        }
    }
    LOG("shutting down");
    if (lobby) lobby_shutdown(lobby);
    return 0;
}
