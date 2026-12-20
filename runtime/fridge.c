/* The big fridge (bigfridge): 64 more places in the fridge, bought from TV Shopping for 8000G.
 *
 * The fridge is 64 places of 6 bytes at 80070D42 (the item, 0, how many), the tool chest right
 * after it (80070EC2). The storage menu (800F787C; its kind the word 80126E40: 0 the tool chest,
 * 1 the cabinet, 2 the fridge) is given the number of places at 800F7A04 (800F84F0: pages of 8,
 * L1 / L2 back, R1 / R2 on, the page the halfword 80126E4A), draws a page from the address made
 * at 800F7A2C and finds every place through 800F82FC (slot 9-16 and page: base + (page x 8 + slot
 * - 9) x 6, made at 800F83E4). With the big fridge the fridge has 128 places, 16 pages: those past
 * 64 are kept in RAM nothing uses (8009C000, 384 bytes) and in the card's file.
 * Cooking (the kitchen's menu) shows the rucksack (tab 0) and the fridge (tabs 1-8; the byte
 * 801273EA, kept in 0..8 at 80101F6C-80101F98); a tab's page is made at 80102574 and a place's
 * address at 8010287C (80102844): tabs 9-16 are the new pages.
 *
 * TV Shopping (Saturdays): 80108A24 moves the 9 things on (once a day) and 801084E0 shows the first
 * one shown / seen / ordered (text 600 + n; 8012D050: +8 the text, +10 = 2 shows it); its advert
 * once seen (80108B8C) is state 2, the one the phone offers (80117370: 8011760C's index, kept at
 * 8012D798; text 285 + it at 80117534; bought by 801176BC, which pays and sets state 3). Every
 * second Saturday (the day count / 7 even), with the kitchen built and no big fridge yet, the
 * channel shows the big fridge instead (the 9 things are left as they are that day): the phone
 * offers it as thing 9 (its text in place of 293's), paid here; it comes 3 days later, like the
 * others. The day it was ordered is kept with the places.
 *
 * Zack brings it, as he brings the 9 things: their deliveries are the farm's events 290-298 (one
 * for each, the farm at 6, done once: event flag 251 + the event), each waiting for its event flag
 * 103 + n (set when ordered; the condition 84 + n of 80104EC8), saying text 880 / 881 + n and giving it
 * by the event command 7 (800E9D28, a1 = n: clears the flag, sets the thing). From the 3rd day on,
 * the fridge borrows the delivery of one of the 8 kitchen things not ordered: its event is let
 * happen again (800F1AE0), its condition is true, its text says the big fridge and its command
 * gives the fridge (bit 15 of the order's day) instead of the thing.
 *
 * The card's file (the 32 KB buffer at 80137830): "FR01" at +0x7B00, the order's day + 1 at +4
 * (0 none), the places from +8, round the check sum's bytes (as greenhouse.c). */
#include "psx.h"
#include "psx_recomp.h"
#include "text_pt.h"
#include <string.h>
#include <stdio.h>

