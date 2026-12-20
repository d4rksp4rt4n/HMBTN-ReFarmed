/* The dog follows you (dogfollow): whistling for him (L1) three times in a row makes him follow
 * the player wherever he can go, three times more and he stops. A while of following in a day
 * trains him as a game of ball does.
 *
 * The game's own (GF_FARM): the dog is the record at 800759E4 (+0 his kind, 0 none; +22 his
 * affection 0-255; +38 what he is doing; +48 the area he is in; +52 the flags; +56 / +64 his x /
 * z; +172 his training, 0-255). L1 asks for the dog's whistle (800C968C: 800CF308 keeps 1 in
 * 80128D68); once the player has whistled, 800D2710 (each frame of the farm, from 800CE834) hands
 * it to 800D2764, which calls the dog (80109188 with a1 = 4) when he is in the player's area
 * (800A0466; the bell, a0 = 0, calls him with 5). 4 starts at 80109A70: by a roll under his
 * affection he barks (8001FABC 25), counts as talked to (+52 0x2), takes the player's x, y, z as
 * his goal (800D05D0: +88 / +92 / +96, +52 0x2000 walking to it) and runs there (17). A ball caught (80109CE8) sets the flag 0x20; at the day change
 * (80108EA0) a dog with 0x20 gains 1, 2 or 3 training by his affection (under 10, under 20, more),
 * up to 255. The horse (80075AD4) is the same record, his +172 his stamina (gains by affection
 * under 100 / 200).
 *
 * Here: three dog whistles, each within WHISTLE_GAP frames of the one before, turn following on
 * or off (the whistles bark as ever). While on, a dog in the player's area who is further than
 * FAR gets the player's position as his goal every CALL_EVERY frames and runs there (17), as
 * whistled for but without the bark (nor counting as talked to), not while an event, a
 * talk or a menu holds the game (8006C844 & 0x18800000, 8006C904, as marks.c); FOLLOW_TRAIN
 * frames of that in a day (the dog in the player's area) set his 0x20, so he gains his night's
 * training. */
#include "psx.h"
#include "psx_recomp.h"
#include <stdint.h>
#include <string.h>

#define DOG 0x800759E4u
#define AREA_KIND 0x800A0466u
#define PLAYER_POS 0x80071B00u      /* the player's x, y, z (words) */
#define DAY 0x80070CF4u
#define SEASON 0x80070CF2u
#define CALL_DOG 0x80109188u        /* a0 the dog, a1 what he is to do */
#define RUN 17                      /* +38: running to his goal */
#define WALKING_TO 0x2000u
#define NOT_WALKING 0x4000u
#define HELD 7                      /* +38: in the player's arms */
#define HIDDEN 0x400u
#define BUSY 0x8006C844u
#define BUSY_MASK 0x18800000u
#define BUSY_B 0x8006C904u
#define PLAYED 0x20u
#define WHISTLES 3
#define WHISTLE_GAP 240             /* frames (4 s) between two whistles of the three */
#define FAR 350
#define CALL_EVERY 20               /* the farm's frames between two calls while he is far */
#define FOLLOW_TRAIN 3600           /* the farm's frames (a minute or two) */

static int following;
static int whistled;
static uint64_t last_whistle;
static int trained_frames, since_call = CALL_EVERY;
static uint32_t trained_day = 0xFFFFFFFFu;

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

static int dog_here(void) {
    return MEM_R16(DOG) && !(MEM_R32(DOG + 52) & HIDDEN) &&
           (int16_t)MEM_R16(DOG + 48) == (int16_t)MEM_R16(AREA_KIND);
}

/* entry of 800D2764 (a0: 0 the bell, 1 the dog's whistle, 2 the horse's) */
void dog_whistled(CPU *c) {
    if (!g_cfg.dogfollow || g_view2_run || c->r[4] != 1) return;
    uint64_t now = frame_count();
    LOGD("dogfollow: whistle at %llu (%d before)", (unsigned long long)now, whistled);
    whistled = whistled && now - last_whistle <= WHISTLE_GAP ? whistled + 1 : 1;
    last_whistle = now;
    if (whistled < WHISTLES) return;
    whistled = 0;
    following = !following;
    LOGI("dogfollow: %s", following ? "on" : "off");
}

/* entry of 800D2710, each frame of the farm's areas */
void dog_follow_tick(CPU *c) {
    if (!g_cfg.dogfollow || !following || g_view2_run || g_machine) return;
    if (!dog_here()) return;
    uint32_t day = (uint32_t)MEM_R16(SEASON) << 8 | MEM_R16(DAY);
    if (day != trained_day) { trained_day = day; trained_frames = 0; }
    if (++trained_frames >= FOLLOW_TRAIN) MEM_W32(DOG + 52, MEM_R32(DOG + 52) | PLAYED);
    if ((int16_t)MEM_R16(DOG + 38) == HELD || MEM_R32(BUSY) & BUSY_MASK || MEM_R8(BUSY_B)) return;
    int32_t dx = (int32_t)MEM_R32(DOG + 56) - (int32_t)MEM_R32(PLAYER_POS);
    int32_t dz = (int32_t)MEM_R32(DOG + 64) - (int32_t)MEM_R32(PLAYER_POS + 8);
    if (dx > -FAR && dx < FAR && dz > -FAR && dz < FAR) return;
    if (++since_call < CALL_EVERY) return;   /* called again now and then: he runs to where the player is now */
    since_call = 0;
    for (uint32_t k = 0; k < 3; k++) MEM_W32(DOG + 88 + k * 4, MEM_R32(PLAYER_POS + k * 4));   /* 800D05D0's */
    MEM_W32(DOG + 52, (MEM_R32(DOG + 52) | WALKING_TO) & ~NOT_WALKING);
    if ((int16_t)MEM_R16(DOG + 38) != RUN) game_call(c, CALL_DOG, DOG, RUN);
}
