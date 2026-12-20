/* The queen bed (queenbed): once the house has a wife and a son, TV Shopping sells a Queen Bed for
 * 10000G (fridge.c: the advert, the call, Zack's delivery and the save). Delivered, the wife's bed is
 * stretched to a queen (z -1800..-800), the son sleeps in the player's old bed on the left, and the
 * player and the wife share the big one. Everything is a plain RAM write, redone each time the area is
 * drawn (the room is rebuilt from the disc at every load, so the edits are lost with it):
 *  - the bed model's vertices (field object 6, TMD 80188908): z x 10/6
 *  - the floor under the bed's new half: the area mesh's floor polys 19,20,23,24,10,25 of object 15
 *    take the vertex indices of poly 12 (a real poly: a degenerate one switches ALL collision off,
 *    the beds are only holes in the floor mesh)
 *  - the sleepers' targets (the blobs' copies), their talk boxes and, right after a load, the two
 *    actors that stand on their old spots */
#include "psx.h"
#include "psx_recomp.h"
#include <string.h>

#define AREA_KIND  0x800A0466u
#define AREA_MODEL 0x80128818u
#define AREA_TMD   0x80178E20u
#define ENT6       (0x80128E08u + 48u * 6u)
#define BED_TMD    0x80188908u
#define ACTORS     0x80076220u
#define ACTOR_SZ   0x1D4u
#define NEW_END    (-800)         /* the stretched bed's far edge (z); its near edge stays -1800 */
#define PLAYER_POS 0x800A03A4u    /* the player's x, y, z halfwords */
#define WALK_TO    0x80128CD0u    /* the bed walk's target (x, y, z words), set by 800CE210 */

/* where the sleepers lie (tuned by eye against the pillows: the lying sprites are not centred on their anchor) */
#define BABY_X   (-3050)
#define BABY_Z   (-2580)          /* the son: middle of the small bed's pillow */
#define WIFE_X   (-2950)
#define WIFE_Z   (-1000)          /* the wife: right half of the big bed, head level with the player's */
#define SLEEP_Y  (-40)            /* lifted like the lying player (y -40): at 0 the covers and pillow hide them with the depth test on */
#define PLAYER_X (-3000)
#define PLAYER_Z (-1430)          /* the player: left half (800CE210 aims at the old bed: x -2950, z -2560) */
static const uint32_t FLOOR_SRC = 0x8017F224u;     /* poly 12 of object 15: 4 vertex indices */
static const struct { uint32_t head, idx; uint16_t kind; } FLOOR[6] = {
    {0x8017F334u, 0x8017F358u, 0x3D01}, {0x8017F360u, 0x8017F384u, 0x3D01}, {0x8017F3E4u, 0x8017F408u, 0x3D01},
    {0x8017F410u, 0x8017F434u, 0x3D01}, {0x8017F1C0u, 0x8017F1D8u, 0x2D01}, {0x8017F43Cu, 0x8017F460u, 0x3D01}};
static const uint32_t BABY_BLOB[4] = {0x8009FA1Eu, 0x801770B2u, 0x80178156u, 0x80178162u};
static const uint32_t WIFE_BLOB[4] = {0x8009FA4Au, 0x801770DEu, 0x8017808Au, 0x80178096u};

int queenbed_owned(void);
int queenbed_enabled(void) { return g_cfg.queenbed; }

/* Just before the field objects are drawn (800DCC5C): the beds are two objects each, an empty one and one with the sheet drawn
 * (left: object 1 / 5, right: 2 / 6); the game swaps them when the player goes to bed and when he wakes (the sheet slides onto the
 * left bed, and in the morning the right bed turns into the empty, unstretched one). The player now sleeps in the right bed, so the
 * left one (the son's) and the right one stay as they are at night: empty left, sheet on the right. */
/* The big bed's own palettes. A 3D texture pack knows a texture by its image and its palette's colours, so the big bed and
 * the small one (the same image and palettes) were one texture. The big bed draws with copies of its five palettes in
 * free VRAM (16 colours each, empty in every bedroom state seen), each colour with its semi-transparency bit flipped:
 * the bed's polygons are opaque, so it looks the same, and its textures get keys of their own. A spot that holds
 * anything else is left alone (that palette stays shared). */
