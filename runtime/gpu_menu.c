/* The start-up settings menu.
 *
 * Every start (unless display.ini's menu = 0 or SSBU_MENU=0), before the shaders' screen
 * (gpu_precompile.c) and the game: Mode, Resolution scale, Upscaling (and Sharpness with FSR), VSync, Window
 * and Renderer, as display.ini has them, then Play. Up/down picks a row, left/right changes it, Enter / the
 * controller's south button selects; only Start (OPTIONS, +) or F5 plays - "Apply and Play" when a page's
 * settings changed -, and Esc / east goes back from a question or a sub-page, nothing at a page's top;
 * a click picks a row, its value's left or right half steps it, a click on Play plays. Select+Start (or
 * Esc) held for a second before the game starts comes back to the menu (menu_restart_menu). Untouched for 10 s, it starts as
 * display.ini was. Play writes what changed into display.ini (display_save: the user's comments
 * and other keys kept) and applies it to this start (display_apply). A setting an environment
 * variable fixes is shown, not changeable, and not written. The renderer is already drawing the
 * menu: another one chosen starts the program again (the menu not shown then), on it.
 *
 * Tab (a controller's shoulder buttons, or a click on the title) shows the other pages: Network
 * (net_menu.c): how this start goes online - as the launcher chose, hosting a room or joining one -
 * saved in netplay.ini and set up before the game's network starts (F8 twice in the game starts
 * the program again on that page, menu_restart_network); Controls (pad_menu.c); and Mods
 * (mod_menu.c): the mods in mods/, to enable, disable, delete, move to another color or open the
 * folder of - read again whenever the folder changes.
 *
 * The window's thread (linux/window.c) feeds menu_input; this thread draws with gfx_menu. */
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <windows.h>

#include "gpu_backend.h"
#include "gpu_menu.h"
#include "gpu_overlay_quads.h"
#include "gpu_scale.h"
#include "gpu_menu_pics.h"
#include "mod_arc.h"
#include "mod_cache.h"
#include "mod_fetch.h"
#include "mod_menu.h"
#include "mod_profile.h"
#include "mod_room.h"
#include "mod_sync.h"
#include "net.h"
#include "net_discover.h"
#include "net_menu.h"
#include "pad_menu.h"
#include "mod_recovery.h"

#define WAIT_S 10.0

volatile int menu_active, menu_typing;

/* ---- the model ------------------------------------------------------------------------------ */
static const Pacing VSYNC_ORDER[] = {PACING_VSYNC, PACING_CLOCK, PACING_VRR};
static const int SCALES[] = {50, 75, 100, 150, 200};
static const unsigned ROW_LOCK[ROWS] = {LOCK_MODE, LOCK_SCALE, LOCK_UPSCALE, LOCK_UPSCALE, LOCK_PACING, LOCK_WINDOW, LOCK_RENDERER, 0};
static const char *const ROW_VAR[ROWS] = {"SSBU_MODE", "SSBU_SCALE", "SSBU_UPSCALE", "SSBU_UPSCALE", "SSBU_PACING", "SSBU_WINDOW", "SSBU_RENDERER", ""};

void menu_init(Menu *m, const DisplaySettings *now, unsigned locked, double now_s) {
    memset(m, 0, sizeof *m);
    m->s = m->initial = *now;
    m->locked = locked;
    m->row = ROW_PLAY;   /* (Enter right away plays) */
    m->state = MENU_OPEN;
    m->deadline = now_s + WAIT_S;
}

int menu_visible(const Menu *m, int row) { return row != ROW_SHARPNESS || m->s.upscale == UPSCALE_FSR; }

const char *menu_label(int row) {
    static const char *const L[ROWS] = {"Mode", "Resolution scale", "Upscaling", "Sharpness", "VSync", "Window", "Renderer", "Play"};
    return row >= 0 && row < ROWS ? L[row] : "";
}

void menu_value(const Menu *m, int row, char *out, unsigned n) {
    const char *v = "";
    char num[32];
    switch (row) {
    case ROW_MODE: v = m->s.operation == OP_HANDHELD ? "Handheld (720p)" : "Docked (1080p)"; break;
    case ROW_SCALE: {   /* the percentage, and what it draws in the chosen mode */
        unsigned w = m->s.operation == OP_HANDHELD ? 1280 : 1920, h = m->s.operation == OP_HANDHELD ? 720 : 1080;
        float f = m->s.scale / 100.0f;
        snprintf(num, sizeof num, "%d%% (%u x %u)", m->s.scale, scaled_size(w, f), scaled_size(h, f));
        v = num;
        break;
    }
    case ROW_UPSCALE: v = m->s.upscale == UPSCALE_FSR ? "FSR" : "Linear"; break;
    case ROW_SHARPNESS: snprintf(num, sizeof num, "%.1f", m->s.sharpness); v = num; break;
    case ROW_VSYNC:
        v = m->s.pacing == PACING_VSYNC ? "On" : m->s.pacing == PACING_VRR ? "VRR" : m->s.pacing == PACING_DISPLAY ? "Display" : "Off";
        break;
    case ROW_WINDOW:
        v = m->s.window == DISPLAY_WINDOWED ? "Windowed" : m->s.window == DISPLAY_MAXIMIZED ? "Windowed (Maximized)"
          : m->s.window == DISPLAY_BORDERLESS ? "Borderless" : "Fullscreen";
        break;
    case ROW_RENDERER: v = m->s.renderer == RENDERER_VULKAN ? "Vulkan (experimental)" : "DXVK"; break;
    }
    if (row != ROW_PLAY && (m->locked & ROW_LOCK[row])) snprintf(out, n, "%s (set by %s)", v, ROW_VAR[row]);
    else snprintf(out, n, "%s", v);
}

static void step(Menu *m, int dir) {
    if (m->row == ROW_PLAY || (m->locked & ROW_LOCK[m->row])) return;
    switch (m->row) {
    case ROW_MODE: m->s.operation = m->s.operation == OP_HANDHELD ? OP_DOCKED : OP_HANDHELD; break;
    case ROW_UPSCALE: m->s.upscale = m->s.upscale == UPSCALE_FSR ? UPSCALE_LINEAR : UPSCALE_FSR; break;
    case ROW_SHARPNESS: {
        int tenths = (int)(m->s.sharpness * 10 + 0.5f) + dir;
        m->s.sharpness = (tenths < 0 ? 0 : tenths > 20 ? 20 : tenths) / 10.0f;
        break;
    }
    case ROW_VSYNC: {
        int i = 0, n = (int)(sizeof VSYNC_ORDER / sizeof VSYNC_ORDER[0]);
        while (i < n && VSYNC_ORDER[i] != m->s.pacing) i++;
        if (i == n) i = 1;   /* (display paces as clock does: stepped from Off) */
        m->s.pacing = VSYNC_ORDER[((i + dir) % n + n) % n];
        break;
    }
    case ROW_WINDOW: {   /* Windowed, Windowed (Maximized), Fullscreen (display.ini's borderless: as Fullscreen) */
        static const int ORDER[] = {DISPLAY_WINDOWED, DISPLAY_MAXIMIZED, DISPLAY_FULLSCREEN};
        int at = m->s.window == DISPLAY_WINDOWED ? 0 : m->s.window == DISPLAY_MAXIMIZED ? 1 : 2;
        m->s.window = ORDER[(at + dir + 3) % 3];
        break;
    }
    case ROW_RENDERER: m->s.renderer = m->s.renderer == RENDERER_VULKAN ? RENDERER_DXVK : RENDERER_VULKAN; break;
    case ROW_SCALE: {
        int i = 0, n = (int)(sizeof SCALES / sizeof SCALES[0]);
        while (i < n && SCALES[i] != m->s.scale) i++;
        if (i == n) i = 2;   /* (100) */
        i += dir;
        m->s.scale = SCALES[i < 0 ? 0 : i >= n ? n - 1 : i];   /* (no wrapping: 50 to 200) */
        break;
    }
    }
}

int menu_recommends_fsr(const Menu *m) { return m->s.scale < 100 && m->s.upscale != UPSCALE_FSR; }

static void move(Menu *m, int dir) {
    do m->row = (m->row + dir + ROWS) % ROWS; while (!menu_visible(m, m->row));
}

void menu_event(Menu *m, int event, double now_s) {
    (void)now_s;
    if (m->state != MENU_OPEN) return;
    m->touched = 1;
    switch (event) {
    case MENU_UP: move(m, -1); break;
    case MENU_DOWN: move(m, 1); break;
    case MENU_LEFT: step(m, -1); break;
    case MENU_RIGHT: step(m, 1); break;
    case MENU_ACCEPT: if (m->row == ROW_PLAY) m->hint_until = now_s + 2; else move(m, 1); break;   /* (Start plays, not accept) */
    case MENU_START: m->state = MENU_PLAY; break;
    case MENU_BACK: break;   /* (back goes back from something; here, at the top, there is nothing to go back from) */
    }
}

int menu_changed(const Menu *m) {
    const DisplaySettings *a = &m->s, *b = &m->initial;
    float d = a->sharpness - b->sharpness;
    return a->window != b->window || a->operation != b->operation || a->upscale != b->upscale || a->pacing != b->pacing ||
           a->scale != b->scale || a->renderer != b->renderer || d > 0.05f || d < -0.05f;
}

void menu_play_label(int device, int changed, char *out, unsigned n) {
    const char *key = device == MENU_PAD_XBOX ? "^XM" : device == MENU_PAD_PS ? "^PM" : device == MENU_PAD_NINTENDO ? "^NM" : "F5";
    snprintf(out, n, "%s\t%s", key, changed ? "Apply and Play" : "Play");
}

