/* SDL2 frontend: window/presentation, keyboard + game controller input (XInput/Xbox pads on
 * Windows, evdev on Linux), audio output and frame pacing.  Also implements the headless
 * test mode (scripted input + screenshots) used for automated verification. */
#include "psx.h"
#include "gpu.h"
#include "gte.h"
#include <SDL.h>
#include <SDL_syswm.h>      /* the Vulkan renderer's window handles (also declares them for sdl_dyn.h) */
#include <SDL_vulkan.h>
#ifndef _WIN32
#include "sdl_dyn.h"
#endif
#include <ctype.h>
#include <math.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif
#ifdef HMBTN_VULKAN
#include "vk/vk_renderer.h"
#endif
#include "overlay.h"
#include "crt_params.h"

uint16_t g_pad_buttons[2];
bool g_pad_connected[2];

static SDL_Window *win;
static void update_title(void);
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_AudioDeviceID audio;
static int audio_ok;
static uint32_t *frame_px;
static int fullscreen;
static uint64_t perf_next;
/* vsync: the game's window waits for the screen's refresh. On a screen of about 60k Hz (60, 120, 180,
 * 240) the game keeps time with it, a VBlank every vsync_k refreshes, each shown alike; on others
 * (vsync_k 0) the emulated clock keeps its 59.29 Hz and G-Sync/FreeSync shows each picture as it comes.
 * frame_hz: VBlanks a second as they come while keeping time with the screen (the sound follows it). */
static int vsync_k;
static double vsync_hz, frame_hz = 59.2898;
static int shot_request;
/* the second view (--p2 on one PC, p2view.c): a second window, following farmer 2 */
static SDL_Window *win2;
static SDL_Renderer *ren2;
static uint32_t *v2i_px;            /* farmer 2's window's in-between picture, when v2i_shown */
static int v2i_shown, v2i_w, v2i_h;
/* Vulkan shows the pictures in the windows (vkp, vkp2): main_gpu, v2i_gpu: the picture is the GPU's
 * (kept in slot 0, 2), not the CPU's in frame_px, v2i_px */
static int vkp, vkp2, main_gpu, v2i_gpu;
static SDL_Texture *tex2;
static uint32_t *frame2_px;
static int fullscreen2;

#define MAX_PADS 4
static SDL_GameController *pads[MAX_PADS];

/* ------------------------------------------------------------------ input bindings */
/* PS buttons in a fixed order; each can be bound to several keys and controller inputs. */
static const struct { const char *name; uint16_t bit; } ps_buttons[14] = {
    { "up", PAD_UP }, { "down", PAD_DOWN }, { "left", PAD_LEFT }, { "right", PAD_RIGHT },
    { "cross", PAD_CROSS }, { "circle", PAD_CIRCLE }, { "square", PAD_SQUARE }, { "triangle", PAD_TRIANGLE },
    { "l1", PAD_L1 }, { "r1", PAD_R1 }, { "l2", PAD_L2 }, { "r2", PAD_R2 },
    { "start", PAD_START }, { "select", PAD_SELECT },
};
#define MAX_BIND 6
static char bind_keys[14][128] = {
    "Up", "Down", "Left", "Right",
    "X,Space,K", "Z,L", "S,J", "A,I",
    "Q", "W", "1", "2",
    "Return", "Right Shift,Backspace",
};
/* SDL game controller names: a b x y back start leftshoulder rightshoulder dpup ...;
 * "lefttrigger"/"righttrigger" are analog triggers */
static char bind_pad[14][128] = {
    "dpup", "dpdown", "dpleft", "dpright",
    "a", "b", "x", "y",
    "leftshoulder", "rightshoulder", "lefttrigger", "righttrigger",
    "start", "back",
};
/* fast-forward (held), not a PS button: key_fastforward / pad_fastforward, the last entry below */
static char ff_keys[128] = "Tab", ff_pad[128] = "leftstick";
/* the screenshot key(s), key_screenshot: F12 is also Steam's overlay screenshot key, which keeps it */
static char shot_keys[128] = "F12";
static SDL_Scancode shot_codes[MAX_BIND];
static SDL_Scancode key_codes[15][MAX_BIND];
static int pad_codes[15][MAX_BIND];     /* SDL_GameControllerButton, or 1000+axis for triggers */
static int stick_as_dpad = 1;
static int rumble = 1;
/* Ctrl / Alt (each side) not bound to a game button: held, they keep the game's buttons as they were
 * (Ctrl+1 is no L2) and make the save state keys, Ctrl+1..8 / Alt+1..8 */
static int shortcut_mods;

bool platform_set_binding(const char *key, const char *val) {
    int is_key = !strncmp(key, "key_", 4), is_pad = !strncmp(key, "pad_", 4);
    if (!strcmp(key, "stick_as_dpad")) { stick_as_dpad = atoi(val); return true; }
    if (!strcmp(key, "rumble")) { rumble = atoi(val); return true; }
    if (!is_key && !is_pad) return false;
    if (!strcmp(key + 4, "fastforward")) { snprintf(is_key ? ff_keys : ff_pad, 128, "%s", val); return true; }
    if (is_key && !strcmp(key + 4, "screenshot")) { snprintf(shot_keys, sizeof shot_keys, "%s", val); return true; }
    for (int i = 0; i < 14; i++) {
        if (!strcmp(key + 4, ps_buttons[i].name)) {
            snprintf(is_key ? bind_keys[i] : bind_pad[i], 128, "%s", val);
            return true;
        }
    }
    return false;
}

/* The first key (pad 0) or controller button (pad 1) bound to PS button i (ps_buttons' order: 4 cross ..
 * 7 triangle, 8 l1 .. 11 r2) as written in hmbtn.ini, for the button prompts (texpack_buttons); "" if none. */
void platform_first_binding(int pad, int i, char *out, size_t n) {
    const char *s = pad ? bind_pad[i] : bind_keys[i];
    size_t k = 0;
    while (*s == ' ') s++;
    while (s[k] && s[k] != ',' && k + 1 < n) { out[k] = s[k]; k++; }
    while (k && out[k - 1] == ' ') k--;
    out[k] = 0;
}

static int shot_key(SDL_Scancode s) {
    for (int k = 0; k < MAX_BIND; k++)
        if (shot_codes[k] != SDL_SCANCODE_UNKNOWN && shot_codes[k] == s) return 1;
    return 0;
}

static void resolve_bindings(void) {
    shortcut_mods = KMOD_CTRL | KMOD_ALT;
    {
        char buf[128], *save = NULL;
        int n = 0;
        snprintf(buf, sizeof buf, "%s", shot_keys);
        for (int k = 0; k < MAX_BIND; k++) shot_codes[k] = SDL_SCANCODE_UNKNOWN;
        for (char *t = strtok_r(buf, ",", &save); t && n < MAX_BIND; t = strtok_r(NULL, ",", &save)) {
            while (*t == ' ') t++;
            SDL_Scancode sc = SDL_GetScancodeFromName(t);
            if (sc == SDL_SCANCODE_UNKNOWN) LOGW("unknown key name '%s' for screenshot", t);
            else shot_codes[n++] = sc;
        }
    }
    for (int i = 0; i < 15; i++) {
        for (int k = 0; k < MAX_BIND; k++) { key_codes[i][k] = SDL_SCANCODE_UNKNOWN; pad_codes[i][k] = -1; }
        char buf[128], *save = NULL;
        const char *what = i < 14 ? ps_buttons[i].name : "fastforward";
        snprintf(buf, sizeof buf, "%s", i < 14 ? bind_keys[i] : ff_keys);
        int n = 0;
        for (char *t = strtok_r(buf, ",", &save); t && n < MAX_BIND; t = strtok_r(NULL, ",", &save)) {
            while (*t == ' ') t++;
            SDL_Scancode sc = SDL_GetScancodeFromName(t);
            if (sc == SDL_SCANCODE_UNKNOWN) LOGW("unknown key name '%s' for %s", t, what);
            else key_codes[i][n++] = sc;
            if (sc == SDL_SCANCODE_LCTRL) shortcut_mods &= ~KMOD_LCTRL;
            if (sc == SDL_SCANCODE_RCTRL) shortcut_mods &= ~KMOD_RCTRL;
            if (sc == SDL_SCANCODE_LALT) shortcut_mods &= ~KMOD_LALT;
            if (sc == SDL_SCANCODE_RALT) shortcut_mods &= ~KMOD_RALT;
        }
        snprintf(buf, sizeof buf, "%s", i < 14 ? bind_pad[i] : ff_pad);
        n = 0;
        for (char *t = strtok_r(buf, ",", &save); t && n < MAX_BIND; t = strtok_r(NULL, ",", &save)) {
            while (*t == ' ') t++;
            if (!strcmp(t, "lefttrigger")) { pad_codes[i][n++] = 1000 + SDL_CONTROLLER_AXIS_TRIGGERLEFT; continue; }
            if (!strcmp(t, "righttrigger")) { pad_codes[i][n++] = 1000 + SDL_CONTROLLER_AXIS_TRIGGERRIGHT; continue; }
            SDL_GameControllerButton gb = SDL_GameControllerGetButtonFromString(t);
            if (gb == SDL_CONTROLLER_BUTTON_INVALID) LOGW("unknown controller button '%s' for %s", t, what);
            else pad_codes[i][n++] = gb;
        }
    }
}

/* ------------------------------------------------------------------ input script (testing) */
typedef struct { int frame, dur, end, period, p2; uint16_t btn; } ScriptEv;   /* p2: farmer 2's buttons */
/* the cheats changed while playing ("cheats@FRAME=money:stamina:clock:rucksack:materials:tools" in a
 * recording; older ones have the first four) */
#define CHEAT_EVENTS 256
static struct { int frame, v[CHEATS]; } cheat_ev[CHEAT_EVENTS];
static int n_cheat_ev;
/* the jukebox's song chosen while playing (F7; "jukebox@FRAME=N" in a recording) */
#define JUKEBOX_EVENTS 256
static struct { int frame, song; } jukebox_ev[JUKEBOX_EVENTS];
static int n_jukebox_ev, jukebox_want = -1;
static ScriptEv *script;
static int nscript, script_cap;

static const struct { const char *n; uint16_t b; } names[] = {
    { "UP", PAD_UP }, { "DOWN", PAD_DOWN }, { "LEFT", PAD_LEFT }, { "RIGHT", PAD_RIGHT },
    { "CROSS", PAD_CROSS }, { "X", PAD_CROSS }, { "CIRCLE", PAD_CIRCLE }, { "O", PAD_CIRCLE },
    { "SQUARE", PAD_SQUARE }, { "TRIANGLE", PAD_TRIANGLE }, { "L1", PAD_L1 }, { "R1", PAD_R1 },
    { "L2", PAD_L2 }, { "R2", PAD_R2 }, { "START", PAD_START }, { "SELECT", PAD_SELECT },
};

static uint16_t parse_buttons(const char *s) {
    uint16_t b = 0;
    char tok[32];
    while (*s) {
        int n = 0;
        while (*s && *s != '+' && n < 31) tok[n++] = (char)toupper((unsigned char)*s++);
        tok[n] = 0;
        if (*s == '+') s++;
        for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (!strcmp(tok, names[i].n)) b |= names[i].b;
    }
    return b;
}