#define FRIDGE 0x80070D42u
#define FRIDGE_PLACES 64u
#define PLACE 6u
#define FRIDGE_N (FRIDGE_PLACES * PLACE)          /* 384 bytes */
#define MORE 0x8009C000u                          /* the places 64-127 (RAM nothing uses) */
#define ORDERED (MORE + FRIDGE_N)                 /* halfword: the day ordered + 1 (0 none) */
#define MENU_KIND 0x80126E40u                     /* word: 2 the fridge */
#define KIND_FRIDGE 2
#define MENU_PAGE 0x80126E4Au
#define COOK_TAB 0x801273EAu                      /* byte: 0 the rucksack, 1.. the fridge's pages */
#define DATE 0x80070CF0u                          /* halfwords: year, season, day */
#define WEEKDAY 0x80070CF6u
#define SATURDAY 6
#define HAS_KITCHEN 0x80070D06u
#define MONEY 0x80071A5Cu
#define PAY 0x800F2354u                           /* (minus the price, 1) */
#define PRICE 8000
#define DAYS 3
#define TV_SHOW 0x8012D050u                       /* +8 the text, +10 = 2 shows it */
#define TV_TEXT 608u                              /* the 9th advert's text, written over */
#define THING 9                                   /* the big fridge's index for the phone */
#define PHONE_TEXT 293u                           /* the 9th offer's text, written over */
#define TEXT_NO 0x8005E5A8u                       /* the text's number (gp+820) */
#define TEXT_BUF 0x8006E110u                      /* the text being shown (gp+828), halfwords */
#define TEXT_MAX 0x800u
#define CARD_FILE 0x80137830u
#define CARD_AT 0x7B00u
#define CARD_MARK 0x31305246u                     /* "FR01" */
#define SUM_BYTE(o) (((o) & 0x7Fu) == 0x7Fu)
#define DELIVERED 0x8000u                         /* in ORDERED: Zack brought it */
#define EV_FLAGS 0x8006C870u                      /* the event flags (8001AF44 / 8001AF70) */
#define ZACK_EVENT 290u                           /* + n: Zack brings the thing n */
#define ZACK_COND 84                              /* + n: its event flag 103 + n is set */
#define ZACK_FLAG 103
#define ZACK_TEXT 880u                            /* "the thing you ordered is here" (zack_text_no) */
#define GIVE_THING 7                              /* 800E9D28's command */
/* the queen bed (queenbed.c) sold the same way: the day ordered + 1 / DELIVERED in the halfword after ORDERED */
#define BEDORD (ORDERED + 2u)
#define BED_PRICE 10000
#define BED_CARD_AT 0x7D00u
#define BED_CARD_MARK 0x31304251u                 /* "QB01" */
#define WIFE_FLAG 0x8007AFB8u                     /* word: 1 married (the farm score's page reads it) */
#define CHILD_REC 0x800759E4u                     /* halfword: not 0 once there is a child */
int queenbed_enabled(void);

static int advert_text, offer_text;               /* our text is the next one loaded (1 fridge, 2 bed) */
static int zack_on = -1;                          /* the delivery borrowed, while it runs */
static int zack_item;                             /* ... and for which item: 1 fridge, 2 bed */
static int advert_seen_day = -1;                  /* the day the big fridge's advert was seen */

static int today(void) {
    return (int)MEM_R16(DATE) * 120 + (int)MEM_R16(DATE + 2) * 30 + (int)MEM_R16(DATE + 4);
}

static int ordered(void) { return MEM_R16(ORDERED) != 0; }

/* the big fridge is in the house: Zack brought it */
static int big(void) {
    return g_cfg.bigfridge && (MEM_R16(ORDERED) & DELIVERED);
}

/* -- Zack brings it -- */

static int ev_flag(int n) { return (int)(MEM_R32(EV_FLAGS + (uint32_t)(n >> 5) * 4u) >> (n & 31)) & 1; }

static int due(uint32_t o) { return o && !(o & DELIVERED) && today() >= (int)o - 1 + DAYS; }

/* the delivery it borrows (0-7), -1 not now: ordered 3 days ago or more, not brought yet. The fridge
 * takes the highest free kitchen thing's, the bed the lowest, so two never meet. *item = which. */
static int zack_thing(int *item) {
    if (g_view2_run) return -1;
    int fr = g_cfg.bigfridge && due(MEM_R16(ORDERED)), bd = queenbed_enabled() && due(MEM_R16(BEDORD));
    if (zack_on >= 0) { *item = zack_item; return zack_on; }   /* the one running */
    int f = -1, b = -1;
    if (fr) for (int n = 7; n >= 0; n--) if (!ev_flag(ZACK_FLAG + n)) { f = n; break; }
    if (bd) for (int n = 0; n < 8; n++) if (!ev_flag(ZACK_FLAG + n) && n != f) { b = n; break; }
    if (f >= 0) { *item = 1; return f; }
    if (b >= 0) { *item = 2; return b; }
    return -1;
}

