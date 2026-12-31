/* mgprobe -- Miniature Golf on the FujiNet Go 2600 desktop's Stella core, run
 * frame by frame and deterministically: the console only runs between
 * breakpoint stops, and every input is applied while it is stopped at the
 * start of a frame, so a run is a function of the ROM and its inputs alone.
 *
 * usage: mgprobe OUTDIR ROM FRAMES [LIBFUJINET RUNTIME]
 *
 * MODE=stock (default)  the 1977 cartridge itself. The frame clock is $F0BB,
 *     where it reads the sticks. SELECT picks the two-player game, RESET starts
 *     it, and a bot PLAYS it: it walks the club behind the ball, aims at the
 *     hole with some error, and hits. Both ports always carry the same input,
 *     as the netplay ROM feeds them. Writes one input byte a frame (INOUT) and
 *     the 128 bytes of RAM before each (RAMOUT), from the RESET frame on.
 * MODE=solo   the harness build (./build.sh solo0 / solo1), the network
 *     replaced by this program: on this console's turns the recorded inputs
 *     (ININ) go to its joystick pins and what it puts in its send ring is
 *     drained and logged (STREAM); on the other's, the recorded inputs are
 *     encoded as the wire has them and put in its receive ring. RAMOUT gets
 *     the RAM of each frame that ran (stall frames excepted).
 *     STALLP=permille withholds ring service at random.
 * MODE=clock  only count: FRAMEPC (and BANK) as the clock, line histogram.
 *
 * Env: PROBES=hex,..  timing at more PCs (PBANK=n: only in that bank);
 *      SEED, SNAP=n,.. (frames saved as fNNNNN.ppm), DIFFSW=1 (difficulty A),
 *      CORRUPT=frame:addr:val (one RAM byte written at that frame)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#include <sys/wait.h>
#include <unistd.h>

#include "mgengine.h"
#include "mgcells.h"

static uint32_t fb[A2600SESSION_FB_WIDTH * A2600SESSION_FB_MAX_HEIGHT];
static FILE *lg;
#define printf(...) (fprintf(lg ? lg : stdout, __VA_ARGS__), fflush(lg ? lg : stdout))

static void sleep_us(int us)
{
    struct timespec ts = { us / 1000000, (long)(us % 1000000) * 1000L };
    nanosleep(&ts, NULL);
}

static uint32_t rng = 1, srng = 777;
static uint32_t rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }
static uint32_t srnd(void) { srng = srng * 1103515245u + 12345u; return srng >> 8; }

#include "mgbot.h"

static int parse_list(const char *e, int *out, int max, int base)
{
    int n = 0;
    char *q;
    while (e && *e && n < max) {
        out[n++] = (int)strtol(e, &q, base);
        if (*q != ',') break;
        e = q + 1;
    }
    return n;
}

#define R(a) ram[(a) - 0x80]
static const char *outd;
static void save_ppm(const char *dir_, int frame)
{
    char path[1024];
    int h = eng_picture(fb);
    FILE *f;
    snprintf(path, sizeof path, "%s/f%05d.ppm", dir_, frame);
    f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", A2600SESSION_FB_WIDTH, h);
    for (int i = 0; i < A2600SESSION_FB_WIDTH * h; i++) {
        uint8_t px[3] = { (uint8_t)(fb[i] >> 16), (uint8_t)(fb[i] >> 8), (uint8_t)fb[i] };
        fwrite(px, 1, 3, f);
    }
    fclose(f);
}

/* The joystick pins, written straight into the controllers. `in` is the wire's low five bits: bits 3-0 right
 * left down up active low, bit 4 fire (1 = up). ports: 1 left, 3 both. */
static int lastpins = -1;
static void pins(int in, int ports)
{
    if (in == lastpins) return;
    for (int p = 0; p < 2; p++)
        if (ports >> p & 1) eng_joy(p, in);
    lastpins = in;
}

/* SOLVE: find a short way to play one turn. Children forked from here each
 * play it with another seed; the seed that holes out soonest is the one the
 * parent then plays. The emulator is on this thread, so a child has all of it. */
