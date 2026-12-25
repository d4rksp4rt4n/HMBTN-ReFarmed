/* The horse goes to town (horsetown): the grown horse can be ridden out of the farm, into the
 * town, the mountain and the other outdoor areas; where the player gets off he stays, and he is
 * back in his stable the next morning.
 *
 * The game's own (GF_FARM): the horse is the record at 80075AD4 (+0 his kind, 350 the foal, 351
 * grown; +38 what he is doing; +46 / +48 the area he is in, its pair at 800A0464 / 800A0466;
 * +52 the flags, 0x2000 walking to a goal; +56 / +60 / +64 x / y / z). The player's flags
 * (80071A6C): 0x100 on the horse. Riding, an area's way out is taken only when it leads to the
 * farm (its record's +2 is 0) or its +10 is 3 (800CDA60). Each area's start sets the horse up
 * (8010B67C): only on the farm and in the stable (area kinds 1 and 3) are his pictures loaded
 * (800BD238) and he is put in; getting off puts him where the player is (800C5E30 -> 800CF314).
 * His frame (8010B4D8) runs what he is doing (the table at 800BAA34 by +38) and, every 300
 * frames, picks something new to do (8010B8DC: he walks about); his steps are taken by 8010B198.
 * 80107DD0 (a0 = his +168) stops what he was led to.
 *
 * Here, as the area record says (800A0378: +2 its kind, +4 its map, +8 its flags, 0x9000 for an
 * indoor one): an outdoor area of the town and the mountain (the kinds in OUTDOOR) lets the horse
 * in. Riding, the way out of such an area to another map of them (+10 99, +2 the map 24-79, not
 * a door: +0 without 4000) is taken, but not on a festival's day (the table at 80122F0C) nor while the game's flag 44 is up
 * (a day of its own). The horse's area follows the player's while he is ridden, so in a new area
 * he is put in as on the farm; got off outside the allowed areas he goes home. Outside the farm and
 * the stable the grown horse does not walk about on his own (he stays where he was left) and takes
 * steps only when he comes to the whistle (L2), for 300 frames at most; on the farm he walks about
 * as in the game. The next morning, a horse left outside the farm and the stable is in the stable
 * again. Off, the morning still brings home a horse left outside.
 *
 * His pictures go to VRAM 576-703 x 0-254 (the farm keeps it for him; the rects are in the table
 * his file puts at 8007AFF8: +16 / +20 the start and end of 8-byte x, y, w, h). The town's and the
 * mountain's own pictures are there, so outside the farm and the stable what was there is kept
 * (800BD264, before he is loaded) and put back after (800BD338). There is no room for his 43
 * pictures anywhere else: the villagers come to 640-831 of the lower half (some after he is
 * loaded), the menu's background, the areas and the HUD to 768-895 of the upper half. So they are
 * kept here, and each time he is drawn (800165D8) the one of his frame (every frame is one picture,
 * 16 x 64 at most) and his palette go to a place of the screen being built, 928-959 x 120-184, that
 * nothing else uses (logged at the GPU over recorded sessions of play, all the outdoor areas, the
 * menus and talks among them; farmer 2 has 960-1023 x 0-159). The Japanese build's font takes that
 * place and there is no other, so there the horse stays on the farm. */
#include "psx.h"
#include "psx_recomp.h"
#include "gpu.h"
#include <stdint.h>
#include <string.h>

#define HORSE 0x80075AD4u
#define FOAL 350
#define GROWN 351
#define PLAYER_FLAGS 0x80071A6Cu
#define RIDING 0x100u
#define RIDING_MASK 0x180u
#define AREA_REC 0x800A0378u        /* word: the area's record */
#define AREA_PAIR 0x800A0464u       /* the halfwords the horse's +46 / +48 take */
#define AREA_KIND 0x800A0466u
#define FARM_KIND 1
#define STABLE_KIND 3
#define INDOOR 0x9000u
#define SEASON 0x80070CF2u
#define DAY 0x80070CF4u
#define FESTIVALS 0x80122F0Cu       /* 18 of 6 bytes: season, day, ... */
#define FESTIVAL_COUNT 18
#define GAME_FLAGS 0x8006C870u      /* the game's flags, a bit each (8001AF44) */
#define SPECIAL_DAY_FLAG 44
#define WAY_TO_MAP 99               /* a way out's +10 */
#define DOORISH 0xD200u             /* a way out's +0: a door (4000), the mines' too, and the others not ridden */
#define FIRST_MAP 24
#define MAPS 56
#define SET_STATE 0x8010B57Cu       /* a0 the horse, a1 what he is to do */
#define STOP_LED 0x80107DD0u        /* a0 his +168 */
#define RUN 17                      /* +38: going to his goal (the whistle) */
#define WALKING_TO 0x2000u
#define KEEP_GOING 0x01000000u
#define RUN_MAX 300                 /* frames of coming to the whistle */
#define STABLE_X 460
#define STABLE_Z 600
#define PICS_X 576
#define PICS_W 128
#define PICS_H 256
#define PIC_W 16                    /* a picture of his, at most */
#define PIC_H 64
#define SHOWN_X 928                 /* the picture drawn, one place per screen side by side, its palette under it */
#define SHOWN_Y 120
#define BUFFER 0x8005E3A4u          /* which of the two screens is being built (0 / 1) */
#define SPRITE (HORSE + 120)        /* his sprite: +28 the rects, +32 / +36 the pictures' parts, +40 / +44 the frames */
#define JAPANESE 5                  /* g_game_lang */