#include "gpu.h"
#define CLUTS 5
static const uint16_t CLUT_OF[CLUTS] = {12392, 12456, 12520, 12584, 12648};        /* x 640, rows 193 .. 197 */
static const uint16_t CLUT_AT[CLUTS][2] = {{832, 186}, {848, 186}, {864, 186}, {672, 200}, {672, 224}};
static int clut_ok[CLUTS];
static uint16_t cba_of(int k) { return (uint16_t)(CLUT_AT[k][1] << 6 | CLUT_AT[k][0] >> 4); }
static void tmd_cluts(uint32_t tmd) {           /* the textured polygons of a one-object TMD of 2D01 / 3D01 polygons */
    uint32_t tab = tmd + 12u, p = tab + MEM_R32(tab + 16u), n = MEM_R32(tab + 20u);
    for (uint32_t j = 0; j < n && n < 256u; j++) {
        uint32_t kind = (MEM_R32(p) >> 16) & 0xFDFFu, cba = MEM_R16(p + 6u);
        if (kind != 0x2D01u && kind != 0x3D01u) return;
        for (int k = 0; k < CLUTS; k++) {
            if (clut_ok[k] && cba == CLUT_OF[k]) MEM_W16(p + 6u, cba_of(k));
            else if (!clut_ok[k] && cba == cba_of(k)) MEM_W16(p + 6u, CLUT_OF[k]);
        }
        p += kind == 0x2D01u ? 32u : 44u;
    }
}
static void own_clut(void) {
    const uint16_t *v = gpu_vram();
    for (int k = 0; k < CLUTS; k++) {
        const uint16_t *src = v + (CLUT_OF[k] >> 6) * 1024 + (CLUT_OF[k] & 63u) * 16u;
        const uint16_t *dst = v + CLUT_AT[k][1] * 1024 + CLUT_AT[k][0];
        uint16_t c[16];
        int same = 1, empty = 1;
        for (int i = 0; i < 16; i++) {
            c[i] = (src[i] & 0x7FFFu) ? src[i] ^ 0x8000u : src[i];
            same &= dst[i] == c[i]; empty &= dst[i] == 0;
        }
        if (!same && (empty || clut_ok[k])) {    /* ponytail: "ours" is any copy we wrote, so a game write over it is lost once */
            gpu_write_gp0(0xA0000000u);
            gpu_write_gp0((uint32_t)CLUT_AT[k][1] << 16 | CLUT_AT[k][0]);
            gpu_write_gp0(1u << 16 | 16u);
            for (int i = 0; i < 16; i += 2) gpu_write_gp0(c[i] | (uint32_t)c[i + 1] << 16);
            clut_ok[k] = 1;
        } else clut_ok[k] = same;
    }
    tmd_cluts(BED_TMD);
}

/* Two pillows on the big bed instead of one stretched one: the bed's pillow (polygons 18 top, 19 its near side, 20 its foot
 * side) is hidden, and a small model of two pillows the original size (the same polygons' textures) and the mattress and
 * headboard pieces they hide is drawn as field object 7 (free in the bedroom) at the bed's spot. The model lives in the
 * kernel's RAM (0x80001000: the BIOS is the port's own, nothing there in any state seen). */
