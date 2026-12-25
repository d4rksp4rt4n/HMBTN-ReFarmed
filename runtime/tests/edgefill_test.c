/* in_view(): the version without divisions against the original (division) version, on random and
 * edge-case inputs; and the claim that a part the whole-part test rejects has no polygon in view.
 * Includes edgefill.c itself, so the function tested is the one the game runs.
 * build: see tools/run_tests.py (edgefill_test) */
#include "../edgefill.c"
#include <stdio.h>

/* ---- stubs for what edgefill.c needs from the rest of the runtime ---- */
uint8_t g_ram[0x200000];
Config g_cfg;
uint32_t g_cycle_scale;
int g_view2_run;
void call_addr(CPU *c, uint32_t addr) { (void)c; (void)addr; }
const char *exe_dir_path(void) { return ""; }
void log_msg(int level, const char *fmt, ...) { (void)level; (void)fmt; }
const uint16_t *gpu_vram(void) { return NULL; }
int texpack_write_png(const char *path, int w, int h, const uint16_t *px) { (void)path; (void)w; (void)h; (void)px; return 0; }
void queenbed_apply(void) {}
uint32_t mem_read8_slow(uint32_t a) { (void)a; return 0; }
uint32_t mem_read16_slow(uint32_t a) { (void)a; return 0; }
uint32_t mem_read32_slow(uint32_t a) { (void)a; return 0; }
void mem_write16_slow(uint32_t a, uint32_t v) { (void)a; (void)v; }
void mem_write32_slow(uint32_t a, uint32_t v) { (void)a; (void)v; }

/* ---- the original in_view, as it was before (a division per corner) ---- */
static int in_view_ref(const View *v, int x0, int x1, int y0, int y1, int z0, int z1) {
    int out_l = 1, out_r = 1, out_u = 1, out_d = 1, depth = 0x7FFFFFFF, front = 0, behind = 0;
    for (int k = 0; k < 8; k++) {
        int64_t x = k & 1 ? x1 : x0, z = k & 2 ? z1 : z0, y = k & 4 ? y1 : y0;
        int64_t vx = v->t[0] + ((v->r[0] * x + v->r[1] * y + v->r[2] * z) >> 12);
        int64_t vy = v->t[1] + ((v->r[3] * x + v->r[4] * y + v->r[5] * z) >> 12);
        int64_t vz = v->t[2] + ((v->r[6] * x + v->r[7] * y + v->r[8] * z) >> 12);
        if (vz < 64) { behind = 1; continue; }
        front = 1;
        if (vz < depth) depth = (int)vz;
        int64_t sx = vx * v->h / vz, sy = vy * v->h / vz;
        if (sx >= v->left - MARGIN) out_l = 0;
        if (sx <= v->right + MARGIN) out_r = 0;
        if (sy >= v->top - MARGIN) out_u = 0;
        if (sy <= v->bottom + MARGIN) out_d = 0;
    }
    if (!front || (!behind && (out_l || out_r || out_u || out_d))) return -1;
    return depth;
}

static uint64_t rs = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)(rs >> 20); }
static int32_t rr(int32_t lo, int32_t hi) { return lo + (int32_t)(rnd() % (uint32_t)(hi - lo + 1)); }   /* hi - lo + 1 < 2^32 */
static int32_t edge(const int32_t *e, int n) { return e[rnd() % (unsigned)n]; }

/* does any step of the reference overflow int64? (then C leaves the result open: not required to agree) */
static int ref_overflows(const View *v, int x0, int x1, int y0, int y1, int z0, int z1) {
    for (int k = 0; k < 8; k++) {
        __int128 x = k & 1 ? x1 : x0, z = k & 2 ? z1 : z0, y = k & 4 ? y1 : y0;
        for (int a = 0; a < 2; a++) {
            __int128 s = (__int128)v->r[a * 3] * x + (__int128)v->r[a * 3 + 1] * y + (__int128)v->r[a * 3 + 2] * z;
            __int128 q = (__int128)v->t[a] + (s >> 12);
            __int128 lim = (__int128)1 << 62;
            if (s > lim || s < -lim || q * v->h > lim || q * v->h < -lim) return 1;
        }
    }
    return 0;
}

static void rand_view(View *v, int mode) {
    for (int k = 0; k < 9; k++) {
        static const int32_t e[] = {0, 4096, -4096, 32767, -32768, 1, -1, 2048, 5792};
        v->r[k] = mode == 0 ? rr(-4096, 4096) : mode == 1 ? (int16_t)rnd() : mode == 2 ? edge(e, 9) : rr(-32768, 32767);
    }
    if (mode == 4) { for (int k = 0; k < 9; k++) v->r[k] = (int32_t)rnd(); }             /* stress: beyond the GTE's 16 bits */
    static const int32_t te[] = {0, 63, 64, 65, -64, 1 << 20, -(1 << 20), 0x7FFFFFFF, (int32_t)0x80000000, 1000, 100000};
    for (int k = 0; k < 3; k++) v->t[k] = rnd() % 3 == 0 ? edge(te, 11) : mode == 4 ? (int32_t)rnd() : rr(-(1 << 22), 1 << 22);
    static const int32_t he[] = {1, 2, 64, 100, 255, 256, 500, 1000, 1023, 1024, 2000, 4096, 65535};
    v->h = rnd() % 3 == 0 ? edge(he, 13) : rr(1, mode == 4 ? 65535 : 2000);
    static const int32_t be[] = {0, 1, -1, 47, 48, 49, -47, -48, -49, 160, -160, 214, -214, 320, -320, 240, 100, -100, 4095, -4096};
    int32_t b[4];
    for (int k = 0; k < 4; k++) b[k] = rnd() % 2 ? edge(be, 20) : rr(-2000, 2000);
    v->left = b[0]; v->right = b[1]; v->top = b[2]; v->bottom = b[3];
}