static const uint8_t OUTDOOR[] = { 8, 12, 13, 14, 15, 20, 26, 29, 34, 39, 42, 44, 48, 52 };

static uint32_t game_call(CPU *c, uint32_t at, uint32_t a0, uint32_t a1) {
    uint32_t regs[32], hi = c->hi, lo = c->lo;
    memcpy(regs, c->r, sizeof regs);
    c->r[29] = regs[29] - 0x80;
    c->r[4] = a0;
    c->r[5] = a1;
    call_addr(c, at);
    uint32_t v = c->r[2];
    memcpy(c->r, regs, sizeof regs);
    c->hi = hi;
    c->lo = lo;
    return v;
}

static int grown(void) {
    return MEM_R16(HORSE) == GROWN;
}

static int riding(void) {
    return (MEM_R32(PLAYER_FLAGS) & RIDING_MASK) == RIDING;
}

/* the area the player is in lets the horse in */
static int area_ok(void) {
    uint32_t rec = MEM_R32(AREA_REC);
    if (!rec) return 0;
    int kind = (int16_t)MEM_R16(rec + 2);
    if (kind == STABLE_KIND) return 1;
    if (MEM_R16(rec + 8) & INDOOR || MEM_R32(rec + 4) >= FIRST_MAP + MAPS) return 0;
    if (kind == FARM_KIND) return 1;
    if (g_game_lang == JAPANESE) return 0;
    for (size_t k = 0; k < sizeof OUTDOOR; k++) if (kind == OUTDOOR[k]) return 1;
    return 0;
}

/* a festival's day, or a day the game keeps for itself */
static int special_day(void) {
    int16_t season = (int16_t)MEM_R16(SEASON), day = (int16_t)MEM_R16(DAY);
    for (uint32_t k = 0; k < FESTIVAL_COUNT; k++)
        if ((int16_t)MEM_R16(FESTIVALS + k * 6) == season && (int16_t)MEM_R16(FESTIVALS + k * 6 + 2) == day) return 1;
    return MEM_R32(GAME_FLAGS + (SPECIAL_DAY_FLAG >> 5) * 4) >> (SPECIAL_DAY_FLAG & 31) & 1;
}

static void send_home(CPU *c) {
    MEM_W16(HORSE + 48, STABLE_KIND);
    MEM_W16(HORSE + 46, 0);
    MEM_W32(HORSE + 56, STABLE_X);
    MEM_W32(HORSE + 60, 0);
    MEM_W32(HORSE + 64, STABLE_Z);
    game_call(c, STOP_LED, HORSE + 168, 0);
}

/* entry of 8010B67C, the area's start: ridden, the horse is in the player's new area */
void horse_area_start(CPU *c) {
    (void)c;
    if (!g_cfg.horsetown || !riding() || !grown() || !area_ok()) return;
    for (uint32_t k = 0; k < 4; k++) MEM_W8(HORSE + 46 + k, MEM_R8(AREA_PAIR + k));
}

/* 8010B67C's area kind (a0 just loaded, 8010B6B4): the farm's as well where he is to be put in */
uint32_t horse_area_kind(uint32_t kind) {
    if (!g_cfg.horsetown || kind == FARM_KIND || kind == STABLE_KIND || !area_ok()) return kind;
    if ((int16_t)MEM_R16(HORSE + 48) == (int16_t)kind || MEM_R32(PLAYER_FLAGS) & RIDING) return FARM_KIND;
    return kind;
}

