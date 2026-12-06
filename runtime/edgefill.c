/* Widescreen: the ground carried on past the edge of the area (edgefill).
 *
 * An area's ground is one model (80128818: +0 the TMD, +4 a point for each of its objects), drawn by
 * the model renderer 8001C0D4: its objects are the cells of a grid of 1600 (x, z; a few layers in y)
 * sharing one vertex pool, each a list of polygons that 8001C37C draws (a0 the object table, a1 the
 * object). Past the last cell there is nothing. The game's camera stops where a 4:3 view stays inside
 * the area, so the console never shows it, but a wider view does: black wedges at the sides, at the
 * corners of the picture where the edge of the area comes into view.
 *
 * After the renderer has drawn the area (edge_fill, a site hook before its last call, 8001C194), the
 * ground of each column of cells at the edge (no column next to it on that side) is drawn again
 * outside it, shifted outward one, two, ... times (and diagonally from the corners) by the size of
 * that ground (1600 for a whole cell), wherever the area has no ground of its own on most of the spot:
 * through the game's own 8001C37C, one polygon at a time (an object of one polygon on the stack), with
 * the GTE translation moved by R (dx, dy, dz). So the copies are sorted, culled, drawn (and in-between
 * pictures made) like the area itself. dy carries on the rise of the ground across the column (outer
 * side - inner side, up to RISE_MAX a cell), so a copy meets a raised edge (the bank along the farm's
 * south side) instead of leaving a step with black under it.
 *
 * - The ground: polygons at most 45 degrees steep, with no such polygon under their middle and at
 *   most HIGH_MAX above the column's lowest (grass, roads, water, banks; not walls, fences, lamp posts,
 *   hedge tops or roofs). Worked out once per area (every area is loaded at the same place, so it is
 *   known by a hash of its objects, points and some of its data).
 * - What it can't fill: holes in a cell of the area (a cell with ground on part of it only, as at the
 *   town's east end), and black further out than REACH cells.
 * - Only copies that can be in the view (a corner of their box in front of the camera and inside the
 *   widened picture, with a margin), one per spot of the grid, nearest first.
 * - Only in the open-air areas (AREA_KIND, outdoor_kinds): copies of a room's floor would show outside
 *   its walls. Not while farmer 2's view is drawn.
 * - The game's primitive buffer (96000 bytes a frame, no check of its own) is used up to PRIM_KEEP from
 *   its end; the area takes 27-52 KB, the rest of the frame a few hundred bytes.
 * - No game time (g_cycle_scale 0), and the registers, the GTE, the polygon count (gp+628) and the
 *   words on the stack it uses are put back: only the primitive buffer and the ordering table differ,
 *   so the game plays the same, but recordings and co-op carry the option (edgefill). */
#include "psx.h"
#include "psx_recomp.h"
#include "gte.h"
#include <stdlib.h>
#include <string.h>

#define AREA_KIND 0x800A0466u     /* halfword: the kind of area */
#define DRAW_SET 0x8005E3C0u      /* -> the frame's drawing set: +280 its primitive buffer's next free byte, +292 its start */
#define PRIM_ROOM 96000u
#define PRIM_KEEP 16000u
#define PART_DRAW 0x8001C37Cu     /* draws one object (a0 the object table, a1 the object) */
#define SAVED_SP 0x1F8003FCu      /* the model renderer runs on the scratchpad; the stack it left is here */
#define GP_POLYS 628u             /* gp+628: polygons drawn by the renderer (its result) */
#define CELL 1600
#define REACH 5                   /* copies outward, at most */
#define MARGIN 48                 /* picture units around the view */
#define RISE_MAX 400              /* the most a copy is raised or lowered by, a cell further */
#define HIGH_MAX 600              /* ground is at most this far above the column's lowest */
#define MAX_COLS 1024
#define MAX_POLYS 32768
#define MAX_COPIES 4096
#define SPOTS 8192

/* the open-air areas, by AREA_KIND: 1 the farm, 8 the village by the farm (Ranch, the Poultry Farm
 * road), 12 the way up the mountain, 20, 26, 29 and 39 the town's streets, 34 the road from the
 * farm, 42 Rose Square, 48 the Poultry Farm. The house (2), the barn and coop (5, 4), the greenhouse
 * (6) and the town's houses are rooms. Not listed: no fill (as before). */