static void parse_script(const char *s) {
    /* "frame:BUTTONS[:dur],..." or repeating "start-end/period:BUTTONS[:dur]", farmer 2's (--p2)
     * with "p2 " before; "@FILE" reads the events from a file, one per line (e.g. made with --record) */
    char *buf;
    if (s[0] == '@') {
        FILE *f = fopen(s + 1, "rb");
        long n;
        if (!f) { LOGE("cannot open input script %s", s + 1); return; }
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        buf = calloc((size_t)n + 1, 1);
        if (fread(buf, 1, (size_t)n, f) != (size_t)n) LOGE("short read of %s", s + 1);
        fclose(f);
        for (char *p = buf; *p; p++) if (*p == '\n' || *p == '\r') *p = ',';
    } else {
        buf = strdup(s);
    }
    char *save = NULL;
    for (char *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        ScriptEv e = { 0, 6, 0, 0, 0, 0 };
        if (!strncmp(tok, "p2 ", 3)) { e.p2 = 1; tok += 3; }
        if (!strncmp(tok, "fastcd=", 7)) {      /* from --record (first line) */
            g_cfg.fast_cd = atoi(tok + 7);
            g_cfg.precisecull = 0;              /* recordings made before it have no precisecull= */
            g_cfg.spritechair = 0;              /* nor spritechair= */
            g_cfg.shipreach = 0;                /* nor shipreach= */
            g_cfg.shipfree = 0;                 /* nor shipfree= (shipreach took game time) */
            g_cfg.edgefill = 0;                 /* nor edgefill= */
            g_cfg.mapext = 0;                   /* nor mapext= */
            g_cfg.friendpage = 0;               /* written only when on */
            g_cfg.birthdays = 0;                /* nor birthdays= */
            g_cfg.spritespeed = 3;              /* spritespeed= only when not 3 */
            g_cfg.spriteskill = 5;              /* spriteskill= only when not 5 */
            g_cfg.bellherd = 0;                 /* nor bellherd= */
            g_cfg.doorreach = 0;                /* nor doorreach= */
            g_cfg.eggreach = 0;                 /* nor eggreach= */
            g_cfg.bagstack = 0;                 /* nor bagstack= */
            g_cfg.shipopen = 0;                 /* nor shipopen= */
            g_cfg.pileamount = 0;               /* nor pileamount= */
            g_cfg.festivalwool = 0;             /* nor festivalwool= */
            g_cfg.shopcount = 0;                /* nor shopcount= */
            g_cfg.hardmode = 0;                 /* nor hardmode= */
            g_cfg.bigfridge = 0;                /* nor bigfridge= */
            g_cfg.clockspeed = 100;             /* clockspeed= only when not 100 */
            g_cfg.queenbed = 0;                 /* nor queenbed= */
            g_jukebox = 0;                      /* nor jukebox= */
            g_cfg.animalmarks = 0;              /* nor animalmarks= */
            g_cfg.mailmark = 0;                 /* nor mailmark= */
            g_cfg.tvmark = 0;                   /* nor tvmark= */
            g_cfg.nowilddog = 0;                /* nor nowilddog= */
            g_cfg.dogfollow = 0;                /* nor dogfollow= */
            g_cfg.petstats = 0;                 /* nor petstats= */
            g_cfg.horsetown = 0;                /* nor horsetown= */
            g_cfg.eggmarks = 0;                 /* nor eggmarks= */
            g_cfg.outfitshop = 0;               /* nor outfitshop= */
            g_cfg.giftback = 0;                 /* nor giftback= */
            g_cfg.swapitem = 0;                 /* nor swapitem= */
            g_cfg.dualshock = 0;                /* nor dualshock=: a digital pad then */
            continue;
        }
        if (!strncmp(tok, "precisecull=", 12)) { g_cfg.precisecull = atoi(tok + 12); continue; }
        if (!strncmp(tok, "dualshock=", 10)) { g_cfg.dualshock = atoi(tok + 10); continue; }
        if (!strncmp(tok, "widescreen=", 11)) {     /* from --record: widescreen changes what the game does */
            if (sscanf(tok + 11, "%d:%d", &g_cfg.ws_w, &g_cfg.ws_h) != 2) g_cfg.ws_w = g_cfg.ws_h = 0;
            continue;
        }
        if (!strncmp(tok, "autoslot=", 9)) { g_cfg.autoslot = atoi(tok + 9); continue; }
        if (!strncmp(tok, "quickui=", 8)) { g_cfg.quickui = atoi(tok + 8); continue; }
        if (!strncmp(tok, "skipscenes=", 11)) { g_cfg.skipscenes = atoi(tok + 11); continue; }
        if (!strncmp(tok, "textspeed=", 10)) { g_cfg.textspeed = atoi(tok + 10); continue; }
        if (!strncmp(tok, "emptybag=", 9)) { g_cfg.emptybag = atoi(tok + 9); continue; }
        if (!strncmp(tok, "earlycabinet=", 13)) { g_cfg.earlycabinet = atoi(tok + 13); continue; }
        if (!strncmp(tok, "cropwalk=", 9)) { g_cfg.cropwalk = atoi(tok + 9); continue; }
        if (!strncmp(tok, "spritechair=", 12)) { g_cfg.spritechair = atoi(tok + 12); continue; }
        if (!strncmp(tok, "shipreach=", 10)) { g_cfg.shipreach = atoi(tok + 10); continue; }
        if (!strncmp(tok, "shipfree=", 9)) { g_cfg.shipfree = atoi(tok + 9); continue; }
        if (!strncmp(tok, "edgefill=", 9)) { g_cfg.edgefill = atoi(tok + 9); continue; }
        if (!strncmp(tok, "mapext=", 7)) { g_cfg.mapext = atoi(tok + 7); continue; }
        if (!strncmp(tok, "friendpage=", 11)) { g_cfg.friendpage = atoi(tok + 11); continue; }
        if (!strncmp(tok, "birthdays=", 10)) { g_cfg.birthdays = atoi(tok + 10); continue; }
        if (!strncmp(tok, "staminabar=", 11)) { g_cfg.staminabar = atoi(tok + 11); continue; }
        if (!strncmp(tok, "bulkfood=", 9)) { g_cfg.bulkfood = atoi(tok + 9); continue; }
        if (!strncmp(tok, "shopcount=", 10)) { g_cfg.shopcount = atoi(tok + 10); continue; }
        if (!strncmp(tok, "spritehire=", 11)) { g_cfg.spritehire = atoi(tok + 11); continue; }
        if (!strncmp(tok, "clockspeed=", 11)) { g_cfg.clockspeed = atoi(tok + 11); continue; }
        if (!strncmp(tok, "spritespeed=", 12)) { g_cfg.spritespeed = atoi(tok + 12); continue; }
        if (!strncmp(tok, "spriteskill=", 12)) { g_cfg.spriteskill = atoi(tok + 12); continue; }
        if (!strncmp(tok, "sturdygreenhouse=", 17)) { g_cfg.sturdygreenhouse = atoi(tok + 17); continue; }
        if (!strncmp(tok, "biggreenhouse=", 14)) { g_cfg.biggreenhouse = atoi(tok + 14); continue; }
        if (!strncmp(tok, "buildorder=", 11)) { g_cfg.buildorder = atoi(tok + 11); continue; }
        if (!strncmp(tok, "runthrough=", 11)) { g_cfg.runthrough = atoi(tok + 11); continue; }
        if (!strncmp(tok, "bellherd=", 9)) { g_cfg.bellherd = atoi(tok + 9); continue; }
        if (!strncmp(tok, "doorreach=", 10)) { g_cfg.doorreach = atoi(tok + 10); continue; }
        if (!strncmp(tok, "eggreach=", 9)) { g_cfg.eggreach = atoi(tok + 9); continue; }
        if (!strncmp(tok, "bagstack=", 9)) { g_cfg.bagstack = atoi(tok + 9); continue; }
        if (!strncmp(tok, "shipopen=", 9)) { g_cfg.shipopen = atoi(tok + 9); continue; }
        if (!strncmp(tok, "pileamount=", 11)) { g_cfg.pileamount = atoi(tok + 11); continue; }
        if (!strncmp(tok, "festivalwool=", 13)) { g_cfg.festivalwool = atoi(tok + 13); continue; }
        if (!strncmp(tok, "hardmode=", 9)) { g_cfg.hardmode = atoi(tok + 9); continue; }
        if (!strncmp(tok, "bigfridge=", 10)) { g_cfg.bigfridge = atoi(tok + 10); continue; }
        if (!strncmp(tok, "queenbed=", 9)) { g_cfg.queenbed = atoi(tok + 9); continue; }
        if (!strncmp(tok, "jukebox=", 8)) { jukebox_set(atoi(tok + 8)); continue; }
        if (!strncmp(tok, "jukebox@", 8)) {
            if (n_jukebox_ev < JUKEBOX_EVENTS &&
                sscanf(tok + 8, "%d=%d", &jukebox_ev[n_jukebox_ev].frame, &jukebox_ev[n_jukebox_ev].song) == 2)
                n_jukebox_ev++;
            continue;
        }
        if (!strncmp(tok, "animalmarks=", 12)) { g_cfg.animalmarks = atoi(tok + 12); continue; }
        if (!strncmp(tok, "mailmark=", 9)) { g_cfg.mailmark = atoi(tok + 9); continue; }
        if (!strncmp(tok, "tvmark=", 7)) { g_cfg.tvmark = atoi(tok + 7); continue; }
        if (!strncmp(tok, "nowilddog=", 10)) { g_cfg.nowilddog = atoi(tok + 10); continue; }
        if (!strncmp(tok, "dogfollow=", 10)) { g_cfg.dogfollow = atoi(tok + 10); continue; }
        if (!strncmp(tok, "petstats=", 9)) { g_cfg.petstats = atoi(tok + 9); continue; }
        if (!strncmp(tok, "horsetown=", 10)) { g_cfg.horsetown = atoi(tok + 10); continue; }
        if (!strncmp(tok, "eggmarks=", 9)) { g_cfg.eggmarks = atoi(tok + 9); continue; }
        if (!strncmp(tok, "outfitshop=", 11)) { g_cfg.outfitshop = atoi(tok + 11); continue; }
        if (!strncmp(tok, "giftback=", 9)) { g_cfg.giftback = atoi(tok + 9); continue; }
        if (!strncmp(tok, "swapitem=", 9)) { g_cfg.swapitem = atoi(tok + 9); continue; }
        if (!strncmp(tok, "randomnames=", 12)) { g_cfg.randomnames = atoi(tok + 12); continue; }
        if (!strncmp(tok, "split=", 6)) { g_split = atoi(tok + 6); continue; }
        if (!strncmp(tok, "cheats@", 7) && n_cheat_ev < CHEAT_EVENTS) {
            int *v = cheat_ev[n_cheat_ev].v;
            if (sscanf(tok + 7, "%d=%d:%d:%d:%d:%d:%d", &cheat_ev[n_cheat_ev].frame, &v[0], &v[1], &v[2], &v[3],
                       &v[4], &v[5]) >= 5)
                n_cheat_ev++;
            continue;
        }
        if (!strncmp(tok, "cheats=", 7)) {      /* from --record: the cheats change what the game does */
            sscanf(tok + 7, "%d:%d:%d:%d:%d:%d", &g_cfg.cheat_money, &g_cfg.cheat_stamina, &g_cfg.cheat_clock,
                   &g_cfg.cheat_bag, &g_cfg.cheat_items, &g_cfg.cheat_tools);
            continue;
        }
        if (!strncmp(tok, "overclock=", 10)) { g_cfg.overclock = atoi(tok + 10); g_cycle_scale = 256u * 100u / (uint32_t)(g_cfg.overclock < 100 ? 100 : g_cfg.overclock); continue; }
        char *c1 = strchr(tok, ':');
        if (!c1) continue;
        *c1 = 0;
        char *dash = strchr(tok, '-'), *slash = strchr(tok, '/');
        e.frame = atoi(tok);
        if (dash && slash) { e.end = atoi(dash + 1); e.period = atoi(slash + 1); }
        char *c2 = strchr(c1 + 1, ':');
        if (c2) { *c2 = 0; e.dur = atoi(c2 + 1); }
        e.btn = parse_buttons(c1 + 1);
        if (nscript == script_cap) {
            script_cap = script_cap ? script_cap * 2 : 256;
            script = realloc(script, (size_t)script_cap * sizeof *script);
        }
        script[nscript++] = e;
    }
    free(buf);
}

/* testing: --record FILE writes each run of identical pad state as "frame:BUTTONS:frames"
 * (farmer 2's, with --p2, as "p2 frame:BUTTONS:frames"), which --input @FILE replays (the
 * emulation is deterministic, so the replay is the session). The first lines are the settings
 * that change what the game does. */
static FILE *rec_file;
static struct { uint16_t btn; int start, last; } rec[2];   /* the player's, farmer 2's */

static void rec_write(int who, int end) {
    uint16_t done = 0;
    if (!rec[who].btn) return;
    fprintf(rec_file, "%s%d:", who ? "p2 " : "", rec[who].start);
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if ((rec[who].btn & names[i].b) && !(done & names[i].b)) {
            fprintf(rec_file, "%s%s", done ? "+" : "", names[i].n);
            done |= names[i].b;
        }
    fprintf(rec_file, ":%d\n", end - rec[who].start);
    fflush(rec_file);
}

static void record_pad(int who, int frame, uint16_t b) {
    if (!rec_file) return;
    rec[who].last = frame;
    if (b == rec[who].btn) return;
    rec_write(who, frame);
    rec[who].btn = b;
    rec[who].start = frame;
}

/* the cheats at a frame boundary: a recording's changes, or (playing) the ini's when the F5 page
 * saved it, which go into the recording */
static void cheat_events(int frame) {
    for (int i = 0; i < n_cheat_ev; i++)
        if (cheat_ev[i].frame == frame) cheats_set(cheat_ev[i].v);
    int v[CHEATS];
    if (g_cfg.headless || g_cfg.input_script[0] || netplay_active() || frame % 30 || !config_cheats(v)) return;
    if (v[0] == g_cfg.cheat_money && v[1] == g_cfg.cheat_stamina && v[2] == g_cfg.cheat_clock && v[3] == g_cfg.cheat_bag &&
        v[4] == g_cfg.cheat_items && v[5] == g_cfg.cheat_tools)
        return;
    cheats_set(v);
    LOGI("cheats: money %d, stamina %d, clock %d, rucksack %d, materials %d, tools %d", v[0], v[1], v[2], v[3], v[4], v[5]);
    if (rec_file) {
        fprintf(rec_file, "cheats@%d=%d:%d:%d:%d:%d:%d\n", frame, v[0], v[1], v[2], v[3], v[4], v[5]);
        fflush(rec_file);
    }
}

/* the jukebox at a frame boundary: a recording's changes, or the overlay's choice (saved in the
 * ini, and into the recording) */
static void jukebox_events(int frame) {
    for (int i = 0; i < n_jukebox_ev; i++)
        if (jukebox_ev[i].frame == frame) jukebox_set(jukebox_ev[i].song);
    int s = jukebox_want;
    jukebox_want = -1;
    if (s < 0 || s == g_jukebox || netplay_active()) return;
    jukebox_set(s);
    char v[8];
    snprintf(v, sizeof v, "%d", g_jukebox);
    config_save("behaviour", "jukebox", v);
    if (rec_file) {
        fprintf(rec_file, "jukebox@%d=%d\n", frame, g_jukebox);
        fflush(rec_file);
    }
}

/* the overlay (F7) */
int  jukebox_choice(void) { return jukebox_want >= 0 ? jukebox_want : g_jukebox; }
void jukebox_choose(int song) { jukebox_want = song; }

static void record_frame(int frame, uint16_t b) {
    record_pad(0, frame, b);
    if (g_p2_enabled) record_pad(1, frame, g_p2_buttons);
}

static void record_close(void) {
    if (!rec_file) return;
    rec_write(0, rec[0].last + 1);
    rec_write(1, rec[1].last + 1);
    fclose(rec_file);
    rec_file = NULL;
}

static uint16_t script_buttons(int frame);
static uint16_t script_pad(int frame, int p2);
/* testing: pseudo-random button presses that still let the game make progress */
static uint16_t fuzz_buttons(int frame) {
    static uint32_t rng;
    static uint16_t cur;
    static int hold;
    if (!g_cfg.fuzz_seed || frame < g_cfg.fuzz_start) return 0;
    if (!rng) rng = (uint32_t)g_cfg.fuzz_seed * 2654435761u + 1;
    if (--hold > 0) return cur;
    rng = rng * 1664525u + 1013904223u;
    uint32_t r = rng >> 8;
    static const uint16_t dirs[4] = { PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT };
    static const uint16_t acts[8] = { PAD_CROSS, PAD_CROSS, PAD_CROSS, PAD_CIRCLE, PAD_SQUARE, PAD_TRIANGLE, PAD_L1, PAD_R1 };
    cur = 0;
    switch (r % 10) {
    case 0: case 1: case 2: case 3: cur = dirs[(r >> 4) & 3]; hold = 10 + (int)((r >> 8) % 50); break;
    case 4: case 5: case 6: cur = acts[(r >> 4) & 7]; hold = 3; break;
    case 7: cur = dirs[(r >> 4) & 3] | PAD_CROSS; hold = 8; break;
    case 8: cur = ((r >> 4) % 23 == 0) ? PAD_START : (((r >> 4) % 31 == 0) ? PAD_SELECT : 0); hold = 4; break;
    default: cur = 0; hold = 10; break;
    }
    return cur;
}