static uint32_t solve(const uint8_t *ram0, int bp)
{
    int cap = 1500;
    uint32_t base = rnd();
    for (int round = 0; ; round++, cap += 500) {
        struct { uint32_t seed; int frames; } r, best = { 0, 1 << 30 };
        int fd[2];
        if (pipe(fd)) return base;
        for (int k = 0; k < 12; k++)
            if (fork() == 0) {
                uint8_t ram[128];
                int hole = ram0[0x12], owner = ram0[0x11], in;
                r.seed = rng = base + 7919u * (uint32_t)(round * 12 + k);
                memcpy(ram, ram0, 128);
                bot_reset();
                for (r.frames = 0; r.frames < cap; r.frames++) {
                    in = bot(ram);
                    pins(in, 3);
                    if (eng_run(&bp, 1) < 0) _exit(1);
                    eng_ram(ram);
                    if (ram[0x12] != hole || ram[0x11] != owner || ram[0] & 0x80) {
                        if (write(fd[1], &r, sizeof r) < 0) _exit(1);
                        break;
                    }
                }
                _exit(0);
            }
        close(fd[1]);
        while (read(fd[0], &r, sizeof r) == (ssize_t)sizeof r) if (r.frames < best.frames) best = r;
        close(fd[0]);
        while (wait(NULL) > 0) {}
        if (best.frames < 1 << 30) { printf("hole %d player %d: seed %u, %d frames (round %d)\n", ram0[0x12] + 1, ram0[0x11] + 1, best.seed, best.frames, round); return best.seed; }
    }
}

/* ---- solo: the other end of the ring ---- */
static uint8_t *ins, *ref;
static int nin, nref;
static uint8_t q[256];              /* bytes on their way to the ring */
static int qh, qn;
static void qput(int b) { q[(qh + qn++) & 255] = (uint8_t)b; }

/* ---- play: one console of a live match, its FujiNet in-process and real
 * time, every frame seen. The game is a recording's, from frame START on: each
 * player's part is played by the console whose turn it is, and the state is
 * compared with stock's on every frame of BOTH consoles. RAMOUT keeps them for
 * tools/cmpruns.py. Env, beside main's:
 *   START=n END=n    the part of the recording; past its end a bot plays
 *   KPC=addr         bank 0's frame clock (after DFRAME's wait)
 *   CORRUPT=n:a:v    set a cell before frame n (a desync on purpose)
 *   QUITAT=n         vanish at frame n     KEYS=f:what,..  at screen frame f:
 *   REMATCH=1        RESET 100 frames after the game is over     fire reset
 */
