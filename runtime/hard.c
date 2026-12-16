/* Hard mode (hardmode): the farm's work costs more, the rest is slower, the shops dearer and the
 * shipping bin pays less.
 *
 * The game's own (GF_FARM): 800D622C(a0, a1, a2) adds a0 to the player's stamina (80071A12, up to
 * the most at +014), a1 to the tiredness (+016, 0-100) and a2 to +058; a0 and a1 are bytes. Its
 * callers: the tools (800C66C0, a0 from the table at 801231C0), an item's effect (800D58D0 takes
 * the function and its bytes from the item's record, jalr at 800D593C: the food and the medicine,
 * ra 800D5944), the night's sleep (800CCD94-800CCE40, ra inside SLEEP_FROM..SLEEP_TO), the hourly
 * tiredness (800CD4B4, a0 0) and a resting player (800C6C60: +2 stamina, -1 tiredness each time).
 * A shop's price is the item record's +010 (800D6014, called only by the shops), the shipping
 * bin's the record's +012 (800D603C, added to the bin's gold at 800F3C24 and, for the basket, at
 * 800F3E78).
 *
 * Here: stamina spent (a0 < 0, any caller) and the tiredness that comes with it count SPEND times;
 * the stamina an item gives (food, medicine) a quarter more; any other rest but the night's sleep
 * (the hot springs) one time in REST_EVERY. The Chef's sprites (sprites.c) cost 1000G a week and
 * 1500G for 30 days instead of 200G and 450G. The shops ask half as much again (up to 32767: the
 * game reads the price as a signed halfword), the bin pays SELL_TENTHS tenths.
 *
 * Friendships (hardmode too): the townspeople are records of 0x1D4 bytes from 80076220, +2 the
 * friendship (0-255), +4 a girl's love (0-65535). A talk, a gift or an event changes them through
 * the event scripts' variables (800EFB..: the new value is worked out at 800EFBD8 / 800EFBE8, kept
 * at sp+20 by 800EFBF0 and then written to s0, the variable's place, whose old value is still
 * there); a few events change everyone's at once (8011FEA0 friendship, 8011FF0C love: a0 the
 * person, a1 how much). Here a gain counts half; the odd one left is kept for the next gain of
 * the same person, so a +1 a day still comes every other day. Losses are as ever.
 *
 * The clock (hardmode too, HARD_CLOCK percent of the game's pace): 800C0A4C counts the sub-minute (8006C90C)
 * once a call and turns the minute when it reaches half the pace at 80122F78 (a2, 30; an eighth of
 * it plus 1 with 0x01000000 in 8006C848, left as is). Back at 800C0B64 (srl v0, a2, 31) the pace is
 * made smaller, so v0 is made again. Only the time goes faster: people and animals walk as ever. */
#include "psx.h"
#include "psx_recomp.h"
#include <stdint.h>

#define ITEM_EFFECT_RA 0x800D5944u
#define SLEEP_FROM 0x800CCD90u
#define SLEEP_TO 0x800CCE50u
#define ITEMS 0x8006C858u           /* the item records, 40 bytes each */
#define BUY_PRICE 16                /* the record's shop price (halfword) */
#define SPEND 2
#define REST_EVERY 3
#define SELL_TENTHS 7

static int clamp8(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }

/* 800D622C's entry: 1 = skip the call (it returns 1) */
int hard_stamina(CPU *c) {
    static unsigned rests[2];
    if (!g_cfg.hardmode) return 0;
    int st = (int8_t)c->r[4], tired = (int8_t)c->r[5];
    uint32_t ra = c->r[31];
    if (st < 0) {
        c->r[4] = (uint32_t)clamp8(st * SPEND);
        if (tired > 0) c->r[5] = (uint32_t)clamp8(tired * SPEND);
    } else if (st > 0) {
        if (ra == ITEM_EFFECT_RA) c->r[4] = (uint32_t)clamp8(st + (st + 3) / 4);
        else if (ra < SLEEP_FROM || ra >= SLEEP_TO) {
            if (rests[g_view2_run ? 1 : 0]++ % REST_EVERY) return 1;
        }
    }
    return 0;
}

/* 800D6014's entry: 1 = the price is in R2 */
int hard_buy(CPU *c) {
    if (!g_cfg.hardmode) return 0;
    uint32_t item = c->r[4] & 0xFFFF;
    int32_t p = (int16_t)MEM_R16(MEM_R32(ITEMS) + item * 40u + BUY_PRICE);
    if (p > 0) {
        p += p / 2;
        if (p > 32767) p = 32767;
    }
    c->r[2] = (uint32_t)p;
    return 1;
}

/* what the shipping bin pays for one */
uint32_t hard_sell(uint32_t v) {
    if (!g_cfg.hardmode || (int32_t)v <= 0) return v;
    uint32_t s = v * SELL_TENTHS / 10;
    return s ? s : 1;
}

#define HARD_CLOCK 125              /* the clock goes a quarter faster */
#define PEOPLE 0x80076220u
#define PERSON 0x1D4u
#define PERSONS 37

static int halves[2][PERSONS][2];     /* the farm's run and the second window's */

static int32_t half_gain(int who, int love, int32_t gain) {
    if (gain <= 0 || who < 0 || who >= PERSONS) return gain;
    int *h = &halves[g_view2_run ? 1 : 0][who][love], t = gain + *h;
    *h = t & 1;
    return t / 2;
}

/* 800EFBF0 (after its sw): the scripts' new value at sp+20, about to go to s0 */
void hard_friend_set(CPU *c) {
    if (!g_cfg.hardmode) return;
    uint32_t at = c->r[16], o = (at & 0x1FFFFFu) - (PEOPLE & 0x1FFFFFu);
    if (o >= PERSONS * PERSON) return;
    uint32_t f = o % PERSON;
    if (f != 2 && f != 4) return;
    int who = (int)(o / PERSON), love = f == 4;
    int32_t old = (int32_t)MEM_R16(at), now = (int32_t)(MEM_R32(c->r[29] + 20) & 0xFFFFu);
    int32_t gain = half_gain(who, love, now - old);
    if (now > old) MEM_W32(c->r[29] + 20, (MEM_R32(c->r[29] + 20) & 0xFFFF0000u) | (uint32_t)(old + gain));
}

/* 8011FEA0 / 8011FF0C's entry: everyone's friendship / love, a1 how much */
void hard_friend_all(CPU *c, int love) {
    if (!g_cfg.hardmode) return;
    int16_t gain = (int16_t)c->r[5];
    if (gain > 0) c->r[5] = (uint32_t)(int32_t)half_gain((int16_t)c->r[4], love, gain);
}

/* 800C0B64: the clock's pace (a2), smaller for a faster clock */
uint32_t hard_clock_pace(uint32_t pace) {
    int pct = HARD_CLOCK;
    if (!g_cfg.hardmode || (MEM_R32(0x8006C848u) & 0x01000000u)) return pace;
    int32_t p = (int32_t)pace;
    if (p <= 0) return pace;
    return (uint32_t)((p * 100 + pct / 2) / pct);
}