static uint16_t script_buttons(int frame) {
    return (uint16_t)(fuzz_buttons(frame) | script_pad(frame, 0));
}

static uint16_t script_pad(int frame, int p2) {
    uint16_t b = 0;
    for (int i = 0; i < nscript; i++) {
        const ScriptEv *e = &script[i];
        if (e->p2 != p2) continue;
        if (e->period > 0) {
            if (frame >= e->frame && frame <= e->end && (frame - e->frame) % e->period < e->dur) b |= e->btn;
        } else if (frame >= e->frame && frame < e->frame + e->dur) {
            b |= e->btn;
        }
    }
    return b;
}

/* ------------------------------------------------------------------ screenshots */
static int write_bmp(const char *path, const uint32_t *px, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    uint32_t rowb = (uint32_t)w * 3, pad = (4 - rowb % 4) % 4, img = (rowb + pad) * (uint32_t)h;
    uint8_t hdr[54] = { 'B', 'M' };
    uint32_t fsz = 54 + img;
    memcpy(hdr + 2, &fsz, 4);
    uint32_t v = 54; memcpy(hdr + 10, &v, 4);
    v = 40; memcpy(hdr + 14, &v, 4);
    int32_t ww = w, hh = h;
    memcpy(hdr + 18, &ww, 4);
    memcpy(hdr + 22, &hh, 4);
    hdr[26] = 1; hdr[28] = 24;
    memcpy(hdr + 34, &img, 4);
    fwrite(hdr, 1, 54, f);
    static uint8_t row[16384 * 3 + 4];  /* widest frame: 1024 at upscale 8 (Vulkan), widened for widescreen */
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            uint32_t p = px[y * w + x];
            row[x * 3 + 0] = (uint8_t)p;
            row[x * 3 + 1] = (uint8_t)(p >> 8);
            row[x * 3 + 2] = (uint8_t)(p >> 16);
        }
        fwrite(row, 1, rowb + pad, f);
    }
    return fclose(f) == 0;
}

/* A widescreen picture as it is shown: widened by 1 / squeeze, linear between columns. */
static uint32_t *widen(const uint32_t *px, int w, int h, int *ow) {
    int W = (int)lrint((double)w * 3.0 * g_cfg.ws_w / (4.0 * g_cfg.ws_h));
    uint32_t *out;
    if (W > 16384) W = 16384;
    out = malloc((size_t)W * (size_t)h * 4);
    if (!out) return NULL;
    for (int y = 0; y < h; y++) {
        const uint32_t *row = px + (size_t)y * w;
        for (int x = 0; x < W; x++) {
            double sx = ((double)x + 0.5) * w / W - 0.5;
            int x0 = sx < 0 ? 0 : (int)sx, x1 = x0 + 1 < w ? x0 + 1 : w - 1;
            uint32_t f = (uint32_t)((sx < 0 ? 0 : sx - x0) * 256.0), a = row[x0], b = row[x1], c = 0xFF000000u;
            for (int k = 0; k < 24; k += 8)
                c |= ((((a >> k) & 255u) * (256u - f) + ((b >> k) & 255u) * f) >> 8) << k;
            out[(size_t)y * W + x] = c;
        }
    }
    *ow = W;
    return out;
}

static void save_screenshot_as(const char *name, const uint32_t *px, int w, int h, uint64_t frame, int wide) {
    char path[1400];
    uint32_t *wpx = wide ? widen(px, w, h, &w) : NULL;
#ifdef _WIN32
    _mkdir(g_cfg.screenshot_dir);
#else
    mkdir(g_cfg.screenshot_dir, 0755);
#endif
    snprintf(path, sizeof path, "%s/%s_%06llu.bmp", g_cfg.screenshot_dir, name, (unsigned long long)frame);
    int ok = write_bmp(path, wpx ? wpx : px, w, h);
    if (!ok) {      /* the game folder read-only: the per-user folder's, from now on */
        char d[1100];
        config_user_dir(d, sizeof d);
        snprintf(g_cfg.screenshot_dir, sizeof g_cfg.screenshot_dir, "%s/screenshots", d);
#ifdef _WIN32
        _mkdir(g_cfg.screenshot_dir);
#else
        mkdir(g_cfg.screenshot_dir, 0755);
#endif
        LOGW("screenshot: can't write %s; using %s", path, g_cfg.screenshot_dir);
        snprintf(path, sizeof path, "%s/%s_%06llu.bmp", g_cfg.screenshot_dir, name, (unsigned long long)frame);
        ok = write_bmp(path, wpx ? wpx : px, w, h);
    }
    free(wpx);
    if (ok) LOGI("screenshot %s (%dx%d)", path, w, h);
    else LOGE("screenshot: can't write %s", path);
}

/* HD images (gpu.h g_hd_images): the pieces of the HD rectangles in the picture shown, from the
 * game's GPU (0) or the second view's (1), drawn again at the window's resolution */
#define HD_PIECES 256
static HdPiece hd_pc[HD_PIECES];
static int hd_main_view2;           /* the game's window shows the second view (online guest, two farmers) */

static int hd_get(int view2) {
    if (!g_hd_images) return 0;
    return view2 ? view2_gpu_hd_pieces(hd_pc, HD_PIECES) : gpu_hd_pieces(hd_pc, HD_PIECES);
}

/* testing (HMBTN_HDSHOT=k): the picture k times larger with the HD pieces over it, as Vulkan draws
 * them (smooth, premultiplied), as hd<pieces>_<frame>.bmp */
static void save_hd_screenshot(const uint32_t *px, int w, int h, uint64_t frame) {
    const char *e = getenv("HMBTN_HDSHOT");
    int k = e ? atoi(e) : 0, n = hd_get(0), W = w * k, H = h * k;
    char name[64];
    uint32_t *o;
    if (k < 1 || k > 8 || !(o = malloc((size_t)W * H * 4))) return;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) o[(size_t)y * W + x] = px[(size_t)(y / k) * w + x / k];
    for (int i = 0; i < n; i++) {
        const HdPiece *p = &hd_pc[i];
        const TexImage *im = p->img;
        int x0 = (int)lrintf(p->x0 * k), x1 = (int)lrintf(p->x1 * k), y0 = (int)lrintf(p->y0 * k), y1 = (int)lrintf(p->y1 * k);
        for (int y = y0 < 0 ? 0 : y0; y < y1 && y < H; y++)
            for (int x = x0 < 0 ? 0 : x0; x < x1 && x < W; x++) {
                float u = p->u0 + ((float)x + 0.5f - p->x0 * k) / ((p->x1 - p->x0) * k) * (p->u1 - p->u0) - 0.5f;
                float v = p->v0 + ((float)y + 0.5f - p->y0 * k) / ((p->y1 - p->y0) * k) * (p->v1 - p->v0) - 0.5f;
                int iu = (int)floorf(u), iv = (int)floorf(v);
                float fu = u - iu, fv = v - iv, acc[4] = { 0, 0, 0, 0 };
                for (int t = 0; t < 4; t++) {
                    int su = iu + (t & 1), sv = iv + (t >> 1);
                    float wt = ((t & 1) ? fu : 1 - fu) * ((t >> 1) ? fv : 1 - fv);
                    su = su < 0 ? 0 : su >= im->w ? im->w - 1 : su;
                    sv = sv < 0 ? 0 : sv >= im->h ? im->h - 1 : sv;
                    uint32_t c = im->px[sv * im->w + su];
                    if (!c) continue;
                    if (im->c8) {       /* true colour: the image's own 8 bits */
                        const uint32_t e = im->c8[sv * im->w + su];
                        acc[0] += wt * (float)(e & 0xFFu);
                        acc[1] += wt * (float)((e >> 8) & 0xFFu);
                        acc[2] += wt * (float)(e >> 16);
                    } else {
                        acc[0] += wt * (float)((c & 31u) * 255 / 31);
                        acc[1] += wt * (float)(((c >> 5) & 31u) * 255 / 31);
                        acc[2] += wt * (float)(((c >> 10) & 31u) * 255 / 31);
                    }
                    acc[3] += wt;
                }
                uint32_t d = o[(size_t)y * W + x];
                float r = acc[0] + (float)((d >> 16) & 255) * (1 - acc[3]);
                float g = acc[1] + (float)((d >> 8) & 255) * (1 - acc[3]);
                float b = acc[2] + (float)(d & 255) * (1 - acc[3]);
                o[(size_t)y * W + x] = 0xFF000000u | (uint32_t)lrintf(r) << 16 | (uint32_t)lrintf(g) << 8 | (uint32_t)lrintf(b);
            }
    }
    snprintf(name, sizeof name, "hd%d", n);
    save_screenshot_as(name, o, W, H, frame, 0);
    free(o);
}

static void save_screenshot(const uint32_t *px, int w, int h, uint64_t frame, int wide) {
    save_screenshot_as("frame", px, w, h, frame, wide);
    save_hd_screenshot(px, w, h, frame);
    if (g_view2 > 0) {                  /* and farmer 2's window: frame2_... */
        static uint32_t *px2;
        static int w2, h2;
        int up = g_cfg.upscale > 1 ? g_cfg.upscale : 1;   /* as frame_px (Vulkan: gpu_upscale is 1) */
        if (!px2) px2 = calloc((size_t)1024 * 512 * up * up, sizeof(uint32_t));
        if (!px2) return;
        extern int g_view2_mirror;
        if (p2view_swapped() || p2view_scene() || g_view2_mirror) gpu_render_display(px2, &w2, &h2);   /* as the window */
        else if (v2i_shown) { memcpy(px2, v2i_px, (size_t)v2i_w * v2i_h * 4); w2 = v2i_w; h2 = v2i_h; }
        else if (!w2 || !p2view_held()) view2_gpu_render_display(px2, &w2, &h2);
        save_screenshot_as("frame2", px2, w2, h2, frame, wide);
    }
}

/* ------------------------------------------------------------------ init */
/* SDL also sends SDL_CONTROLLERDEVICEADDED at start for the controllers opened at init: opened again,
 * the same controller (SDL hands back the same one) was the first and the second, so with farmer 2
 * the first controller moved both farmers */
static void open_pad(int index) {
    if (!SDL_IsGameController(index)) return;
    SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(index);
    for (int i = 0; i < MAX_PADS; i++)
        if (pads[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads[i])) == id) return;
    for (int i = 0; i < MAX_PADS; i++) {
        if (!pads[i]) {
            pads[i] = SDL_GameControllerOpen(index);
            if (pads[i]) LOGI("controller connected: %s", SDL_GameControllerName(pads[i]));
            return;
        }
    }
}

/* Open the default output device.  Skipped when the system has no output device at all
 * (WASAPI would otherwise stall for seconds); a device plugged in later is picked up via
 * SDL_AUDIODEVICEADDED. */
static void open_audio(void) {
    if (audio_ok) return;
    if (SDL_GetNumAudioDevices(0) <= 0) {
        LOGW("no audio output device found - running without sound until one is connected");
        return;
    }
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = 44100;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512;
    audio = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (audio) {
        audio_ok = 1;
        SDL_PauseAudioDevice(audio, 0);
        LOGI("audio: %s", SDL_GetCurrentAudioDriver());
    } else {
        LOGW("cannot open audio device: %s", SDL_GetError());
    }
}