static uint16_t kept[PICS_H][PICS_W];   /* the area's own pictures where his go */
static int keeping;
static uint16_t his[PICS_H][PICS_W];    /* his pictures, while he is out */
static int pics_out;                    /* 1: he is out; 2: a state of 1.21 (horse_state_older) */

/* a save state's (and the second machine's) */
void horse_machine(MachineAdd add) {
    add("horse_out", &pics_out, sizeof pics_out);
    add("horse_pics", his, sizeof his);
}

static const uint16_t *vram(void) {
    return g_gpu_route == 2 ? view2_gpu_vram() : gpu_vram();
}

static void send_rect(int x, int y, int w, int h, const uint16_t *px, int stride) {
    gpu_write_gp0(0xA0000000u);
    gpu_write_gp0((uint32_t)y << 16 | (uint32_t)x);
    gpu_write_gp0((uint32_t)h << 16 | (uint32_t)w);
    uint32_t word = 0;              /* the halfwords go on from row to row, the last word padded */
    int half = 0;
    for (int r = 0; r < h; r++)
        for (int k = 0; k < w; k++) {
            word |= (uint32_t)px[r * stride + k] << (half * 16);
            if (half ^= 1) continue;
            gpu_write_gp0(word);
            word = 0;
        }
    if (half) gpu_write_gp0(word);
}

/* A state from before his pictures were kept here (1.21), made with him out, has them over the
 * menu's background and the HUD (832-895 x 0-154), which the game loads only once, at its start:
 * that part stays as it is now (loaded 0: before the state is loaded, 1: after). 0: not there yet.
 * Until the next area his table says 768-860 for his pictures: those of 832-895 are kept in his */
#define FIXED_X 832
#define FIXED_W 64
#define FIXED_H 155
int horse_state_older(int loaded) {
    static uint16_t fixed[FIXED_H][FIXED_W];
    if (loaded) {
        for (int r = 0; r < PICS_H; r++) memcpy(his[r], gpu_vram() + r * 1024 + FIXED_X, FIXED_W * 2);
        pics_out = 2;
        send_rect(FIXED_X, 0, FIXED_W, FIXED_H, &fixed[0][0], FIXED_W);
        return 1;
    }
    for (int r = 0; r < FIXED_H; r++) memcpy(fixed[r], gpu_vram() + r * 1024 + FIXED_X, sizeof fixed[r]);
    return memcmp(fixed[0], fixed[0] + 1, sizeof fixed - 2) != 0;      /* all one colour: not loaded */
}

/* 800BD238's area kind (v1 just loaded, 800BD264): his pictures are loaded where he may be, and
 * outside the farm the area's own pictures where his go are kept */
uint32_t horse_pictures_kind(uint32_t kind) {
    keeping = pics_out = 0;
    if (!g_cfg.horsetown || kind == FARM_KIND || kind == STABLE_KIND || !area_ok()) return kind;
    const uint16_t *v = vram();
    for (int r = 0; r < PICS_H; r++) memcpy(kept[r], v + r * 1024 + PICS_X, sizeof kept[r]);
    keeping = 1;
    return FARM_KIND;
}

/* 800BD238's end (800BD338): his pictures, loaded where the area's were, are kept here and the
 * area's put back */
void horse_pictures_moved(void) {
    if (!keeping) return;
    keeping = 0;
    const uint16_t *v = vram();
    for (int r = 0; r < PICS_H; r++) memcpy(his[r], v + r * 1024 + PICS_X, sizeof his[r]);
    send_rect(PICS_X, 0, PICS_W, PICS_H, &kept[0][0], PICS_W);
    pics_out = 1;
}

/* rect n of his table: 0 if it is not in his pictures or larger than w x h */
static int his_rect(uint32_t n, int w, int h, int *r) {
    uint32_t at = MEM_R32(SPRITE + 28) + n * 8;
    for (uint32_t k = 0; k < 4; k++) r[k] = (int16_t)MEM_R16(at + k * 2);
    r[0] -= pics_out == 2 ? FIXED_X : PICS_X;
    return r[0] >= 0 && r[1] >= 0 && r[2] > 0 && r[3] > 0 && r[2] <= w && r[3] <= h &&
           r[0] + r[2] <= PICS_W && r[1] + r[3] <= PICS_H;
}

/* entry of 800165D8, the sprite builder (a2 the sprite, a3 what it does, sp+16 its frame; sp+44 /
 * +48 and sp+52 / +56: where in VRAM its picture and palette are, -1 as its table says) */