void menu_click(Menu *m, const MenuRect rects[ROWS], float value_x, float x, float y, double now_s) {
    for (int row = 0; row < ROWS; row++) {
        const MenuRect *r = &rects[row];
        if (!menu_visible(m, row) || r->w <= 0 || x < r->x || x >= r->x + r->w || y < r->y || y >= r->y + r->h) continue;
        m->touched = 1;
        m->row = row;
        if (row == ROW_PLAY) menu_event(m, MENU_START, now_s);   /* (the mouse has no Start: a click on Play plays) */
        else if (x >= value_x) menu_event(m, x < value_x + (r->x + r->w - value_x) / 2 ? MENU_LEFT : MENU_RIGHT, now_s);
        return;
    }
}

void menu_tick(Menu *m, double now_s) {
    if (m->state == MENU_OPEN && !m->touched && now_s >= m->deadline) m->state = MENU_KEEP;
}

/* ---- the window's input --------------------------------------------------------------------- */
typedef struct Input { int event, x, y; } Input;
static Input queue[64];
static LONG head, tail;   /* (writers: the window's thread and, in the game, hle_pad.c's; one reader) */
static SRWLOCK queue_lock = SRWLOCK_INIT;
volatile int menu_device;
char menu_pad_name[96];
volatile int menu_axes[4], menu_listening, menu_sticks_still, menu_stick_free, menu_pad_kind_seen = MENU_PAD_XBOX;
volatile int menu_snapback[2], menu_axes_game[4], menu_snap_count[2];
volatile unsigned long long menu_controls;
volatile int menu_triggers[2];

void menu_input(int event, int x, int y) {
    AcquireSRWLockExclusive(&queue_lock);
    if (head - tail < 64) queue[head++ & 63] = (Input){event, x, y};
    ReleaseSRWLockExclusive(&queue_lock);
}

static int next_input(Input *in) {   /* the oldest input not taken yet: 0 when there is none */
    AcquireSRWLockExclusive(&queue_lock);
    int got = tail != head;
    if (got) *in = queue[tail++ & 63];
    ReleaseSRWLockExclusive(&queue_lock);
    return got;
}

static void drop_inputs(void) {
    AcquireSRWLockExclusive(&queue_lock);
    tail = head;
    ReleaseSRWLockExclusive(&queue_lock);
}

/* The key or button that plays: a pad's Start ("^" kind 'M', overlay_quads' pad_button), or F5 */
static const char *start_key(void) {
    switch (menu_device) {
    case MENU_PAD_XBOX: return "^XM";
    case MENU_PAD_PS: return "^PM";
    case MENU_PAD_NINTENDO: return "^NM";
    default: return "F5";
    }
}

static const char *start_name(void) {   /* (what the pad calls its Start) */
    return menu_device == MENU_PAD_PS ? "OPTIONS" : menu_device == MENU_PAD_NINTENDO ? "+" : "Menu";
}

/* The keys or buttons the hints name: what selects (or applies), what goes back, what changes pages */
static void device_keys(const char **accept, const char **back, const char **pages) {
    switch (menu_device) {
    /* (a pad's buttons drawn: "^" its kind and the button's place, south or east - overlay_quads' pad_button;
     * pages: the two shoulders, '|' between) */
    case MENU_PAD_XBOX: *accept = "^XS"; *back = "^XE"; *pages = "LB|RB"; return;
    case MENU_PAD_PS: *accept = "^PS"; *back = "^PE"; *pages = "L1|R1"; return;
    case MENU_PAD_NINTENDO: *accept = "^NS"; *back = "^NE"; *pages = "L|R"; return;   /* (positional: the south button is B) */
    default: *accept = "Enter"; *back = "Esc"; *pages = "Q|E"; return;   /* (Q and E, or Tab and Shift+Tab) */
    }
}

/* The Mods page's other keys: delete, move, open the folder, share in rooms */
static void mod_keys(const char **del, const char **mv, const char **folder, const char **share) {
    switch (menu_device) {
    case MENU_PAD_XBOX: *del = "^XW"; *mv = "RT"; *folder = "^XN"; *share = "LT"; return;
    case MENU_PAD_PS: *del = "^PW"; *mv = "R2"; *folder = "^PN"; *share = "L2"; return;
    case MENU_PAD_NINTENDO: *del = "^NW"; *mv = "ZR"; *folder = "^NN"; *share = "ZL"; return;
    default: *del = "Del"; *mv = "M"; *folder = "F"; *share = "S"; return;
    }
}

static const char *name_key(void) {   /* the Mods page's name of a color (MENU_NAME): a pad's right stick pressed, R */
    switch (menu_device) {
    case MENU_PAD_PS: return "R3";
    case MENU_PAD_XBOX: case MENU_PAD_NINTENDO: return "RS";
    default: return "R";
    }
}

static const char *review_key(void) {   /* the Mods page's check (MENU_REVIEW): a pad's Select button, N */
    switch (menu_device) {
    case MENU_PAD_XBOX: return "View";
    case MENU_PAD_PS: return "Create";
    case MENU_PAD_NINTENDO: return "-";
    default: return "N";
    }
}

/* ---- starting again ------------------------------------------------------------------------ */
volatile int menu_prestart, menu_back, menu_back_hold;

#ifndef _WIN32
/* The program again, with the same arguments: for another renderer (chosen at its first frame, the
 * menu's; display.ini names the new one now) without the menu, or on the Network page with it (F8 in
 * the game). The environment goes along: the network the menu set up, the launcher's kept aside.
 * Returns only if it cannot. */
enum { AGAIN_RENDERER, AGAIN_NETWORK_PAGE, AGAIN_NETWORK, AGAIN_MENU, AGAIN_ROOM_MODS };
static void start_again(int network) {
    static char args[65536];
    char *argv[256];
    FILE *f = fopen("/proc/self/cmdline", "rb");
    size_t n = f ? fread(args, 1, sizeof args - 1, f) : 0;
    if (f) fclose(f);
    int argc = 0;
    for (size_t at = 0; at < n && argc < 255; at += strlen(args + at) + 1) argv[argc++] = args + at;
    argv[argc] = NULL;
    if (!argc) return;
    if (network == AGAIN_NETWORK_PAGE) {
        setenv("SSBU_MENU", "1", 1);
        setenv("SSBU_MENU_PAGE", "network", 1);
    } else if (network == AGAIN_MENU) {   /* (before the game: back to the menu, no countdown) */
        setenv("SSBU_MENU", "1", 1);
        setenv("SSBU_MENU_WAIT", "0", 1);
    } else setenv("SSBU_MENU", "0", 1);
    int in_game = network == AGAIN_MENU && !menu_prestart;   /* (L + R + Select + Start in the game, hle_pad.c) */
    net_discover_stop();
    net_stop();   /* (peers/relay told, sockets and router port closed: exit's work, which execv skips) */
    fprintf(stderr, network == AGAIN_NETWORK_PAGE ? "[menu] F8: starting again on the Network page\n"
                    : network == AGAIN_ROOM_MODS ? "[mods] starting again directly into the room with its mods\n"
                    : in_game ? "[menu] back to the menu from the game: starting again\n"
                    : network == AGAIN_MENU ? "[menu] back to the menu before the game: starting again\n"
                    : network ? "[menu] the network changed to or from LAN mode: starting again\n" : "[menu] another renderer: starting again on it\n");
    mod_recovery_close();   /* (starting again is not a failure) */
    fflush(NULL);
    execv("/proc/self/exe", argv);
    fprintf(stderr, "[menu] cannot start again: %s\n", network == AGAIN_MENU ? "starting the game"
                    : network ? "change the network at the next start" : "the renderer changes at the next start");
}
#endif

void menu_restart_network(void) {
#ifndef _WIN32
    start_again(AGAIN_NETWORK_PAGE);
#endif
}

void menu_restart_menu(void) {
#ifndef _WIN32
    start_again(AGAIN_MENU);
#endif
}

/* SSBU_MENU_INPUT="<seconds>:<key>,...": the menu's keys pressed at those times since it opened, for
 * tests without hands - up down left right accept back start tab tabprev delete folder move, or a letter
 * typed ("char:f"). Returns the next one due (its event and character), 0 when none is. */
static int scripted_input(double since, int *event, int *ch) {
    static const char *at;
    static int started;
    if (!started) { started = 1; at = getenv("SSBU_MENU_INPUT"); }
    if (!at || !*at) return 0;
    double when = atof(at);
    if (since < when) return 0;
    const char *colon = strchr(at, ':'), *end = strchr(at, ',');
    if (!colon || (end && colon > end)) { at = end ? end + 1 : ""; return 0; }
    char key[16];
    size_t len = (size_t)((end ? end : colon + strlen(colon)) - colon - 1);
    snprintf(key, sizeof key, "%.*s", (int)(len < sizeof key ? len : sizeof key - 1), colon + 1);
    at = end ? end + 1 : "";
    static const struct { const char *name; int event; } K[] = {
        {"up", MENU_UP}, {"down", MENU_DOWN}, {"left", MENU_LEFT}, {"right", MENU_RIGHT}, {"accept", MENU_ACCEPT}, {"back", MENU_BACK}, {"start", MENU_START},
        {"tab", MENU_TAB}, {"tabprev", MENU_TAB_PREV}, {"delete", MENU_DELETE}, {"folder", MENU_FOLDER}, {"move", MENU_MOVE}, {"share", MENU_SHARE}, {"name", MENU_NAME}};
    *ch = 0;
    if (!strncmp(key, "char", 4) && key[4]) { *event = MENU_CHAR; *ch = key[5]; return 1; }
    for (size_t i = 0; i < sizeof K / sizeof K[0]; i++)
        if (!strcmp(K[i].name, key)) { *event = K[i].event; return 1; }
    return 0;
}

