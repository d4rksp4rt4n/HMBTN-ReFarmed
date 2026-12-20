/* A gift that would change nothing in the friendship is not taken (giftback). Hooks emitted by
 * tools/recomp.py.
 *
 * Each villager has a talk script (A_FILE's file 12, scripts 351-400), loaded at 8006E910 and run by
 * 800E40CC: 16 bytes an instruction (+0 the command, +1 / +2 the instruction to go to when it answers
 * yes / no, 0xFF the next one, +4 / +6 halfwords and +8 / +12 words, its arguments), with variables
 * of its own (words from 80129560) and the game's own through the table at 80124A18 (20 bytes each:
 * the address, the kind and the stride by person, the least, the most, the bits). With an item in
 * hand the script asks how much the villager likes it (command 57, 800E8C14: 1 loves ... 5 hates,
 * 6 and 7 animals, shown only, 0 nothing to say), and from that works out what the gift is worth:
 * 9, 3, 1, -3, -9 friendship (a bachelorette 500, 300, 100, -500, -800 love), and 3, 1, 0, -3, -9 for
 * one more the same day. Then it takes the item and adds it, up to 255 (65535).
 *
 * Here, as soon as the script has asked, the rest of it is followed without doing anything: when it
 * ends in taking the item and adding nothing, the answer is made the one for an animal shown, so the villager only says something and the item stays in hand; the text is written over
 * with why. What lowers the friendship is taken, as
 * always. What the script does not decide that way (a story's item, a tool) is left alone.
 * The Harvest Sprites (8010DE68) do the same in code: what they like in v1 at 8010DF10. */
#include "psx.h"
#include "psx_recomp.h"
#include "gpu.h"
#include "text_pt.h"

#define SCRIPT_BASE 0x801291B0u     /* -> the script's first instruction */
#define SCRIPT_AT 0x801291B4u       /* -> the one being run */
#define SCRIPT_VARS 0x80129560u
#define VARS 64
#define GAME_VARS 0x80124A18u
#define GAME_VARS_N 48
#define V_LOVE 31
#define V_FRIENDSHIP 32
#define V_GIFT_TODAY 45
#define EVENT_BITS 0x8006C870u
#define HAND_ITEM 0x80071A8Au
#define TEXT_HEAD 5
#define SHOWN 6                     /* the answer for an animal they like */

enum { R_NONE, R_TODAY, R_MOST, R_NOTHING };
static int why_of[2];             /* the next text is ours (one for each machine, machine.c) */
#define why why_of[g_machine != 0]

static int32_t game_var(int v, int person) {
    if (v >= 49 && v < 800) return (int32_t)(MEM_R32(EVENT_BITS + (uint32_t)(v - 48) / 32 * 4) >> ((v - 48) & 31) & 1);
    if (v < 0 || v >= GAME_VARS_N) return 0;
    uint32_t e = GAME_VARS + (uint32_t)v * 20;
    uint32_t at = MEM_R32(e) + (uint32_t)person * MEM_R16(e + 6), bits = MEM_R32(e + 16);
    int kind = MEM_R16(e + 4);
    int32_t x = kind < 2 ? MEM_R8(at) : kind == 2 ? MEM_R16(at) : kind == 3 ? (int16_t)MEM_R16(at) : (int32_t)MEM_R32(at);
    if (bits) return ((uint32_t)x & bits) != 0;
    return v == 12 || v == 14 ? x + 1 : x;
}

static int compare(int32_t a, int32_t b, int how) {
    switch (how) {
    case 0: return a >= b;
    case 1: return a > b;
    case 2: return a <= b;
    case 3: return a < b;
    case 4: return a == b;
    }
    return 0;
}

static int32_t work_out(int32_t x, int32_t v, int how) {
    int64_t a = x, b = v;               /* (wide: no overflow, and INT_MIN / -1 is fine) */
    switch (how) {
    case 0: return v;
    case 1: return (int32_t)(a + b);
    case 2: return (int32_t)(a - b);
    case 3: return (int32_t)(a * b);
    case 4: return b ? (int32_t)(a / b) : x;
    case 5: return b ? (int32_t)(a % b) : x;
    }
    return x;
}

enum { F_OTHER, F_GIFT, F_WORDS };
/* where the script goes from the question with this answer: F_GIFT, the item is taken and `gain`
 * added to the game's variable `what`; F_WORDS, a text and nothing else */