void horse_draw(CPU *c) {
    if (!pics_out || c->r[6] != SPRITE) return;
    uint32_t sp = c->r[29], does = MEM_R32(SPRITE + 40) + (c->r[7] & 0xFFu) * 4;
    uint32_t id = MEM_R16(MEM_R32(SPRITE + 44) + MEM_R16(does + 2) + MEM_R8(sp + 16) * 10u);
    if (id > 0xFFFDu) return;                       /* nothing shown */
    uint32_t parts = MEM_R32(SPRITE + 32) + id * 4, part = MEM_R32(SPRITE + 36) + MEM_R16(parts + 2);
    int p[4], pal[4], x = SHOWN_X + (int)(MEM_R32(BUFFER) & 1) * PIC_W;
    if (MEM_R16(parts) != 1 || !his_rect(MEM_R16(part), PIC_W, PIC_H, p) ||
        (pics_out == 1 && !his_rect(MEM_R16(part + 2), 16, 1, pal))) return;
    send_rect(x, SHOWN_Y, p[2], p[3], &his[p[1]][p[0]], PICS_W);
    MEM_W16(sp + 44, (uint32_t)x);
    MEM_W16(sp + 48, SHOWN_Y);
    if (pics_out == 2) return;                      /* his palette is where his table says */
    send_rect(x, SHOWN_Y + PIC_H, pal[2], 1, &his[pal[1]][pal[0]], PICS_W);
    MEM_W16(sp + 52, (uint32_t)x);
    MEM_W16(sp + 56, SHOWN_Y + PIC_H);
}

/* the way out's map (v0 = its +2 just loaded, 800CDA9C; a1 its record), riding: 0 lets him out */
uint32_t horse_way_out(uint32_t to, uint32_t way) {
    if (!g_cfg.horsetown || !to) return to;
    if (MEM_R32(PLAYER_FLAGS) & 0x80u || MEM_R16(way) & DOORISH) return to;
    if ((int16_t)MEM_R16(way + 10) != WAY_TO_MAP || to - FIRST_MAP >= MAPS) return to;
    if (!area_ok() || special_day()) return to;
    return 0;
}

/* entry of 800CF314 (a0 the horse), getting off: outside the allowed areas he goes home */
int horse_got_off(CPU *c) {
    if (!g_cfg.horsetown || c->r[4] != HORSE || area_ok()) return 0;
    send_home(c);
    return 1;
}

/* the grown horse is out of the farm and the stable */
static int out_grown(void) {
    int area = (int16_t)MEM_R16(HORSE + 48);
    return grown() && area != FARM_KIND && area != STABLE_KIND;
}

/* entry of 8010B8DC (a0 the horse): out of the farm, the grown horse picks nothing new to do */
int horse_no_wander(CPU *c) {
    return g_cfg.horsetown && c->r[4] == HORSE && out_grown();
}

/* entry of 8010B198 (a0 the horse): his steps out of the farm, only when he comes to the whistle */
int horse_no_steps(CPU *c) {
    if (!g_cfg.horsetown || c->r[4] != HORSE || !out_grown()) return 0;
    return !((int16_t)MEM_R16(HORSE + 38) == RUN && MEM_R32(HORSE + 52) & WALKING_TO);
}

/* 8010B4D8 after what he does (8010B528, v0 = his flags just loaded): coming to the whistle ends
 * after RUN_MAX frames */
uint32_t horse_run_end(CPU *c, uint32_t flags) {
    if (!g_cfg.horsetown || c->r[16] != HORSE || !out_grown()) return flags;
    if ((int16_t)MEM_R16(HORSE + 38) != RUN || flags & KEEP_GOING) return flags;
    if (flags & WALKING_TO) {
        uint16_t t = (uint16_t)(MEM_R16(HORSE + 42) + 1);
        MEM_W16(HORSE + 42, t);
        if ((int16_t)t < RUN_MAX) return flags;
    }
    MEM_W32(HORSE + 52, MEM_R32(HORSE + 52) & ~WALKING_TO);
    game_call(c, SET_STATE, HORSE, 0);
    return MEM_R32(HORSE + 52);
}

/* the new day's (800DDF7C): a horse left outside is in his stable again */
void horse_morning(CPU *c) {
    uint32_t kind = MEM_R16(HORSE);
    if (kind != FOAL && kind != GROWN) return;
    int area = (int16_t)MEM_R16(HORSE + 48);
    int out = area != FARM_KIND && area != STABLE_KIND;
    if (g_cfg.horsetown ? out || riding() : out) send_home(c);
}