#define PILLOW_TMD 0x80001000u
#define OBJ7       (0x80128E08u + 48u * 7u)
static const int16_t PILLOW_Z[2][2] = {{170, 450}, {550, 830}};   /* local z (the big bed's 0 .. 1000) */
static void pillows(void) {
    uint32_t btab = BED_TMD + 12u, bp = btab + MEM_R32(btab + 16u), bv = btab + MEM_R32(btab);
    if (MEM_R32(btab + 20u) != 37u || (int16_t)MEM_R16(bv + 8u * 0u + 4u) != 733) return;     /* the stretched bed (vertex 0: z 440 x 10/6) */
    if (MEM_R32(OBJ7) != PILLOW_TMD && !(MEM_R32(OBJ7 + 40u) & 0x8000u)) return;              /* the game's own object 7 */
    uint32_t prim[37];
    for (uint32_t j = 0, p = bp; j < 37u; j++) { prim[j] = p; p += j < 11u ? 32u : 44u; }
    if ((MEM_R32(prim[18]) >> 16) != 0x3D01u || (MEM_R32(prim[32]) >> 16) != 0x3D01u || (MEM_R32(prim[11]) >> 16) != 0x3D01u) return;
    /* the model: 2 x 7 corners and 8 for the pieces under them; polygons 18, 19, 20 per pillow, 32 (mattress) and 11 (headboard) once */
    uint32_t tab = PILLOW_TMD + 12u, prims = tab + 28u, verts = prims + 8u * 44u;
    int16_t V[22][3];
    int nv = 0;
    for (int i = 0; i < 2; i++) {
        int z0 = PILLOW_Z[i][0], z1 = PILLOW_Z[i][1];
        const int16_t c[7][3] = {{-720, -200, z0}, {-560, -200, z0}, {-720, -200, z1}, {-560, -200, z1}, {-720, -160, z0}, {-560, -160, z0}, {-560, -160, z1}};
        memcpy(V[nv], c, sizeof c); nv += 7;
    }
    const int16_t u[8][3] = {{-720, -160, 267}, {-720, -160, 733}, {-560, -160, 267}, {-560, -160, 733},
                             {-720, -200, 267}, {-720, -200, 733}, {-720, -160, 267}, {-720, -160, 733}};
    memcpy(V[nv], u, sizeof u); nv += 8;
    static const struct { int from; uint16_t at[4]; } P[8] = {
        {18, {2, 3, 0, 1}}, {19, {0, 1, 4, 5}}, {20, {1, 3, 5, 6}},           /* pillow 1: top, near side, foot side */
        {18, {9, 10, 7, 8}}, {19, {7, 8, 11, 12}}, {20, {8, 10, 12, 13}},     /* pillow 2 */
        {32, {14, 15, 16, 17}}, {11, {18, 19, 20, 21}}};                      /* the mattress under them, the headboard's foot behind */
    MEM_W32(PILLOW_TMD, MEM_R32(BED_TMD)); MEM_W32(PILLOW_TMD + 4u, MEM_R32(BED_TMD + 4u)); MEM_W32(PILLOW_TMD + 8u, 1u);
    MEM_W32(tab, verts - tab); MEM_W32(tab + 4u, (uint32_t)nv); MEM_W32(tab + 8u, verts - tab); MEM_W32(tab + 12u, 0u);
    MEM_W32(tab + 16u, prims - tab); MEM_W32(tab + 20u, 8u); MEM_W32(tab + 24u, MEM_R32(btab + 24u));
    for (int j = 0; j < 8; j++) {
        uint32_t d = prims + 44u * (uint32_t)j, s0 = prim[P[j].from];
        for (uint32_t b = 0; b < 36u; b += 4u) MEM_W32(d + b, MEM_R32(s0 + b));
        for (int q = 0; q < 4; q++) MEM_W16(d + 36u + 2u * (uint32_t)q, P[j].at[q]);
    }
    /* the headboard's foot: the texture's rows for y -200 .. -160 (v 205 .. 211) across the pillows' u 173 .. 202 */
    static const uint8_t HB_UV[4][2] = {{173, 205}, {202, 205}, {173, 211}, {202, 211}};
    for (int q = 0; q < 4; q++) { MEM_W8(prims + 44u * 7u + 4u + 4u * (uint32_t)q, HB_UV[q][0]); MEM_W8(prims + 44u * 7u + 5u + 4u * (uint32_t)q, HB_UV[q][1]); }
    for (int k = 0; k < nv; k++) {
        uint32_t a = verts + 8u * (uint32_t)k;
        MEM_W16(a, (uint16_t)V[k][0]); MEM_W16(a + 2u, (uint16_t)V[k][1]); MEM_W16(a + 4u, (uint16_t)V[k][2]); MEM_W16(a + 6u, 0u);
    }
    for (int j = 18; j <= 20; j++) {                         /* the stretched pillow: no area, nothing drawn */
        uint16_t v0 = MEM_R16(prim[j] + 36u);
        for (int q = 1; q < 4; q++) MEM_W16(prim[j] + 36u + 2u * (uint32_t)q, v0);
    }
    for (uint32_t b = 0; b < 48u; b += 4u) MEM_W32(OBJ7 + b, MEM_R32(0x80128E08u + 48u * 2u + b));   /* the right bed's spot */
    MEM_W32(OBJ7, PILLOW_TMD);
    MEM_W16(OBJ7 + 40u, (uint16_t)(MEM_R16(OBJ7 + 40u) & ~0x1000u));
    MEM_W32(OBJ7 + 44u, 0u);
    tmd_cluts(PILLOW_TMD);
}