/* ---- the screen ----------------------------------------------------------------------------- */
static double seconds(void) { return GetTickCount64() / 1000.0; }

#ifndef _WIN32
/* A click on the Network page: a row picked, its value's halves stepping it (as menu_click does);
 * Join's list: a room's button joins it, the heading's button and Refresh look again, the pages' halves turn them */
static int net_click(NetMenu *nm, const MenuRect rects[NROWS], float value_x, float x, float y) {
    for (int row = 0; row < NROWS; row++) {
        const MenuRect *r = &rects[row];
        if (!net_menu_visible(nm, row) || r->w <= 0 || x < r->x || x >= r->x + r->w || y < r->y || y >= r->y + r->h) continue;
        if (row == NROW_LAN) return x >= r->x + r->w - MENU_ICON_BUTTON ? NET_EV_REFRESH : NET_EV_NONE;
        if (!net_menu_selectable(nm, row)) return NET_EV_NONE;
        nm->row = row;
        if (row == NROW_PLAY) return net_menu_event(nm, MENU_ACCEPT, 0);
        if (row >= NROW_LIST && row <= NROW_LIST_END) return x >= r->x + r->w - MENU_JOIN_BUTTON ? net_menu_event(nm, MENU_ACCEPT, 0) : NET_EV_NONE;
        if (row == NROW_PAGER && x < value_x) return NET_EV_REFRESH;
        if (x >= value_x) return net_menu_event(nm, x < value_x + (r->x + r->w - value_x) / 2 ? MENU_LEFT : MENU_RIGHT, 0);
        return NET_EV_NONE;
    }
    return NET_EV_NONE;
}

/* A click on the tabs, just above the first row (where overlay_build_menu drew them last): the page
 * clicked, 1 + its number; else 0 */
static int title_click(const MenuRect *rects, int n, float x, float y) {
    float x0, w;
    int count;
    overlay_menu_tabs(&x0, &w, &count);
    for (int i = 0; i < n; i++)
        if (rects[i].w > 0) {
            if (!count || w <= 0 || y >= rects[i].y || y < rects[i].y - 64 || x < x0 || x >= x0 + w * count) return 0;
            return 1 + (int)((x - x0) / w);
        }
    return 0;
}

/* A click on the Controls page: a row picked, its value's halves stepping it; a button row's value
 * clicked again (selected already) waits for a control pressed */
static int pad_click(PadMenu *pm, const MenuRect rects[CROWS], float value_x, float x, float y) {
    for (int row = 0; row < CROWS; row++) {
        const MenuRect *r = &rects[row];
        if (!pad_menu_visible(pm, row) || r->w <= 0 || x < r->x || x >= r->x + r->w || y < r->y || y >= r->y + r->h) continue;
        if (!pad_menu_selectable(pm, row)) return PAD_EV_NONE;
        int again = pm->row == row;
        pm->row = row;
        if (row == CROW_PLAY || row == CROW_RESET || row == CROW_DEADZONE || row == CROW_DZ_TEST || row == CROW_DZ_BACK ||
            (again && pad_menu_row_button(row) >= 0 && x < value_x))
            return pad_menu_event(pm, MENU_ACCEPT, 0);
        if (x >= value_x) return pad_menu_event(pm, x < value_x + (r->x + r->w - value_x) / 2 ? MENU_LEFT : MENU_RIGHT, 0);
        return PAD_EV_NONE;
    }
    return PAD_EV_NONE;
}

/* What "Apply and Play" looks at besides the Display page: the Network page's settings, and the mods
 * (which are enabled, where they are moved to, which are there) - a fingerprint to compare */
static int net_changed(const NetMenu *nm) {
    const NetSettings *a = &nm->s, *b = &nm->initial;
    return a->mode != b->mode || strcmp(a->name, b->name) || strcmp(a->room, b->room) || strcmp(a->port, b->port) ||
           (a->mode == NET_MODE_JOIN && strcmp(a->host, b->host)) || (a->mode == NET_MODE_HOST && strcmp(a->host_profile, b->host_profile));
}

static unsigned long long mods_print(const ModList *l) {
    unsigned long long h = 1469598103934665603ull;   /* (FNV-1a) */
#define MIX(byte) (h = (h ^ (unsigned char)(byte)) * 1099511628211ull)
    for (int i = 0; i < l->n; i++) {
        const ModInfo *x = &l->mods[i];
        for (const char *p = x->key; *p; p++) MIX(*p);
        MIX(0);
        MIX(x->enabled);
        for (int c = 0; c < MOD_COLORS; c++) MIX(x->to[c]);
    }
#undef MIX
    return h;
}

static int pad_kind_of(int device) { return device == MENU_PAD_PS ? PK_PS : device == MENU_PAD_NINTENDO ? PK_NINTENDO : PK_XBOX; }

static void net_refresh(NetMenu *nm) {
    NetProbe p;
    net_discover_probe(&p);
    net_menu_set_self(nm, &p);   /* (this PC's addresses: never offered to join) */
    NetChoice found[NET_CHOICES];
    int join = nm->s.mode == NET_MODE_JOIN;
    int n = join ? net_discover_found(found, NET_CHOICES) : 0;
    net_menu_set_found(nm, found, n);
    if (join) {   /* the address asked directly; Join's own choice while it is not typed or picked */
        int self = net_menu_is_self(nm, nm->s.host);
        net_menu_auto_host(nm, net_discover_watch(self ? "" : nm->s.host));
        if (!net_menu_is_self(nm, nm->s.host)) net_discover_watch(nm->s.host);   /* (the address it chose now) */
    } else net_discover_watch("");
    if (nm->s.mode == NET_MODE_HOST) net_discover_check_router(nm->s.port[0] ? nm->s.port : "39420");
    net_menu_describe(nm, &p);
}
#endif

#ifndef _WIN32
/* ---- a private room's mods (mod_room.h), after Start with Join: the room's relay joined, its host
 * asked, the dialog when there is something to agree to, the download with its bar - before the game,
 * in this same start. Back cancels the download; Select+Start (or Esc) held, the menu; Menu in the
 * dialog, the Network page (both start the program again: the room left). */
static void room_phase(void) {
    if (!net_configured()) return;
    menu_active = 1;
    menu_prestart = 1;   /* (Select+Start held: window.c's) */
    menu_back = 0;
    drop_inputs();
    double t0 = seconds();
    int begun = 0, again = -1;
    MenuRect rects[1];
    float value_x;
    memset(rects, 0, sizeof rects);
    for (;;) {
        if (!begun && net_local_ip()) { net_room_mods_handled(); mod_room_begin(0, 0); begun = 1; }   /* (joined: the room's broadcast reaches its host) */
        if (!begun && seconds() - t0 > 6) { fprintf(stderr, "[mods] the room did not answer in time: its mods not asked for\n"); break; }
        if (begun) mod_room_tick();
        int r = RM_EV_NONE;
        Input in;
        while (r == RM_EV_NONE && next_input(&in)) {
            if (in.event == MENU_CLICK) {
                float rr[16];
                overlay_menu_room_rects(rr);
                for (int b = 0; b < 4; b++)
                    if (rr[b * 4 + 2] > 0 && in.x >= rr[b * 4] && in.x < rr[b * 4] + rr[b * 4 + 2] && in.y >= rr[b * 4 + 1] && in.y < rr[b * 4 + 1] + rr[b * 4 + 3])
                        r = mod_room_click(b == 3 ? -1 : b);
            } else if (begun) r = mod_room_event(in.event);
            else if (in.event == MENU_BACK) r = RM_EV_MENU;
        }
        if (menu_back) { again = AGAIN_MENU; break; }
        if (r == RM_EV_MENU) { again = AGAIN_NETWORK_PAGE; break; }
        if (r == RM_EV_PLAY || (begun && mod_room_stage() == RM_READY)) break;
        RoomView v;
        mod_room_view(&v);
        if (!begun || !v.show) {
            memset(&v, 0, sizeof v);
            v.show = 1;
            v.progress = -1;
            snprintf(v.title, sizeof v.title, "Joining the room...");
            snprintf(v.lines[0], sizeof v.lines[0], "iAsking the host which mods it plays with");
            v.nlines = 1;
        }
        overlay_menu_room(&v);
        const char *accept, *back, *pages;
        device_keys(&accept, &back, &pages);
        char footer[200];
        if (mod_room_stage() == RM_FETCHING) snprintf(footer, sizeof footer, "%s=cancel\t%s=back to the menu", back, menu_device == MENU_KEYS ? "Esc held" : "Select+Start held");
        else if (mod_room_stage() == RM_DIALOG) snprintf(footer, sizeof footer, "%s=choose\t%s=play without them", accept, back);
        else snprintf(footer, sizeof footer, "%s=back to the menu", menu_device == MENU_KEYS ? "Esc held" : "Select+Start held");
        static const char *const label[1] = {""}, *const value[1] = {""};
        static const int shown[1] = {0};
        if (!gfx_menu("Network", 1, label, value, shown, -1, -1, footer, (float *)rects, &value_x)) Sleep(30);
        overlay_menu_room(NULL);
        Sleep(16);
    }
    if (again >= 0) mod_fetch_cancel();
    menu_prestart = 0;   /* (start_again: the room left, as from the game) */
    menu_active = 0;
    menu_back = 0;
    if (again >= 0) start_again(again);
    const char *note = mod_room_note();
    if (*note) fprintf(stderr, "[mods] %s\n", note + (note[0] == '!'));
}
#endif