static const int16_t outdoor_kinds[] = {1, 8, 12, 20, 26, 29, 34, 39, 42, 48};

typedef struct { int16_t x, z; int x0, x1, y0, y1, z0, z1, first, count, rise_x, rise_z; } Column;
typedef struct { int col, dx, dy, dz, depth; } Copy;

static Column cols[MAX_COLS];
static int ncols;
static struct { uint32_t off; uint16_t part; } polys[MAX_POLYS];
static int npolys;
static uint32_t area_hash;
static int area_n = -1;

/* a polygon packet of the renderer's kinds (header & FDFF0000: mode, flag 1 = no light): its size
 * and where its vertex numbers are (halfwords; vo[3] -1 for a triangle) */
static int packet(uint32_t h, int vo[4]) {
    static const struct { uint16_t k, size; int8_t v[4]; } kinds[] = {
        {0x2101, 16, {8, 10, 12, -1}},  {0x3101, 24, {16, 18, 20, -1}}, {0x2501, 28, {20, 22, 24, -1}},
        {0x3501, 36, {28, 30, 32, -1}}, {0x2901, 16, {8, 10, 12, 14}},  {0x3901, 28, {20, 22, 24, 26}},
        {0x2D01, 32, {24, 26, 28, 30}}, {0x3D01, 44, {36, 38, 40, 42}}};
    uint16_t k = (uint16_t)((h & 0xFDFF0000u) >> 16);
    for (size_t i = 0; i < sizeof kinds / sizeof kinds[0]; i++)
        if (kinds[i].k == k) {
            for (int j = 0; j < 4; j++) vo[j] = kinds[i].v[j];
            return kinds[i].size;
        }
    return 0;
}

/* a polygon's box; 1 = ground-like (at most 45 degrees steep, not tiny) */
static int poly_box(uint32_t table, uint32_t verts, uint32_t off, const int vo[4], int b[6]) {
    b[0] = b[2] = b[4] = 99999;
    b[1] = b[3] = b[5] = -99999;
    for (int k = 0; k < 4 && vo[k] >= 0; k++) {
        uint32_t v = verts + 8u * MEM_R16(table + off + (uint32_t)vo[k]);
        int p[3] = {(int16_t)MEM_R16(v), (int16_t)MEM_R16(v + 2u), (int16_t)MEM_R16(v + 4u)};
        for (int j = 0; j < 3; j++) {
            if (p[j] < b[2 * j]) b[2 * j] = p[j];
            if (p[j] > b[2 * j + 1]) b[2 * j + 1] = p[j];
        }
    }
    int size = b[1] - b[0] > b[5] - b[4] ? b[1] - b[0] : b[5] - b[4], rise = b[3] - b[2];
    return size >= 32 && (rise <= 8 || rise <= size);
}