/* is the event done (800F1AE0's entry, a0 the event): the borrowed one is not */
int fridge_zack_new(CPU *c) {
    int it, n = zack_thing(&it);
    if (n < 0 || (c->r[4] & 0x3FFu) != ZACK_EVENT + (uint32_t)n) return 0;
    c->r[2] = 1;
    return 1;
}

/* a condition (80104EC8's entry, a0): the borrowed thing is ordered */
int fridge_zack_cond(CPU *c) {
    int it, n = zack_thing(&it);
    if (n < 0 || (int16_t)c->r[4] != ZACK_COND + n) return 0;
    c->r[2] = 1;
    return 1;
}

/* an event starts (800F12D0's entry, a0 the event) */
void fridge_zack_start(uint32_t ev) {
    if (g_view2_run) return;
    int it, n = zack_thing(&it);
    if (n >= 0 && (ev & 0x3FFu) == ZACK_EVENT + (uint32_t)n) { zack_on = n; zack_item = it; }   /* until given (or the card loads) */
}

/* an event's command (800E9D28's entry): the borrowed thing given is the big fridge */
int fridge_zack_give(CPU *c) {
    if (g_view2_run || zack_on < 0 || (int16_t)c->r[4] != GIVE_THING || (int16_t)c->r[5] != zack_on) return 0;
    zack_on = -1;
    uint32_t at = zack_item == 2 ? BEDORD : ORDERED;
    MEM_W16(at, (uint16_t)(MEM_R16(at) | DELIVERED));
    LOGI("%s: Zack brought it (day %d)", zack_item == 2 ? "queenbed" : "bigfridge", today());
    c->r[2] = 1;
    return 1;
}

/* TV Shopping shows the big fridge today */
static int fridge_day(void) {
    if (!g_cfg.bigfridge || ordered() || MEM_R16(HAS_KITCHEN) == 0) return 0;
    if (MEM_R16(WEEKDAY) != SATURDAY) return 0;
    return (today() / 7) % 2 == 0;
}

/* the queen bed is owned (queenbed.c): Zack brought it */
int queenbed_owned(void) { return queenbed_enabled() && (MEM_R16(BEDORD) & DELIVERED); }

/* TV Shopping shows the queen bed today: a Saturday the fridge does not have, married with a child,
 * not ordered yet */
static int bed_day(void) {
    if (!queenbed_enabled() || MEM_R16(BEDORD) || fridge_day()) return 0;
    if (MEM_R16(WEEKDAY) != SATURDAY) return 0;
    return MEM_R32(WIFE_FLAG) == 1 && MEM_R16(CHILD_REC) != 0;
}

/* what the 9th advert slot is today: 0 none, 1 the big fridge, 2 the queen bed */
static int tv_item(void) { return fridge_day() ? 1 : bed_day() ? 2 : 0; }
int fridge_tv_day(void) { return tv_item() != 0; }

/* its advert seen today (marks.c: the TV's mark goes) */
int fridge_tv_seen(void) { return advert_seen_day == today(); }

/* an address past the fridge's 64 places (made from the fridge's base): one of the new places */
static uint32_t more_addr(uint32_t a) {
    if (a >= FRIDGE + FRIDGE_N && a < FRIDGE + 2u * FRIDGE_N) return MORE + (a - FRIDGE - FRIDGE_N);
    return a;
}

/* -- the storage menu -- */

/* the places given to the menu (800F7A04's a0 = 64) */
uint32_t fridge_menu_places(uint32_t n) {
    if (g_view2_run || !big() || MEM_R32(MENU_KIND) != KIND_FRIDGE) return n;
    return 2u * FRIDGE_PLACES;
}