volatile int menu_safe_held;

#ifndef _WIN32
/* The recovery's "start without mods": this start alone (the environment does not outlive it, but for
 * the menu's own restarts of the same start) */
static void start_without_mods(void) {
    setenv("SSBU_MODS", "0", 1);
    mod_recovery_mods_off = 1;
    fprintf(stderr, "[mods] this start goes without mods (the recovery's choice); they stay enabled\n");
}

/* ---- the profile a room is hosted with (host-mod-profiles) ---- */
/* The Network page's Room mods choices: the profiles (mod_profiles), then No mods - summed later, the chosen one */
static void net_profiles(NetMenu *nm, const char *own) {
    static ModProfile v[PROFILES_MAX];
    static NetProfile out[NET_PROFILES];
    int n = mod_profiles(own, v, PROFILES_MAX), k = 0;
    for (int i = 0; i < n && k < NET_PROFILES - 1; i++, k++) {
        memset(&out[k], 0, sizeof out[k]);
        mod_ascii(v[i].name, out[k].name, sizeof out[k].name);
        if (v[i].kind == PROF_HOST) snprintf(out[k].name + strlen(out[k].name), sizeof out[k].name - strlen(out[k].name), " (host)");
        mod_profile_spec(&v[i], out[k].spec, sizeof out[k].spec);
    }
    memset(&out[k], 0, sizeof out[k]);
    ModProfile none = {.kind = PROF_NONE};
    snprintf(out[k].name, sizeof out[k].name, "No mods");
    snprintf(out[k].spec, sizeof out[k].spec, "none");
    mod_profile_summary(&none, out[k].sub, sizeof out[k].sub);
    out[k++].summed = 1;
    net_menu_set_profiles(nm, out, k);
}

/* The chosen one's line (its mods counted: a scan of its folder), once */
static void net_profile_sum(NetMenu *nm, const char *own) {
    if (!nm->nprofs || nm->profs[nm->prof].summed) return;
    NetProfile *np = &nm->profs[nm->prof];
    ModProfile p;
    mod_profile_resolve(own, np->spec, &p);
    mod_profile_sum(own, &p);
    mod_profile_summary(&p, np->sub, sizeof np->sub);
    mod_profile_warning(&p, (long long)time(NULL), np->warn, sizeof np->warn);
    np->summed = 1;
}

/* SSBU_HOST_PROFILE for hle_fs.c and net_relay.c: hosting with a profile other than My mods, its folder (none:
 * "none"); else unset. A profile gone: My mods, said */
static void host_profile_env(const NetSettings *s) {
    const char *spec = s->host_profile;
    if (s->mode != NET_MODE_HOST || !spec[0] || !strcmp(spec, "own")) { unsetenv("SSBU_HOST_PROFILE"); return; }
    if (!strcmp(spec, "none")) { setenv("SSBU_HOST_PROFILE", "none", 1); fprintf(stderr, "[mods] hosting with no mods\n"); return; }
    char own[512];
    static ModProfile p;
    if (!mod_profile_resolve(mod_root(own, sizeof own), spec, &p) || p.kind == PROF_OWN) {
        fprintf(stderr, "[mods] host profile %s not found; hosting with your own mods\n", spec);
        unsetenv("SSBU_HOST_PROFILE");
        return;
    }
    setenv("SSBU_HOST_PROFILE", p.root, 1);
    fprintf(stderr, "[mods] hosting with the profile %s (%s)\n", p.name, p.root);
}

/* A mod enabled in mods/ (a folder not starting with '.'): the safe mode's keys looked for */
static int mods_enabled_any(void) {
    char root[512];
    DIR *d = opendir(mod_root(root, sizeof root));
    int any = 0;
    for (struct dirent *e; d && !any && (e = readdir(d));) any = e->d_name[0] != '.';
    if (d) closedir(d);
    return any;
}

/* The Mods grid's tile at (x, y), as the last frame drew it: -1 none */
static int grid_tile(float x, float y) {
    float r[ROSTER_TILES * 4];
    int cols, n = overlay_menu_grid(r, ROSTER_TILES, &cols);
    for (int t = 0; t < n; t++)
        if (r[t * 4 + 2] > 0 && x >= r[t * 4] && x < r[t * 4] + r[t * 4 + 2] && y >= r[t * 4 + 1] && y < r[t * 4 + 1] + r[t * 4 + 3]) return t;
    return -1;
}
#endif