static void rand_box(int *c, int mode) {   /* x0 x1 y0 y1 z0 z1 */
    static const int e[] = {0, 1, -1, 99999, -99999, 32767, -32768, 65535, 100, -100, 1600, -1600, 8000, -8000};
    for (int a = 0; a < 3; a++) {
        int p, q;
        if (mode == 4) { p = (int)rnd(); q = (int)rnd(); }
        else if (rnd() % 4 == 0) { p = e[rnd() % 14]; q = e[rnd() % 14]; }
        else { p = rr(-40000, 40000); q = p + rr(0, rnd() % 2 ? 300 : 20000); }
        if (p > q) { int t = p; p = q; q = t; }
        c[2 * a] = p; c[2 * a + 1] = q;
    }
}

int main(void) {
    long n_ok = 0, n_bad = 0, n_skip = 0, n_cases[5] = {0}, bad_cases[5] = {0}, n_front = 0, n_visible = 0, n_behind = 0;
    for (int mode = 0; mode < 5; mode++) {
        long iters = mode == 4 ? 400000 : 1000000;
        for (long i = 0; i < iters; i++) {
            View v; int b[6];
            rand_view(&v, mode);
            rand_box(b, mode);
            int ref = in_view_ref(&v, b[0], b[1], b[2], b[3], b[4], b[5]);
            int got = in_view(&v, b[0], b[1], b[2], b[3], b[4], b[5]);
            n_cases[mode]++;
            if (ref >= 0) n_visible++;
            if (ref == got) { n_ok++; continue; }
            if (ref_overflows(&v, b[0], b[1], b[2], b[3], b[4], b[5])) { n_skip++; continue; }
            n_bad++; bad_cases[mode]++;
            if (n_bad <= 10) printf("MISMATCH mode %d: ref %d new %d  r=%d,%d,%d,%d,%d,%d,%d,%d,%d t=%d,%d,%d h=%d lrtb=%d,%d,%d,%d box=%d %d %d %d %d %d\n", mode, ref, got,
                   v.r[0], v.r[1], v.r[2], v.r[3], v.r[4], v.r[5], v.r[6], v.r[7], v.r[8], v.t[0], v.t[1], v.t[2], v.h, v.left, v.right, v.top, v.bottom, b[0], b[1], b[2], b[3], b[4], b[5]);
        }
    }
    (void)n_front; (void)n_behind;
    printf("in_view new vs original: %ld cases, %ld agree, %ld differ only where the original overflows int64 (open in C), %ld DIFFER\n",
           n_ok + n_skip + n_bad, n_ok, n_skip, n_bad);
    printf("  (%ld of the cases were in view; per mode: ", n_visible);
    for (int m = 0; m < 5; m++) printf("%ld/%ld ", bad_cases[m], n_cases[m]);
    printf("differ/total)\n");

    /* the whole-part test: a part box (middle c, half sizes h, as part_boxes makes them) the picture widened by 16 dots
     * rejects => no polygon inside it is in the normal view. Violations per projection distance h. */
    long viol[6] = {0}, rej[6] = {0}, tot[6] = {0};
    static const int hmax[6] = {512, 1024, 1536, 2048, 4096, 65535};
    for (int hb = 0; hb < 6; hb++) {
        for (long i = 0; i < 500000; i++) {
            View v; rand_view(&v, rnd() % 2 ? 0 : 1);
            v.h = rr(hb ? hmax[hb - 1] + 1 : 1, hmax[hb]);
            for (int k = 0; k < 4; k++) { int32_t *p = k == 0 ? &v.left : k == 1 ? &v.right : k == 2 ? &v.top : &v.bottom; if (rnd() % 2) *p = (k & 1 ? 1 : -1) * rr(0, 700); }
            int lo[3], hi[3], pc[3], ph[3];
            for (int a = 0; a < 3; a++) { lo[a] = rr(-3000, 3000); hi[a] = lo[a] + rr(0, rnd() % 2 ? 100 : 3000); pc[a] = (lo[a] + hi[a]) / 2; ph[a] = (hi[a] - lo[a] + 1) / 2; }
            View wide = v; wide.left -= 16; wide.right += 16; wide.top -= 16; wide.bottom += 16;
            tot[hb]++;
            if (in_view(&wide, pc[0] - ph[0] - 1, pc[0] + ph[0] + 1, pc[1] - ph[1] - 1, pc[1] + ph[1] + 1, pc[2] - ph[2] - 1, pc[2] + ph[2] + 1) >= 0) continue;
            rej[hb]++;
            for (int j = 0; j < 6; j++) {                       /* polygons: any box inside the part's */
                int l[3], h[3];
                for (int a = 0; a < 3; a++) { l[a] = rr(lo[a], hi[a]); h[a] = rr(l[a], hi[a]); }
                if (in_view_ref(&v, l[0], h[0], l[1], h[1], l[2], h[2]) >= 0) { viol[hb]++; break; }
            }
        }
    }
    /* targeted: parts right at the edge of the widened picture, near the camera (where the rounding of the corners weighs most) */
    long tviol[6] = {0}, trej[6] = {0}, ttot[6] = {0};
    for (int hb = 0; hb < 6; hb++) {
        for (long i = 0; i < 700000; i++) {
            View v;
            v.r[0] = v.r[4] = v.r[8] = 4096 + rr(-60, 60); v.r[1] = rr(-400, 400); v.r[2] = rr(-400, 400); v.r[3] = rr(-400, 400);
            v.r[5] = rr(-400, 400); v.r[6] = rr(-400, 400); v.r[7] = rr(-400, 400);
            v.h = rr(hb ? hmax[hb - 1] + 1 : 1, hmax[hb] > 8192 ? 8192 : hmax[hb]);
            v.left = -rr(100, 330); v.right = rr(100, 330); v.top = -rr(80, 240); v.bottom = rr(80, 240);
            for (int k = 0; k < 3; k++) v.t[k] = rr(-3000, 3000);
            int lo[3], hi[3], pc[3], ph[3];
            for (int a2 = 0; a2 < 3; a2++) { lo[a2] = rr(-1500, 1500); hi[a2] = lo[a2] + rr(0, rnd() % 2 ? 6 : 300); pc[a2] = (lo[a2] + hi[a2]) / 2; ph[a2] = (hi[a2] - lo[a2] + 1) / 2; }
            /* put the part's middle where its projection lands near a side of the widened picture */
            int side = (int)(rnd() % 4);
            int vz = rr(64, 600);
            v.t[2] = vz - (int)(((int64_t)v.r[6] * pc[0] + (int64_t)v.r[7] * pc[1] + (int64_t)v.r[8] * pc[2]) >> 12);
            int target = (side == 0 ? v.left : side == 1 ? v.right : side == 2 ? v.top : v.bottom) + (side & 1 ? 16 + 48 : -(16 + 48)) + rr(-30, 30);
            int a_ = side < 2 ? 0 : 1;
            int64_t want = (int64_t)target * vz / v.h;
            v.t[a_] = (int)(want - (((int64_t)v.r[a_ * 3] * pc[0] + (int64_t)v.r[a_ * 3 + 1] * pc[1] + (int64_t)v.r[a_ * 3 + 2] * pc[2]) >> 12));
            View wide = v; wide.left -= 16; wide.right += 16; wide.top -= 16; wide.bottom += 16;
            ttot[hb]++;
            if (in_view(&wide, pc[0] - ph[0] - 1, pc[0] + ph[0] + 1, pc[1] - ph[1] - 1, pc[1] + ph[1] + 1, pc[2] - ph[2] - 1, pc[2] + ph[2] + 1) >= 0) continue;
            trej[hb]++;
            for (int j = 0; j < 8; j++) {
                int l[3], h[3];
                for (int a2 = 0; a2 < 3; a2++) { l[a2] = rr(lo[a2], hi[a2]); h[a2] = rr(l[a2], hi[a2]); if (j == 0) { l[a2] = lo[a2]; h[a2] = hi[a2]; } }
                if (in_view_ref(&v, l[0], h[0], l[1], h[1], l[2], h[2]) >= 0) { tviol[hb]++; break; }
            }
        }
    }
    printf("whole-part rejection, targeted at the picture's edge (z 64..600), by projection distance h:\n");
    for (int hb = 0; hb < 6; hb++) printf("  h %5d..%5d: %8ld parts rejected of %8ld, with a polygon in view anyway: %ld\n", hb ? hmax[hb - 1] + 1 : 1, hmax[hb] > 8192 ? 8192 : hmax[hb], trej[hb], ttot[hb], tviol[hb]);
    printf("whole-part rejection (16-dot slack) vs the polygons inside, by projection distance h:\n");
    long vt = 0;
    for (int hb = 0; hb < 6; hb++) { printf("  h %5d..%5d: %8ld parts rejected of %8ld, parts with a polygon in view anyway: %ld\n", hb ? hmax[hb - 1] + 1 : 1, hmax[hb], rej[hb], tot[hb], viol[hb]); vt += viol[hb]; }
    long tv = 0; for (int hb = 0; hb < 6; hb++) tv += tviol[hb];
    printf("in_view: %ld cases agree with the division version (%ld differ); whole-part test: %ld polygons in view in rejected parts\n", n_ok + n_skip, n_bad, vt + tv);
    return n_bad || vt || tv ? 1 : 0;
}