static int pulled, based, base[3];
void queenbed_objs(void) {
    if ((int16_t)MEM_R16(AREA_KIND) != 2) pulled = based = 0;
    if (!queenbed_owned() || (int16_t)MEM_R16(AREA_KIND) != 2 || MEM_R32(AREA_MODEL) != AREA_TMD || MEM_R32(ENT6) != BED_TMD) return;
    uint32_t o1 = 0x80128E08u + 48u, f5 = 0x80128E08u + 48u * 5u + 40u, f2 = 0x80128E08u + 48u * 2u + 40u;
    /* the left bed (object 1) is a morphing object: its block (word +44) names its model, a second model and a work copy, and
     * when the player picks Sleep the game blends the blanket from the first to the second (the sheet folded back) over about
     * 20 frames while drawing it. The son sleeps there now: make it blend to itself */
    uint32_t blk = MEM_R32(o1 + 44u);
    if (blk >= 0x80000000u && blk < 0x80200000u && MEM_R32(blk) == 0x80187A28u && MEM_R32(blk + 8u) == 0x80188198u)
        MEM_W32(blk + 8u, 0x80187A28u);
    if (!(MEM_R16(f5) & 0x1000u)) pulled = 1;      /* the game swapped to the "in bed" model: the player picked Sleep */
    if (!(MEM_R16(f2) & 0x1000u)) pulled = 0;      /* the morning swap back */
    /* the same fold-back on the player's half of the big bed (the row at z 266: vertices 10, 12, 14); the left bed moves that
     * row's middle 104 units (x) towards the foot, the outer one 12. It follows the game's own: the left bed's blend counts
     * 0 .. 8 (its block +46) during the takeoff (the jump waits for it), and once the beds are swapped the sheeted bed's
     * blend (object 5's block +46) counts 0 .. 12 as Pete lands and lies down: the sheet pulled back over him */
    static const int V[3] = {10, 12, 14}, PULL[3] = {104, 104, 12};
    uint32_t tab = BED_TMD + 12u, vt = tab + MEM_R32(tab);
    if (!based) { for (int k = 0; k < 3; k++) base[k] = (int16_t)MEM_R16(vt + 8u * (uint32_t)V[k]); based = 1; }   /* ponytail: assumes the room loads unfolded (a state saved mid-sleep would fold twice) */
    uint32_t b5 = MEM_R32(f5 + 4u), c1 = blk >> 24 == 0x80u ? MEM_R16(blk + 46u) : 0, c5 = b5 >> 24 == 0x80u ? MEM_R16(b5 + 46u) : 0;
    int jump = MEM_R16(0x80071A3Cu) == 0x4Au || MEM_R16(0x80071A3Eu) == 0x4Au;
    int ticks;
    if (!pulled) ticks = jump ? (int)(c1 > 8u ? 8u : c1) * 20 / 8 : 0;
    else ticks = c5 ? 20 - (int)(c5 > 12u ? 12u : c5) * 20 / 12 : 20;
    for (int k = 0; k < 3; k++) MEM_W16(vt + 8u * (uint32_t)V[k], (uint16_t)(int16_t)(base[k] + PULL[k] * ticks / 20));
    /* the beds are two objects each, an empty one and one with the sheet drawn (left: object 1 / 5, right: 2 / 6); the game swaps
     * them when the player goes to bed and when he wakes. The player sleeps in the right bed, so the left one (the son's) and the
     * right one stay as they are at night: left as is (1), right with the sheet (6) */
    static const struct { int i; uint16_t show; } E[4] = {{1, 1}, {5, 0}, {6, 1}, {2, 0}};
    for (int k = 0; k < 4; k++) {
        uint32_t f = 0x80128E08u + 48u * (uint32_t)E[k].i + 40u;
        MEM_W16(f, E[k].show ? MEM_R16(f) & ~0x1000u : MEM_R16(f) | 0x1000u);
    }
    own_clut();
    pillows();
}