int platform_init(void) {
    int up = g_cfg.upscale > 1 ? g_cfg.upscale : 1;
    frame_px = calloc((size_t)1024 * 512 * up * up, sizeof(uint32_t));
    if (g_cfg.input_script[0]) parse_script(g_cfg.input_script);
    if (g_cfg.record_path[0]) {
        rec_file = fopen(g_cfg.record_path, "w");
        if (rec_file) {
            fprintf(rec_file, "fastcd=%d\n", g_cfg.fast_cd);   /* changes loading timing: the replay needs it */
            fprintf(rec_file, "autoslot=%d\n", g_cfg.autoslot);   /* skips a menu: the replay needs it too */
            fprintf(rec_file, "quickui=%d\n", g_cfg.quickui);     /* shortens animations: so does this */
            fprintf(rec_file, "widescreen=%d:%d\n", g_cfg.ws_w, g_cfg.ws_h);   /* changes what the game does too */
            fprintf(rec_file, "skipscenes=%d\n", g_cfg.skipscenes);
            fprintf(rec_file, "textspeed=%d\n", g_cfg.textspeed);
            fprintf(rec_file, "overclock=%d\n", g_cfg.overclock);
            fprintf(rec_file, "emptybag=%d\n", g_cfg.emptybag);
            fprintf(rec_file, "earlycabinet=%d\n", g_cfg.earlycabinet);
            fprintf(rec_file, "cropwalk=%d\n", g_cfg.cropwalk);
            fprintf(rec_file, "spritechair=%d\n", g_cfg.spritechair);
            fprintf(rec_file, "shipreach=%d\n", g_cfg.shipreach);
            fprintf(rec_file, "shipfree=%d\n", g_cfg.shipfree);     /* how long a throw's frames take */
            fprintf(rec_file, "edgefill=%d\n", g_cfg.edgefill);     /* fills the game's primitive buffer further */
            fprintf(rec_file, "mapext=%d\n", g_cfg.mapext);         /* the same, with the authored ground */
            fprintf(rec_file, "precisecull=%d\n", g_cfg.precisecull);   /* changes what the game draws */
            fprintf(rec_file, "dualshock=%d\n", g_cfg.dualshock);       /* the pad's answers change the game's code */
            if (g_cfg.staminabar) fprintf(rec_file, "staminabar=%d\n", g_cfg.staminabar);
            if (g_cfg.friendpage) fprintf(rec_file, "friendpage=%d\n", g_cfg.friendpage);
            if (g_cfg.birthdays) fprintf(rec_file, "birthdays=%d\n", g_cfg.birthdays);
            if (g_cfg.bulkfood) fprintf(rec_file, "bulkfood=%d\n", g_cfg.bulkfood);
            if (g_cfg.shopcount) fprintf(rec_file, "shopcount=%d\n", g_cfg.shopcount);
            if (g_cfg.spritehire) fprintf(rec_file, "spritehire=%d\n", g_cfg.spritehire);
            if (g_cfg.spritehire && g_cfg.spritespeed != 3) fprintf(rec_file, "spritespeed=%d\n", g_cfg.spritespeed);
            if (g_cfg.clockspeed != 100) fprintf(rec_file, "clockspeed=%d\n", g_cfg.clockspeed);
            if (g_cfg.spritehire && g_cfg.spriteskill != 5) fprintf(rec_file, "spriteskill=%d\n", g_cfg.spriteskill);
            if (g_cfg.sturdygreenhouse) fprintf(rec_file, "sturdygreenhouse=%d\n", g_cfg.sturdygreenhouse);
            if (g_cfg.biggreenhouse) fprintf(rec_file, "biggreenhouse=%d\n", g_cfg.biggreenhouse);
            if (g_cfg.buildorder) fprintf(rec_file, "buildorder=%d\n", g_cfg.buildorder);
            if (g_cfg.runthrough) fprintf(rec_file, "runthrough=%d\n", g_cfg.runthrough);
            if (g_cfg.bellherd) fprintf(rec_file, "bellherd=%d\n", g_cfg.bellherd);
            if (g_cfg.doorreach) fprintf(rec_file, "doorreach=%d\n", g_cfg.doorreach);
            if (g_cfg.eggreach) fprintf(rec_file, "eggreach=%d\n", g_cfg.eggreach);
            if (g_cfg.bagstack) fprintf(rec_file, "bagstack=%d\n", g_cfg.bagstack);
            if (g_cfg.shipopen) fprintf(rec_file, "shipopen=%d\n", g_cfg.shipopen);
            if (g_cfg.pileamount) fprintf(rec_file, "pileamount=%d\n", g_cfg.pileamount);
            if (g_cfg.festivalwool) fprintf(rec_file, "festivalwool=%d\n", g_cfg.festivalwool);
            if (g_cfg.hardmode) fprintf(rec_file, "hardmode=%d\n", g_cfg.hardmode);
            if (g_cfg.bigfridge) fprintf(rec_file, "bigfridge=%d\n", g_cfg.bigfridge);
            if (g_cfg.queenbed) fprintf(rec_file, "queenbed=%d\n", g_cfg.queenbed);
            if (g_jukebox) fprintf(rec_file, "jukebox=%d\n", g_jukebox);   /* the music changes the game's RAM */
            if (g_cfg.animalmarks) fprintf(rec_file, "animalmarks=%d\n", g_cfg.animalmarks);
            if (g_cfg.mailmark) fprintf(rec_file, "mailmark=%d\n", g_cfg.mailmark);
            if (g_cfg.tvmark) fprintf(rec_file, "tvmark=%d\n", g_cfg.tvmark);
            if (g_cfg.nowilddog) fprintf(rec_file, "nowilddog=%d\n", g_cfg.nowilddog);
            if (g_cfg.dogfollow) fprintf(rec_file, "dogfollow=%d\n", g_cfg.dogfollow);
            if (g_cfg.petstats) fprintf(rec_file, "petstats=%d\n", g_cfg.petstats);
            if (g_cfg.horsetown) fprintf(rec_file, "horsetown=%d\n", g_cfg.horsetown);
            if (g_cfg.eggmarks) fprintf(rec_file, "eggmarks=%d\n", g_cfg.eggmarks);
            if (g_cfg.outfitshop) fprintf(rec_file, "outfitshop=%d\n", g_cfg.outfitshop);
            if (g_cfg.giftback) fprintf(rec_file, "giftback=%d\n", g_cfg.giftback);
            if (g_cfg.swapitem) fprintf(rec_file, "swapitem=%d\n", g_cfg.swapitem);
            if (g_cfg.randomnames) fprintf(rec_file, "randomnames=%d\n", g_cfg.randomnames);
            if (g_split) fprintf(rec_file, "split=1\n");     /* the farmers in different places (machine.c) */
            fprintf(rec_file, "cheats=%d:%d:%d:%d:%d:%d\n", g_cfg.cheat_money, g_cfg.cheat_stamina, g_cfg.cheat_clock,
                    g_cfg.cheat_bag, g_cfg.cheat_items, g_cfg.cheat_tools);
            atexit(record_close);
        }
        else LOGE("cannot write %s", g_cfg.record_path);
    }
    if (g_cfg.headless) return 0;
#ifndef _WIN32
    const char *err = sdl_dyn_load();
    if (err) { fprintf(stderr, "%s\n", err); return 1; }
#endif
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    resolve_bindings();
    SDL_SetHint(SDL_HINT_RENDER_VSYNC, "0");          /* pacing is done by the emulated video clock */
    SDL_SetHint(SDL_HINT_TIMER_RESOLUTION, "1");
    uint64_t t0 = SDL_GetPerformanceCounter();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    int sc = g_cfg.scale > 0 ? g_cfg.scale : 3;
    int win_w = g_cfg.ws_w ? 240 * sc * g_cfg.ws_w / g_cfg.ws_h : 320 * sc;
    win = SDL_CreateWindow("Harvest Moon: Back to Nature", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                           win_w, 240 * sc, SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
    if (g_view2 > 0) {
        /* farmer 2's window: the two side by side when they fit */
        SDL_Rect r;
        int x2 = SDL_WINDOWPOS_UNDEFINED, y2 = SDL_WINDOWPOS_UNDEFINED;
        if (SDL_GetDisplayUsableBounds(0, &r) == 0 && 2 * win_w + 16 <= r.w) {
            int x1 = r.x + (r.w - 2 * win_w - 16) / 2;
            y2 = r.y + (r.h - 240 * sc) / 2;
            SDL_SetWindowPosition(win, x1, y2);
            x2 = x1 + win_w + 16;
        }
        win2 = SDL_CreateWindow("Harvest Moon: Back to Nature  -  farmer 2", x2, y2, win_w, 240 * sc,
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
        if (win2) ren2 = SDL_CreateRenderer(win2, -1, SDL_RENDERER_ACCELERATED);
        if (win2 && !ren2) ren2 = SDL_CreateRenderer(win2, -1, SDL_RENDERER_SOFTWARE);
        if (ren2) tex2 = SDL_CreateTexture(ren2, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 1024 * up, 512 * up);
        frame2_px = calloc((size_t)1024 * 512 * up * up, sizeof(uint32_t));
        if (!tex2 || !frame2_px) LOGW("second view: no window (%s)", SDL_GetError());
        SDL_RaiseWindow(win);
    }
    update_title();
    {   /* the overlay (F7): its font about 18 pixels on a 1080-line screen */
        SDL_DisplayMode m;
        int px = SDL_GetCurrentDisplayMode(SDL_GetWindowDisplayIndex(win), &m) == 0 && m.h > 0 ? m.h * 18 / 1080 : 18;
        overlay_init(px < 14 ? 14 : px);
    }
    {
        SDL_DisplayMode m;
        if (g_cfg.vsync && SDL_GetCurrentDisplayMode(SDL_GetWindowDisplayIndex(win), &m) == 0 && m.refresh_rate > 0) {
            vsync_hz = m.refresh_rate;
            for (int k = 1; k <= 4 && !vsync_k; k++)
                if (fabs(vsync_hz / k - 60.0) < 1.6) vsync_k = k;
            LOGI("vsync: %.0f Hz screen, %s", vsync_hz, vsync_k ? "the game keeps time with it" : "the game's own 59.29 Hz");
        }
    }
    /* SDL's renderer waits for the refresh only while the game keeps time with it (the wait is the
     * clock then). Otherwise the emulated clock has waited already: waiting again, up to a refresh,
     * left the CPU renderer short of time at 144 Hz (slowdowns, crackling sound). G-Sync/FreeSync
     * still shows each picture as it comes. The game's window only: farmer 2's never waits */
    SDL_SetHint(SDL_HINT_RENDER_VSYNC, vsync_k ? "1" : "0");
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); return 1; }
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, 1024 * up, 512 * up);
    if (g_cfg.fullscreen) { SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP); fullscreen = 1; }

    open_audio();

    for (int i = 0; i < SDL_NumJoysticks(); i++) open_pad(i);
    perf_next = SDL_GetPerformanceCounter();
    LOGI("platform init took %.0f ms", (double)(perf_next - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency());
    return 0;
}

/* renderer = vulkan: the windows show its pictures from the GPU (a swapchain each, vkr_present)
 * instead of SDL's renderer, which lets go of them. HMBTN_VK_COPY=1: through the CPU, as before. */
#ifdef HMBTN_VULKAN
static int vk_window(int i, SDL_Window *w) {
    SDL_SysWMinfo wi;
    SDL_VERSION(&wi.version);
    if (!w || !SDL_GetWindowWMInfo(w, &wi)) return 0;
#ifdef _WIN32
    return vkr_window(i, 0, wi.info.win.hinstance, wi.info.win.window);
#else
    /* x11 {display, window} and wl {display, surface} start the union: read them without the
     * X11/Wayland headers (which SDL's own headers leave out when built without them) */
    void *h[2];
    memcpy(h, wi.info.dummy, sizeof h);
    return vkr_window(i, wi.subsystem == SDL_SYSWM_X11 ? 1 : wi.subsystem == SDL_SYSWM_WAYLAND ? 2 : -1, h[0], h[1]);
#endif
}

/* before vkr_present: the window's size in pixels (Wayland's swapchain takes it from us) */
static void vk_size(int i, SDL_Window *w) {
    int ww, wh;
    SDL_Vulkan_GetDrawableSize(w, &ww, &wh);
    vkr_window_size(i, ww, wh);
}
#endif

void platform_vulkan(void) {
#ifdef HMBTN_VULKAN
    if (g_cfg.headless || getenv("HMBTN_VK_COPY")) return;
    if (vk_window(0, win)) {
        SDL_DestroyTexture(tex);        /* (the sharp-bilinear target is made at the first present) */
        SDL_DestroyRenderer(ren);
        tex = NULL;
        ren = NULL;
        vkp = 1;
        /* the CPU renderer (the CRT filters): waits only while keeping time with the screen, as SDL's */
        vkr_vsync(0, g_cfg.vsync && (g_vk || vsync_k));
    }
    if (vkp && vk_window(1, win2)) {
        if (tex2) SDL_DestroyTexture(tex2);
        if (ren2) SDL_DestroyRenderer(ren2);
        tex2 = NULL;
        ren2 = NULL;
        vkp2 = 1;
    }
#endif
}

/* The CRT filter (0 off, 1 scanlines, 2 CRT; F6 goes round): a Vulkan shader where the windows are
 * shown, so with the CPU renderer Vulkan shows them from the first filter on (when it can). */
void platform_crt(int mode) {
    if (g_cfg.headless) return;
#ifdef HMBTN_VULKAN
    static int tried;
    if (mode && !vkp && !tried && !g_cfg.renderer_vk) {
        tried = 1;
        if (vkr_init(0, 0)) platform_vulkan();
    }
    if (vkp) {
        static int logged;
        if (mode && mode != logged) LOGI("CRT filter: %s", mode == 2 ? "crt-lottes" : "crt-hyllian (scanlines)");
        logged = mode;
        g_cfg.crt = mode;
        vkr_crt(mode, mode ? g_cfg.crt_param[mode - 1] : NULL, mode ? crt_param_count(mode - 1) : 0, g_cfg.crt_smooth);
        return;
    }
#endif
    if (mode) LOGW("CRT filter: needs Vulkan, which isn't available here");
    g_cfg.crt = 0;
}

int platform_crt_mode(void) { return g_cfg.crt; }
float *platform_crt_params(int shader) { return g_cfg.crt_param[shader & 1]; }
int *platform_crt_smooth(void) { return &g_cfg.crt_smooth; }

void platform_shutdown(void) {
    if (g_cfg.headless) return;
    if (audio) SDL_CloseAudioDevice(audio);
    SDL_Quit();
}

void platform_error_box(const char *title, const char *msg) {
    if (g_cfg.headless || !win) return;
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, msg, win);
}

static FILE *wav_file;
static uint32_t wav_frames;

static void wav_finish(void) {
    if (!wav_file) return;
    uint32_t data = wav_frames * 4, riff = 36 + data;
    fseek(wav_file, 4, SEEK_SET); fwrite(&riff, 4, 1, wav_file);
    fseek(wav_file, 40, SEEK_SET); fwrite(&data, 4, 1, wav_file);
    fclose(wav_file);
    wav_file = NULL;
}

/* a turbo (Tab, a card or a load, a skipped scene) queues none of its frames, so the sound card plays
 * no short slivers of them: what is queued fades out over 46 ms (2048 samples at 44.1 kHz) when the
 * turbo starts; when it ends, silence is queued first and the sound fades back in over 48 ms. */
#define TURBO_OUT 2048
#define TURBO_IN 2116              /* 48 ms: the sound back in (after the silence below) */
#define TURBO_PRIME 2940           /* 4 frames of silence queued when a turbo ends, so the card never runs dry */
static bool turbo(void);
static int16_t q_buf[8192 * 2], q_last[2];   /* the last sample queued: the fade out starts from it */
static int fade_in_n;                         /* samples of the fade in still to come */
static bool was_turbo;
static int16_t rs_prev[2];                    /* the vsync resampler: the sample before the frame */
static double rs_pos = -1.0;                  /* where its next sample is, from rs_prev (-1) through the frame */

static void queue_out(const int16_t *s, int n) {
    while (n > 0) {
        int m = n < 8192 ? n : 8192;
        memcpy(q_buf, s, (size_t)m * 4);
        for (int i = 0; i < m && fade_in_n > 0; i++, fade_in_n--)
            for (int c = 0; c < 2; c++) q_buf[i * 2 + c] = (int16_t)lrint(q_buf[i * 2 + c] * (double)(TURBO_IN - fade_in_n) / TURBO_IN);
        SDL_QueueAudio(audio, q_buf, (Uint32)m * 4);
        q_last[0] = q_buf[m * 2 - 2];
        q_last[1] = q_buf[m * 2 - 1];
        s += m * 2;
        n -= m;
    }
}

static void fade_out_queued(void) {
    for (int k = 0; k < TURBO_OUT; k++)
        for (int c = 0; c < 2; c++) q_buf[k * 2 + c] = (int16_t)lrint(q_last[c] * (1.0 - (double)k / TURBO_OUT));
    SDL_QueueAudio(audio, q_buf, TURBO_OUT * 4);
}