/* the page drawn (800F7A2C: a3 = s3 + page x 48, s3 the storage) */
uint32_t fridge_menu_page(uint32_t base, uint32_t a) {
    if (!big() || base != FRIDGE) return a;
    return more_addr(a);
}

/* a place's address (800F83E4, v0) */
uint32_t fridge_menu_place(uint32_t a) {
    if (!big() || MEM_R32(MENU_KIND) != KIND_FRIDGE) return a;
    return more_addr(a);
}

/* the menu's tidying (Square: 800F8224 with the base and 64, a1 at 800F7CFC): the new places too,
 * once the game is done with its own */
static void tidy(uint32_t base, uint32_t n) {
    uint32_t to = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a = base + i * PLACE;
        if (!MEM_R16(a)) continue;
        if (to != i) {
            uint32_t b = base + to * PLACE;
            for (uint32_t k = 0; k < PLACE; k += 2) MEM_W16(b + k, MEM_R16(a + k));
            for (uint32_t k = 0; k < PLACE; k += 2) MEM_W16(a + k, 0);
        }
        to++;
    }
}

void fridge_menu_tidied(void) {
    if (g_view2_run || !big() || MEM_R32(MENU_KIND) != KIND_FRIDGE) return;
    tidy(MORE, FRIDGE_PLACES);
}

/* -- cooking: the fridge's tabs -- */

/* the tab kept in 0..8 (80101F6C..80101F98): v0 = tab < 9 at 80101F78 and 80101F8C, 8 at 80101F7C */
uint32_t fridge_cook_tab_ok(uint32_t v) {
    if (!big()) return v;
    return (int8_t)MEM_R8(COOK_TAB) < 1 + 2 * 8;
}

uint32_t fridge_cook_last_tab(uint32_t v) { return big() ? 16u : v; }

/* a tab's page (80102574, s5) and a place in it (8010287C, v0) */
uint32_t fridge_cook_addr(uint32_t a) { return big() ? more_addr(a) : a; }

/* -- TV Shopping -- */

/* the day's move of the 9 things (80108A24's entry): not on the big fridge's day */
int fridge_tv_skip(void) { return !g_view2_run && fridge_tv_day(); }

/* a thing's state read by the advert's search (80108558, v0): none of the 9 that day */
uint32_t fridge_tv_state(uint32_t v) { return fridge_tv_day() ? 0u : v; }

/* nothing of the 9 to show (80108580, v0 = 0): the big fridge's advert */
uint32_t fridge_tv_show(uint32_t v) {
    if (g_view2_run || !fridge_tv_day()) return v;
    MEM_W16(TV_SHOW + 8u, TV_TEXT);
    MEM_W16(TV_SHOW + 10u, 2);
    advert_text = tv_item();
    return 1;
}

/* the advert seen (80108B8C's entry): ours is not one of the 9 */
int fridge_tv_seen_now(void) {
    if (g_view2_run || !fridge_tv_day()) return 0;
    if ((int16_t)MEM_R16(TV_SHOW + 10u) == 2 && MEM_R16(TV_SHOW + 8u) == TV_TEXT
        && advert_seen_day != today()) {
        advert_seen_day = today();
        LOGI("bigfridge: the advert seen");
    }
    return 1;
}

/* the phone's thing (80117388: 8011760C's index, -1 none): the big fridge once its advert was seen */
uint32_t fridge_phone_pick(uint32_t v) {
    if (g_view2_run || !fridge_tv_day() || !fridge_tv_seen()) return v;
    return THING;
}

/* the offer's text (80117534: s1 = a0 + 285) */
uint32_t fridge_phone_text(uint32_t a0, uint32_t s1) {
    if (g_view2_run || a0 != THING) return s1;
    offer_text = tv_item();
    return PHONE_TEXT;
}