static int follow(int like, int *what, int *person, int32_t *gain) {
    int32_t var[VARS];
    uint32_t base = MEM_R32(SCRIPT_BASE), at = MEM_R32(SCRIPT_AT);
    int said = 0, took = 0, out = (int16_t)MEM_R16(at + 6);
    if (out < 0 || out >= VARS) return F_OTHER;
    for (uint32_t i = 0; i < VARS; i++) var[i] = (int32_t)MEM_R32(SCRIPT_VARS + i * 4);
    var[out] = like;
    uint32_t to = MEM_R8(at + 1);
    at = to == 0xFF ? at + 16 : base + to * 16;
    for (int step = 0; step < 120; step++) {
        int a0 = (int16_t)MEM_R16(at + 4), a1 = (int16_t)MEM_R16(at + 6), yes = 1;
        int32_t a2 = (int32_t)MEM_R32(at + 8), a3 = (int32_t)MEM_R32(at + 12);
        switch (MEM_R8(at)) {
        case 2: said = 1; break;                                        /* a text */
        case 13: yes = compare(game_var(a0, a1), a3, a2); break;
        case 15: if (a0 < 0 || a0 >= VARS) return F_OTHER; yes = compare(var[a0], a3, a2); break;
        case 17: { int32_t x = game_var(a0, a1); yes = a2 <= x && x <= a3; break; }
        case 19: case 80: case 81: break;                               /* sets a bit; comes back; a feeling */
        case 21:
            if (a0 < 0 || a0 >= VARS || (a1 && (a2 < 0 || a2 >= VARS))) return F_OTHER;
            var[a0] = work_out(var[a0], a1 ? var[a2] : a2, a3);
            break;
        case 29: if (a0 != 1 || a1) return F_OTHER; yes = 0; break;     /* the hand is empty? */
        case 30:                                                        /* is it there? / takes it */
            if (a3 & 1) took = 1;
            else if (a0 == 164 && a1 == 1) yes = MEM_R16(HAND_ITEM) == 164;     /* wrapped */
            else return F_OTHER;
            break;
        case 79: case 94: yes = 0; break;                               /* the birthday's words (5 times as much) */
        case 20:
            if ((a0 != V_LOVE && a0 != V_FRIENDSHIP) || a2 < 0 || a2 >= VARS || a3 != 1) return F_OTHER;
            *what = a0;
            *person = a1;
            *gain = var[a2];
            return F_GIFT;
        case 37: return said && !took ? F_WORDS : F_OTHER;              /* the end */
        default: return F_OTHER;
        }
        to = MEM_R8(at + (yes ? 1 : 2));
        at = to == 0xFF ? at + 16 : base + to * 16;
    }
    return F_OTHER;
}

/* 800E8CE4 (800E8C14, command 57: the answer just stored) */
void gift_liked(void) {
    why = R_NONE;
    if (!g_cfg.giftback || g_view2_run || !MEM_R16(HAND_ITEM)) return;
    uint32_t at = MEM_R32(SCRIPT_AT);
    int what, person, w2, p2, out = (int16_t)MEM_R16(at + 6);
    int32_t gain, g2;
    if (MEM_R8(at) != 57 || out < 0 || out >= VARS) return;
    uint32_t answer = SCRIPT_VARS + (uint32_t)out * 4;
    int like = (int)MEM_R32(answer);
    if (like < 1 || like > 5 || follow(like, &what, &person, &gain) != F_GIFT) return;
    int reason = gain < 0 ? R_NONE
               : gain == 0 ? (game_var(V_GIFT_TODAY, person) ? R_TODAY : R_NOTHING)
               : game_var(what, person) >= (what == V_LOVE ? 65535 : 255) ? R_MOST : R_NONE;
    if (!reason) return;
    if (follow(SHOWN, &w2, &p2, &g2) != F_WORDS) return;
    MEM_W32(answer, SHOWN);
    why = reason;
}

/* 8010DF10 (8010DE68, a gift to a Harvest Sprite: s0 one was given today, s1 the sprite, s4 the
 * item; v1 what they think, 0-4, 5 and 6 animals). A wrapped one has just given 2 more */
uint32_t gift_sprite(uint32_t like, int today, uint32_t sprite, int item) {
    static const int8_t worth[2][5] = { { 9, 3, 1, -3, -9 }, { 3, 1, 0, -3, -9 } };
    why = R_NONE;
    if (!g_cfg.giftback || g_view2_run || like > 4) return like;
    int wrapped = MEM_R16(HAND_ITEM) == 164 ? 2 : 0, gain = worth[today != 0][like] + wrapped, now = (int16_t)MEM_R16(sprite + 22);
    if ((item >= 247 && item <= 249) || item == 256) return like;       /* have words of their own */
    why = gain < 0 ? R_NONE : gain == 0 ? R_TODAY : now - wrapped >= 255 ? R_MOST : R_NONE;
    if (why == R_NONE) return like;
    MEM_W16(sprite + 22, (uint16_t)(now - wrapped));
    return 5;
}

/* a save state was loaded: what was waiting for a text is not that state's (the state itself says
 * the villager shows the item, so the game's own line comes) */
void gift_state_loaded(void) {
    why_of[0] = why_of[1] = R_NONE;
}

/* a text was loaded (80022A94): the words for the animal are written over, the face stays */
void gift_text_loaded(void) {
    static const char *const en[] = { 0,
        "You already gave me a gift\ntoday. Keep this one for\nanother day!",
        "We're already the best of\nfriends! You don't need to\ngive me this, keep it.",
        "Thank you, but you should\nkeep this one!" };
    static const char *const pt[] = { 0,
        "Você já me deu um presente\nhoje. Guarde este para\noutro dia!",
        "Nossa amizade já é a maior\nque existe! Não precisa me\ndar isso, guarde para você.",
        "Agradeço, mas é melhor\nvocê ficar com este!" };
    static const char *const es[] = { 0,
        "Ya me diste un regalo hoy.\nGuarda este para otro día.",
        "¡Ya somos los mejores\namigos! No hace falta que me\nlo des, guárdalo.",
        "Gracias, pero es mejor que\nte quedes con este." };
    if (g_view2_run || !why) return;
    if (!g_cfg.giftback) { why = R_NONE; return; }
    talk_put(talk_put_words(TEXT_HEAD, (GAME_PT ? pt : g_game_lang == 4 ? es : en)[why]), 0xFFFF);
    why = R_NONE;
}
