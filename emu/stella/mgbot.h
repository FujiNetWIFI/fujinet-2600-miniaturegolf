/* mgbot.h -- a bot that plays Miniature Golf from its RAM: it walks the club
 * to a spot behind the ball, hits, and waits. Its aim is off by a random
 * amount, more so with every stroke, which is how it gets round the walls. A
 * function of the RAM and `rng` alone. Returns the wire's low five bits. */
static int bt_tx, bt_ty, bt_plan, bt_wait, bt_fire, bt_strokes, bt_owner, bt_hole, bt_rs, bt_rn;
static void bot_reset(void) { bt_plan = bt_wait = bt_fire = bt_strokes = 0; bt_owner = bt_hole = -1; }

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static int bot(const uint8_t *ram)
{
#define B(a) ((int)ram[(a) - 0x80])
    int in = 0x1F, owner = B(0x91), sound = B(0xBB) | B(0xBD) | B(0xBE) | B(0xBF);
    if (B(0x80) & 0x80) return in;
    if (owner != bt_owner || B(0x92) != bt_hole) {
        /* the last player's console plays on, hands off, till the sound ends */
        if (bt_owner >= 0 && sound) return in;
        bt_owner = owner; bt_hole = B(0x92); bt_plan = bt_fire = bt_wait = bt_strokes = 0;
    }
    if (B(0xA9) | B(0xAA)) {            /* rolling: wander, sometimes fire */
        bt_plan = 0;
        if (--bt_rn <= 0) {
            static const int pick[9] = { 0xF, 0xE, 0xD, 0xB, 0x7, 0xA, 0x6, 0x9, 0x5 };
            bt_rs = pick[rnd() % 9] | (rnd() % 5 ? 0x10 : 0);
            bt_rn = 1 + (int)(rnd() % 30);
        }
        return bt_rs;
    }
    if (bt_fire > 0) { bt_fire--; return bt_fire >= 3 ? 0x0F : 0x1F; }
    int bx = B(0x9D), by = B(0x97), cx = B(0x9C), cy = B(0x96);
    if (!bt_plan) {
        int dx = B(0x9A) - bx, dy = B(0x94) - by;
        int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, m = ax > ay ? ax : ay, v, vx, vy;
        if (m == 0) m = 1;
        v = 4 + (int)(rnd() % 14);
        vx = dx * v / m; vy = dy * v / m;
        if (bt_strokes > 1) {
            int j = 2 + bt_strokes; if (j > 14) j = 14;
            vx += (int)(rnd() % (2 * j + 1)) - j; vy += (int)(rnd() % (2 * j + 1)) - j;
        }
        if (!vx && !vy) vx = 5;
        bt_tx = clampi(bx - 4 * vx, 3, 0x9D); bt_ty = clampi(by - 4 * vy, 0, 0x56);
        if (bt_tx == bx && bt_ty == by) bt_tx = bx > 80 ? bx - 40 : bx + 40;
        bt_plan = 1; bt_wait = 0;
    }
    if (cx < bt_tx) in &= ~8; else if (cx > bt_tx) in &= ~4;
    if ((in & 0xC) == 0xC) { if (cy < bt_ty) in &= ~1; else if (cy > bt_ty) in &= ~2; }
    if (in == 0x1F || ++bt_wait > 900) { bt_fire = 6; bt_plan = 0; bt_strokes++; return 0x1F; }
    return in;
}