/* bought (801176BC's entry, a0 the thing): v0 = 1 paid, 0 not enough money */
int fridge_phone_buy(CPU *c) {
    if (c->r[4] != THING) return 0;
    int item = tv_item(), price = item == 2 ? BED_PRICE : PRICE;
    if ((int32_t)MEM_R32(MONEY) < price) {
        c->r[2] = 0;
        return 1;
    }
    uint32_t regs[32], hi = c->hi, lo = c->lo;
    memcpy(regs, c->r, sizeof regs);
    c->r[29] = regs[29] - 0x80;
    c->r[4] = (uint32_t)-price;
    c->r[5] = 1;
    call_addr(c, PAY);
    memcpy(c->r, regs, sizeof regs);
    c->hi = hi;
    c->lo = lo;
    MEM_W16(item == 2 ? BEDORD : ORDERED, (uint16_t)(today() + 1));
    LOGI("%s: ordered (day %d), here in %d days", item == 2 ? "queenbed" : "bigfridge", today(), DAYS);
    c->r[2] = 1;
    return 1;
}

/* -- the texts -- */

static uint32_t put_base = TEXT_BUF, put_max = TEXT_MAX;

static uint32_t put(uint32_t at, uint16_t h) {
    if (at < put_max) MEM_W16(put_base + at * 2, h);
    return at + 1;
}

static uint32_t put_words(uint32_t at, const char *s) {
    for (; *s; s++) {
        char ch = *s;
        int g = pt_glyph(&s);
        if (g >= 0) at = put(at, (uint16_t)g);
        else if (ch == '-') at = put(at, 0x69);
        else if (ch >= 'A' && ch <= 'Z') at = put(at, (uint16_t)(ch - 'A'));
        else if (ch >= 'a' && ch <= 'z') at = put(at, (uint16_t)(0x20 + ch - 'a'));
        else if (ch >= '0' && ch <= '9') at = put(at, game_digit(ch - '0'));
        else if (ch == ' ') at = put(at, 0x0FFD);
        else if (ch == ',') at = put(at, 0x8C);
        else if (ch == '.') at = put(at, 0x6C);
        else if (ch == '?') at = put(at, 0x62);
        else if (ch == '!') at = put(at, 0x63);
        else if (ch == ':') at = put(at, 0x66);
        else if (ch == '"') at = put(at, 0x8E);
        else if (ch == '\'') at = put(at, 0x8D);
        else if (ch == '\n') at = put(at, 0xFFFE);
    }
    return at;
}

/* the window's codes before the words (0E00-0FFF), kept */
static uint32_t words_at(void) {
    uint32_t at = 0;
    while (at < 16) {
        uint16_t h = MEM_R16(TEXT_BUF + at * 2);
        if (h < 0x0E00 || h > 0x0FFF) break;
        at++;
    }
    return at;
}

/* the port's own words, in the game's glyphs, at addr (up to max halfwords with the 0xFFFF end) */
void text_write(uint32_t addr, uint32_t max, const char *s) {
    put_base = addr;
    put_max = max - 1u;
    uint32_t at = put_words(0, s);
    MEM_W16(addr + (at < max ? at : max - 1u) * 2u, 0xFFFF);
    put_base = TEXT_BUF;
    put_max = TEXT_MAX;
}

/* the port's own words in place of the text just loaded, its window's codes kept */
void text_put_own(const char *s) { put(put_words(words_at(), s), 0xFFFF); }

/* a line of the port's own words after the text just loaded (0: no room) */
int text_add_line(const char *s) {
    uint32_t end = words_at();
    while (end < TEXT_MAX && MEM_R16(TEXT_BUF + end * 2) != 0xFFFF) end++;
    if (end + 40 >= TEXT_MAX) return 0;
    put(put_words(put(end, 0xFFFE), s), 0xFFFF);
    return 1;
}