void platform_audio_push(const int16_t *stereo, int frames) {
    if (g_cfg.wav_path[0]) {
        if (!wav_file) {
            wav_file = fopen(g_cfg.wav_path, "wb");
            if (wav_file) {
                static const uint8_t hdr[44] = { 'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,
                    0x44,0xAC,0,0,0x10,0xB1,2,0,4,0,16,0,'d','a','t','a',0,0,0,0 };
                fwrite(hdr, 1, 44, wav_file);
                atexit(wav_finish);
            }
        }
        if (wav_file) { fwrite(stereo, 4, (size_t)frames, wav_file); wav_frames += (uint32_t)frames; }
    }
    if (!audio_ok || g_cfg.headless || g_cfg.unthrottled) return;
    if (turbo()) {                      /* none of a turbo's frames is queued: silence (see above) */
        if (!was_turbo) fade_out_queued();
        was_turbo = true;
        return;
    }
    if (was_turbo) {
        was_turbo = false;
        /* the card ran dry while the turbo was silent: silence is queued first, so the sound card has
         * a few frames to play while the game refills the queue; the sound fades in after it */
        memset(q_buf, 0, sizeof(int16_t) * 2 * TURBO_PRIME);
        SDL_QueueAudio(audio, q_buf, TURBO_PRIME * 4);
        q_last[0] = q_last[1] = 0;
        fade_in_n = TURBO_IN;
        rs_pos = -1.0;
    }
    if (!vsync_k) { queue_out(stereo, frames); return; }
    /* keeping time with the screen, the game runs at its rate (60 Hz: 1.2% fast): the sound is
     * resampled to the sound card's rate, and nudged by up to 1% to keep ~4 frames queued */
    static int16_t out[8192 * 2];
    double queued = (double)SDL_GetQueuedAudioSize(audio) / 4.0 / 735.0;
    double nudge = 0.002 * (4.0 - queued);
    double step = frame_hz / 59.2898 * (1.0 - (nudge > 0.01 ? 0.01 : nudge < -0.01 ? -0.01 : nudge));
    int n = 0;
    while (rs_pos < frames - 1 && n < 8192) {
        int i = (int)floor(rs_pos);
        double f = rs_pos - i;
        for (int c = 0; c < 2; c++) {
            int a = i < 0 ? rs_prev[c] : stereo[i * 2 + c], b = stereo[(i + 1) * 2 + c];
            out[n * 2 + c] = (int16_t)lrint(a + (b - a) * f);
        }
        n++;
        rs_pos += step;
    }
    rs_pos -= frames;
    if (frames > 0) { rs_prev[0] = stereo[frames * 2 - 2]; rs_prev[1] = stereo[frames * 2 - 1]; }
    queue_out(out, n);
}

/* ------------------------------------------------------------------ per-frame */
/* with a second farmer (--p2): the second controller and the numeric keypad are its pad (8 4 5 6
 * the directions, 7 Square, 9 Cross, 1 Circle, 3 R1, + R2, / L1, * L2, 0 Triangle, Enter Start,
 * . Select) */
static uint16_t p2_pad;

/* the fast-forward key or controller button held (on any controller) */
static bool fast_forward_held(void) {
    const Uint8 *ks = SDL_GetKeyboardState(NULL);
    for (int k = 0; k < MAX_BIND && key_codes[14][k] != SDL_SCANCODE_UNKNOWN; k++)
        if (ks[key_codes[14][k]]) return true;
    for (int p = 0; p < MAX_PADS; p++) {
        if (!pads[p]) continue;
        for (int k = 0; k < MAX_BIND && pad_codes[14][k] >= 0; k++) {
            int code = pad_codes[14][k];
            if (code >= 1000 ? SDL_GameControllerGetAxis(pads[p], (SDL_GameControllerAxis)(code - 1000)) > 16000
                             : SDL_GameControllerGetButton(pads[p], (SDL_GameControllerButton)code))
                return true;
        }
    }
    return false;
}

static uint16_t read_controllers(void) {
    uint16_t b = 0, p2 = 0;
    const Uint8 *ks = SDL_GetKeyboardState(NULL);
    for (int i = 0; i < 14; i++)
        for (int k = 0; k < MAX_BIND && key_codes[i][k] != SDL_SCANCODE_UNKNOWN; k++)
            if (ks[key_codes[i][k]]) b |= ps_buttons[i].bit;
    if (ks[SDL_SCANCODE_KP_8]) p2 |= PAD_UP;
    if (ks[SDL_SCANCODE_KP_5] || ks[SDL_SCANCODE_KP_2]) p2 |= PAD_DOWN;
    if (ks[SDL_SCANCODE_KP_4]) p2 |= PAD_LEFT;
    if (ks[SDL_SCANCODE_KP_6]) p2 |= PAD_RIGHT;
    if (ks[SDL_SCANCODE_KP_7]) p2 |= PAD_SQUARE;
    if (ks[SDL_SCANCODE_KP_9]) p2 |= PAD_CROSS;
    if (ks[SDL_SCANCODE_KP_1]) p2 |= PAD_CIRCLE;
    if (ks[SDL_SCANCODE_KP_3]) p2 |= PAD_R1;
    if (ks[SDL_SCANCODE_KP_0]) p2 |= PAD_TRIANGLE;
    if (ks[SDL_SCANCODE_KP_PLUS]) p2 |= PAD_R2;
    if (ks[SDL_SCANCODE_KP_DIVIDE]) p2 |= PAD_L1;
    if (ks[SDL_SCANCODE_KP_MULTIPLY]) p2 |= PAD_L2;
    if (ks[SDL_SCANCODE_KP_ENTER]) p2 |= PAD_START;
    if (ks[SDL_SCANCODE_KP_PERIOD]) p2 |= PAD_SELECT;
    for (int p = 0; p < MAX_PADS; p++) {
        SDL_GameController *c = pads[p];
        if (!c) continue;
        uint16_t mine = b;
        if (g_p2_enabled && p == 1) b = p2;     /* this controller's buttons go to farmer 2 */
        for (int i = 0; i < 14; i++) {
            for (int k = 0; k < MAX_BIND && pad_codes[i][k] >= 0; k++) {
                int code = pad_codes[i][k];
                if (code >= 1000) { if (SDL_GameControllerGetAxis(c, (SDL_GameControllerAxis)(code - 1000)) > 16000) b |= ps_buttons[i].bit; }
                else if (SDL_GameControllerGetButton(c, (SDL_GameControllerButton)code)) b |= ps_buttons[i].bit;
            }
        }
        if (stick_as_dpad) {
            int lx = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX);
            int ly = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY);
            const int dz = 16000;
            if (lx < -dz) b |= PAD_LEFT;
            if (lx > dz) b |= PAD_RIGHT;
            if (ly < -dz) b |= PAD_UP;
            if (ly > dz) b |= PAD_DOWN;
        }
        if (g_p2_enabled && p == 1) { p2 = b; b = mine; }
    }
    p2_pad = p2;
    return b;
}

/* the DualShock motors the game drives (sio.c) on farmer 1's controllers: the large one is the
 * low-frequency rumble, the small one (on/off) the high-frequency buzz */
static void update_rumble(void) {
    static uint16_t last_lo, last_hi;
    static int refresh, hold;
    /* the game's buzzes are the small motor for 4 frames: a DualShock's spins up at once, an Xbox
     * pad's high-frequency motor barely starts in that time, so the buzz also drives the big motor
     * and lasts 8 frames at least */
    if (g_pad_motor[0][0] & 1) hold = 8;
    else if (hold) hold--;
    uint16_t lo = rumble ? (uint16_t)(g_pad_motor[0][1] * 257) : 0;
    uint16_t hi = rumble && hold ? 0xFFFF : 0;
    if (hi && lo < 0xC000) lo = 0xC000;
    if (lo == last_lo && hi == last_hi && (!(lo | hi) || ++refresh < 30)) return;
    int ok = 1;
    for (int p = 0; p < MAX_PADS; p++)     /* each call lasts 1 s at most: a stop or a stall can't leave it on */
        if (pads[p] && !(g_p2_enabled && p == 1)) {
            if (SDL_GameControllerRumble(pads[p], lo, hi, 1000)) ok = 0;
        }
    if (!ok) return;    /* refused (on Windows SDL pairs an Xbox pad with XInput at its first press): retry next frame */
    last_lo = lo; last_hi = hi; refresh = 0;
}

/* autofish: fishing is holding Square and letting go when the fish bites.  F (keyboard) or a click of
 * the right stick makes the port hold Square; the large motor (sio.c; dualshock = 2, the default) is
 * the bite and lets it go.  The shortcut again, or Square pressed by hand, cancels.  The tool that had
 * a bite is the rod: from then on Square alone starts it.  The catch is then put away with R2, the
 * game's own button (pressed until the hands are empty; 9 places, so a full rucksack ends as it was) */
static uint16_t autofish(uint16_t pad) {
    static int holding, release, was_key, was_on, was_square;
    static int stow, wait, taps;        /* stow: frames left to put the catch away */
    static uint16_t rod;                /* learnt at the first bite */
    /* autorecast: after a catch, cast again.  recast: frames of free hands still to wait (0 = off) */
    static int recast;
    static uint16_t was_pad;
    uint16_t pressed = pad & (uint16_t)~was_pad;
    was_pad = pad;
    uint16_t stop = PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT | PAD_CIRCLE | PAD_TRIANGLE | PAD_START |
                    PAD_SELECT | PAD_R1;
    int tired = MEM_R16(0x80071A12u) < 5;       /* the player's stamina: never fish till fainting */
    uint16_t tool = MEM_R16(0x80071A84u), item = MEM_R16(0x80071A8Au);     /* in the hands, 0 = none */
    int key = SDL_GetKeyboardState(NULL)[SDL_SCANCODE_F] != 0;
    for (int p = 0; p < MAX_PADS; p++)
        if (pads[p] && SDL_GameControllerGetButton(pads[p], SDL_CONTROLLER_BUTTON_RIGHTSTICK)) key = 1;
    int on = g_pad_motor[0][1] != 0, square = (pad & PAD_SQUARE) != 0;
    if (recast && ((pressed & stop) || (key && !was_key) || square)) {
        recast = 0;                 /* the player takes over */
        LOGI("autofish: recast stopped");
    }
    if (!g_cfg.autofish || overlay_open()) holding = 0, recast = 0;
    else if (key && !was_key) {
        holding = !holding;
        release = 0;
        LOGI("autofish: %s", holding ? "holding Square" : "cancelled");
    } else if (holding && square && !was_square) {
        holding = 0;
    } else if (!holding && rod && tool == rod && !item && square && !was_square) {
        holding = 1;
        release = 0;
        stow = 0;
        LOGI("autofish: holding Square (rod in hand)");
    } else if (holding && on && !was_on && !release) {
        release = 4;            /* a few frames to react, then let go */
        LOGI("autofish: bite (large motor %02X)", g_pad_motor[0][1]);
        rod = tool;
        LOGI("autofish: rod is tool %u", rod);
        if (!item) { stow = 1200; wait = 90; taps = 0; }
        recast = g_cfg.autorecast ? 240 : 0;
    }
    was_key = key;
    was_on = on;
    was_square = square;
    if (holding && release && !--release) holding = 0;
    if (recast && !holding) {
        if (pressed & PAD_CROSS) recast = 240;          /* a message closed: wait again */
        else if (item) recast = recast < 150 ? 150 : recast;
        else if (!--recast) {
            if (tool != rod || tired) LOGI("autofish: no recast (%s)", tired ? "tired" : "rod not in hand");
            else {
                holding = 1;
                release = 0;
                stow = 0;
                LOGI("autofish: recasting");
            }
        }
    }
    if (holding) return pad | PAD_SQUARE;
    if (!g_cfg.autofish || overlay_open()) stow = 0, recast = 0;
    if (stow) {
        stow--;
        if (!item) {
            if (taps) stow = 0;                 /* put away */
        } else if (wait) {
            wait--;
        } else if (taps >= 9) {
            stow = recast = 0;                  /* the rucksack is full */
        } else {
            wait = 45;
            taps++;
            LOGI("autofish: putting item %u away (R2, try %d)", item, taps);
        }
        if (item && taps && wait > 40) pad |= PAD_R2;
    }
    return pad;
}

static double t_upload, t_present;
static int t_n;

/* sharp-bilinear: the frame enlarged by whole numbers (render target of exactly that size) */
static SDL_Texture *pre;
static int pre_w, pre_h, pre_ok = 1;

static int prescale_target(int w, int h) {
    if (pre && pre_w == w && pre_h == h) return 1;
    if (pre) SDL_DestroyTexture(pre);
    pre = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
    if (!pre) { LOGW("sharp-bilinear: %s - using smooth scaling", SDL_GetError()); pre_ok = 0; return 0; }
    SDL_SetTextureScaleMode(pre, SDL_ScaleModeLinear);
    pre_w = w;
    pre_h = h;
    return 1;
}

/* Widescreen: the GTE squeezes the 3D world into the picture, which is shown stretched to the
 * wider aspect. The title screen, the full-screen menus and the map are wide too: the GPU fills
 * the sides from their background and keeps the rest 4:3 in the middle (upscale 2+). Other screens
 * the game draws without 3D (videos, ...) are shown as they are, at 4:3: the picture is wide
 * while the game projected a 3D scene's worth of vertices in one of the last few frames (it may
 * draw only every other frame; with a full-screen menu open it still projects a vertex or two,
 * against thousands for a room) and the display isn't 24-bit video. Leaving an area, the game
 * stops drawing 3D and fades out the last picture, then shows black or "Now Loading": all of that
 * stays wide, so going from one area to the next never flashes to 4:3. Only a picture that is
 * mostly not black, without 3D, after a black one (a screen fading in from black, from its first
 * frame) switches to 4:3, and any picture without 3D after a menu. Coming from 4:3, the first 3D
 * picture is the one being drawn while the last 4:3 one ("Now Loading") is still shown: the
 * switch waits for the display to turn to it. The new game's flashback pictures (a 4:3 picture
 * in a black frame, over 3D the scene still draws; platform_picture_drawn) are shown at 4:3. */
static int display_dark(const GpuDisplay *d) {
    const uint16_t *vram = gpu_vram();
    int dark = 0;
    if (!d->enabled) return 1;
    for (int y = 0; y < d->height; y++) {
        const uint16_t *row = vram + (((d->vram_y + y) & 511) << 10);
        for (int x = 0; x < d->width; x++)
            dark += (row[(d->vram_x + x) & 1023] & 0x7BDE) == 0;    /* red, green and blue 0 or 1 */
    }
    return dark * 10 >= d->width * d->height * 9;
}

/* The game is showing a 3D scene: it projected 32 or more vertices since the last frame, or in
 * one of the 10 frames before. Also asked when the GPU draws the HUD, which is kept at 4:3
 * (squeezed back) only in 3D scenes, the pictures shown wide. */