/* The black wedge at the right bed's headboard (in the game's own bed too): the wall behind the bed
 * (area objects 24 and 27, the plane x -3200) has a hole the bed's size, z -1800..-1200 up to the
 * headboard's outline (y -280 at its ends, -360 between), and the headboard has no faces on its left
 * post's side nor along its slanted top corners, so the hole shows black through them (more with the
 * stretched headboard, which slants over a longer run). Filled here, hidden behind the bed:
 *  - the hole's three top corners go down to -280, the headboard's lowest top (the vertex array is
 *    the area's, shared by all its objects; these three are used by the hole's edge only);
 *  - the wainscot strip left of it (object 24 poly 23, y 0..-160, z -2000..-1800) is re-pointed to
 *    reach z -1200, and the wall over it (poly 24) to reach -1200 at y -160: both corners exist
 *    already (object 27's, vertices 730 / 964), so nothing moves for the floor (its vertices are
 *    in the same array: never move them, the collision is the floor).
 * Every room load builds the area again from the disc. */
#define AREA_VT 0x80184D3Cu         /* the area's vertex array (all objects) */
/* The wall's texture is laid on it evenly (u = 96 + 0.08 (z + 2000), v = 63 + 0.08 y on object 24's
 * side), so a corner that moves or a polygon that reaches further gets the texture coordinates of its
 * new spot: what shows (left of the headboard) is drawn exactly as before. */
static const struct { uint32_t at; uint16_t from, to; uint8_t u, uv_at; } WALL_POLY[3] = {
    {0x8018109Cu, 99, 730, 160, 2}, {0x8018109Cu, 939, 964, 160, 3}, {0x801810C8u, 939, 964, 160, 3}};
static const struct { uint32_t poly; uint16_t kind; uint8_t v; } WALL_EDGE[6] = {   /* polygons on the hole's top edge */
    {0x80180F34u, 0x2D01, 41}, {0x80180F54u, 0x2D01, 41}, {0x80180F74u, 0x2D01, 41},     /* object 24's */
    {0x801814CCu, 0x2D01, 40}, {0x801814ECu, 0x2D01, 40}, {0x8018150Cu, 0x2D01, 40}};    /* object 27's */