/* how many of an item the fridge keeps (its 64 more places too, once in the house) */
int fridge_count(int16_t item) {
    int n = 0;
    for (uint32_t i = 0; i < 2u * FRIDGE_PLACES; i++) {
        if (i >= FRIDGE_PLACES && !big()) break;
        uint32_t e = i < FRIDGE_PLACES ? FRIDGE + i * PLACE : MORE + (i - FRIDGE_PLACES) * PLACE;
        if ((int16_t)MEM_R16(e) == item) n += MEM_R16(e + 4) ? MEM_R16(e + 4) : 1;
    }
    return n;
}

/* the delivery's words: 880 the first thing's, 881 said after each, 882.. the others' */
static uint32_t zack_text_no(int n) { return n == 0 ? ZACK_TEXT : ZACK_TEXT + 1u + (uint32_t)n; }

/* Zack's words for the big fridge. An event's text comes from the disc a few frames after
 * 80022A94: written again (each vblank) until it stays ours. */
static uint16_t zack_head[8];

static void zack_put(void) {
    static const char *const here[2][3] = {
        { "Hey, the Big Fridge you\nordered is here.",
          "Ei, chegou a Geladeira Grande\nque você encomendou.",
          "Oye, llegó la Nevera Grande\nque encargaste." },
        { "Hey, the Queen Bed you\nordered is here. Enjoy it\nwith your family!",
          "Ei, chegou a Cama de Casal\nque você encomendou.\nAproveite com a família!",
          "Oye, llegó la Cama Grande\nque encargaste.\n¡Disfrútala en familia!" } };
    int l = GAME_PT ? 1 : g_game_lang == 4 ? 2 : 0;
    uint32_t at = words_at();
    put(put_words(at, here[zack_item == 2][l]), 0xFFFF);
    for (int i = 0; i < 8; i++) zack_head[i] = MEM_R16(TEXT_BUF + (at + (uint32_t)i) * 2);
}

/* each vblank (sched.c): events don't run the farm's tick */
void fridge_text_tick(void) {
    if (zack_on < 0) return;                       /* given: the event is over */
    if (MEM_R32(TEXT_NO) != zack_text_no(zack_on)) return;   /* (another number while loading) */
    uint32_t at = words_at();
    for (int i = 0; i < 8; i++)
        if (MEM_R16(TEXT_BUF + (at + (uint32_t)i) * 2) != zack_head[i]) {
            zack_put();
            return;
        }
}

/* a text was loaded (80022A94): the big fridge's advert or offer in place of the 9th's */
void fridge_text_loaded(void) {
    if (g_view2_run) return;
    uint32_t no = MEM_R32(TEXT_NO);                /* other texts first (the TV's question...) */
    if (zack_on >= 0 && no == zack_text_no(zack_on)) {
        zack_put();
        return;
    }
    if (!advert_text && !offer_text) return;
    int ad = advert_text && no == TV_TEXT;
    if (!ad && !(offer_text && no == PHONE_TEXT)) return;
    static const char *const advert[2][3] = {
      { "\"Today's special offer:\nthe Big Fridge! 64 more\nplaces for your food, for\nonly 8000G. Call us now!\"",
        "\"Oferta especial de hoje:\na Geladeira Grande! Mais 64\nlugares para sua comida, por\napenas 8000G. Ligue já!\"",
        "\"Oferta especial de hoy:\nla Nevera Grande! 64 sitios\nmás para tu comida, por\nsolo 8000G. ¡Llama ya!\"" },
      { "\"Today's special offer:\nthe Queen Bed! One big bed\nfor the whole family, for\nonly 10000G. Call us now!\"",
        "\"Oferta especial de hoje:\na Cama de Casal! Uma cama\ngrande para a família toda,\npor apenas 10000G. Ligue já!\"",
        "\"Oferta especial de hoy:\nla Cama Grande! Una cama\npara toda la familia, por\nsolo 10000G. ¡Llama ya!\"" } };
    static const char *const offer[2][3] = {
      { "\"Our next item is this\nBig Fridge for 8000G.\nHow would you like to own\nthis?\"",
        "\"Nosso próximo item é esta\nGeladeira Grande por 8000G.\nGostaria de comprá-la?\"",
        "\"Nuestro siguiente artículo\nes esta Nevera Grande por\n8000G. ¿Le gustaría tenerla?\"" },
      { "\"Our next item is this\nQueen Bed for 10000G.\nHow would you like to own\nthis?\"",
        "\"Nosso próximo item é esta\nCama de Casal por 10000G.\nGostaria de comprá-la?\"",
        "\"Nuestro siguiente artículo\nes esta Cama Grande por\n10000G. ¿Le gustaría tenerla?\"" } };
    int lang = GAME_PT ? 1 : g_game_lang == 4 ? 2 : 0;
    int bed = (ad ? advert_text : offer_text) == 2;
    const char *s = ad ? advert[bed][lang] : offer[bed][lang];
    if (ad) advert_text = 0; else offer_text = 0;
    put(put_words(words_at(), s), 0xFFFF);
}