static uint32_t proj_mark;          /* projections counted up to the last frame */
static int hold_3d;                 /* frames left in which the last 3D scene still counts */
static uint64_t picture_frame;      /* frame + 1 the game last drew a flashback picture in */

void platform_picture_drawn(void) {
    picture_frame = frame_count() + 1;
}

/* a flashback picture was drawn in one of the last few frames (the game draws every other one) */
static int picture_shown(void) {
    return picture_frame && frame_count() + 1 - picture_frame < 4;
}

int platform_3d_scene(void) {
    return (gte_projections() - proj_mark >= 32 || hold_3d > 0) && !picture_shown();
}

static int display_wide(void) {
    static int was_wide, blank;      /* blank: black was shown since the 3D stopped */
    static int wait_y = -1, waited;  /* from 4:3: the display buffer shown when the 3D started */
    uint32_t n = gte_projections();
    GpuDisplay d;
    int wide;
    if (!g_cfg.ws_w) return 0;
    if (n - proj_mark >= 32) hold_3d = 10;
    else if (hold_3d > 0) hold_3d--;
    proj_mark = n;
    gpu_get_display(&d);
    if (!(hold_3d > 0 && was_wide == 0 && !picture_shown())) wait_y = -1;
    else if (wait_y < 0) { wait_y = d.vram_y; waited = 0; }
    if (d.is_24bit || picture_shown()) wide = 0;        /* video, flashback picture */
    else if (gpu_display_menu()) wide = 2;              /* a full-screen menu or the title screen */
    else if (wait_y >= 0 && d.vram_y == wait_y && ++waited < 4) wide = 0;   /* 3D not shown yet */
    else if (hold_3d > 0) { wide = 1; blank = 0; }
    else if (was_wide != 1) wide = 0;                   /* not after a menu either ("Now Loading") */
    else if (display_dark(&d)) { wide = 1; blank = 1; }
    else wide = !blank;
    if (!wide != !was_wide) LOGD("display: %s", wide ? "widescreen" : "4:3 (no 3D)");
    was_wide = wide;
    return wide != 0;
}

/* width:height of the picture on screen */
static double display_aspect(int w, int h, int wide) {
    double aspect = g_cfg.aspect_4_3 ? 4.0 / 3.0 : (double)w / h;
    return wide ? aspect * (3.0 * g_cfg.ws_w) / (4.0 * g_cfg.ws_h) : aspect;
}

/* the image as 0xAARRGGBB; transparent pixels take the colour of an opaque one next to them (a few
 * times over), so smooth scaling blends the outline with its own colour, not black */
static uint32_t *hd_argb(const TexImage *img) {
    int w = img->w, h = img->h, x, y, k, pass;
    uint32_t *o = malloc((size_t)w * h * 4);
    if (!o) return NULL;
    for (k = 0; k < w * h; k++) {
        uint32_t t = img->px[k], r = t & 31u, g = (t >> 5) & 31u, b = (t >> 10) & 31u;
        if (t && img->c8)   /* true colour: the image's own 8 bits */
            r = img->c8[k] & 0xFFu, g = (img->c8[k] >> 8) & 0xFFu, b = img->c8[k] >> 16;
        else
            r = r << 3 | r >> 2, g = g << 3 | g >> 2, b = b << 3 | b >> 2;
        o[k] = (t ? 0xFF000000u : 0) | r << 16 | g << 8 | b;
    }
    for (pass = 0; pass < 3; pass++) {
        uint8_t *set = calloc((size_t)w * h, 1);
        if (!set) break;
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                static const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };
                if (o[y * w + x] >> 24 || (o[y * w + x] & 0xFFFFFFu)) continue;
                for (k = 0; k < 4; k++) {
                    int X = x + dx[k], Y = y + dy[k];
                    if (X < 0 || Y < 0 || X >= w || Y >= h || set[Y * w + X]) continue;
                    if (o[Y * w + X] & 0xFFFFFFu) { o[y * w + x] = o[Y * w + X] & 0xFFFFFFu; set[y * w + x] = 1; break; }
                }
            }
        free(set);
    }
    return o;
}

static struct { SDL_Renderer *r; const TexImage *img; SDL_Texture *t; uint32_t used; } hd_tex[16];

static SDL_Texture *hd_texture(SDL_Renderer *r, const TexImage *img) {
    static uint32_t clock;
    int i, old = 0;
    for (i = 0; i < 16; i++) {
        if (hd_tex[i].r == r && hd_tex[i].img == img) { hd_tex[i].used = ++clock; return hd_tex[i].t; }
        if (hd_tex[i].used < hd_tex[old].used) old = i;
    }
    uint32_t *px = hd_argb(img);
    SDL_Texture *t = px ? SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, img->w, img->h) : NULL;
    if (!t) { free(px); return NULL; }
    SDL_UpdateTexture(t, NULL, px, img->w * 4);
    free(px);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
    if (hd_tex[old].t) SDL_DestroyTexture(hd_tex[old].t);
    hd_tex[old].r = r;
    hd_tex[old].img = img;
    hd_tex[old].t = t;
    hd_tex[old].used = ++clock;
    return t;
}

/* the n pieces over the picture (w x h) shown at dst */
static void hd_draw(SDL_Renderer *r, int n, int w, int h, SDL_Rect dst) {
    float kx = (float)dst.w / (float)w, ky = (float)dst.h / (float)h;
    for (int i = 0; i < n; i++) {
        const HdPiece *p = &hd_pc[i];
        SDL_Texture *t = hd_texture(r, p->img);
        if (!t) continue;
        SDL_Rect src = { (int)floorf(p->u0 + 0.5f), (int)floorf(p->v0 + 0.5f), 0, 0 };
        src.w = (int)floorf(p->u1 + 0.5f) - src.x;
        src.h = (int)floorf(p->v1 + 0.5f) - src.y;
        SDL_FRect d = { (float)dst.x + p->x0 * kx, (float)dst.y + p->y0 * ky, (p->x1 - p->x0) * kx, (p->y1 - p->y0) * ky };
        if (src.w > 0 && src.h > 0) SDL_RenderCopyF(r, t, &src, &d);
    }
}

#ifdef HMBTN_VULKAN
/* the first n of hd_pc over window win's next picture */
static void hd_vk(int win, int n) {
    static VkHdPiece vp[HD_PIECES];
    for (int i = 0; i < n; i++) {
        const HdPiece *p = &hd_pc[i];
        vp[i] = (VkHdPiece){ p->img->key, p->img->px, p->img->w, p->img->h,
                             p->x0, p->y0, p->x1, p->y1, p->u0, p->v0, p->u1, p->v1, p->img->c8 };
    }
    vkr_overlay(win, vp, n);
}
#endif

/* The overlay (F7) through SDL's renderer: ImGui's triangles with the font as a texture
 * (SDL_RenderGeometryRaw: SDL 2.0.18 and newer) */
static SDL_Texture *ov_tex;
typedef struct { const char *vtx; int nvtx; const unsigned short *idx; } OvList;

static void ov_list(void *ctx, const void *vtx, int nvtx, const unsigned short *idx, int nidx) {
    OvList *o = ctx;
    o->vtx = vtx;
    o->nvtx = nvtx;
    o->idx = idx;
    (void)nidx;
}

static void ov_cmd(void *ctx, const float c[4], int idx_offset, int vtx_offset, int count) {
    OvList *o = ctx;
    SDL_Rect r = { (int)c[0], (int)c[1], (int)(c[2] - c[0]), (int)(c[3] - c[1]) };
    if (r.w <= 0 || r.h <= 0) return;
    SDL_RenderSetClipRect(ren, &r);
    const char *v = o->vtx + (size_t)vtx_offset * 20;     /* x, y, u, v (floats), then R, G, B, A */
    SDL_RenderGeometryRaw(ren, ov_tex, (const float *)v, 20, (const SDL_Color *)(v + 16), 20, (const float *)(v + 8), 20,
                          o->nvtx - vtx_offset, o->idx + idx_offset, count, 2);
}

static void overlay_sdl(void) {
    int nv, ni;
#ifndef _WIN32
    if (!dyn_SDL_RenderGeometryRaw) return;     /* an older SDL: no overlay */
#endif
    if (!overlay_sizes(&nv, &ni)) return;
    if (!ov_tex) {
        const unsigned char *px;
        int w, h;
        overlay_font(&px, &w, &h);
        if (!(ov_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h))) return;
        SDL_UpdateTexture(ov_tex, NULL, px, w * 4);
        SDL_SetTextureBlendMode(ov_tex, SDL_BLENDMODE_BLEND);
    }
    OvList o = { 0 };
    overlay_draw(&o, ov_list, ov_cmd);
    SDL_RenderSetClipRect(ren, NULL);
}