static void wall_fill(void) {
    if (MEM_R32(AREA_TMD + 8u) != 48u || MEM_R32(AREA_TMD + 12u + 28u * 24u) + AREA_TMD + 12u != AREA_VT) return;
    if ((MEM_R32(0x8018109Cu) >> 16) != 0x3D01 || (MEM_R32(0x801810C8u) >> 16) != 0x3D01) return;
    for (int i = 0; i < 6; i++) if ((MEM_R32(WALL_EDGE[i].poly) >> 16) != WALL_EDGE[i].kind) return;
    if ((int16_t)MEM_R16(AREA_VT + 8u * 730u + 4u) != -1200 || (int16_t)MEM_R16(AREA_VT + 8u * 964u + 2u) != -160) return;
    for (int i = 0; i < 3; i++) {                            /* the wainscot and the wall over it reach z -1200 */
        uint32_t at = WALL_POLY[i].at + 36u + 2u * (i == 0 ? 2u : 3u);
        if (MEM_R16(at) != WALL_POLY[i].from) continue;
        MEM_W16(at, WALL_POLY[i].to);
        MEM_W8(WALL_POLY[i].at + 4u + 4u * WALL_POLY[i].uv_at, WALL_POLY[i].u);
        if (i == 0) MEM_W8(WALL_POLY[i].at + 4u + 4u * 3u, WALL_POLY[i].u);
    }
    uint32_t nv = MEM_R32(AREA_TMD + 12u + 28u * 24u + 4u);
    for (uint32_t k = 0; k < nv && nv < 4000u; k++) {      /* the hole's top corners down to -280 */
        uint32_t a = AREA_VT + 8u * k;
        int z = (int16_t)MEM_R16(a + 4u);
        if ((int16_t)MEM_R16(a) == -3200 && (int16_t)MEM_R16(a + 2u) == -360 && (z == -1640 || z == -1600 || z == -1360))
            MEM_W16(a + 2u, (uint16_t)-280);
    }
    for (int i = 0; i < 6; i++)                              /* ... with the texture's row for -280 */
        for (uint32_t q = 0; q < 4; q++) {
            uint32_t a = AREA_VT + 8u * MEM_R16(WALL_EDGE[i].poly + 24u + 2u * q);
            int z = (int16_t)MEM_R16(a + 4u);
            if ((int16_t)MEM_R16(a + 2u) == -280 && (z == -1640 || z == -1600 || z == -1360))
                MEM_W8(WALL_EDGE[i].poly + 5u + 4u * q, WALL_EDGE[i].v);
        }
}

void queenbed_apply(void) {
    if (queenbed_enabled() && (int16_t)MEM_R16(AREA_KIND) == 2 && MEM_R32(AREA_MODEL) == AREA_TMD) wall_fill();
    if (!queenbed_owned() || (int16_t)MEM_R16(AREA_KIND) != 2 || MEM_R32(AREA_MODEL) != AREA_TMD) return;
    if (MEM_R32(ENT6) != BED_TMD || (MEM_R32(ENT6 + 40u) & 0x1000u)) return;   /* the wife's bed */
    for (int i = 0; i < 6; i++) if ((MEM_R32(FLOOR[i].head) >> 16) != FLOOR[i].kind) return;
    uint32_t tab = BED_TMD + 12u, vt = tab + MEM_R32(tab), nv = MEM_R32(tab + 4u);
    if (nv == 0 || nv > 200) return;
    int zmax = -32768;
    for (uint32_t k = 0; k < nv; k++) { int z = (int16_t)MEM_R16(vt + 8u * k + 4u); if (z > zmax) zmax = z; }
    int fresh = zmax == 600;                                 /* the disc's bed: not stretched yet */
    if (!fresh && zmax != NEW_END + 1800) return;            /* something else: leave it */
    if (fresh) {
        for (uint32_t k = 0; k < nv; k++) {
            uint32_t a = vt + 8u * k + 4u;
            MEM_W16(a, (uint16_t)(int16_t)((int16_t)MEM_R16(a) * (NEW_END + 1800) / 600));
        }
        for (int i = 0; i < 6; i++)
            for (int j = 0; j < 4; j++) MEM_W16(FLOOR[i].idx + 2u * j, MEM_R16(FLOOR_SRC + 2u * j));
        LOGI("queenbed: the big bed is in");
    }
    for (int i = 0; i < 40; i++) {                           /* the sleepers, wherever the game put them in bed */
        uint32_t a = ACTORS + ACTOR_SZ * i; uint16_t id = MEM_R16(a);
        int x = (int32_t)MEM_R32(a + 48u), z = (int32_t)MEM_R32(a + 56u), tx, tz;
        if (id == 36 && (x == -3050 || x == BABY_X) && (z == -1500 || z == -2700 || z == BABY_Z)) { tx = BABY_X; tz = BABY_Z; }
        else if (id == 3 && (x == -3050 || x == WIFE_X) && (z == -1280 || z == -1050 || z == -930 || z == WIFE_Z)) { tx = WIFE_X; tz = WIFE_Z; }
        else continue;                                       /* awake, or not one of them: the game's old and this mod's earlier spots only */
        MEM_W32(a + 48u, (uint32_t)tx); MEM_W32(a + 56u, (uint32_t)tz); MEM_W32(a + 64u, (uint32_t)tx << 16); MEM_W32(a + 72u, (uint32_t)tz);
    }
    if ((int32_t)MEM_R32(WALK_TO) == -2950 && (int32_t)MEM_R32(WALK_TO + 8u) == -2560) {   /* the player goes to the big bed... */
        MEM_W32(WALK_TO, (uint32_t)PLAYER_X); MEM_W32(WALK_TO + 8u, (uint32_t)PLAYER_Z);
    }
    for (int i = 0; i < 4; i++) { MEM_W16(BABY_BLOB[i], (uint16_t)BABY_X); MEM_W16(BABY_BLOB[i] + 4u, (uint16_t)BABY_Z); MEM_W16(WIFE_BLOB[i], (uint16_t)WIFE_X); MEM_W16(WIFE_BLOB[i] + 4u, (uint16_t)WIFE_Z); }
    /* the talk records (0x8009FA04 / 30: box x1, z1, x2, z2 and the way the player must face, 0 down, 2 up): the game
     * talks to a sleeper when the player stands in the box facing that way. The game's own: the son's in the gap
     * between the nightstand and the right bed facing up, the wife's on that bed's far side facing down. Both now
     * from the gap: down to the son in the left bed, up to the wife in the big bed (left: the diary) */
    static const struct { uint32_t at; int16_t v[4]; uint16_t face; } TALK[2] = {
        {0x8009FA12u, {-2840, -2700, -2450, -2100}, 0}, {0x8009FA3Eu, {-2840, -2100, -2450, -1400}, 2}};   /* the game tests a point a step ahead of the player: the first box it is in decides */
    for (int i = 0; i < 2; i++) {
        MEM_W16(TALK[i].at, (uint16_t)TALK[i].v[0]); MEM_W16(TALK[i].at + 4u, (uint16_t)TALK[i].v[1]);
        MEM_W16(TALK[i].at + 6u, (uint16_t)TALK[i].v[2]); MEM_W16(TALK[i].at + 10u, (uint16_t)TALK[i].v[3]);
        MEM_W16(TALK[i].at - 6u, TALK[i].face);
    }
}