static int floor_div(int a, int b) {
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

static int find_col(int x, int z) {
    for (int k = 0; k < ncols; k++)
        if (cols[k].x == x && cols[k].z == z) return k;
    return -1;
}

/* the area's ground, column by column */
static void build(uint32_t table, uint32_t points, int n) {
    static int box[4096][6];
    static uint32_t offs[4096];
    static int parts[4096];
    ncols = npolys = 0;
    for (int i = 0; i < n && ncols < MAX_COLS; i++) {
        int16_t x = (int16_t)MEM_R16(points + 8u * i), z = (int16_t)MEM_R16(points + 8u * i + 4u);
        if (find_col(x, z) < 0) { cols[ncols].x = x; cols[ncols].z = z; ncols++; }
    }
    for (int k = 0; k < ncols; k++) {
        Column *col = &cols[k];
        int nc = 0;
        for (int i = 0; i < n; i++) {
            if ((int16_t)MEM_R16(points + 8u * i) != col->x || (int16_t)MEM_R16(points + 8u * i + 4u) != col->z) continue;
            uint32_t obj = table + 28u * (uint32_t)i, verts = table + MEM_R32(obj), off = MEM_R32(obj + 16);
            int32_t np = (int32_t)MEM_R32(obj + 20);
            for (int j = 0; j < np; j++) {
                int vo[4], size = packet(MEM_R32(table + off), vo);
                if (!size) break;
                if (nc < 4096 && poly_box(table, verts, off, vo, box[nc])) { offs[nc] = off; parts[nc] = i; nc++; }
                off += (uint32_t)size;
            }
        }
        col->first = npolys;
        col->count = 0;
        col->x0 = col->z0 = col->y0 = 99999;
        col->x1 = col->z1 = col->y1 = -99999;
        int low = -99999;                                  /* the column's lowest ground (y grows downward) */
        for (int a = 0; a < nc; a++) if (box[a][3] > low) low = box[a][3];
        for (int a = 0; a < nc && npolys < MAX_POLYS; a++) {
            int cx = (box[a][0] + box[a][1]) / 2, cz = (box[a][4] + box[a][5]) / 2, under = 0;
            if (box[a][2] < low - HIGH_MAX) continue;      /* the top of a lamp post, a roof's ridge */
            for (int b = 0; b < nc && !under; b++)      /* another one lower (y grows downward) under its middle */
                under = b != a && box[b][2] > box[a][3] + 40 && box[b][0] <= cx && cx <= box[b][1] &&
                        box[b][4] <= cz && cz <= box[b][5];
            if (under) continue;
            polys[npolys].off = offs[a];
            polys[npolys].part = (uint16_t)parts[a];
            npolys++;
            col->count++;
            if (box[a][0] < col->x0) col->x0 = box[a][0];
            if (box[a][1] > col->x1) col->x1 = box[a][1];
            if (box[a][4] < col->z0) col->z0 = box[a][4];
            if (box[a][5] > col->z1) col->z1 = box[a][5];
            if (box[a][2] < col->y0) col->y0 = box[a][2];
            if (box[a][3] > col->y1) col->y1 = box[a][3];
        }
        /* the height of its ground along its four sides: a copy outward is raised or lowered by
         * the rise across it (outer side - inner side), so that it meets the edge (a bank at the
         * edge of the farm goes on rising gently); a rise over RISE_MAX (a cliff, a wall) not */
        int64_t sum[4] = {0}, cnt[4] = {0};
        for (int j = col->first; j < col->first + col->count; j++) {
            uint32_t obj = table + 28u * polys[j].part, verts = table + MEM_R32(obj);
            int vo[4];
            packet(MEM_R32(table + polys[j].off), vo);
            for (int q = 0; q < 4 && vo[q] >= 0; q++) {
                uint32_t vv = verts + 8u * MEM_R16(table + polys[j].off + (uint32_t)vo[q]);
                int x = (int16_t)MEM_R16(vv), y = (int16_t)MEM_R16(vv + 2u), z = (int16_t)MEM_R16(vv + 4u);
                int side[4] = {abs(x - col->x0) <= 50, abs(x - col->x1) <= 50, abs(z - col->z0) <= 50, abs(z - col->z1) <= 50};
                for (int s = 0; s < 4; s++) if (side[s]) { sum[s] += y; cnt[s]++; }
            }
        }
        int hgt[4];
        for (int s = 0; s < 4; s++) hgt[s] = cnt[s] ? (int)(sum[s] / cnt[s]) : 0;
        col->rise_x = cnt[0] && cnt[1] && abs(hgt[1] - hgt[0]) <= RISE_MAX ? hgt[1] - hgt[0] : 0;   /* x1 side - x0 side */
        col->rise_z = cnt[2] && cnt[3] && abs(hgt[3] - hgt[2]) <= RISE_MAX ? hgt[3] - hgt[2] : 0;
    }
}

/* the area has ground of its own on more than half of the box */
static int covered(int x0, int x1, int z0, int z1) {
    int64_t area = (int64_t)(x1 - x0) * (z1 - z0), on = 0;
    for (int k = 0; k < ncols; k++) {
        const Column *c = &cols[k];
        int ox = (x1 < c->x1 ? x1 : c->x1) - (x0 > c->x0 ? x0 : c->x0);
        int oz = (z1 < c->z1 ? z1 : c->z1) - (z0 > c->z0 ? z0 : c->z0);
        if (c->count && ox > 0 && oz > 0) on += (int64_t)ox * oz;
    }
    return on * 2 > area;
}

typedef struct { int32_t r[9], t[3], h, left, right, top, bottom; } View;   /* bounds: projection units about the centre */

/* the depth of the box (x0..x1, y0..y1, z0..z1) if it can be in the picture, else -1 */
static int in_view(const View *v, int x0, int x1, int y0, int y1, int z0, int z1) {
    int out_l = 1, out_r = 1, out_u = 1, out_d = 1, depth = 0x7FFFFFFF, front = 0, behind = 0;
    for (int k = 0; k < 8; k++) {
        int64_t x = k & 1 ? x1 : x0, z = k & 2 ? z1 : z0, y = k & 4 ? y1 : y0;
        int64_t vx = v->t[0] + ((v->r[0] * x + v->r[1] * y + v->r[2] * z) >> 12);
        int64_t vy = v->t[1] + ((v->r[3] * x + v->r[4] * y + v->r[5] * z) >> 12);
        int64_t vz = v->t[2] + ((v->r[6] * x + v->r[7] * y + v->r[8] * z) >> 12);
        if (vz < 64) { behind = 1; continue; }            /* near or behind: the sides can't rule it out */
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

static int by_depth(const void *a, const void *b) {
    return ((const Copy *)a)->depth - ((const Copy *)b)->depth;
}

static int outdoor(int kind) {
    for (size_t i = 0; i < sizeof outdoor_kinds / sizeof outdoor_kinds[0]; i++)
        if (outdoor_kinds[i] == kind) return 1;
    return 0;
}

void edge_fill(CPU *c) {
    if (!g_cfg.edgefill || !g_cfg.ws_w || g_view2_run || !outdoor((int16_t)MEM_R16(AREA_KIND))) return;
    uint32_t tmd = c->r[19], table = tmd + 12u;               /* s3: the TMD */
    int32_t n = (int32_t)MEM_R32(tmd + 8u);
    if (n <= 0 || n > 4096) return;
    uint32_t points = c->r[16] - 8u * (uint32_t)n;           /* s0 walked past the objects' points */

    uint32_t hash = 2166136261u;
    for (uint32_t a = 0; a < 28u * (uint32_t)n; a += 4) hash = (hash ^ MEM_R32(table + a)) * 16777619u;
    for (uint32_t a = 0; a < 8u * (uint32_t)n; a += 4) hash = (hash ^ MEM_R32(points + a)) * 16777619u;
    {
        uint32_t last = table + 28u * (uint32_t)(n - 1), verts = table + MEM_R32(last), prims = table + MEM_R32(last + 16);
        for (uint32_t a = 0; a < 64; a += 4) hash = (hash ^ MEM_R32(verts + a) ^ MEM_R32(prims + a)) * 16777619u;
    }
    if (hash != area_hash || n != area_n) { build(table, points, n); area_hash = hash; area_n = n; }

    View v;
    uint32_t rm[5];
    for (int k = 0; k < 5; k++) rm[k] = gte_read_ctrl(k);
    v.r[0] = (int16_t)rm[0]; v.r[1] = (int16_t)(rm[0] >> 16); v.r[2] = (int16_t)rm[1];
    v.r[3] = (int16_t)(rm[1] >> 16); v.r[4] = (int16_t)rm[2]; v.r[5] = (int16_t)(rm[2] >> 16);
    v.r[6] = (int16_t)rm[3]; v.r[7] = (int16_t)(rm[3] >> 16); v.r[8] = (int16_t)rm[4];
    for (int k = 0; k < 3; k++) v.t[k] = (int32_t)gte_read_ctrl(5 + k);
    v.h = (int32_t)(gte_read_ctrl(26) & 0xFFFFu);
    int32_t ofx = (int32_t)gte_read_ctrl(24) >> 16, ofy = (int32_t)gte_read_ctrl(25) >> 16;
    v.left = -gte_widescreen_widen(ofx);                 /* the picture, 320 x 240, widened about the centre */
    v.right = gte_widescreen_widen(320 - ofx);
    v.top = -ofy;
    v.bottom = 240 - ofy;
    if (v.h <= 0) return;

    /* the copies that can be seen, one per spot */
    static Copy copies[MAX_COPIES];
    static uint32_t spots[SPOTS];
    int ncopies = 0;
    memset(spots, 0, sizeof spots);
    for (int k = 0; k < ncols; k++) {
        const Column *col = &cols[k];
        if (!col->count) continue;
        int ex = find_col(col->x + CELL, col->z) < 0 ? 1 : find_col(col->x - CELL, col->z) < 0 ? -1 : 0;
        int ez = find_col(col->x, col->z + CELL) < 0 ? 1 : find_col(col->x, col->z - CELL) < 0 ? -1 : 0;
        int sx = col->x1 - col->x0, sz = col->z1 - col->z0;
        if ((!ex && !ez) || sx < 200 || sz < 200) continue;
        if (abs(sx - CELL) <= 200) sx = CELL;               /* a whole cell: the copies on the grid, no seams */
        if (abs(sz - CELL) <= 200) sz = CELL;
        for (int a = 0; a <= REACH; a++)
            for (int b = 0; b <= REACH; b++) {
                if ((!a && !b) || (a && !ex) || (b && !ez) || ncopies >= MAX_COPIES) continue;
                int dx = ex * a * sx, dz = ez * b * sz, dy = a * ex * col->rise_x + b * ez * col->rise_z;
                int x0 = col->x0 + dx, x1 = col->x1 + dx, z0 = col->z0 + dz, z1 = col->z1 + dz;
                if (covered(x0, x1, z0, z1)) continue;
                int depth = in_view(&v, x0, x1, col->y0 + dy, col->y1 + dy, z0, z1);
                if (depth < 0) continue;
                /* the spot of the grid it covers (its middle), once */
                int gx = floor_div((x0 + x1) / 2, CELL), gz = floor_div((z0 + z1) / 2, CELL);
                uint32_t key = ((uint32_t)(gx & 0xFFFF) << 16 | (uint32_t)(gz & 0xFFFF)) + 1u, slot = (key * 2654435761u) % SPOTS;
                while (spots[slot] && spots[slot] != key) slot = (slot + 1) % SPOTS;
                if (spots[slot]) continue;
                spots[slot] = key;
                copies[ncopies].col = k; copies[ncopies].dx = dx; copies[ncopies].dy = dy; copies[ncopies].dz = dz; copies[ncopies].depth = depth;
                ncopies++;
            }
    }
    if (!ncopies) return;
    qsort(copies, (size_t)ncopies, sizeof copies[0], by_depth);

    /* draw them, nearest first, while the primitive buffer has room */
    static uint8_t *gte_keep;
    if (!gte_keep) gte_keep = malloc(gte_state_size());
    if (!gte_keep) return;
    gte_save_state(gte_keep);
    uint32_t regs[32], hi = c->hi, lo = c->lo, scale = g_cycle_scale, gp = c->r[28];
    uint16_t polys_drawn = MEM_R16(gp + GP_POLYS);
    memcpy(regs, c->r, sizeof regs);
    uint32_t obj = MEM_R32(SAVED_SP) - 0x800u, keep[7];      /* below the game's stack */
    for (int k = 0; k < 7; k++) keep[k] = MEM_R32(obj + 4u * k);
    uint32_t set = MEM_R32(DRAW_SET), limit = MEM_R32(set + 292) + PRIM_ROOM - PRIM_KEEP;
    g_cycle_scale = 0;
    for (int i = 0, full = 0; i < ncopies && !full; i++) {
        const Column *col = &cols[copies[i].col];
        int64_t dx = copies[i].dx, dy = copies[i].dy, dz = copies[i].dz;
        gte_write_ctrl(5, (uint32_t)(v.t[0] + (int32_t)((v.r[0] * dx + v.r[1] * dy + v.r[2] * dz) >> 12)));
        gte_write_ctrl(6, (uint32_t)(v.t[1] + (int32_t)((v.r[3] * dx + v.r[4] * dy + v.r[5] * dz) >> 12)));
        gte_write_ctrl(7, (uint32_t)(v.t[2] + (int32_t)((v.r[6] * dx + v.r[7] * dy + v.r[8] * dz) >> 12)));
        for (int j = 0; j < col->count; j++) {
            if (MEM_R32(set + 280) + 64u > limit) { full = 1; break; }
            uint32_t from = table + 28u * polys[col->first + j].part;
            for (int k = 0; k < 7; k++) MEM_W32(obj + 4u * k, MEM_R32(from + 4u * k));
            MEM_W32(obj + 16, polys[col->first + j].off);    /* its one polygon */
            MEM_W32(obj + 20, 1);
            c->r[4] = table;
            c->r[5] = obj;
            call_addr(c, PART_DRAW);
        }
    }
    g_cycle_scale = scale;
    for (int k = 0; k < 7; k++) MEM_W32(obj + 4u * k, keep[k]);
    MEM_W16(gp + GP_POLYS, polys_drawn);
    gte_load_state(gte_keep);
    memcpy(c->r, regs, sizeof regs);
    c->hi = hi;
    c->lo = lo;
}