static void play(int role, int frames, FILE *ramout, FILE *stream)
{
    int start = getenv("START") ? atoi(getenv("START")) : 0, end = getenv("END") ? atoi(getenv("END")) : nref - 2;
    int quitat = getenv("QUITAT") ? atoi(getenv("QUITAT")) : -1, rematch = getenv("REMATCH") != NULL;
    /* CARTLAG=us: a real cartridge answers milliseconds after the commit, where
     * the emulated one answers at once: until then the compare of ACKSEQ sees
     * the number before. LAGPC names its address and LAUNCH's last one. */
    int bps[4] = { 0x10BB, (int)strtol(getenv("KPC"), NULL, 16), -1, -1 }, nbps = 2;
    unsigned long long lag = getenv("CARTLAG") ? (unsigned long long)(atoi(getenv("CARTLAG")) * 1.193182) : 0, launched = 0;
    if (lag) { sscanf(getenv("LAGPC"), "%x,%x", &bps[2], &bps[3]); nbps = 4; }
    int cf = -1, ca = 0, cv = 0, hist[2][400] = { { 0 } }, lastfc = -1, lastb = -1;
    int n = start - 1, stalls[2] = { 0, 0 }, runs[2] = { 0, 0 }, cur = 0, most[2] = { 0, 0 }, bad = 0, after = 0, over = 0, in = 0;
    int startstall = 0, turnstall = 0, swapped = 0, reqs = 0, snaps_ = 0, lastreq = 0, lastsn = 0, minleft = 99, sn = 0, snaps[32], nsnap;
    int local = 0, oddn = 0, longs = 0, lastlive = -1, isref = 1;
    char *keys = getenv("KEYS");
    nsnap = parse_list(getenv("SNAP"), snaps, 32, 10);
    if (getenv("CORRUPT") && *getenv("CORRUPT")) sscanf(getenv("CORRUPT"), "%d:%x:%x", &cf, &ca, &cv);
    bot_reset();
    if (stream) stream = NULL;
    for (int f = 0; f < frames; ) {
        int pc = eng_run(bps, nbps);
        uint8_t ram[128];
        if (pc >= 0 && lag && (pc == bps[2] || pc == bps[3])) {
            if (eng_bank() != 2) continue;
            if (pc == bps[3]) launched = now_.cycles;
            else if (now_.cycles - launched < lag) E->debugger().cpuDebug().setA((eng_peek(MG_NSEQ) - 1) & 0xFF);
            continue;
        }
        if (pc < 0) { printf("TIMEOUT at frame %d\n", f); break; }
        int bank = eng_bank(), b = pc == 0x10BB ? 1 : 0;
        if (bank == 3 && b) { if (!local++) printf("LOCAL PLAY at frame %d\n", f); if (local > 200) break; f++; continue; }
        if (bank != b) continue;
        f++;
        eng_ram(ram);
        if (now_.frame == lastfc + 1 && now_.last > 0 && now_.last < 400) hist[b][now_.last]++;
        lastfc = now_.frame;
        for (; oddn < eng_nodd; oddn++) printf("ODD %d lines, TIA frame %d, by frame %d (n %d), bank %d after bank %d\n", eng_odd[oddn][1], eng_odd[oddn][0], f, n, bank, lastb);
        if (b != lastb) printf("bank %d at frame %d (SERR %d)\n", b, f, R(MG_SERR));
        lastb = b;
        if (sn < nsnap && f >= snaps[sn]) { save_ppm(outd, snaps[sn]); sn++; }
        while (keys && *keys) {
            char *q; int kf = (int)strtol(keys, &q, 10);
            if (f < kf) break;
            if (f < kf + 12) { if (q[1] == 'f') pins(0x0F, 1); else E->debugger().riotDebug().reset(0); break; }
            pins(0x1F, 1); E->debugger().riotDebug().reset(1);
            keys = strchr(q, ','); if (keys) keys++;
        }
        if (!b) { if (in && !getenv("KEYS") && ++after > 240) break; continue; }
        if (!in || n < 0) in = 1;
        int stalled = R(MG_FLG) & MG_F_STALL, live = R(MG_FLG) & MG_F_LIVE ? 1 : 0;
        if ((R(MG_FLG) & MG_F_REQ) && !lastreq) { reqs++; printf("REQ at frame %d\n", n); }
        lastreq = R(MG_FLG) & MG_F_REQ;
        if ((R(MG_FLG) & MG_F_SNAP) && !lastsn) { snaps_++; printf("SNAP to send at frame %d\n", n); }
        lastsn = R(MG_FLG) & MG_F_SNAP;
        if (live != lastlive) { printf("%s from frame %d\n", live ? "PUTTING" : "watching", n + 1); lastlive = live; swapped = 1; }
        if (!stalled) {
            n++;
            if (n == start && ref)
                for (unsigned k = 0; k < sizeof mg_cells; k++) {
                    int a = mg_cells[k];
                    eng_poke(a, mg_cell(ref + 128 * n, a)); R(a) = mg_cell(ref + 128 * n, a);
                }
            if (n == cf) { eng_poke(ca, cv); R(ca) = (uint8_t)cv; printf("CORRUPT $%02X at frame %d\n", ca, n); isref = 0; }
            if (n == quitat) { printf("QUIT at frame %d\n", n); return; }
            if (ramout) fwrite(&n, 4, 1, ramout), fwrite(ram, 1, 128, ramout);
            runs[live]++;
            if (isref && n < nref - 1) {
                int c = mg_state_differs(ram, ref + 128 * n);
                if (c && bad++ < 5) printf("DIFF at frame %d: $%02X is %02X, stock %02X\n", n, c, R(c), ref[128 * n + c - 0x80]);
            }
            if (cur > 30) printf("%d stall frames before frame %d%s\n", cur, n, swapped ? " (a turn's start)" : "");
            if (cur && !swapped && !live) longs++;
            cur = 0; swapped = 0;
            if (R(0x80) & 0x80) {
                over++;
                if (rematch && over == 100) { E->debugger().riotDebug().reset(0); printf("RESET pressed at frame %d\n", n); }
                if (rematch && over == 120) E->debugger().riotDebug().reset(1);
            } else if (over && rematch) { printf("REMATCH: playing again at frame %d\n", n); rematch = 0; over = 0; isref = 0; E->debugger().riotDebug().reset(1); }
        } else {
            cur++;
            if (n < start) startstall++;
            else if (swapped) turnstall++;
            else { stalls[live]++; if (cur > most[live]) most[live] = cur; }
        }
        if (n >= end && ++after > 90) break;        /* long enough for the other to catch up */
        int next = 0x1F;
        if (n + 1 < nin - 1 && isref) next = mg_owner(ref + 128 * (n + 1)) == role ? ins[n + 1] : 0x1F;
        else if (mg_owner(ram) == role && !(R(0x80) & 0x80)) next = bot(ram);
        pins(next, 1);
    }
    printf("EVERY FRAME:"); for (int i = 0; i < 600; i++) if (eng_hist[i]) printf(" %d:x%d", i, eng_hist[i]); printf("\n");
    for (int b = 0; b < 2; b++) for (int i = 0; i < 400; i++) if (hist[b][i]) printf("LINES %s %d: %d\n", b ? "match" : "screens", i, hist[b][i]);
    printf("SUMMARY role %d frames %d..%d: putting %d stalls %d (most %d) | watching %d stalls %d in %d pauses (most %d) | start %d turns %d | reqs %d snaps %d | %d differ from stock%s\n",
           role, start, n, runs[1], stalls[1], most[1], runs[0], stalls[0], longs, most[0], startstall, turnstall, reqs, snaps_, bad, n < end ? " | SHORT" : "");
    (void)minleft;
}