/* The son and the wife asleep (on their spot, lifted to SLEEP_Y): the NPC draw (800C36D0, s1 the
 * actor) files the sprite in the ordering table by its anchor's depth (s0, at 800C3778), which is
 * level with the pillow's front and the turned-down sheet, so these flip over and under the sprite
 * as the camera moves. Filed some entries nearer, it is always drawn over the pillow and the sheet's
 * fold and still under the cover (by eye, walking round the room). The son: -1 lets the
 * pillow cut his face now and then, -6 puts his body over the cover. The wife, in the stretched bed
 * (bigger polygons): -3 / -4 let a stripe of the sheet flip over her chin, -12 shows her body. */
#define SON_OT  (-3)
#define WIFE_OT (-6)
static int asleep(uint32_t a) {                              /* the son or the wife on his spot in bed */
    uint16_t id = MEM_R16(a);
    int x = (int32_t)MEM_R32(a + 48u), z = (int32_t)MEM_R32(a + 56u);
    return queenbed_enabled() && ((id == 36 && x == BABY_X && z == BABY_Z) || (id == 3 && x == WIFE_X && z == WIFE_Z));
}
/* The lift is for the drawing only (the NPC draw reads y at 800C3704, v1): talking to a sleeper needs him at y 0 */
uint32_t queenbed_draw_y(uint32_t y, uint32_t a) { return asleep(a) ? (uint32_t)(uint16_t)((int16_t)y + SLEEP_Y) : y; }
uint32_t queenbed_sleep_ot(uint32_t ot, uint32_t a) {
    uint16_t id = MEM_R16(a);
    if (asleep(a))
        return ot + 4u * (uint32_t)(id == 3 ? WIFE_OT : SON_OT);   /* ponytail: no check against the table's start; sleepers are never that near */
    return ot;
}