static void present(int w, int h, int wide, bool same) {
#ifdef HMBTN_VULKAN
    if (vkp) {
        hd_vk(0, w > 0 && main_gpu ? hd_get(hd_main_view2) : 0);
        vk_size(0, win);
        vkr_present(0, main_gpu ? 0 : -1, main_gpu ? NULL : frame_px, w, h, display_aspect(w, h, wide), g_cfg.scaling);
        return;
    }
#endif
    uint64_t f = SDL_GetPerformanceFrequency(), t0 = SDL_GetPerformanceCounter();
    int ww, wh;
    SDL_Rect src = { 0, 0, w, h }, dst = { 0, 0, 0, 0 };
    SDL_Texture *show = tex;
    SDL_GetRendererOutputSize(ren, &ww, &wh);
    if (w > 0 && h > 0) {
        if (!same) SDL_UpdateTexture(tex, &src, frame_px, w * 4);   /* same: tex holds it already */
        double aspect = display_aspect(w, h, wide);
        int dw = ww, dh = (int)(ww / aspect);
        if (dh > wh) { dh = wh; dw = (int)(wh * aspect); }
        dst = (SDL_Rect){ (ww - dw) / 2, (wh - dh) / 2, dw, dh };
        SDL_SetTextureScaleMode(tex, g_cfg.scaling == SCALING_SHARP ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
        if (g_cfg.scaling == SCALING_SHARP_BILINEAR && pre_ok) {
            /* enlarge by whole numbers with sharp pixels to at least the output size, then let the
             * smooth copy do the rest: every source pixel gets the same width on screen (no uneven
             * pixels sliding over sprites when the picture scrolls), with a 1-pixel blend at edges */
            int kx = (dw + w - 1) / w, ky = (dh + h - 1) / h;
            while (kx > 1 && kx * w > 8192) kx--;
            while (ky > 1 && ky * h > 8192) ky--;
            if ((kx > 1 || ky > 1) && prescale_target(kx * w, ky * h)) {
                SDL_Rect pr = { 0, 0, kx * w, ky * h };
                SDL_SetTextureScaleMode(tex, SDL_ScaleModeNearest);
                SDL_SetRenderTarget(ren, pre);
                SDL_RenderCopy(ren, tex, &src, &pr);
                SDL_SetRenderTarget(ren, NULL);
                src = pr;
                show = pre;
            }
        }
    }
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    if (w > 0 && h > 0) {
        SDL_RenderCopy(ren, show, &src, &dst);
        hd_draw(ren, hd_get(hd_main_view2), w, h, dst);
    }
    overlay_sdl();
    uint64_t t1 = SDL_GetPerformanceCounter();
    SDL_RenderPresent(ren);
    uint64_t t2 = SDL_GetPerformanceCounter();
    t_upload += (double)(t1 - t0) * 1000.0 / (double)f;
    t_present += (double)(t2 - t1) * 1000.0 / (double)f;
    if (++t_n == 120) {
        SDL_RendererInfo ri;
        SDL_GetRendererInfo(ren, &ri);
        static uint64_t last;
        uint64_t nowt = SDL_GetPerformanceCounter();
        double fps = last ? 120.0 * (double)f / (double)(nowt - last) : 0;
        last = nowt;
        LOGD("present: renderer=%s upload %.2f ms, present %.2f ms (avg), %.2f fps", ri.name, t_upload / t_n, t_present / t_n, fps);
        t_upload = t_present = 0;
        t_n = 0;
    }
}

/* farmer 2's window: the second GPU's picture, scaled smoothly (or sharply) to fit. A picture kept
 * (the player's menu) keeps the shape it was made with. Shown again only when it changed (the game
 * draws every other VBlank) or the window did (win2_due) */
static int win2_due = 1;            /* 2: the texture may have lost the picture too */

/* farmer 2's window under Vulkan: the picture just made is the GPU's (kept in slot), or the CPU's */
static int keep2(int slot) {
#ifdef HMBTN_VULKAN
    return vkp2 && vkr_keep(slot) ? slot : 0;
#else
    (void)slot;
    return 0;
#endif
}
extern int g_view2_mirror;         /* dma.c: the second window shows the game's picture */
static void present2(int wide_now) {
    static uint32_t changes, mirror_changes;
    static int mirror_shown;
    static int w, h, valid, wide;
    static int gpu;                     /* the picture is the GPU's (Vulkan): 1 slot 1, 2 slot 2 (in-between) */
    static HdPiece pc2[HD_PIECES];      /* the HD pieces of the picture, taken when it was made */
    static int npc2;
    int ww, wh, fresh = win2_due;
    if (!tex2 && !vkp2) return;
    int was_mirror = mirror_shown;
    win2_due = 0;
    mirror_shown = 0;
    if (g_view2_mirror && !p2view_swapped() && !p2view_scene()) {
        /* another screen than the farm's frame: the game's picture, made again when it changes */
        if (!was_mirror || fresh == 2 || gpu_changes() != mirror_changes) {
            gpu_render_display(frame2_px, &w, &h);
            mirror_changes = gpu_changes();
            npc2 = hd_get(0);
            memcpy(pc2, hd_pc, (size_t)npc2 * sizeof *pc2);
            wide = wide_now;
            valid = 0;
            fresh = 1;
            gpu = keep2(1);
            if (w > 0 && h > 0 && !vkp2) {
                SDL_Rect src = { 0, 0, w, h };
                SDL_UpdateTexture(tex2, &src, frame2_px, w * 4);
            }
        }
        mirror_shown = 1;
    } else if (p2view_swapped() || p2view_scene()) {   /* farmer 2 has the game (or a scene): the game's picture */
        gpu_render_display(frame2_px, &w, &h);
        npc2 = hd_get(0);
        memcpy(pc2, hd_pc, (size_t)npc2 * sizeof *pc2);
        wide = wide_now;
        valid = 0;
        fresh = 1;
        gpu = keep2(1);
        if (w > 0 && h > 0 && !vkp2) {
            SDL_Rect src = { 0, 0, w, h };
            SDL_UpdateTexture(tex2, &src, frame2_px, w * 4);
        }
    } else if (v2i_shown && v2i_w > 0 && v2i_h > 0) {     /* an in-between picture */
        w = v2i_w;
        h = v2i_h;
        wide = wide_now;
        valid = 0;                      /* the next one is the frame's own again */
        fresh = 1;
        gpu = v2i_gpu ? 2 : 0;
        npc2 = hd_get(1);
        memcpy(pc2, hd_pc, (size_t)npc2 * sizeof *pc2);
        SDL_Rect src = { 0, 0, w, h };
        if (!vkp2) SDL_UpdateTexture(tex2, &src, v2i_px, w * 4);
    } else if ((!valid && !p2view_held()) || (view2_gpu_changes() != changes && !p2view_held())) {
        /* a picture kept (the player's menu) is the last one shown: drawn again from the second
         * GPU's VRAM after an in-between picture, it was whatever the menu's loads left there */
        view2_gpu_render_display(frame2_px, &w, &h);
        npc2 = hd_get(1);
        memcpy(pc2, hd_pc, (size_t)npc2 * sizeof *pc2);
        changes = view2_gpu_changes();
        wide = wide_now;
        valid = 1;
        fresh = 1;
        gpu = keep2(1);
        if (w > 0 && h > 0 && !vkp2) {
            SDL_Rect src = { 0, 0, w, h };
            SDL_UpdateTexture(tex2, &src, frame2_px, w * 4);
        }
    }
    if (!fresh) return;
#ifdef HMBTN_VULKAN
    if (vkp2) {     /* in-between pictures of the CPU stay in v2i_px */
        const uint32_t *px = gpu ? NULL : (v2i_shown && w == v2i_w && h == v2i_h && !valid) ? v2i_px : frame2_px;
        memcpy(hd_pc, pc2, (size_t)npc2 * sizeof *pc2);
        hd_vk(1, gpu && w > 0 ? npc2 : 0);
        vk_size(1, win2);
        vkr_present(1, gpu == 2 ? 2 : gpu ? 1 : -1, px, w, h, display_aspect(w, h, wide), g_cfg.scaling);
        return;
    }
#endif
    if (fresh == 2 && w > 0 && h > 0) {
        SDL_Rect src = { 0, 0, w, h };
        SDL_UpdateTexture(tex2, &src, frame2_px, w * 4);
    }
    SDL_GetRendererOutputSize(ren2, &ww, &wh);
    SDL_SetRenderDrawColor(ren2, 0, 0, 0, 255);
    SDL_RenderClear(ren2);
    if (w > 0 && h > 0) {
        SDL_Rect src = { 0, 0, w, h };
        double aspect = display_aspect(w, h, wide);
        int dw = ww, dh = (int)(ww / aspect);
        if (dh > wh) { dh = wh; dw = (int)(wh * aspect); }
        SDL_Rect dst = { (ww - dw) / 2, (wh - dh) / 2, dw, dh };
        SDL_SetTextureScaleMode(tex2, g_cfg.scaling == SCALING_SHARP ? SDL_ScaleModeNearest : SDL_ScaleModeLinear);
        SDL_RenderCopy(ren2, tex2, &src, &dst);
        memcpy(hd_pc, pc2, (size_t)npc2 * sizeof *pc2);
        hd_draw(ren2, npc2, w, h, dst);
    }
    SDL_RenderPresent(ren2);
}

static void dump_ram(uint64_t frame) {
    for (int k = 0; k < 8; k++) {
        if (g_cfg.dump_frame[k] && (uint64_t)g_cfg.dump_frame[k] == frame) {
            char path[1400];
#ifdef _WIN32
            _mkdir(g_cfg.screenshot_dir);
#else
            mkdir(g_cfg.screenshot_dir, 0755);
#endif
            snprintf(path, sizeof path, "%s/ram_%06llu.bin", g_cfg.screenshot_dir, (unsigned long long)frame);
            FILE *f = fopen(path, "wb");
            if (f) { fwrite(g_ram, 1, sizeof g_ram, f); fwrite(g_scratch, 1, sizeof g_scratch, f); fclose(f); }
            LOGI("RAM dump %s", path);
            /* full VRAM as a 1024x512 image */
            static uint32_t vpx[1024 * 512];
            const uint16_t *vr = gpu_vram();
            for (int i = 0; i < 1024 * 512; i++) {
                uint16_t c = vr[i];
                uint32_t r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
                vpx[i] = 0xFF000000u | ((r << 3 | r >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (b << 3 | b >> 2);
            }
            snprintf(path, sizeof path, "%s/vram_%06llu.bmp", g_cfg.screenshot_dir, (unsigned long long)frame);
            write_bmp(path, vpx, 1024, 512);
        }
    }
}

/* Wait until the next emulated frame is due (59.29 Hz NTSC).  When an audio device is
 * present the queue depth is used as the clock instead, so audio never drifts. */
static int fast_forward;

/* the window title shows the memory card in slot 1 (F1-F4) and the co-op version */
static void update_title(void) {
    char t[240];
    const char *net = netplay_status(NULL);
    if (net) snprintf(t, sizeof t, "Harvest Moon: Back to Nature  [Memory card %d]  [build %08x]  -  %s", memcard_bank(), netplay_build_id(), net);
    else snprintf(t, sizeof t, "Harvest Moon: Back to Nature  [Memory card %d]  [build %08x]", memcard_bank(), netplay_build_id());
    if (win) SDL_SetWindowTitle(win, t);
}

/* window events while the co-op waits for the other side (the window stays responsive) */
int platform_poll_quit(void) {
    SDL_Event ev;
    int changed;
    netplay_status(&changed);
    if (changed) update_title();
    while (SDL_PollEvent(&ev))
        if (ev.type == SDL_QUIT) return 1;
    return 0;
}
static bool frame_black;   /* the console's picture is black (fastload) */
static uint32_t px_changes;    /* gpu_changes() when frame_px was converted */
static int px_w, px_h;
static bool px_valid, shown_last;   /* frame_px holds that picture; the last frame was shown */

/* A coarse grid of the console's picture, all (nearly) black. Read from the native VRAM, not from
 * the picture on screen: it decides whether the music waits (quick_hold_music), which changes the
 * game's RAM, so it must come out alike on both co-op PCs and in replays, whatever each one shows
 * (resolution, in-between pictures, farmer 2's view) or whether it shows anything (headless). */
static bool display_black(void) {
    GpuDisplay d;
    gpu_get_display(&d);
    if (!d.enabled) return true;
    int w = d.width, h = d.height;
    if (w <= 0 || h <= 0) return false;
    const uint16_t *vram = gpu_vram();
    for (int y = h / 16; y < h; y += h / 8 + 1) {
        const uint16_t *row = vram + (size_t)((d.vram_y + y) & 511) * 1024;
        for (int x = w / 32; x < w; x += w / 16 + 1) {
            if (d.is_24bit) {
                size_t at = (size_t)(d.vram_x & 1023) * 2 + (size_t)x * 3;
                if (at + 3 > 2048) break;                   /* past the row's end */
                const uint8_t *p = (const uint8_t *)row + at;
                if (((p[0] | p[1] | p[2]) & 0xF0) != 0) return false;
            } else if ((row[(d.vram_x + x) & 1023] & 0x7BDEu) != 0) {   /* a 5-bit channel of 2 or more */
                return false;
            }
        }
    }
    return true;
}

/* running at full speed: Tab, or one of the waits the speed-up options skip */
static bool turbo(void) {
    return fast_forward || memcard_busy() || quick_loading(frame_black) || quick_skipping();
}

static void throttle(void) {
    if (g_cfg.unthrottled) return;
    if (turbo()) { perf_next = SDL_GetPerformanceCounter(); return; }   /* no sound queued meanwhile: platform_audio_push */
    uint64_t freq = SDL_GetPerformanceFrequency();
    double period = (double)freq / 59.2898;          /* NTSC PS1 frame rate */
    if (vsync_k) {
        /* the screen's refresh keeps time (the window's present waits for it): this only stops the
         * game running away where it doesn't wait (a minimized window) */
        period = (double)freq * vsync_k / (vsync_hz * 1.03);
    } else if (audio_ok) {
        /* keep ~3-5 frames of audio queued: nudge the frame period by up to 1% so the
           emulated clock follows the sound card's clock without audible gaps */
        double queued = (double)SDL_GetQueuedAudioSize(audio) / 4.0 / 735.0;   /* in frames */
        if (queued > 5.0) period *= 1.0 + 0.002 * (queued - 5.0 > 5.0 ? 5.0 : queued - 5.0);
        else if (queued < 3.0) period *= 1.0 - 0.003 * (3.0 - queued);
    }
    perf_next += (uint64_t)period;
    uint64_t now = SDL_GetPerformanceCounter();
    if (now > perf_next + (uint64_t)period * 4 || perf_next > now + (uint64_t)period * 4) perf_next = now;   /* resync after a stall */
    for (;;) {
        now = SDL_GetPerformanceCounter();
        if (now >= perf_next) break;
        uint64_t us = (perf_next - now) * 1000000u / freq;
        if (us > 2000) SDL_Delay((Uint32)(us / 1000 - 1));   /* coarse sleep, then spin the rest */
    }
}

/* Frame interpolation: the worker threads drawing in-between pictures (a band each) */
static SDL_Thread *interp_thread[INTERP_WORKERS];
static SDL_sem *interp_go[INTERP_WORKERS], *interp_done;
static int interp_pending;          /* workers still drawing */
static int pack_reload;             /* Ctrl+R pressed: the texture packs read again */
static int pack_toggle;             /* Ctrl+T pressed: the texture packs off / on */
static int interp_jobs;             /* 1: the game's in-between picture, 2: farmer 2's window's, 3: both */
void place_thread(int which, int nbands);   /* cpu_place.c */

static void interp_work(int k) {
    if (interp_jobs & 1) gpu_interp_work(k);
    if (interp_jobs & 2) view2_gpu_interp_work(k);
}

static int interp_worker(void *part) {
    int k = (int)(intptr_t)part;
    place_thread(1 + k, gpu_threads());     /* a performance core of its own */
    /* with few cores the workers share them with the game's thread: the game goes first, and an
     * in-between picture not done in time is skipped (gpu_interp_late) */
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
    for (;;) {
        SDL_SemWait(interp_go[k]);
        interp_work(k);
        SDL_SemPost(interp_done);
    }
    return 0;
}

/* The in-between pictures for the next VBlank (jobs: interp_jobs), drawn while the game goes on */
static void interp_start(int jobs) {
    interp_jobs = jobs;
    if (!interp_thread[0] && (!g_cfg.headless || getenv("HMBTN_INTERP_THREAD"))) {   /* headless: SDL may be absent */
        place_thread(0, gpu_threads());     /* the game's thread: the other performance cores */
        interp_done = SDL_CreateSemaphore(0);
        for (int k = 0; k < INTERP_WORKERS; k++) {
            interp_go[k] = SDL_CreateSemaphore(0);
            interp_thread[k] = SDL_CreateThread(interp_worker, "interp", (void *)(intptr_t)k);
        }
    }
    if (interp_thread[INTERP_WORKERS - 1]) {
        interp_pending = INTERP_WORKERS;
        for (int k = 0; k < INTERP_WORKERS; k++) SDL_SemPost(interp_go[k]);
    } else {
        for (int k = 0; k < INTERP_WORKERS; k++) interp_work(k);
    }
}

/* the window's pixels and its pixels per mouse unit */
static void window_pixels(int *w, int *h, float *mx, float *my) {
    int lw, lh;
#ifdef HMBTN_VULKAN
    if (vkp) SDL_Vulkan_GetDrawableSize(win, w, h);
    else
#endif
    SDL_GetRendererOutputSize(ren, w, h);
    SDL_GetWindowSize(win, &lw, &lh);
    *mx = lw > 0 ? (float)*w / lw : 1.0f;
    *my = lh > 0 ? (float)*h / lh : 1.0f;
}

int platform_can_pause(void) { return !netplay_active(); }

/* a save state was loaded (savestate.c): the sound queued and the picture are the old game's; a
 * recording ends (its replay runs from the boot) */
void platform_state_loaded(void) {
    if (audio_ok) SDL_ClearQueuedAudio(audio);
    px_valid = false;
    if (rec_file) {
        LOGI("recording: ended, a save state was loaded");
        record_close();
    }
}

/* while the overlay is open: the player's keys, mouse and controller go to it (F6, F11, F12 and
 * Alt+Enter still to the game's window) */
static int overlay_takes(const SDL_Event *e) {
    switch (e->type) {
    case SDL_KEYDOWN: case SDL_KEYUP: {
        SDL_Scancode s = e->key.keysym.scancode;
        return !(s == SDL_SCANCODE_F6 || s == SDL_SCANCODE_F11 || shot_key(s) ||
                 (s == SDL_SCANCODE_RETURN && (e->key.keysym.mod & KMOD_ALT)));
    }
    case SDL_TEXTINPUT: case SDL_MOUSEMOTION: case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: case SDL_MOUSEWHEEL:
    case SDL_CONTROLLERBUTTONDOWN: case SDL_CONTROLLERBUTTONUP: case SDL_CONTROLLERAXISMOTION:
        return 1;
    }
    return 0;
}

/* F7 with "Pause the game": the overlay over the last picture, the game paused (its sound too)
 * until it closes or the box is unticked */
static void overlay_pause(int w, int h, int wide) {
    uint64_t f = SDL_GetPerformanceFrequency(), last = SDL_GetPerformanceCounter();
    if (audio_ok) SDL_PauseAudioDevice(audio, 1);
    while (overlay_pauses() && !g_quit) {
        int ww, wh;
        float mx, my;
        window_pixels(&ww, &wh, &mx, &my);
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT || (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE)) g_quit = 1;
            if (ev.type == SDL_KEYDOWN && !ev.key.repeat && ev.key.windowID == SDL_GetWindowID(win) &&
                (ev.key.keysym.scancode == SDL_SCANCODE_F11 ||
                 (ev.key.keysym.scancode == SDL_SCANCODE_RETURN && (ev.key.keysym.mod & KMOD_ALT)))) {
                fullscreen = !fullscreen;
                SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                continue;
            }
            if (ev.type == SDL_KEYDOWN && !ev.key.repeat && ev.key.keysym.scancode == SDL_SCANCODE_F6) {
                platform_crt((g_cfg.crt + 1) % 3);
                continue;
            }
            overlay_event(&ev, mx, my);
        }
        uint64_t t = SDL_GetPerformanceCounter();
        overlay_frame(ww, wh, (float)(t - last) / (float)f);
        last = t;
        present(w, h, wide, false);
#ifdef HMBTN_VULKAN
        if (vkp) vkr_paused_frame();    /* no VBlank meanwhile: nothing else frees each picture's buffers */
#endif
        SDL_Delay(5);
    }
    if (audio_ok) SDL_PauseAudioDevice(audio, 0);
    px_valid = false;
}

void platform_frame(void) {
    uint64_t frame = frame_count();
    dump_ram(frame);
    frame_black = g_cfg.fastload && display_black();
    int w = 0, h = 0;
    bool shot = g_cfg.screenshot_every && frame >= (uint64_t)g_cfg.screenshot_start &&
                frame % (uint64_t)g_cfg.screenshot_every == 0;
    /* at full speed only every 4th frame is shown: the rest would only slow it down */
    bool shown = !g_cfg.headless && (!turbo() || (frame & (g_cfg.vsync ? 15 : 3)) == 0);   /* vsync: each waits */
    if (!g_cfg.headless) {
        SDL_Event ev;
        int ov = overlay_open(), ovw, ovh;
        float ovx = 1.0f, ovy = 1.0f;
        if (ov) window_pixels(&ovw, &ovh, &ovx, &ovy);
        while (SDL_PollEvent(&ev)) {
            if (ov && overlay_takes(&ev)) {     /* the game running behind the overlay: not its input */
                overlay_event(&ev, ovx, ovy);
                continue;
            }
            switch (ev.type) {
            case SDL_QUIT: g_quit = 1; break;
            case SDL_WINDOWEVENT:
                if (ev.window.event == SDL_WINDOWEVENT_CLOSE) g_quit = 1;   /* either of two windows */
                if (win2 && ev.window.windowID == SDL_GetWindowID(win2)) win2_due = 1;   /* shown, resized, ... */
                /* fall through */
            case SDL_RENDER_TARGETS_RESET:
            case SDL_RENDER_DEVICE_RESET:
                px_valid = false;           /* the texture may have lost the picture: upload it again */
                if (ev.type != SDL_WINDOWEVENT) win2_due = 2;
                break;
            case SDL_CONTROLLERDEVICEADDED: open_pad(ev.cdevice.which); break;
            case SDL_AUDIODEVICEADDED: if (!ev.adevice.iscapture) open_audio(); break;
            case SDL_CONTROLLERDEVICEREMOVED:
                for (int i = 0; i < MAX_PADS; i++)
                    if (pads[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads[i])) == ev.cdevice.which) {
                        SDL_GameControllerClose(pads[i]);
                        pads[i] = NULL;
                    }
                break;
            case SDL_KEYDOWN:
                if (ev.key.repeat) break;
                if (ev.key.keysym.scancode == SDL_SCANCODE_F11 ||
                    (ev.key.keysym.scancode == SDL_SCANCODE_RETURN && (ev.key.keysym.mod & KMOD_ALT))) {
                    if (win2 && ev.key.windowID == SDL_GetWindowID(win2)) {
                        fullscreen2 = !fullscreen2;
                        SDL_SetWindowFullscreen(win2, fullscreen2 ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                        break;
                    }
                    fullscreen = !fullscreen;
                    SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                } else if (shot_key(ev.key.keysym.scancode)) {
                    shot_request = 1;
                } else if (ev.key.keysym.scancode >= SDL_SCANCODE_F1 && !netplay_active() &&   /* co-op: same card on both sides */
                           ev.key.keysym.scancode < SDL_SCANCODE_F1 + CARD_BANKS) {
                    if (memcard_select_bank(ev.key.keysym.scancode - SDL_SCANCODE_F1)) update_title();
                } else if (ev.key.keysym.scancode == SDL_SCANCODE_F5 && !netplay_active()) {
                    open_cheats_window();       /* co-op: the cheats are the host's from the start */
                } else if (ev.key.keysym.scancode == SDL_SCANCODE_F9 && g_cfg.interp && g_pgxp) {
                    g_interp = !g_interp;       /* compare: in-between pictures on/off */
                    view2_g_interp = g_interp;
                    LOGI("interp %s", g_interp ? "on" : "off");
                } else if (ev.key.keysym.scancode == SDL_SCANCODE_F6) {
                    platform_crt((g_cfg.crt + 1) % 3);      /* off, scanlines, CRT */
                } else if (ev.key.keysym.scancode == SDL_SCANCODE_F7) {
                    overlay_show(1);            /* (co-op: not paused, overlay_pauses) */
                } else if (ev.key.keysym.scancode == SDL_SCANCODE_F8) {
                    savestate_request(0, savestate_slot());     /* save state (savestate.c; slots in F7) */
                } else if (ev.key.keysym.scancode == SDL_SCANCODE_F10) {
                    savestate_request(1, savestate_slot());
                } else if (ev.key.keysym.scancode >= SDL_SCANCODE_1 && ev.key.keysym.scancode < SDL_SCANCODE_1 + SS_SLOTS &&
                           !(ev.key.keysym.mod & KMOD_CTRL & shortcut_mods) != !(ev.key.keysym.mod & KMOD_ALT & shortcut_mods)) {
                    /* Ctrl+N saves to slot N, Alt+N loads it (not both: AltGr is Ctrl+Alt); N is then F8 / F10's */
                    savestate_set_slot(ev.key.keysym.scancode - SDL_SCANCODE_1);
                    savestate_request((ev.key.keysym.mod & KMOD_ALT & shortcut_mods) != 0, savestate_slot());
                } else if (ev.key.keysym.scancode == SDL_SCANCODE_R && (ev.key.keysym.mod & KMOD_CTRL)) {
                    pack_reload = 1;            /* done below, between pictures */
                } else if (ev.key.keysym.scancode == SDL_SCANCODE_T && (ev.key.keysym.mod & KMOD_CTRL)) {
                    pack_toggle = 1;            /* (as Ctrl+R) */
                } else if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE && fullscreen) {
                    fullscreen = 0;
                    SDL_SetWindowFullscreen(win, 0);
                }
                break;
            }
        }
        fast_forward = g_cfg.allow_fast_forward && !overlay_open() && fast_forward_held();
        uint16_t b = read_controllers();
        if (overlay_open()) b = 0;          /* the overlay has the player's controls */
        update_rumble();
        static uint16_t mine;           /* Ctrl / Alt held: keeps the buttons as they were */
        if (netplay_role() == 2) b |= p2_pad;   /* online guest: the numeric keypad and a 2nd controller are its too */
        if (!(SDL_GetModState() & shortcut_mods)) mine = b | script_buttons((int)frame);
        cheat_events((int)frame);
        jukebox_events((int)frame);
        g_p2_buttons = p2_pad | script_pad((int)frame, 1);   /* co-op with two farmers: the guest's buttons instead */
        g_pad_buttons[0] = netplay_frame((int)frame, mine);   /* co-op: with the other player's */
        { int changed; netplay_status(&changed); if (changed) update_title(); }
        record_frame((int)frame, g_pad_buttons[0]);
        g_pad_buttons[0] = quick_skip(g_pad_buttons[0]);   /* after recording: replays skip alike */
        if (!netplay_role()) g_pad_buttons[0] = autofish(g_pad_buttons[0]);   /* not online: would desync */
        { static int shown_bank; if (memcard_bank() != shown_bank) { shown_bank = memcard_bank(); update_title(); } }
        /* wait until this VBlank is due, then show its picture: the pictures come at even intervals
         * however the game's work is spread over its VBlanks (drawing a frame can take longer than
         * one), and an in-between picture has until then to be drawn */
        throttle();
    }
    if (pack_reload || pack_toggle) {
        /* Ctrl+R: the texture packs' folders read again (Ctrl+T: turned off or on), with nothing else
         * looking for images: the in-between pictures' workers and the band workers done first */
        if (interp_pending) {
            gpu_interp_late();
            view2_gpu_interp_late();
        }
        for (; interp_pending; interp_pending--) SDL_SemWait(interp_done);
        gpu_set_threads(gpu_threads());             /* (waits for the bands, changes nothing) */
        view2_gpu_set_threads(view2_gpu_threads());
        if (pack_reload) {
            int n3, n2 = texpack_reload(&n3);
            overlay_reloaded(n2, n3);
        } else
            overlay_packs(texpack_toggle());
        pack_reload = pack_toggle = 0;
    }
    static int render_all = -1;     /* timing test: headless runs make every picture, as a window does */
    if (render_all < 0) render_all = getenv("HMBTN_RENDER_ALL") != NULL;
    bool need_pixels = shown || shot || shot_request || render_all, same = false;
#ifdef HMBTN_VULKAN
    if (vkp) {
        vkr_want_pixels(shot || shot_request);
        vkr_keep(-1);
    }
#endif
    /* farmer 2's talk or menu: this window keeps the player's picture (farmer 2's shows the game's) */
    bool keep = p2view_swapped() && g_view2 != 2;
    if (keep) {
        w = px_w;
        h = px_h;
    } else if (need_pixels) {
        /* workers not done yet: no in-between picture this time, rather than holding the game up */
        while (interp_pending && SDL_SemTryWait(interp_done) == 0) interp_pending--;
        if (interp_pending) {
            gpu_interp_late();
            view2_gpu_interp_late();
        }
        /* farmer 2's window has in-between pictures of its own, while it shows its own farm frames */
        int v2 = g_view2 > 0 && !turbo() && !p2view_held() && !g_view2_mirror;
        if (v2) {
            int up = g_cfg.upscale > 1 ? g_cfg.upscale : 1;
            if (!v2i_px) v2i_px = malloc((size_t)1024 * 512 * up * up * sizeof(uint32_t));
            v2i_shown = v2i_px && view2_gpu_render_interp(v2i_px, &v2i_w, &v2i_h);
#ifdef HMBTN_VULKAN
            v2i_gpu = vkp2 && v2i_shown && vkr_keep(2);
#endif
        } else {
            v2i_shown = 0;
        }
        /* an in-between picture (not at full speed): the frame on screen is still the last one,
         * so frame_black stays as it was */
        static int v2_valid;
        static uint32_t v2_changes;
        int v2main = g_view2 == 2 && !p2view_swapped() && !p2view_scene() && !g_view2_mirror;
        hd_main_view2 = v2main;
        if (!v2main) v2_valid = 0;
        if (v2main) {
            /* online guest with two farmers: its window shows farmer 2's view (farmer 1's talk or
             * menu: the last picture stays) */
            px_valid = false;
            if (v2i_shown) {
                memcpy(frame_px, v2i_px, (size_t)v2i_w * v2i_h * 4);
                w = v2i_w;
                h = v2i_h;
                v2_valid = 0;           /* the next one is the frame's own again */
            } else if ((!v2_valid && !p2view_held()) || (view2_gpu_changes() != v2_changes && !p2view_held())) {
                view2_gpu_render_display(frame_px, &w, &h);
                v2_changes = view2_gpu_changes();
                v2_valid = 1;
                px_w = w;
                px_h = h;
            } else {
                w = px_w;
                h = px_h;
                same = true;
            }
        } else if (turbo() || !gpu_render_interp(frame_px, &w, &h)) {
            /* the game draws every other VBlank or less: a picture nothing changed since is
             * in frame_px (and the texture) already */
            if (px_valid && gpu_changes() == px_changes) {
                w = px_w;
                h = px_h;
                same = true;
            } else {
                gpu_render_display(frame_px, &w, &h);
                px_changes = gpu_changes();
                px_w = w;
                px_h = h;
                px_valid = true;
            }
        } else {
            px_valid = false;   /* an in-between picture in frame_px */
        }
#ifdef HMBTN_VULKAN
        if (vkp) {                      /* made now: the GPU's or the CPU's (a video); else as before */
            if (vkr_keep(0)) main_gpu = 1;
            else if (!same) main_gpu = 0;
        }
#endif
        if (!interp_pending && !turbo()) {
            int jobs = gpu_interp_prepare() | (v2 && view2_gpu_interp_prepare()) << 1;
            if (jobs) interp_start(jobs);
        }
    }
    quick_hold_music(quick_loading(frame_black));   /* for the frame run next */
    int wide = display_wide();
    if (shot) save_screenshot(frame_px, w, h, frame, wide);

    if (g_cfg.headless) {
        cheat_events((int)frame);
        jukebox_events((int)frame);
        g_p2_buttons = script_pad((int)frame, 1);
        g_pad_buttons[0] = netplay_frame((int)frame, script_buttons((int)frame));
        record_frame((int)frame, g_pad_buttons[0]);
        g_pad_buttons[0] = quick_skip(g_pad_buttons[0]);
        if (g_cfg.max_frames && frame >= (uint64_t)g_cfg.max_frames) g_quit = 1;
        return;
    }

    if (shot_request) { save_screenshot(frame_px, w, h, frame, wide); shot_request = 0; }
    if (overlay_visible() && shown) {   /* the overlay over this picture (the game runs behind it) */
        int ow, oh;
        float a, c;
        window_pixels(&ow, &oh, &a, &c);
        overlay_frame(ow, oh, 1.0f / 59.29f);
    }
    if (shown && !keep) present(w, h, wide, same && shown_last);
    /* keeping time with a 120 Hz (or faster) screen: the picture again, a VBlank every vsync_k refreshes */
    for (int i = 1; i < vsync_k && shown && !keep && !turbo(); i++) present(w, h, wide, true);
    if (vsync_k) {      /* the rate the screen's refresh keeps (the sound follows it): mean interval of the pictures */
        static uint64_t last;
        static double ms = 1000.0 / 59.2898;
        uint64_t f = SDL_GetPerformanceFrequency(), t = SDL_GetPerformanceCounter();
        double dt = last ? (double)(t - last) * 1000.0 / (double)f : 0;
        if (dt > 0 && dt < 3 * ms) { ms += (dt - ms) * 0.01; frame_hz = 1000.0 / ms; }
        last = shown && !keep && !turbo() ? t : 0;
    }
    if (shown && win2) present2(wide);
    shown_last = shown;
    if (overlay_pauses()) overlay_pause(w ? w : px_w, h ? h : px_h, wide);
    if (g_cfg.max_frames && frame >= (uint64_t)g_cfg.max_frames) g_quit = 1;
}