int main(int argc, char **argv)
{
    char cfg[1024], data[1024];
    a2600session_paths p;
    a2600session_start_opts o;
    a2600session *s;
    int probes[8], snaps[64], nprobe, nsnap, frames, hist[400] = { 0 };
    int mode = 0, framepc = 0xF0BB, wantbank = -1, pbank = -1, stallp = 0, diffsw = 0, role = 0;
    int cf = -1, ca = 0, cv = 0, tra = 0, trb = -9, idle = 0;
    FILE *ramout = NULL, *inout = NULL, *stream = NULL;
    uint64_t fstart = 0;
    long long pmin[8], pmax[8];
    int pseen[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };
    int plmin[8], plmax[8], pcmax[8], ptmin[8], pover[8];

    if (argc < 4) { fprintf(stderr, "usage: mgprobe OUTDIR ROM FRAMES [LIBFUJINET RUNTIME]\n"); return 2; }
    frames = atoi(argv[3]);
    outd = argv[1];
    if (argc > 5) {
        char lp[1024];
        snprintf(lp, sizeof lp, "%s/probe.log", argv[1]);
        lg = fopen(lp, "w");
    }
    if (getenv("MODE")) mode = !strcmp(getenv("MODE"), "solo") ? 1 : !strcmp(getenv("MODE"), "clock") ? 2 : !strcmp(getenv("MODE"), "play") ? 3 : 0;
    if (mode == 1) { framepc = 0x10BB; wantbank = 1; }
    if (getenv("FRAMEPC")) framepc = (int)strtol(getenv("FRAMEPC"), NULL, 16);
    if (getenv("BANK")) wantbank = atoi(getenv("BANK"));
    if (getenv("PBANK")) pbank = atoi(getenv("PBANK"));
    if (getenv("ROLE")) role = atoi(getenv("ROLE"));
    if (getenv("STALLP")) stallp = atoi(getenv("STALLP"));
    if (getenv("DIFFSW")) diffsw = atoi(getenv("DIFFSW"));
    if (getenv("SEED")) rng = (uint32_t)atoi(getenv("SEED"));
    if (getenv("CORRUPT")) sscanf(getenv("CORRUPT"), "%d:%x:%x", &cf, &ca, &cv);
    if (getenv("TRACE")) sscanf(getenv("TRACE"), "%d,%d", &tra, &trb);
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (getenv("RAMOUT")) ramout = fopen(getenv("RAMOUT"), "wb");
    if (getenv("INOUT")) inout = fopen(getenv("INOUT"), "wb");
    if (getenv("STREAM")) stream = fopen(getenv("STREAM"), "wb");
    nprobe = parse_list(getenv("PROBES"), probes, 8, 16);
    nsnap = parse_list(getenv("SNAP"), snaps, 64, 10);
    if (getenv("ININ")) {
        FILE *f = fopen(getenv("ININ"), "rb");
        ins = (uint8_t *)malloc(1 << 20); nin = (int)fread(ins, 1, 1 << 20, f); fclose(f);
        if (mode & 1) f = fopen(getenv("REFRAM"), "rb");
        if (mode & 1) ref = (uint8_t *)malloc(1 << 27), nref = (int)fread(ref, 128, 1 << 20, f), fclose(f);
    }
    for (int k = 0; k < 8; k++) {
        pmin[k] = 1LL << 40; pmax[k] = -1; plmin[k] = 999; plmax[k] = pcmax[k] = -1;
        ptmin[k] = 999; pover[k] = 0;
    }

    snprintf(cfg, sizeof cfg, "%s/cfg", argv[1]);
    snprintf(data, sizeof data, "%s/data", argv[1]);
    memset(&p, 0, sizeof p);
    p.config_dir = cfg;
    p.data_dir = data;
    if (argc > 5) { p.fujinet_lib = argv[4]; p.fujinet_runtime_src = argv[5]; }
    s = a2600session_new(&p);
    a2600session_default_opts(s, &o);
    o.cart_path = argv[2];
    o.tv_format = A2600_TV_NTSC;
    o.enable_audio = 0;
    o.enable_gamepad = 0;
    o.enable_fujinet = argc > 5;
    o.external_fujinet = 0;
    if (a2600session_start(s, &o) != 0) { printf("start: %s\n", a2600session_last_error(s)); return 1; }
    if (argc > 5) eng_pace = 16688;
    int bps[9], rc = 0;
    bps[0] = framepc;
    for (int k = 0; k < nprobe; k++) bps[k + 1] = probes[k];
    a2600session_host(s)->withStella([&](OSystem &os) {
    E = &os;
    if (mode < 2) E->console().system().reset();      /* the session has run a few frames of its own */
    if (diffsw) { E->debugger().riotDebug().diffP0(1); E->debugger().riotDebug().diffP1(1); }

    if (mode == 3) { play(role, frames, ramout, stream); if (ramout) fclose(ramout); fflush(NULL); return 0; }
    int f = -1, lastfc = -1, si = 0, n = -1, nstall = 0, bad = 0, turns = 0, holes = 0, over = 0;
    int feed = 0, feeding = 0, last_owner = 0, drained = 0, fedturn = 0;
    bot_reset();
    while (f < frames) {
        int pc = eng_run(bps, nprobe + 1);
        if (pc < 0) { printf("TIMEOUT at frame %d\n", f); break; }
        uint8_t tim[2], ram[128], bank = 0xFF;
        tim[1] = E->debugger().riotDebug().timint();
        tim[0] = E->debugger().riotDebug().intim();
        if (wantbank >= 0 || pbank >= 0) bank = eng_bank();
        if (pc != framepc) {
            if (pbank >= 0 && bank != pbank) continue;
            for (int k = 0; k < nprobe; k++)
                if (pc == probes[k] && n >= 0 && pseen[k] != f) {
                    pseen[k] = f;         /* the first hit in the frame: a spin's top */
                    long long c = (long long)(now_.cycles - fstart);
                    if (c < pmin[k]) pmin[k] = c;
                    if (c > pmax[k]) pmax[k] = c;
                    if (now_.line < plmin[k]) plmin[k] = now_.line;
                    if (now_.line > plmax[k]) plmax[k] = now_.line;
                    if (now_.cyc > pcmax[k]) pcmax[k] = now_.cyc;
                    if (tim[1] & 0x80) pover[k]++;
                    else if (tim[0] < ptmin[k]) ptmin[k] = tim[0];
                }
            continue;
        }
        if (wantbank >= 0 && bank != wantbank) continue;
        f++;
        eng_ram(ram);
        if (n >= 0 || mode == 2) {
            if (lastfc >= 0 && now_.frame == lastfc + 1 && now_.last > 0 && now_.last < 400) {
                hist[now_.last]++;
                if (now_.last != 262) printf("ODD %d lines before frame %d\n", now_.last, f);
            }
        }
        lastfc = now_.frame;
        fstart = now_.cycles;
        if (si < nsnap && f == snaps[si]) { save_ppm(argv[1], f); si++; }
        if (mode == 0) {
            if (n < 0) {
                if (f == 0) pins(0x1F, 3);
                if (f == 5 || f == 6) E->debugger().riotDebug().select(f != 5);
                if (f == 10 || f == 11) E->debugger().riotDebug().reset(f != 10);
                if (R(0x80) != 0) continue;
                if (R(0x8F) != 2) { printf("not the two-player game ($8F=%d)\n", R(0x8F)); break; }
                /* what the attract screen leaves behind that a match does not */
                eng_poke(0xAC, 0); R(0xAC) = 0;
                for (int a = 0xBB; a <= 0xC1; a++) { eng_poke((uint16_t)a, 0); R(a) = 0; }
            }
            n++;
            if (n == cf) { eng_poke((uint16_t)ca, (uint8_t)cv); R(ca) = (uint8_t)cv; }
            if (getenv("SOLVE") && !(R(0x80) & 0x80) && (n == 0 || ((R(0x91) != bt_owner || R(0x92) != bt_hole) &&
                    !(R(0xBB) | R(0xBD) | R(0xBE) | R(0xBF))))) {
                rng = solve(ram, framepc);
                bot_reset();
                lastpins = -1;
            }
            if (ins && n >= nin) break;
            int in = ins ? ins[n] : bot(ram);
            pins(in, 3);
            if (ramout) fwrite(ram, 1, 128, ramout);
            if (inout) { uint8_t b = (uint8_t)in; fwrite(&b, 1, 1, inout); }
            if (R(0x91) != last_owner) { turns++; last_owner = R(0x91); }
            if (R(0x92) > holes) holes = R(0x92);
            if (R(0x80) & 0x80) { if (++over > 200) { printf("GAME OVER at %d\n", n); break; } }
        } else if (mode == 1) {
            /* the ring, both ways; then this frame's record */
            int stalled = R(MG_FLG) & MG_F_STALL, live = R(MG_FLG) & MG_F_LIVE;
            if (!stalled) {
                n++;
                if (n == 0)     /* start where the recording did: attract leaves $A5-$A8, $AB behind */
                    for (unsigned k = 0; k < sizeof mg_cells; k++) {
                        int a = mg_cells[k];
                        eng_poke(a, mg_cell(ref, a)); R(a) = mg_cell(ref, a);
                    }
                if (n + 2 >= nref || n + 2 >= nin) { printf("END of the recording at %d\n", n); break; }
                if (n == cf) { eng_poke((uint16_t)ca, (uint8_t)cv); R(ca) = (uint8_t)cv; }
                if (ramout) fwrite(ram, 1, 128, ramout);
                int badcell = mg_state_differs(ram, ref + 128 * n);
                if (badcell) {
                    if (bad++ < 5) printf("DIFF at frame %d: $%02X is %02X, stock %02X\n", n, badcell, R(badcell), ref[128 * n + badcell - 0x80]);
                }
                /* the input this frame runs on, against the recording */
                int got = (R(MG_WSTK) >> 4) | (R(MG_WFIR) >> 7 << 4);
                if (got != ins[n] && bad++ < 5) printf("INPUT at frame %d: %02X, recorded %02X\n", n, got, ins[n]);
            } else nstall++;
            if (n >= tra && n < trb) {
                printf("n %d fc %d %s FLG %02X %02X CTLB %02X ring %d@%d cur %02X run %d crc %02X/%02X own %d:", n, now_.frame, stalled ? "stall" : "RUN  ",
                       R(MG_FLG), R(MG_FLG2), R(MG_CTLB), R(MG_RN), R(MG_RH), R(MG_RCUR), R(MG_RRUN), mg_crc(ram), n >= 0 ? mg_crc(ref + 128 * n) : 0, mg_owner(ram));
                for (int k = 0; k < R(MG_RN) && k < 16; k++) printf(" %02X", R(MG_RING + ((R(MG_RH) + k) & 15)));
                printf("\n");
            }
            if (bad > 5 || (stalled && ++idle > 900)) { printf("GIVING UP at %d: %s\n", n, bad > 5 ? "too many differences" : "900 stalls in a row"); bad++; break; }
            if (!stalled) idle = 0;
            /* pins: the input the NEXT frame samples, in this one's overscan */
            if (n + 1 < nin) pins(n + 1 < nref && mg_owner(ref + 128 * (n + 1)) == role ? ins[n + 1] : 0x1F, 1);
            int serve = (int)(srnd() % 1000) >= stallp;
            if (live || (R(MG_FLG) & (MG_F_RTX | MG_F_TURNP))) {
                if (serve && (R(MG_FLG) & MG_F_RTX) && R(MG_RN)) {
                    int h = R(MG_RH), c = R(MG_RN), k;
                    if (c > 8) c = 8;
                    for (k = 0; k < c; k++) {
                        uint8_t b = R(MG_RING + ((h + k) & 15));
                        if (stream) fwrite(&b, 1, 1, stream);
                        drained++;
                    }
                    eng_poke(MG_RH, (uint8_t)((h + c) & 15));
                    eng_poke(MG_RN, (uint8_t)(R(MG_RN) - c));
                }
                feeding = 0;
            } else {
                if (!feeding) { feeding = 1; feed = n + 1; fedturn = 0; qn = 0; }
                /* encode the recording from `feed` on, as the wire has it */
                while (qn < 64 && !fedturn && feed < nin - 1 && feed < nref - 1) {
                    if (mg_turn_over(ref + 128 * feed, 1 - role)) {
                        qput(MG_WC_TURN); qput(mg_crc(ref + 128 * feed)); fedturn = 1; break;
                    }
                    if ((feed & 63) == 7) { qput(MG_WC_CHECK); qput(mg_crc(ref + 128 * feed)); }
                    int run = 1;
                    while (run < 8 && feed + run < nin && ins[feed + run] == ins[feed] &&
                           !mg_turn_over(ref + 128 * (feed + run), 1 - role) && ((feed + run) & 63) != 7) run++;
                    qput((run - 1) << 5 | ins[feed]);
                    feed += run;
                }
                int rn = R(MG_RN), rh = R(MG_RH), put = 0;
                while (serve && qn && rn < 16 && put < 8) {
                    eng_poke((uint16_t)(MG_RING + ((rh + rn) & 15)), q[qh]);
                    qh = (qh + 1) & 255; qn--; rn++; put++;
                }
                if (put) eng_poke(MG_RN, (uint8_t)rn);
            }
            if (R(MG_CTLB)) { printf("CONTROL $%02X out at frame %d\n", R(MG_CTLB), n); eng_poke(MG_CTLB, 0); bad++; }
            if (R(0x91) != last_owner) { turns++; last_owner = R(0x91); }
            if (R(0x92) > holes) holes = R(0x92);
        }
    }
    if (n < 0) n = f;
    for (int i = 0; i < 400; i++) if (hist[i]) printf("LINES %d: %d\n", i, hist[i]);
    printf("FRAMES %d run, %d stalls, %d turns, hole %d, %d bytes sent\n", n + (mode != 2), nstall, turns, holes + 1, drained);
    if (mode == 1) printf("%s: %d frames differ from stock\n", bad ? "FAIL" : "PASS", bad);
    for (int k = 0; k < nprobe; k++)
        printf("PROBE %04X: since clock %lld..%lld, line %d..%d, max cycle %d, least ticks left %d, past timer %d\n",
               probes[k], pmin[k], pmax[k], plmin[k], plmax[k], pcmax[k], ptmin[k], pover[k]);
    if (ramout) fclose(ramout);
    if (inout) fclose(inout);
    if (stream) fclose(stream);
    fflush(NULL);
    rc = mode == 1 && bad ? 1 : 0;
    return 0;
    });
    _Exit(rc);
}