void menu_run(void) {
#ifdef _WIN32
    return;   /* (no start-up phase on Windows: display.ini is edited there) */
#else
    net_launch_snapshot();   /* (what the launcher asked for, kept for "As launched") */
    NetSettings ns;
    net_settings_load(&ns);
    const char *page_env = getenv("SSBU_MENU_PAGE");
    enum { P_DISPLAY, P_NETWORK, P_CONTROLS, P_MODS, PAGES };
    int page = page_env && !strcmp(page_env, "network") ? P_NETWORK : page_env && !strcmp(page_env, "mods") ? P_MODS : P_DISPLAY;
    unsetenv("SSBU_MENU_PAGE");
    /* the recovery (mod_recovery.h): after a failed session with mods, or with Shift / L+R held (the safe
     * mode), the menu opens on the Mods page with its question - display.ini's menu = 0 or not */
    Recovery *rec = mod_recovery_state();
    int safe = 0;
    if (!display_menu_enabled() && !rec->failed && mods_enabled_any()) {   /* (a moment to see the keys held) */
        menu_active = 1;
        for (int t = 0; t < 40 && !menu_safe_held; t++) Sleep(10);
        menu_active = 0;
        safe = menu_safe_held;
    }
    {   /* a room's mods (mod_room.h): chosen again each start - but Restart and rejoin keeps its own */
        const char *keep = getenv("SSBU_ROOM_MODS_KEEP");
        int kept = keep && !strcmp(keep, "1");
        if (!kept) unsetenv("SSBU_ROOM_MODS");
        unsetenv("SSBU_ROOM_MODS_KEEP");
        RoomPrefs rp;
        memset(&rp, 0, sizeof rp);
        rp.room_mods = ns.room_mods;
        rp.mode = ns.room_mods_mode == ROOM_MODE_OVERLAY ? ROOM_OVERLAY : ROOM_MIRROR;
        uint64_t cid;
        int cmode;
        if (kept && mod_room_chosen(&cid, &cmode)) rp.mode = cmode;   /* (keep the mode chosen in the dialog) */
        mod_root(rp.mods_root, sizeof rp.mods_root);
        mod_room_setup(&rp);
        mod_room_tidy();
        mod_profiles_tidy(rp.mods_root);   /* (a profile's copy cut short gone: host-mod-profiles) */
    }
    if (!display_menu_enabled() && !rec->failed && !safe) {
        net_settings_apply(&ns);
        host_profile_env(&ns);
        return;
    }
    if (rec->failed || safe) page = P_MODS;
    DisplaySettings now;
    unsigned locked;
    display_get_settings(&now, NULL, &locked);
    Menu m;
    menu_init(&m, &now, locked, seconds());
    NetMenu nm;
    net_menu_init(&nm, &ns);
    nm.no_play = 1;   /* (Play is the Display page's alone) */
    nm.row = NROW_MODE;
    net_launch_describe(nm.launched, sizeof nm.launched);
    if (page) { m.touched = 1; nm.row = NROW_MODE; }   /* (F8: here to change the network - no countdown) */
    {
        const char *wait = getenv("SSBU_MENU_WAIT");   /* (back to the menu from before the game: no countdown) */
        if (wait && !strcmp(wait, "0")) m.touched = 1;
        unsetenv("SSBU_MENU_WAIT");
    }
    PadSettings ps;
    pad_settings_load(&ps);
    PadMenu pm;
    pad_menu_init(&pm, &ps);
    pm.no_play = 1;
    {
        InputDisplaySettings ids;   /* (the input display's page: display.ini's) */
        display_input_get(&ids);
        pad_menu_set_display(&pm, &ids);
    }
    static ModList ml;   /* (big: not on the stack) */
    static ModMenu mm;
    char mods_root[512];
    mod_body_hook = mod_arc_game_body;   /* (a move only to colors of the same body: the game's data.arc says) */
    mod_game_file_hook = mod_arc_game_file;   /* (the normalizer's checks: the game's sound banks) */
    mod_scan(&ml, mod_root(mods_root, sizeof mods_root));
    mod_menu_init(&mm, &ml);
    snprintf(mm.host_profile, sizeof mm.host_profile, "%s", nm.s.host_profile);   /* (the bar's mark of the one hosted with) */
    net_profiles(&nm, mods_root);
    int profiles_seen = mm.profiles_changed;
    char rec_dir[1100];
    mod_recovery_dir(rec_dir, sizeof rec_dir);
    int rec_shown = rec->failed || safe;
    if (rec_shown) {
        m.touched = 1;   /* (no countdown) */
        rec->safe = safe;
        mod_menu_recovery(&mm, rec, rec_dir);
    }
    if (mod_menu_normalize(&mm)) {   /* (a mod with something to fix and nothing chosen: its question, on the Mods page, no countdown) */
        m.touched = 1;
        page = P_MODS;
    }
    unsigned long long mods_opened = mods_print(&ml);
    static MenuRect mrects[MENU_MAX_ROWS + 1];
    float mvalue_x = 0;
    time_t mods_seen = 0;   /* the folder's time when it was read */
    double mods_checked = 0;
    {
        struct stat st;
        if (!stat(mods_root, &st)) mods_seen = st.st_mtime;
    }
    int searching = 0;
    double refreshed = 0;
    MenuRect rects[ROWS], nrects[NROWS], prects[CROWS];
    float value_x = 0, nvalue_x = 0, pvalue_x = 0;
    memset(rects, 0, sizeof rects);
    memset(nrects, 0, sizeof nrects);
    memset(prects, 0, sizeof prects);
    drop_inputs();
    overlay_menu_pictures(menu_pic);   /* (the Mods page's portraits and icons, loaded aside) */
    menu_active = 1;
    double opened = seconds();
    while (m.state == MENU_OPEN) {
        for (int ev, ch; scripted_input(seconds() - opened, &ev, &ch);) menu_input(ev, ch, 0);
        Input in;
        while (next_input(&in)) {
            int ev = in.event;
            if (ev == MENU_HOVER) {   /* (the mouse moved: the Mods grid's tile under it - it touches nothing else) */
                if (page == P_MODS && mod_menu_grid(&mm) && !mm.dialog) {
                    int t = grid_tile((float)in.x, (float)in.y);
                    if (t >= 0) mod_menu_hover(&mm, t);
                }
                continue;
            }
            if (page == P_CONTROLS && pm.listening) {   /* (waiting for a control: that, or going back, only) */
                m.touched = 1;
                if (ev == MENU_PADKEY || ev == MENU_BACK || ev == MENU_ACCEPT || ev == MENU_CLICK) pad_menu_event(&pm, ev == MENU_CLICK ? MENU_BACK : ev, in.x);
                continue;
            }
            if (ev == MENU_PADKEY) continue;
            if (page == P_MODS && (mm.dialog || mm.moving) && ev != MENU_CLICK) {   /* (the question, or a move: theirs, Esc too) */
                m.touched = 1;
                if (mm.dialog == 7 && ev == MENU_ACCEPT && menu_device == MENU_KEYS) ev = MENU_START;   /* (Enter saves what is typed; A, the key chosen) */
                if (ev != MENU_TAB && ev != MENU_TAB_PREV && mod_menu_event(&mm, ev, in.x) == MOD_EV_NO_MODS) start_without_mods();
                continue;
            }
            if (page == P_MODS && mm.dialog == 7 && ev == MENU_CLICK) {   /* (the on-screen keyboard's keys) */
                float kr[4 * 48];
                int nk = overlay_menu_keyboard_rects(kr), hit = -1;
                for (int k = 0; k < nk && hit < 0; k++)
                    if (in.x >= kr[k * 4] && in.x < kr[k * 4] + kr[k * 4 + 2] && in.y >= kr[k * 4 + 1] && in.y < kr[k * 4 + 1] + kr[k * 4 + 3]) hit = k;
                if (hit >= 0) { m.touched = 1; mod_menu_click_key(&mm, hit); continue; }
            }
            if (page == P_MODS && mm.dialog && ev == MENU_CLICK) {
                m.touched = 1;
                float r[16];
                overlay_menu_dialog_rects(r);
                for (int b = 0; b < 4; b++)
                    if (r[b * 4 + 2] > 0 && in.x >= r[b * 4] && in.x < r[b * 4] + r[b * 4 + 2] && in.y >= r[b * 4 + 1] && in.y < r[b * 4 + 1] + r[b * 4 + 3]) {
                        if (mod_menu_click_dialog(&mm, b) == MOD_EV_NO_MODS) start_without_mods();
                        break;
                    }
                continue;
            }
            if ((ev == MENU_DELETE || ev == MENU_FOLDER || ev == MENU_MOVE || ev == MENU_SHARE || ev == MENU_REVIEW || ev == MENU_NAME) && page != P_MODS) continue;
            if (ev == MENU_CLICK) {
                int tab = page == P_DISPLAY ? title_click(rects, ROWS, (float)in.x, (float)in.y)
                        : page == P_NETWORK ? title_click(nrects, NROWS, (float)in.x, (float)in.y)
                        : page == P_MODS ? title_click(mrects, mod_menu_rows(&mm), (float)in.x, (float)in.y) : title_click(prects, CROWS, (float)in.x, (float)in.y);
                if (tab) { m.touched = 1; refreshed = 0; page = (tab - 1) % PAGES; continue; }
            }
            if (ev == MENU_START) { menu_event(&m, MENU_START, seconds()); break; }   /* (on any page; not in a question or a move: those took it above) */
            if (ev == MENU_TAB || ev == MENU_TAB_PREV) { page = (page + (ev == MENU_TAB ? 1 : PAGES - 1)) % PAGES; m.touched = 1; refreshed = 0; continue; }
            if (ev == MENU_BACK && page == P_CONTROLS && pad_menu_takes_back(&pm)) { m.touched = 1; pad_menu_event(&pm, MENU_BACK, 0); continue; }
            /* (at a page's top: nothing to go back from - it never plays; a Mods tile's page goes back to the grid) */
            if (ev == MENU_BACK && !(page == P_MODS && mm.level == 1)) { m.touched = 1; continue; }
            if (page == P_CONTROLS) {
                m.touched = 1;
                if (ev == MENU_CHAR || ev == MENU_ERASE) continue;
                int r = ev == MENU_CLICK ? pad_click(&pm, prects, pvalue_x, (float)in.x, (float)in.y) : pad_menu_event(&pm, ev, in.x);
                if (r == PAD_EV_PLAY) m.state = MENU_PLAY;
                continue;
            }
            if (page == P_MODS) {
                m.touched = 1;
                int r = MOD_EV_NONE;
                int t = ev == MENU_CLICK && mod_menu_grid(&mm) ? grid_tile((float)in.x, (float)in.y) : -1;
                int act = -1, color = -1, bar = -1;
                if (ev == MENU_CLICK && mod_menu_grid(&mm)) {   /* (the profile bar's arrows and buttons) */
                    float br[32];
                    int nb = overlay_menu_bar(br);
                    for (int k = 0; k < nb && bar < 0; k++)
                        if (in.x >= br[k * 4] && in.x < br[k * 4] + br[k * 4 + 2] && in.y >= br[k * 4 + 1] && in.y < br[k * 4 + 1] + br[k * 4 + 3]) bar = k;
                }
                if (ev == MENU_CLICK && !mod_menu_grid(&mm)) {   /* (the detail's actions, a page's colors) */
                    float ar[32], cr[32];
                    int na = overlay_menu_actions(ar), nc = overlay_menu_colors(cr);
                    for (int k = 0; k < na && act < 0; k++)
                        if (in.x >= ar[k * 4] && in.x < ar[k * 4] + ar[k * 4 + 2] && in.y >= ar[k * 4 + 1] && in.y < ar[k * 4 + 1] + ar[k * 4 + 3]) act = k;
                    for (int k = 0; k < nc && color < 0; k++)
                        if (in.x >= cr[k * 4] && in.x < cr[k * 4] + cr[k * 4 + 2] && in.y >= cr[k * 4 + 1] && in.y < cr[k * 4 + 1] + cr[k * 4 + 3]) color = k;
                }
                if (bar >= 0) r = mod_menu_click_bar(&mm, bar);
                else if (t >= 0) r = mod_menu_click_tile(&mm, t);
                else if (act >= 0) r = mod_menu_click_action(&mm, act);
                else if (color >= 0) r = mod_menu_click_color(&mm, color);
                else if (ev == MENU_CLICK) {
                    int rows = mod_menu_rows(&mm);
                    for (int row = 0; row < rows; row++) {
                        const MenuRect *rr = &mrects[row];
                        if (rr->w <= 0 || in.x < rr->x || in.x >= rr->x + rr->w || in.y < rr->y || in.y >= rr->y + rr->h) continue;
                        r = mod_menu_click_row(&mm, row, in.x >= rr->x + rr->w - 150);
                        break;
                    }
                } else if (ev != MENU_ERASE) r = mod_menu_event(&mm, ev, in.x);   /* (MOD_EV_BACK at the top: nothing) */
                if (r == MOD_EV_OPEN_FOLDER) {
                    snprintf(mm.note, sizeof mm.note, mod_open_folder(ml.root) ? "Opening the mods folder..." : "!Cannot open the mods folder");   /* (the profile shown's) */
                    fprintf(stderr, "[mods] open folder %s\n", ml.root);
                }
                continue;
            }
            if (page == P_DISPLAY) {
                if (ev == MENU_CLICK) menu_click(&m, rects, value_x, (float)in.x, (float)in.y, seconds());
                else if (ev != MENU_CHAR && ev != MENU_ERASE) menu_event(&m, ev, seconds());
                continue;
            }
            m.touched = 1;
            int mode = nm.s.mode;
            int r = ev == MENU_CLICK ? net_click(&nm, nrects, nvalue_x, (float)in.x, (float)in.y) : net_menu_event(&nm, ev, in.x);
            if (r == NET_EV_PLAY) m.state = MENU_PLAY;
            if (r == NET_EV_REFRESH) { net_discover_refresh(); refreshed = 0; }
            if (nm.s.mode != mode) refreshed = 0;
        }
        if (!rec_shown && menu_safe_held && seconds() - opened < 1.5) {   /* (Shift / L+R held as it opened: the safe mode) */
            rec_shown = 1;
            rec->safe = 1;
            page = P_MODS;
            m.touched = 1;
            mod_menu_recovery(&mm, rec, rec_dir);
            fprintf(stderr, "[mods] safe mode asked (Shift or L+R held)\n");
        }
        menu_tick(&m, seconds());
        /* Play from the Display page with Join and no address: the Network page first */
        if (m.state == MENU_PLAY && nm.s.mode == NET_MODE_JOIN && !nm.s.host[0]) {
            m.state = MENU_OPEN;
            page = P_NETWORK;
            nm.row = nm.nchoices ? NROW_LIST : NROW_HOST;
        }
        if (m.state != MENU_OPEN) break;
        /* (Join looks for rooms from the start, on either page: its address chosen before Play) */
        int network = page == P_NETWORK || nm.s.mode == NET_MODE_JOIN;
        if (network && !searching) { net_discover_start(); searching = 1; }
        if (network && seconds() - refreshed >= 0.5) { refreshed = seconds(); net_refresh(&nm); }
        menu_typing = (page == P_NETWORK && net_menu_text_row(&nm)) || (page == P_MODS && (mm.dialog == 5 || mm.dialog == 7));   /* (a profile's or a color's name typed) */
        if (!strcmp(ml.root, mods_root)) mod_gameplay_warning(&ml, nm.mods_warn, sizeof nm.mods_warn);   /* (the Network page: My mods' that can desync online play) */
        if (mm.profiles_changed != profiles_seen) {   /* (a profile made, renamed or deleted on the Mods page: the Room mods row's list again) */
            profiles_seen = mm.profiles_changed;
            snprintf(nm.s.host_profile, sizeof nm.s.host_profile, "%s", mm.host_profile);
            net_profiles(&nm, mods_root);
        }
        snprintf(mm.host_profile, sizeof mm.host_profile, "%s", nm.s.host_profile);
        if (page == P_NETWORK) net_profile_sum(&nm, mods_root);
        pm.kind = pad_kind_of(menu_device == MENU_KEYS ? menu_pad_kind_seen : menu_device);   /* (the pad drawn: the one used, or seen, last) */
        snprintf(pm.pad, sizeof pm.pad, "%s", menu_pad_name);
        for (int a = 0; a < 4; a++) pm.axes[a] = menu_axes[a], pm.game_axes[a] = menu_axes_game[a];
        menu_snapback[0] = pm.s.snapback_left, menu_snapback[1] = pm.s.snapback_right;
        static int counted[2];   /* (a bounce ignored: said for a second) */
        static double flashed[2];
        for (int side = 0; side < 2; side++) {
            if (menu_snap_count[side] != counted[side]) { counted[side] = menu_snap_count[side]; flashed[side] = seconds(); }
            pm.snap_flash[side] = flashed[side] > 0 && seconds() - flashed[side] < 1.0;
        }
        menu_listening = page == P_CONTROLS && pm.listening;
        menu_sticks_still = page == P_CONTROLS && (pm.dead_zones || pm.input_display);
        {   /* the Mods grid: the left stick moves its cursor (after the snapback fix, through the left dead zone) */
            static double stepped;
            double now = seconds(), dt = stepped > 0 ? now - stepped : 0;
            stepped = now;
            if (dt > 0.1) dt = 0.1;   /* (a slow frame: no jump) */
            menu_stick_free = page == P_MODS && mod_menu_grid(&mm) && !mm.dialog;
            float ax, ay;
            mod_menu_stick(menu_axes_game[0], menu_axes_game[1], pm.s.deadzone_left, &ax, &ay);
            if (menu_stick_free && (ax || ay)) { m.touched = 1; mod_menu_cursor(&mm, ax, ay, (float)dt); }
            if (page == P_MODS) mod_menu_tick(&mm, (float)dt);   /* (the colors row's transitions: each frame, before its rows) */
        }
        /* the footer, for overlay_build_menu: '\t' between hints, "key=what" a key's, '#' a countdown's fraction */
        char footer[320], tabs[80];
        const char *accept, *back, *pages;
        device_keys(&accept, &back, &pages);
        const char *start = start_key();
        int keys = menu_device == MENU_KEYS;
        int changed = menu_changed(&m) || net_changed(&nm) || memcmp(&pm.s, &pm.initial, sizeof pm.s) ||
                      memcmp(&pm.idisp, &pm.idisp_initial, sizeof pm.idisp) || mods_print(&ml) != mods_opened;
        char play[48];
        menu_play_label(menu_device, changed, play, sizeof play);
        double left = m.deadline - seconds();
        if (!m.touched) snprintf(footer, sizeof footer, "#%.3f\tStarting in %.0f s - press %s to change settings", left / WAIT_S, left + 0.5,
                                 keys ? "any key" : "a button");
        else if (page == P_CONTROLS && pm.listening) snprintf(footer, sizeof footer, "!Press a button on the pad\t%s=cancel", keys ? "Esc" : back);
        else if (page == P_CONTROLS && pm.testing)
            snprintf(footer, sizeof footer, "%s=dead zone\t%s=stop the test", keys ? "< >" : "D-pad", back);
        else if (page == P_CONTROLS && (pm.dead_zones || pm.input_display))
            snprintf(footer, sizeof footer, "%s%s=select\t%s=back to Controls", keys ? "" : "D-pad=move\t", accept, back);
        else if (page == P_CONTROLS && pad_menu_row_button(pm.row) >= 0)
            snprintf(footer, sizeof footer, "%s=assign by pressing\t%s=play", accept, start);
        else if (page == P_CONTROLS) snprintf(footer, sizeof footer, "%s=select\t%s=play", accept, start);
        else if (page == P_NETWORK) snprintf(footer, sizeof footer, "%s%s=select\t%s=play", keys ? "Type=edit\t" : "", accept, start);
        else if (seconds() < m.hint_until)   /* (accept on Play: it does not play) */
            snprintf(footer, sizeof footer, "!Press %s to play\t%s=play", keys ? "F5" : start_name(), start);
        else if (menu_recommends_fsr(&m)) snprintf(footer, sizeof footer, "!FSR recommended below 100%%\t%s=play", start);
        else snprintf(footer, sizeof footer, "%s=select\t%s=play", accept, start);
        snprintf(tabs, sizeof tabs, "%sDisplay\t%sNetwork\t%sControls\t%sMods\t@%s", page == P_DISPLAY ? "*" : "", page == P_NETWORK ? "*" : "",
                 page == P_CONTROLS ? "*" : "", page == P_MODS ? "*" : "", pages);
        if (page == P_MODS) {
            /* the folder read again when it changed (a mod copied in, renamed, deleted outside) */
            if (!mm.dialog && !mm.moving && seconds() - mods_checked >= 1) {
                mods_checked = seconds();
                struct stat st;
                time_t t = !stat(ml.root, &st) ? st.st_mtime : 0;   /* (the profile shown's folder) */
                if (t != mods_seen) { mods_seen = t; mod_menu_reload(&mm); }
            }
            const char *del, *mv, *folder, *share;
            mod_keys(&del, &mv, &folder, &share);
            const char *keys[8] = {accept, del, mv, folder, back, share, review_key(), name_key()};
            int rows = mod_menu_rows(&mm);
            static char mlabels[MENU_MAX_ROWS + 1][40], mvalues[MENU_MAX_ROWS + 1][2048], mdetail[4096];
            const char *labels[MENU_MAX_ROWS + 1], *vp[MENU_MAX_ROWS + 1];
            int shown[MENU_MAX_ROWS + 1];
            for (int r = 0; r < rows; r++) {
                int big = r == rows - 2;   /* (the detail, or the grid) */
                mod_menu_row(&mm, r, keys, mlabels[r], sizeof mlabels[r], big ? mdetail : mvalues[r], big ? sizeof mdetail : sizeof mvalues[r]);
                labels[r] = mlabels[r];
                vp[r] = big ? mdetail : mvalues[r];
                shown[r] = 1;
            }
            int grid = mod_menu_grid(&mm);
            char to_grid[80] = "";   /* (a tile's page: back to the grid; a pack's colors shown or hidden) */
            int acc = mod_menu_accordion(&mm);
            if (acc) snprintf(to_grid, sizeof to_grid, "\t%s=%s", menu_device == MENU_KEYS ? (acc == 1 ? "Right" : "Left") : (acc == 1 ? "D-pad Right" : "D-pad Left"),
                              acc == 1 ? "show its colors" : "hide its colors");
            if (!grid) snprintf(to_grid + strlen(to_grid), sizeof to_grid - strlen(to_grid), "\t%s=grid", back);
            if (mm.dialog == 2) snprintf(footer, sizeof footer, "%s=choose\t%s=ignore", accept, back);
            else if (mm.dialog == 3) snprintf(footer, sizeof footer, "%s=choose\t%s=as %s, this time", accept, back, mm.norm_summary ? "they are" : "it is");
            else if (mm.dialog == 5) snprintf(footer, sizeof footer, "Type the profile's name\t%s=choose\t%s=cancel", accept, back);
            else if (mm.dialog == 7 && menu_device == MENU_KEYS) snprintf(footer, sizeof footer, "Type the color's name (empty: the mod's own)\tEnter=save\tEsc=cancel");
            else if (mm.dialog == 7)
                snprintf(footer, sizeof footer, "D-pad=a key\t%s=press it\t%s=erase\t%s=space\t%s=save\t%s=cancel", accept, del, folder, start, back);
            else if (mm.dialog) snprintf(footer, sizeof footer, "%s=choose\t%s=cancel", accept, back);
            else if (mm.moving == MOVING_COLOR)   /* (one of its colors alone) */
                snprintf(footer, sizeof footer, "%s=choose where this color goes\t%s=place it\t%s=cancel", menu_device == MENU_KEYS ? "< >" : "D-pad", accept, back);
            else if (mm.moving) snprintf(footer, sizeof footer, "%s=choose the color\t%s=place it\t%s=cancel", menu_device == MENU_KEYS ? "< >" : "D-pad", accept, back);
            else if (mm.note[0]) snprintf(footer, sizeof footer, "%s\t%s=open the folder%s\t%s=play", mm.note, folder, to_grid, start);
            else if (grid && mm.on_bar && m.touched)
                snprintf(footer, sizeof footer, "%s=another profile\t%s=its actions\t%s=delete it\t%s=play", menu_device == MENU_KEYS ? "< >" : "D-pad", accept, del, start);
            else if (grid && m.touched)
                snprintf(footer, sizeof footer, "%s%s=open\t%s=open the folder\t%s=play", menu_device == MENU_KEYS ? "" : "Stick=move\t", accept, folder, start);
            else if (m.touched) snprintf(footer, sizeof footer, "Changes apply when you play\t%s=open the folder%s\t%s=play", folder, to_grid, start);
            if (mm.dialog) {
                char q[1400];
                mod_menu_dialog_text(&mm, q, sizeof q);
                overlay_menu_dialog(q, mm.dialog_sel);
                char kb[400];
                int key = mod_menu_keyboard(&mm, kb, sizeof kb);
                overlay_menu_keyboard(key >= 0 ? kb : NULL, key);
            }
            int drew = gfx_menu(tabs, rows, labels, vp, shown, mod_menu_selected_row(&mm), mod_menu_button_row(&mm), footer, (float *)mrects, &mvalue_x);
            overlay_menu_dialog(NULL, 0);
            overlay_menu_keyboard(NULL, -1);
            if (grid) {   /* (the columns the window's width gave: the D-pad's up and down, the cursor's rows) */
                float r[4];
                int cols;
                overlay_menu_grid(r, 1, &cols);
                if (cols > 0) mod_menu_set_cols(&mm, cols);
            }
            if (!drew) Sleep(30);
        } else if (page == P_CONTROLS) {
            const char *labels[CROWS], *vp[CROWS];
            char values[CROWS][512];
            int shown[CROWS];
            for (int r = 0; r < CROWS; r++) {
                labels[r] = pad_menu_label(r);
                pad_menu_value(&pm, r, values[r], sizeof values[r]);
                vp[r] = values[r];
                shown[r] = pad_menu_visible(&pm, r);
            }
            static PadView view;   /* (the input display's page: its preview, as F10 shows it in the game) */
            static PadTrail trail;
            static PadTrailRing ring;
            if (pm.input_display) {
                int triggers[2] = {menu_triggers[0], menu_triggers[1]};
                pad_menu_view(&pm, menu_controls, triggers, &view);
                pad_trail_push(&ring, view.raw, view.game);   /* (a sample a frame: enough to see) */
                pad_trail_copy(&ring, &trail);
                overlay_menu_input_preview(&view, pm.idisp.trail ? &trail : NULL, &pm.idisp);
            } else pad_trail_clear(&ring);
            int drew = gfx_menu(tabs, CROWS, labels, vp, shown, pm.row, CROW_PLAY, footer, (float *)prects, &pvalue_x);
            overlay_menu_input_preview(NULL, NULL, NULL);
            if (!drew) Sleep(30);
        } else if (page == P_DISPLAY) {
            const char *labels[ROWS], *vp[ROWS];
            char values[ROWS][64];
            int shown[ROWS];
            for (int r = 0; r < ROWS; r++) {
                labels[r] = r == ROW_PLAY ? play : menu_label(r);   /* (the key that plays, then Play or Apply and Play) */
                menu_value(&m, r, values[r], sizeof values[r]);
                vp[r] = values[r];
                shown[r] = menu_visible(&m, r);
            }
            if (!gfx_menu(tabs, ROWS, labels, vp, shown, m.row, ROW_PLAY, footer, (float *)rects, &value_x)) Sleep(30);
        } else {
            const char *labels[NROWS], *vp[NROWS];
            char values[NROWS][200];
            int shown[NROWS];
            for (int r = 0; r < NROWS; r++) {
                labels[r] = net_menu_label(r);
                net_menu_value(&nm, r, values[r], sizeof values[r]);
                vp[r] = values[r];
                shown[r] = net_menu_visible(&nm, r);
            }
            if (!gfx_menu(tabs, NROWS, labels, vp, shown, nm.row, NROW_PLAY, footer, (float *)nrects, &nvalue_x)) Sleep(30);
        }
        Sleep(16);
    }
    menu_typing = 0;
    menu_listening = 0;
    menu_sticks_still = 0;
    menu_stick_free = 0;
    menu_active = 0;
    overlay_menu_pictures(NULL);
    menu_pics_stop();   /* (their textures, their thread and data.arc's table let go: the game's turn) */
    mod_body_hook = NULL;
    mod_arc_game_done();   /* (the bodies' reads may have come after the pictures' thread let it go) */
    if (searching) net_discover_stop();
    if (m.state == MENU_PLAY && memcmp(&pm.s, &pm.initial, sizeof pm.s)) {   /* (before the game reads controllers.ini) */
        if (!pad_settings_save(&pm.s)) fprintf(stderr, "[menu] cannot write controllers.ini\n");
        else fprintf(stderr, "[menu] controllers.ini: layout %s, dead zones %d%% / %d%%, rumble %d%%\n", pm.s.layout ? "labels" : "positional",
                     pm.s.deadzone_left, pm.s.deadzone_right, pm.s.rumble);
    }
    if (m.state == MENU_PLAY && memcmp(&pm.idisp, &pm.idisp_initial, sizeof pm.idisp)) {   /* (the input display: display.ini's keys) */
        display_input_set(&pm.idisp);
        if (!display_input_save(&pm.idisp)) fprintf(stderr, "[menu] cannot write the input display to display.ini\n");
        else fprintf(stderr, "[menu] input display: %s, %s, %d%%\n", pm.idisp.on ? "on" : "off", input_display_corner_name(pm.idisp.corner),
                     pm.idisp.opacity);
    }
    {
        int on = 0;
        for (int i = 0; i < ml.n; i++) on += ml.mods[i].enabled;
        if (on) fprintf(stderr, "[mods] %d enabled in %s\n", on, mods_root);
        mod_list_free(&ml);
    }
    if (m.state == MENU_PLAY) {
        display_save(&m.s);
        display_apply(&m.s);
        net_settings_remember(&nm.s);
        NetSettings keep = nm.s;   /* (a launcher's own choice, As launched untouched, leaves netplay.ini's mode as it was) */
        if (keep.mode == nm.initial.mode) keep.mode = keep.file_mode;
        if (!net_settings_save(&keep)) fprintf(stderr, "[menu] cannot write netplay.ini\n");
    }
    net_settings_apply(&nm.s);   /* (Esc: as netplay.ini was; untouched: as it is) */
    host_profile_env(&nm.s);
    if (m.state == MENU_PLAY && nm.s.mode == NET_MODE_JOIN) room_phase();   /* (its host's mods, before the game) */
    else if (nm.s.mode != NET_MODE_LAUNCHER) unsetenv("SSBU_ROOM_MODS");   /* (another room, or none: the player's own) */
    fprintf(stderr, "[menu] %s: %s at %d%%, upscale %s, pacing %d, window %d, renderer %s\n", m.state == MENU_PLAY ? "play" : "as display.ini was",
            m.s.operation == OP_HANDHELD ? "handheld" : "docked", m.s.scale, m.s.upscale == UPSCALE_FSR ? "fsr" : "linear", (int)m.s.pacing,
            m.s.window, m.s.renderer == RENDERER_VULKAN ? "vulkan" : "dxvk");
    char launched[96];
    net_launch_describe(launched, sizeof launched);
    fprintf(stderr, "[menu] network: %s\n", nm.s.mode == NET_MODE_HOST ? "hosting a room" : nm.s.mode == NET_MODE_JOIN ? "joining a room" : launched);
    if (m.state == MENU_PLAY && m.s.renderer != m.initial.renderer) start_again(AGAIN_RENDERER);
#endif
}