/* -- the card's file -- */

static void card_copy(uint32_t o, uint32_t ram, uint32_t n, int save) {
    for (uint32_t i = 0; i < n; i++, o++) {
        if (SUM_BYTE(o)) o++;
        if (save) MEM_W8(CARD_FILE + o, MEM_R8(ram + i));
        else MEM_W8(ram + i, MEM_R8(CARD_FILE + o));
    }
}

void fridge_card_save(void) {
    if (g_cfg.bigfridge) {
        MEM_W32(CARD_FILE + CARD_AT, CARD_MARK);
        card_copy(CARD_AT + 4u, ORDERED, 2, 1);
        card_copy(CARD_AT + 8u, MORE, FRIDGE_N, 1);
    }
    if (queenbed_enabled()) {
        MEM_W32(CARD_FILE + BED_CARD_AT, BED_CARD_MARK);
        card_copy(BED_CARD_AT + 4u, BEDORD, 2, 1);
    }
}

void fridge_card_load(void) {
    if (g_cfg.bigfridge) {
        if (MEM_R32(CARD_FILE + CARD_AT) == CARD_MARK) {
            card_copy(CARD_AT + 4u, ORDERED, 2, 0);
            card_copy(CARD_AT + 8u, MORE, FRIDGE_N, 0);
        } else {
            for (uint32_t i = 0; i < FRIDGE_N + 2u; i += 2) MEM_W16(MORE + i, 0);
        }
    }
    if (queenbed_enabled()) {
        if (MEM_R32(CARD_FILE + BED_CARD_AT) == BED_CARD_MARK) card_copy(BED_CARD_AT + 4u, BEDORD, 2, 0);
        else MEM_W16(BEDORD, 0);
    }
    advert_seen_day = -1;
    zack_on = -1;
}

/* -- the page counters: 2 digits from page 10 on (8001A970 / 8001AAF4 with 1 digit draw only the
 * last), the page one glyph to the left so its "/" is not hit -- */

/* the storage menu's (800F8B4C): the page's digits (a2 at 800F8B6C) and x (a2 at 800F8B94), the
 * count's digits (a2 at 800F8BE4, a0 the count) */
uint32_t fridge_page_digits(uint32_t v) { return MEM_R16(MENU_PAGE) + 1u >= 10u ? 2u : v; }
uint32_t fridge_page_x(uint32_t x) { return MEM_R16(MENU_PAGE) + 1u >= 10u ? x - 8u : x; }
uint32_t fridge_count_digits(uint32_t v, uint32_t n) { return (int32_t)n >= 10 ? 2u : v; }

/* cooking's (80101C94: a1 the tab's digits, 80101C9C: a3 its x; 80101CD0: a1 the count's digits) */
uint32_t fridge_tab_digits(uint32_t v) { return (int8_t)MEM_R8(COOK_TAB) >= 10 ? 2u : v; }
uint32_t fridge_tab_x(uint32_t x) { return (int8_t)MEM_R8(COOK_TAB) >= 10 ? x - 9u : x; }