/* ... and the player lying in the big bed (the player's draw 800CA24C: s3 the depth from 800CA2CC,
 * which every part of its drawing files by; 4 depth = one ordering-table entry). */
#define PLAYER_OT (-6)             /* as the wife's: same bed; -100 changes little more, the cut over his chest is the cover */
uint32_t queenbed_player_ot(uint32_t depth) {
    if (depth && queenbed_enabled() && (int16_t)MEM_R16(PLAYER_POS + 2u) == SLEEP_Y &&
        (int16_t)MEM_R16(PLAYER_POS) == PLAYER_X && (int16_t)MEM_R16(PLAYER_POS + 4u) == PLAYER_Z)
        return depth + 4u * (uint32_t)PLAYER_OT;
    return depth;
}

/* The jump into the big bed: the game's jump (its own small sprite bank, loaded for it) is drawn from the front, made
 * for the son's bed on the left; into the big bed Pete faces up and right. The takeoff (the jump bank's animation 0:
 * reaching, then the sheet pulled, 8 frames and held) and the jump (animation 1) are drawn with the walking bank's
 * frames for "up" (frame 2 of its per-direction animations) instead: arms reaching out (animation 44, sprite 72, from
 * the push), then pulled back (animation 0, sprite 2, standing), then in the air animation 10's sprite 84 (from behind,
 * reaching forward: sprite 83's image mirrored). The draw (800CA044 -> 80016C08) reads the sprite through the player's
 * sprite state (+4 animation, +5 its frame, +20 .. +44 the bank's tables): swapped around that one call (800CA1C4 ..
 * 800CA218). The jump is animation 0x4A at 0x80071A3E (at 0x80071A3C already at the takeoff); the walking bank is
 * noted while it is the one drawn (its 177 animations). */
#define PSPR (0x80071A00u + 608u)
static uint32_t walk_bank[7], held[7];
static uint8_t held_af[2];
static int swapped;
static uint16_t walk_sprite(uint32_t anim) { return MEM_R16(walk_bank[6] + MEM_R16(walk_bank[5] + 4u * anim + 2u) + 2u * 10u); }   /* frame 2 */
void queenbed_jump_sprite(uint32_t actor) {
    if (actor != 0x80071A00u) return;
    if (MEM_R32(PSPR + 44u) - MEM_R32(PSPR + 40u) == 4u * 177u) {
        for (int k = 0; k < 7; k++) walk_bank[k] = MEM_R32(PSPR + 20u + 4u * (uint32_t)k);
        return;
    }
    uint32_t phase = MEM_R8(PSPR + 4u);
    if ((MEM_R16(0x80071A3Eu) != 0x4Au && MEM_R16(0x80071A3Cu) != 0x4Au) || phase > 1u || (walk_bank[5] >> 24) != 0x80u) return;   /* the bed jump: takeoff and in the air */
    if (!queenbed_owned() || (int16_t)MEM_R16(AREA_KIND) != 2 || MEM_R32(AREA_MODEL) != AREA_TMD) return;
    if (walk_sprite(10) != 84u || walk_sprite(44) != 72u || walk_sprite(0) != 2u) return;   /* not the bank this was made for */
    uint8_t anim = phase ? 10u : MEM_R8(PSPR + 5u) ? 0u : 44u;
    for (int k = 0; k < 7; k++) { held[k] = MEM_R32(PSPR + 20u + 4u * (uint32_t)k); MEM_W32(PSPR + 20u + 4u * (uint32_t)k, walk_bank[k]); }
    held_af[0] = MEM_R8(PSPR + 4u); held_af[1] = MEM_R8(PSPR + 5u);
    MEM_W8(PSPR + 4u, anim); MEM_W8(PSPR + 5u, 2u);
    swapped = 1;
}
void queenbed_jump_done(void) {
    if (!swapped) return;
    for (int k = 0; k < 7; k++) MEM_W32(PSPR + 20u + 4u * (uint32_t)k, held[k]);
    MEM_W8(PSPR + 4u, held_af[0]); MEM_W8(PSPR + 5u, held_af[1]);
    swapped = 0;
}