/* ---- in the game: F9's Network window ------------------------------------------------------ *
 * The Network page over the game's picture (the renderer draws it, menu_modal_build), with Apply for
 * Play: the settings saved as the start-up menu saves them, then put to work at once (net_switch) -
 * another room joined, this PC's room started or stopped. LAN mode, to or from, starts the program
 * again (without the menu: the settings are made); a local wireless network the game is in now is
 * not cut off - the window says to leave it first. Esc, the pad's east button or F9 closes it. */
volatile int menu_modal;

static int room_modal;   /* a room's mods' dialog over the game (the online lobby): the keys and pads are its */

void menu_modal_toggle(void) {
#ifndef _WIN32
    if (room_modal) return;   /* (the room's dialog first) */
    if (!menu_modal) drop_inputs();   /* (nothing typed before it opened) */
    menu_modal = !menu_modal;
#endif
}

#ifndef _WIN32
static struct {
    int open;               /* (the render thread's: set up, the search for rooms going) */
    NetMenu nm;
    MenuRect rects[NROWS];
    float value_x;
    double refreshed;
    char note[128];         /* why Apply did nothing, shown in the footer */
} modal;

static void modal_open(void) {
    NetSettings ns;
    net_settings_load(&ns);   /* (the mode in use: SSBU_NET_MENU_MODE, net_settings_apply's) */
    net_menu_init(&modal.nm, &ns);
    snprintf(modal.nm.mods_warn, sizeof modal.nm.mods_warn, "%s", mod_gameplay_note);   /* (the mods loaded that can desync) */
    net_launch_describe(modal.nm.launched, sizeof modal.nm.launched);
    modal.nm.row = NROW_MODE;
    memset(modal.rects, 0, sizeof modal.rects);
    modal.value_x = 0;
    modal.refreshed = 0;
    modal.note[0] = 0;
    net_discover_start();
    modal.open = 1;
    fprintf(stderr, "[menu] F9: the Network window\n");
}

static void modal_close(void) {
    net_discover_stop();
    modal.open = 0;
    menu_modal = 0;
    menu_typing = 0;
}

/* Apply: the settings saved and put to work */
static void modal_apply(void) {
    NetMenu *nm = &modal.nm;
    NetSettings s = nm->s;
    net_settings_remember(&s);
    net_settings_apply(&s);
    int r = net_switch();
    if (r == NET_SWITCH_BUSY) {
        net_settings_apply(&nm->initial);   /* (as it was: nothing changed) */
        snprintf(modal.note, sizeof modal.note, "Leave the Local Wireless room in the game first");
        return;
    }
    NetSettings keep = s;   /* (as the start-up menu saves: an unchanged mode leaves netplay.ini's) */
    if (keep.mode == nm->initial.mode) keep.mode = keep.file_mode;
    if (!net_settings_save(&keep)) fprintf(stderr, "[menu] cannot write netplay.ini\n");
    if (r == NET_SWITCH_RESTART) {
        display_show_notice("LAN mode changes: starting again...", 3000);
        start_again(AGAIN_NETWORK);
        snprintf(modal.note, sizeof modal.note, "Cannot start again: the change comes at the next start");
        return;
    }
    {   /* keep mod_room prefs in sync if room_mods or mode changed in netplay.ini / F9 */
        RoomPrefs rp;
        memset(&rp, 0, sizeof rp);
        rp.room_mods = s.room_mods;
        rp.mode = s.room_mods_mode == ROOM_MODE_OVERLAY ? ROOM_OVERLAY : ROOM_MIRROR;
        mod_root(rp.mods_root, sizeof rp.mods_root);
        mod_room_setup(&rp);
    }
    char note[160], launched[96];
    if (s.mode == NET_MODE_HOST) snprintf(note, sizeof note, "Hosting room %s on port %s", s.room, s.port);
    else if (s.mode == NET_MODE_JOIN) snprintf(note, sizeof note, "Joining room %s at %s", s.room, s.host);
    else { net_launch_describe(launched, sizeof launched); snprintf(note, sizeof note, "Network: %s", launched); }
    display_show_notice(note, 4000);
    modal_close();
}

/* A lobby's room's mods over the game (mod_room.h): its dialog takes the input while it shows; the
 * download behind the game, a line at the top; then Restart and rejoin, or Later. */
static int room_modal_build(unsigned w, unsigned h) {
    if (!room_modal) {
        if (modal.open) modal_close();   /* (F9's window gives way) */
        room_modal = 1;
        menu_modal = 1;   /* (window.c, hle_pad.c: the input is the menu's) */
        drop_inputs();
    }
    Input in;
    int r = RM_EV_NONE;
    while (r == RM_EV_NONE && next_input(&in)) {
        if (in.event == MENU_CLICK) {
            float rr[16];
            overlay_menu_room_rects(rr);
            for (int b = 0; b < 4; b++)
                if (rr[b * 4 + 2] > 0 && in.x >= rr[b * 4] && in.x < rr[b * 4] + rr[b * 4 + 2] && in.y >= rr[b * 4 + 1] && in.y < rr[b * 4 + 1] + rr[b * 4 + 3])
                    r = mod_room_click(b == 3 ? -1 : b);
        } else r = mod_room_event(in.event);
    }
    if (r == RM_EV_MENU) { display_show_notice("Leaving the room: back to the menu...", 3000); menu_restart_menu(); }   /* (the room left, as L+R+Select+Start) */
    if (r == RM_EV_RESTART) {
        display_show_notice("Starting again with the room's mods...", 3000);
        start_again(net_lobby() ? AGAIN_NETWORK_PAGE : AGAIN_ROOM_MODS);
    }
    if (!mod_room_busy()) {
        room_modal = 0;
        menu_modal = 0;
        drop_inputs();
        return 0;
    }
    RoomView v;
    mod_room_view(&v);
    overlay_menu_over(1);
    overlay_build_room(w, h, &v);
    overlay_menu_over(0);
    return 1;
}

/* Non-blocking top banner when a peer is downloading this host's mods (never captures input). */
static int host_download_banner(unsigned w, unsigned h) {
    ModHostActivity a;
    mod_host_activity(&a);
    if (!a.active) return 0;
    RoomView v;
    memset(&v, 0, sizeof v);
    v.show = 2;
    v.progress = -1;
    char who[MANI_NAME + 1] = "";
    if (a.peer[0]) mod_ascii(a.peer, who, sizeof who);
    if (a.peers > 1) snprintf(v.title, sizeof v.title, "%d players downloading your mods", a.peers);
    else if (who[0]) snprintf(v.title, sizeof v.title, "%s is downloading your mods", who);
    else snprintf(v.title, sizeof v.title, "A player is downloading your mods");
    char sent[32];
    if (a.bytes >= 10ull << 20) snprintf(sent, sizeof sent, "%llu MB", (unsigned long long)((a.bytes + (1 << 19)) >> 20));
    else if (a.bytes >= 1 << 20) snprintf(sent, sizeof sent, "%.1f MB", a.bytes / 1048576.0);
    else snprintf(sent, sizeof sent, "%llu KB", (unsigned long long)((a.bytes + 1023) >> 10));
    if (a.paused) snprintf(v.status, sizeof v.status, "paused during fight (%s sent)", sent);
    else snprintf(v.status, sizeof v.status, "%s sent", sent);
    overlay_build_room(w, h, &v);
    return 1;
}

int menu_modal_build(unsigned w, unsigned h) {
    mod_room_tick();   /* (a lobby's room just entered: its host asked; the download behind the game) */
    const char *note = mod_room_note();
    if (*note) display_show_notice(note + (note[0] == '!'), 4000);
    const char *version = mod_room_version_note();   /* (the host's game or this one older: long enough to read) */
    if (*version) display_show_notice(version, 12000);
    if (room_modal || mod_room_busy()) return room_modal_build(w, h);
    if (!menu_modal) {
        if (modal.open) modal_close();
        RoomView v;
        mod_room_view(&v);
        if (v.show == 2) { overlay_build_room(w, h, &v); return 1; }   /* (the download's line) */
        if (host_download_banner(w, h)) return 1;                    /* (host: peer downloading mods, non-blocking) */
        return 0;
    }
    if (!modal.open) modal_open();
    NetMenu *nm = &modal.nm;
    Input in;
    while (menu_modal && next_input(&in)) {
        int ev = in.event, mode = nm->s.mode;
        if (ev == MENU_BACK) { modal_close(); return 0; }
        if (ev == MENU_TAB) continue;
        int r = ev == MENU_CLICK ? net_click(nm, modal.rects, modal.value_x, (float)in.x, (float)in.y) : net_menu_event(nm, ev, in.x);
        if (ev != MENU_CLICK || r != NET_EV_NONE) modal.note[0] = 0;
        if (r == NET_EV_REFRESH) { net_discover_refresh(); modal.refreshed = 0; }
        if (nm->s.mode != mode) modal.refreshed = 0;
        if (r == NET_EV_PLAY) { modal_apply(); if (!modal.open) return 0; }
    }
    if (seconds() - modal.refreshed >= 0.5) { modal.refreshed = seconds(); net_refresh(nm); }
    menu_typing = net_menu_text_row(nm);

    const char *labels[NROWS], *vp[NROWS];
    char values[NROWS][200];
    int shown[NROWS];
    for (int r = 0; r < NROWS; r++) {
        labels[r] = r == NROW_PLAY ? "Apply" : net_menu_label(r);
        net_menu_value(nm, r, values[r], sizeof values[r]);
        vp[r] = values[r];
        shown[r] = net_menu_visible(nm, r);
    }
    const char *accept, *back, *pages;
    device_keys(&accept, &back, &pages);
    char footer[200];
    if (modal.note[0]) snprintf(footer, sizeof footer, "!%s\t%s=close", modal.note, menu_device == MENU_KEYS ? "F9 / Esc" : back);
    else if (menu_device == MENU_KEYS) snprintf(footer, sizeof footer, "Type=edit\tEnter=apply\tF9 / Esc=close");
    else snprintf(footer, sizeof footer, "%s=select\t%s=close", accept, back);
    overlay_menu_over(1);
    overlay_build_menu(w, h, "Network - change it without leaving the game", NROWS, labels, vp, shown, nm->row, NROW_PLAY, footer,
                       (float *)modal.rects, &modal.value_x);
    overlay_menu_over(0);
    return 1;
}
#else
int menu_modal_build(unsigned w, unsigned h) { (void)w; (void)h; return 0; }
#endif
