/* Display options: display.ini (SSBU_DISPLAY=<file>, else in the current directory: the port
 * root, where every launcher starts the game), written with the defaults and their documentation
 * when it does not exist.
 *
 * The window: windowed (resizable, kept 16:9 while dragged), borderless over its monitor, or
 * "fullscreen" (borderless and topmost: no display mode change). F11 or Alt+Enter switches
 * between the window and the full-screen form and back. The game's picture is drawn 16:9,
 * centred, with black bars when the window or monitor has another shape.
 *
 * Pacing: the game sees one display refresh per frame at 60 a second (ipc_vi.c's vsync thread
 * waits in display_wait_tick).
 *   clock    a precise 60.000 Hz clock; a frame is shown at the monitor's next refresh.
 *   vrr      the same clock, and each frame goes to the screen the moment it is ready
 *            (DXGI_PRESENT_ALLOW_TEARING): with G-Sync / FreeSync it is shown for exactly
 *            16.7 ms; without, it tears.
 *   display  the monitor's own refreshes (every 1st/2nd/4th at 60/120/240 Hz): every frame is
 *            on screen equally long, but the game then runs at the monitor's real rate (59.94
 *            frames a second on a 59.94 Hz monitor). Falls back to the clock on other rates.
 * SSBU_WINDOW, SSBU_WINDOW_SIZE (WxH) and SSBU_PACING override the file (test runs).
 *
 * Linux: the window is SDL's, made and run by linux/window.c with this file's settings
 * (display_window_mode ...); borderless and fullscreen are both SDL's desktop full screen.
 * DXVK presents at once at sync interval 0 (Vulkan's immediate mode) whatever the pacing, so
 * clock and vrr differ only in the flag; display falls back to the clock (DXVK's WaitForVBlank
 * only sleeps a refresh). */
#define _WIN32_WINNT 0x0A00
#define COBJMACROS
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "display.h"
#include "gpu_input_display.h"
#include "host.h"
#include <dxgi.h>

enum { MODE_WINDOWED, MODE_BORDERLESS, MODE_FULLSCREEN, MODE_MAXIMIZED };

static struct {
    int mode, width, height, latency, hide_cursor;
    Pacing pacing;
    int loaded;
    OperationMode operation;
    Upscale upscale;
    float sharpness;
    int menu;
    int scale;   /* percent */
    int renderer;
} cfg = {MODE_WINDOWED, 1280, 720, 3, 1, PACING_CLOCK, 0, OP_DOCKED, UPSCALE_LINEAR, 0.2f, 1, 100, RENDERER_DXVK};

/* What the start-up menu shows and may write (gpu_menu.c): the file's own values (before the
 * environment's), and which of them a variable fixes */
static DisplaySettings from_file;
static unsigned locked;
static char ini_path[1024];
/* The input display's settings (gpu_input_display.h): now (F10 turns it on and off) and as the file has them */
static InputDisplaySettings idisp, idisp_file;

static const char DEFAULT_INI[] =
    "; display.ini: the game's window and the pacing of its frames. Read when the game starts.\n"
    "; Delete this file to get it written again with the defaults. A line starting with ';' is a comment.\n"
    "\n"
    "; window = windowed | maximized | borderless | fullscreen\n"
#ifdef _WIN32
    ";   windowed:   a normal window, kept 16:9 while you resize it.\n"
    ";   maximized:  a normal window, maximized: the whole screen but the taskbar.\n"
    ";   borderless: no frame, covering the monitor the window is on.\n"
    ";   fullscreen: borderless and always on top (the monitor keeps its resolution).\n"
#else
    ";   windowed:   a normal window; the picture stays 16:9 inside it, with black bars.\n"
    ";   maximized:  a normal window, maximized: the whole screen but the desktop's panels.\n"
    ";   borderless, fullscreen: the desktop's full screen on the window's monitor (it keeps its resolution).\n"
#endif
    "; F11 or Alt+Enter switches between the window and full screen while playing.\n"
    "window = windowed\n"
#ifdef _WIN32
    "; width, height: the window's inside, at 100% display scaling (scaled with Windows' setting).\n"
#else
    "; width, height: the window's inside, in the desktop's units (scaled ones on a scaled Wayland desktop).\n"
#endif
    "width = 1280\n"
    "height = 720\n"
    "\n"
    "; pacing = vsync | clock | vrr | display\n"
    ";   vsync:   the 60-a-second clock, each frame shown at the monitor's next refresh: no tearing.\n"
#ifdef _WIN32
    ";   clock:   a steady 60 frames a second; each is shown at the monitor's next refresh.\n"
    ";   vrr:     for G-Sync / FreeSync monitors: each frame is shown the moment it is ready, so every\n"
    ";            frame stays on screen exactly 16.7 ms. Best with window = borderless. Tears without VRR.\n"
    ";   display: follow the monitor's refreshes (60, 120 or 240 Hz only; else as clock). The game then\n"
    ";            runs at the monitor's exact rate, e.g. 59.94 frames a second.\n"
#else
    ";   clock:   a steady 60 frames a second, each presented the moment it is ready. A compositing\n"
    ";            desktop shows it at its next refresh; in full screen without one it may tear\n"
    ";            (DXVK_CONFIG=\"dxgi.tearFree = True\" in the environment prevents that).\n"
    ";   vrr:     the same clock, for FreeSync / G-Sync monitors with VRR on in the desktop or driver:\n"
    ";            every frame stays on screen exactly 16.7 ms. Best with window = fullscreen.\n"
    ";   display: as clock (Linux has no wait for the monitor's refresh here).\n"
#endif
    "pacing = clock\n"
    "; latency = 1-3: how many frames the graphics card may work ahead. Lower is more responsive.\n"
    "latency = 3\n"
    "; hide_cursor = 1: hide the mouse pointer over the game after 2 seconds without moving it.\n"
    "hide_cursor = 1\n"
    "\n"
    "; mode = docked | handheld: the console the game believes it runs on.\n"
    ";   docked:   on a TV, as it ships: the game draws 1920 x 1080.\n"
    ";   handheld: in the hands: the game draws 1280 x 720, under half the pixels - for a slower\n"
    ";             graphics card (it may also simplify some effects, as on the console).\n"
    "mode = docked\n"
    "; upscale = linear | fsr: how the picture is enlarged to the window, when the window is larger.\n"
    ";   fsr: AMD FidelityFX Super Resolution 1, sharper edges than linear (best with mode = handheld).\n"
    "upscale = linear\n"
    "; sharpness = 0.0-2.0: fsr's sharpening, 0.0 the most; each 1.0 halves it.\n"
    "sharpness = 0.2\n"
    "; scale = 50 | 75 | 100 | 150 | 200: the game drawn at this percentage of the mode's resolution in\n"
    ";   each direction - 75 in handheld: 960 x 540 - its picture and menus as they are; less is lighter\n"
    ";   on the graphics card (best with upscale = fsr), more is sharper on a fast one.\n"
    "scale = 100\n"
#ifndef _WIN32
    "; renderer = dxvk | vulkan: the graphics engine the game draws with.\n"
    ";   dxvk:   Direct3D 11 through DXVK, as the game has always run.\n"
    ";   vulkan: the port's own Vulkan renderer: fewer steps from the game's shaders to the graphics\n"
    ";           card (experimental).\n"
    "renderer = dxvk\n"
    "\n"
    "; input_display = on | off: a small panel over the game with player 1's sticks, buttons and triggers.\n"
    ";   F10 turns it on and off while playing; the start-up menu's Controls page has all its settings.\n"
    "input_display = off\n"
    "; input_display_corner = bottom-left | bottom-right | top-left | top-right: where it is on the picture.\n"
    "input_display_corner = bottom-left\n"
    "; input_display_size = small | medium | large\n"
    "input_display_size = medium\n"
    "; input_display_opacity = 25-100: percent; less lets more of the game show through it.\n"
    "input_display_opacity = 80\n"
    "; What it shows, each on | off: input_display_deadzone the dead zone as a ring in each stick,\n"
    ";   input_display_raw the stick as the pad reports it (white), input_display_game what the game gets\n"
    ";   (green: past the snapback fix and the dead zone), input_display_percent their percentages,\n"
    ";   input_display_trail where they were in the last quarter second, input_display_buttons the\n"
    ";   console's buttons and the triggers, as the game gets them (after controllers.ini's remapping).\n"
    "input_display_deadzone = on\n"
    "input_display_raw = on\n"
    "input_display_game = on\n"
    "input_display_percent = on\n"
    "input_display_trail = off\n"
    "input_display_buttons = on\n"
#endif
    "\n"
    "; menu = 1: the settings menu at every start (mode, upscale, vsync, window); 0: straight to the game.\n"
    "menu = 1\n";

static void parse_window(const char *v) {
    if (!_stricmp(v, "windowed")) cfg.mode = MODE_WINDOWED;
    else if (!_stricmp(v, "borderless")) cfg.mode = MODE_BORDERLESS;
    else if (!_stricmp(v, "fullscreen")) cfg.mode = MODE_FULLSCREEN;
    else if (!_stricmp(v, "maximized")) cfg.mode = MODE_MAXIMIZED;
    else fprintf(stderr, "[display] window is windowed, maximized, borderless or fullscreen, not '%s'\n", v);
}

static void parse_pacing(const char *v) {
    if (!_stricmp(v, "clock")) cfg.pacing = PACING_CLOCK;
    else if (!_stricmp(v, "vrr")) cfg.pacing = PACING_VRR;
    else if (!_stricmp(v, "display")) cfg.pacing = PACING_DISPLAY;
    else if (!_stricmp(v, "vsync")) cfg.pacing = PACING_VSYNC;
    else fprintf(stderr, "[display] pacing is vsync, clock, vrr or display, not '%s'\n", v);
}

static void parse_operation(const char *v) {
    if (!_stricmp(v, "docked")) cfg.operation = OP_DOCKED;
    else if (!_stricmp(v, "handheld")) cfg.operation = OP_HANDHELD;
    else fprintf(stderr, "[display] mode is docked or handheld, not '%s'\n", v);
}

static void parse_upscale(const char *v) {
    if (!_stricmp(v, "linear")) cfg.upscale = UPSCALE_LINEAR;
    else if (!_stricmp(v, "fsr")) cfg.upscale = UPSCALE_FSR;
    else fprintf(stderr, "[display] upscale is linear or fsr, not '%s'\n", v);
}

static void parse_sharpness(const char *v) {
    char *end;
    float f = strtof(v, &end);
    if (end == v || *end) { fprintf(stderr, "[display] sharpness is a number from 0.0 to 2.0, not '%s'\n", v); return; }
    cfg.sharpness = f < 0 ? 0 : f > 2 ? 2 : f;
}

static void parse_renderer(const char *v) {
    if (!_stricmp(v, "dxvk")) cfg.renderer = RENDERER_DXVK;
    else if (!_stricmp(v, "vulkan")) cfg.renderer = RENDERER_VULKAN;
    else fprintf(stderr, "[display] renderer is dxvk or vulkan, not '%s'\n", v);
}

static void parse_scale(const char *v) {
    int n = atoi(v);
    if (n == 50 || n == 75 || n == 100 || n == 150 || n == 200) cfg.scale = n;
    else fprintf(stderr, "[display] scale is 50, 75, 100, 150 or 200, not '%s'\n", v);
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

static BOOL CALLBACK load_once(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    const char *env = getenv("SSBU_DISPLAY"), *path = env && *env ? env : "display.ini";
    FILE *f = fopen(path, "r");
    if (!f && !(env && *env)) {
        FILE *w = fopen(path, "w");
        if (w) { fputs(DEFAULT_INI, w); fclose(w); fprintf(stderr, "[display] wrote the default %s\n", path); }
        f = fopen(path, "r");
    }
    char line[256];
    input_display_defaults(&idisp);
    while (f && fgets(line, sizeof line, f)) {
        char *s = trim(line), *eq;
        if (*s == ';' || *s == '#' || *s == '[' || !(eq = strchr(s, '='))) continue;
        *eq = 0;
        char *key = trim(s), *value = trim(eq + 1);
        for (char *p = value; *p; p++) if ((*p == ';' || *p == '#') && p > value && (p[-1] == ' ' || p[-1] == '\t')) { *p = 0; value = trim(value); break; }
        if (!_stricmp(key, "window")) parse_window(value);
        else if (!_stricmp(key, "width")) cfg.width = atoi(value);
        else if (!_stricmp(key, "height")) cfg.height = atoi(value);
        else if (!_stricmp(key, "pacing")) parse_pacing(value);
        else if (!_stricmp(key, "latency")) cfg.latency = atoi(value);
        else if (!_stricmp(key, "hide_cursor")) cfg.hide_cursor = atoi(value) != 0;
        else if (!_stricmp(key, "mode")) parse_operation(value);
        else if (!_stricmp(key, "upscale")) parse_upscale(value);
        else if (!_stricmp(key, "sharpness")) parse_sharpness(value);
        else if (!_stricmp(key, "menu")) cfg.menu = atoi(value) != 0;
        else if (!_stricmp(key, "scale")) parse_scale(value);
        else if (!_stricmp(key, "renderer")) parse_renderer(value);
#ifndef _WIN32
        else if (input_display_parse(&idisp, key, value)) {}   /* (Linux's alone: Windows has no input display) */
#endif
        else fprintf(stderr, "[display] %s: unknown setting '%s'\n", path, key);
    }
    if (f) fclose(f);
    snprintf(ini_path, sizeof ini_path, "%s", path);
    idisp_file = idisp;
    from_file = (DisplaySettings){cfg.mode, cfg.operation, cfg.upscale, cfg.sharpness, cfg.pacing, cfg.scale, cfg.renderer};
    if ((env = getenv("SSBU_WINDOW")) && *env) locked |= LOCK_WINDOW;
    if ((env = getenv("SSBU_PACING")) && *env) locked |= LOCK_PACING;
    if ((env = getenv("SSBU_MODE")) && *env) locked |= LOCK_MODE;
    if ((env = getenv("SSBU_UPSCALE")) && *env) locked |= LOCK_UPSCALE;
    if ((env = getenv("SSBU_MENU")) && *env) cfg.menu = atoi(env) != 0;
    if ((env = getenv("SSBU_SCALE")) && *env) { locked |= LOCK_SCALE; parse_scale(env); }
    if ((env = getenv("SSBU_WINDOW")) && *env) parse_window(env);
    if ((env = getenv("SSBU_PACING")) && *env) parse_pacing(env);
    if ((env = getenv("SSBU_WINDOW_SIZE")) && *env) sscanf(env, "%dx%d", &cfg.width, &cfg.height);
    if ((env = getenv("SSBU_MODE")) && *env) parse_operation(env);
    if ((env = getenv("SSBU_UPSCALE")) && *env) parse_upscale(env);
    if ((env = getenv("SSBU_RENDERER")) && *env) { locked |= LOCK_RENDERER; parse_renderer(env); }
    if (cfg.operation == OP_HANDHELD || cfg.upscale == UPSCALE_FSR)
        fprintf(stderr, "[display] %s, upscale %s (sharpness %.1f)\n", cfg.operation == OP_HANDHELD ? "handheld: 1280 x 720" : "docked",
                cfg.upscale == UPSCALE_FSR ? "fsr" : "linear", cfg.sharpness);
    if (cfg.width < 320) cfg.width = 320;
    if (cfg.height < 180) cfg.height = 180;
    if (cfg.latency < 1) cfg.latency = 1;
    if (cfg.latency > 3) cfg.latency = 3;
    cfg.loaded = 1;
    return TRUE;
}

static void load(void) {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&once, load_once, NULL, NULL);
}

int display_latency(void) { load(); return cfg.latency; }
OperationMode display_operation_mode(void) { load(); return cfg.operation; }
void display_screen_size(unsigned *w, unsigned *h) {
    load();
    *w = cfg.operation == OP_HANDHELD ? 1280 : 1920;
    *h = cfg.operation == OP_HANDHELD ? 720 : 1080;
}
Upscale display_upscale(void) { load(); return cfg.upscale; }
float display_sharpness(void) { load(); return cfg.sharpness; }
Pacing display_pacing(void) { load(); return cfg.pacing; }
void oe_notify(u32 message);   /* hle_env.c */

/* F7: docked <-> handheld while playing, told to the game as the console tells it (messages 30
 * and 31). Not written to display.ini: the start-up menu decides the next start. */
static volatile ULONGLONG toggled_at;
/* Another key's notice (F8's), shown as F7's is: the latest one wins. */
static char shown_text[96];
static volatile ULONGLONG shown_at, shown_for;

void display_toggle_operation_mode(void) {
    load();
    cfg.operation = cfg.operation == OP_HANDHELD ? OP_DOCKED : OP_HANDHELD;
    toggled_at = GetTickCount64();
    shown_at = 0;
    fprintf(stderr, "[display] F7: %s\n", cfg.operation == OP_HANDHELD ? "handheld (720p)" : "docked (1080p)");
    oe_notify(30);   /* OperationModeChanged */
    oe_notify(31);   /* PerformanceModeChanged */
}


void display_show_notice(const char *text, unsigned ms) {
    snprintf(shown_text, sizeof shown_text, "%s", text);
    shown_for = ms;
    shown_at = GetTickCount64();
    toggled_at = 0;
}

/* The 2 s after F7: what to show over the picture ("Handheld (720p)"); 0 the rest of the time */
int display_notice(char *out, unsigned n) {
    ULONGLONG s = shown_at;
    if (s && GetTickCount64() - s <= shown_for) { snprintf(out, n, "%s", shown_text); return 1; }
    ULONGLONG at = toggled_at;
    if (!at || GetTickCount64() - at > 2000) return 0;
    snprintf(out, n, "%s", cfg.operation == OP_HANDHELD ? "Handheld (720p)" : "Docked (1080p)");
    return 1;
}

float display_scale(void) { load(); return cfg.scale / 100.0f; }
unsigned display_sync_interval(void) { load(); return cfg.pacing == PACING_VSYNC ? 1 : 0; }
int display_menu_enabled(void) { load(); return cfg.menu; }
int display_renderer(void) { load(); return cfg.renderer; }

/* ---- the start-up menu's settings (gpu_menu.c) ----------------------------------------- */
void display_get_settings(DisplaySettings *now, DisplaySettings *file, unsigned *fixed) {
    load();
    *now = (DisplaySettings){cfg.mode, cfg.operation, cfg.upscale, cfg.sharpness, cfg.pacing, cfg.scale, cfg.renderer};
    if (file) *file = from_file;
    if (fixed) *fixed = locked;
}

static volatile LONG window_request = -1;   /* a window mode for linux/window.c to switch to */
int display_take_window_request(void) { return (int)InterlockedExchange(&window_request, -1); }

/* Before the game starts: the settings from now on (nothing has read them yet but the window and
 * the renderer's start, which read the window mode and upscale again where they matter). */
void display_apply(const DisplaySettings *s) {
    load();
    if (s->window != cfg.mode) InterlockedExchange(&window_request, s->window);
    cfg.mode = s->window;
    cfg.operation = s->operation;
    cfg.upscale = s->upscale;
    cfg.sharpness = s->sharpness < 0 ? 0 : s->sharpness > 2 ? 2 : s->sharpness;
    cfg.pacing = s->pacing;
    cfg.scale = s->scale;
    cfg.renderer = s->renderer;
}

char *display_ini_rewrite(const char *text, const char *defaults, int n, const char *const keys[], const char *const values[]);
static int rewrite_ini(int n, const char *const keys[], const char *const values[]);

/* The settings that differ from the file's, and no variable fixes, written into display.ini
 * (gpu_display_ini.c): whole or not at all, the first time with a copy beside it (display.ini.bak).
 * 1 if written (or nothing to write). */
int display_save(const DisplaySettings *s) {
    load();
    static const char *const WINDOW[] = {"windowed", "borderless", "fullscreen", "maximized"}, *const PACE[] = {"clock", "vrr", "display", "vsync"};
    const char *keys[7], *values[7];
    char sharp[16], scale[8];
    int n = 0;
    if (!(locked & LOCK_WINDOW) && s->window != from_file.window) keys[n] = "window", values[n++] = WINDOW[s->window];
    if (!(locked & LOCK_MODE) && s->operation != from_file.operation) keys[n] = "mode", values[n++] = s->operation == OP_HANDHELD ? "handheld" : "docked";
    if (!(locked & LOCK_UPSCALE) && s->upscale != from_file.upscale) keys[n] = "upscale", values[n++] = s->upscale == UPSCALE_FSR ? "fsr" : "linear";
    if (s->sharpness != from_file.sharpness) {
        snprintf(sharp, sizeof sharp, "%.1f", s->sharpness);
        keys[n] = "sharpness", values[n++] = sharp;
    }
    if (!(locked & LOCK_PACING) && s->pacing != from_file.pacing) keys[n] = "pacing", values[n++] = PACE[s->pacing];
    if (!(locked & LOCK_SCALE) && s->scale != from_file.scale) {
        snprintf(scale, sizeof scale, "%d", s->scale);
        keys[n] = "scale", values[n++] = scale;
    }
    if (!(locked & LOCK_RENDERER) && s->renderer != from_file.renderer) keys[n] = "renderer", values[n++] = s->renderer == RENDERER_VULKAN ? "vulkan" : "dxvk";
    if (!n) return 1;
    int ok = rewrite_ini(n, keys, values);
    if (ok) from_file = *s;
    return ok;
}

/* keys set to values in display.ini (gpu_display_ini.c), the rest of it as it was: whole or not at all, the
 * first time with a copy beside it (display.ini.bak). 1 if written. */
static int rewrite_ini(int n, const char *const keys[], const char *const values[]) {
    char *old = NULL;
    FILE *f = fopen(ini_path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        old = calloc(1, (size_t)len + 1);
        if (old && fread(old, 1, (size_t)len, f) != (size_t)len) { free(old); old = NULL; }
        fclose(f);
    }
    char *text = display_ini_rewrite(old ? old : DEFAULT_INI, DEFAULT_INI, n, keys, values);
    char bak[1100], tmp[1100];
    snprintf(bak, sizeof bak, "%s.bak", ini_path);
    snprintf(tmp, sizeof tmp, "%s.tmp", ini_path);
    if (old && !(f = fopen(bak, "rb"))) {   /* (the user's own file, once) */
        if ((f = fopen(bak, "wb"))) { fputs(old, f); fclose(f); }
    } else if (old) fclose(f);
    int ok = 0;
    if ((f = fopen(tmp, "wb"))) {
        ok = fputs(text, f) >= 0;
        ok = fclose(f) == 0 && ok;
        ok = ok && MoveFileExA(tmp, ini_path, MOVEFILE_REPLACE_EXISTING);
        if (!ok) DeleteFileA(tmp);
    }
    if (!ok) fprintf(stderr, "[display] cannot write %s\n", ini_path);
    free(old);
    free(text);
    return ok;
}

/* ---- the input display (gpu_input_display.h; Linux) ---------------------------------------- */
void display_input_get(InputDisplaySettings *now) { load(); *now = idisp; }
void display_input_set(const InputDisplaySettings *s) { load(); idisp = *s; }

int display_input_save(const InputDisplaySettings *s) {
    load();
    const char *keys[INPUT_DISPLAY_KEYS], *vp[INPUT_DISPLAY_KEYS];
    char values[INPUT_DISPLAY_KEYS][16];
    int n = input_display_changed(s, &idisp_file, keys, values);
    if (!n) return 1;
    for (int k = 0; k < n; k++) vp[k] = values[k];
    int ok = rewrite_ini(n, keys, vp);
    if (ok) idisp_file = *s;
    return ok;
}

/* F10: shown or hidden from now on, and so written (input_display alone: the file's other values kept) */
void display_input_toggle(void) {
    load();
    idisp.on = !idisp.on;
    InputDisplaySettings keep = idisp_file;
    keep.on = idisp.on;
    display_input_save(&keep);
    display_show_notice(idisp.on ? "Input display: on (F10)" : "Input display: off (F10)", 2000);
    fprintf(stderr, "[display] F10: input display %s\n", idisp.on ? "on" : "off");
}

#ifdef _WIN32
void display_dpi_aware(void) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    BOOL (WINAPI *set)(DPI_AWARENESS_CONTEXT) =
        user32 ? (BOOL (WINAPI *)(DPI_AWARENESS_CONTEXT))(void *)GetProcAddress(user32, "SetProcessDpiAwarenessContext") : NULL;
    if (set) set(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}
#else
void display_dpi_aware(void) {}   /* (SDL gives the window's pixels: linux/window.c) */
#endif

/* ---- the window --------------------------------------------------------------------- */
static volatile LONG pending_size;          /* client w << 16 | h, 0 = none */
#ifdef _WIN32
static volatile LONG monitor_changed = 1;
static int current_mode, hidden_cursor;
static WINDOWPLACEMENT windowed_place = {sizeof(WINDOWPLACEMENT)};
static int have_place;
static POINT last_mouse;
static ULONGLONG last_mouse_at;

static const DWORD WINDOWED_STYLE = WS_OVERLAPPEDWINDOW | WS_VISIBLE, FULL_STYLE = WS_POPUP | WS_VISIBLE;

/* The frame's thickness around a client area at this DPI. */
static RECT frame_of(DWORD style, UINT dpi) {
    RECT r = {0, 0, 0, 0};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    return r;
}

static RECT monitor_rect(HWND h) {
    MONITORINFO mi = {sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcMonitor;
}

/* The configured windowed size at this window's DPI, centred on its monitor's work area. */
static RECT windowed_rect(HWND h) {
    UINT dpi = GetDpiForWindow(h);
    MONITORINFO mi = {sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
    int cw = MulDiv(cfg.width, (int)dpi, 96), ch = MulDiv(cfg.height, (int)dpi, 96);
    RECT f = frame_of(WINDOWED_STYLE, dpi);
    int ww = cw + f.right - f.left, wh = ch + f.bottom - f.top;
    RECT wa = mi.rcWork;
    int x = wa.left + ((wa.right - wa.left) - ww) / 2, y = wa.top + ((wa.bottom - wa.top) - wh) / 2;
    if (x < wa.left) x = wa.left;
    if (y < wa.top) y = wa.top;
    return (RECT){x, y, x + ww, y + wh};
}

static void set_mode(HWND h, int mode) {
    if (mode == current_mode) return;
    if (current_mode == MODE_WINDOWED) have_place = GetWindowPlacement(h, &windowed_place);
    current_mode = mode;
    if (mode == MODE_MAXIMIZED) {   /* (a window with its frame, filling the monitor's work area) */
        SetWindowLongPtrW(h, GWL_STYLE, WINDOWED_STYLE);
        SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_NOACTIVATE);
        ShowWindow(h, SW_MAXIMIZE);
    } else if (mode == MODE_WINDOWED) {
        SetWindowLongPtrW(h, GWL_STYLE, WINDOWED_STYLE);
        if (have_place) {
            SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_NOACTIVATE);
            SetWindowPlacement(h, &windowed_place);
        } else {
            RECT r = windowed_rect(h);
            SetWindowPos(h, HWND_NOTOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_NOACTIVATE);
        }
    } else {
        RECT m = monitor_rect(h);
        SetWindowLongPtrW(h, GWL_STYLE, FULL_STYLE);
        SetWindowPos(h, mode == MODE_FULLSCREEN ? HWND_TOPMOST : HWND_NOTOPMOST, m.left, m.top, m.right - m.left, m.bottom - m.top,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE);
    }
    fprintf(stderr, "[display] %s\n", mode == MODE_WINDOWED ? "windowed" : mode == MODE_MAXIMIZED ? "maximized" : mode == MODE_BORDERLESS ? "borderless" : "fullscreen");
}

/* F11, Alt+Enter: from a window to full screen (display.ini's kind), and back to its kind of window */
static int other_mode(void) {
    if (current_mode == MODE_WINDOWED || current_mode == MODE_MAXIMIZED) return cfg.mode == MODE_FULLSCREEN ? MODE_FULLSCREEN : MODE_BORDERLESS;
    return cfg.mode == MODE_MAXIMIZED ? MODE_MAXIMIZED : MODE_WINDOWED;
}

HWND display_create_window(HINSTANCE inst, const wchar_t *cls, const wchar_t *title) {
    load();
    /* made at the system DPI first, then sized for its own monitor's */
    HWND h = CreateWindowExW(0, cls, title, WINDOWED_STYLE & ~WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, 640, 360, NULL, NULL, inst, NULL);
    if (!h) return NULL;
    current_mode = MODE_WINDOWED;
    RECT r = windowed_rect(h);
    SetWindowPos(h, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    if (cfg.mode != MODE_WINDOWED) set_mode(h, cfg.mode);
    ShowWindow(h, SW_SHOW);
    SetTimer(h, 1, 500, NULL);   /* the idle pointer */
    return h;
}
#endif

int display_take_size(unsigned *w, unsigned *h) {
    LONG v = InterlockedExchange(&pending_size, 0);
    if (!v) return 0;
    *w = (unsigned)v >> 16;
    *h = (unsigned)v & 0xFFFF;
    return 1;
}

/* The mode bar over the picture in a window (Linux: linux/window.c says how tall, 0 in full
 * screen), and its button's place, drawn by the renderer and clicked in the window */
static volatile LONG bar_px;
static volatile LONG bar_button[4];
void display_note_bar(unsigned px) { InterlockedExchange(&bar_px, (LONG)px); }
unsigned display_bar_height(void) { return (unsigned)bar_px; }
void display_note_bar_button(int x, int y, int w, int h) {
    InterlockedExchange(&bar_button[0], x); InterlockedExchange(&bar_button[1], y);
    InterlockedExchange(&bar_button[2], w); InterlockedExchange(&bar_button[3], h);
}
int display_bar_hit(int x, int y) {
    return bar_px && x >= bar_button[0] && x < bar_button[0] + bar_button[2] && y >= bar_button[1] && y < bar_button[1] + bar_button[3];
}

void display_fit(unsigned w, unsigned h, unsigned *x, unsigned *y, unsigned *fw, unsigned *fh) {
    unsigned bar = display_bar_height() < h ? display_bar_height() : 0;   /* (below the mode bar, in a window) */
    h -= bar;
    if ((unsigned long long)w * 9 > (unsigned long long)h * 16) { *fh = h; *fw = h * 16 / 9; }   /* wider: bars left and right */
    else { *fw = w; *fh = w * 9 / 16; }
    if (!*fw) *fw = 1;
    if (!*fh) *fh = 1;
    *x = (w - *fw) / 2;
    *y = bar + (h - *fh) / 2;
}

#ifdef _WIN32
int display_message(HWND h, UINT msg, WPARAM w, LPARAM l, LRESULT *result) {
    switch (msg) {
    case WM_KEYDOWN:
        if (w != VK_F11 || (l & (1 << 30))) return 0;
        set_mode(h, other_mode());
        *result = 0;
        return 1;
    case WM_SYSKEYDOWN:   /* Alt+Enter */
        if (w != VK_RETURN || !(l & (1 << 29))) return 0;
        if (!(l & (1 << 30))) set_mode(h, other_mode());
        *result = 0;
        return 1;
    case WM_MENUCHAR:     /* (no "ding" for Alt+key) */
        *result = MAKELRESULT(0, MNC_CLOSE);
        return 1;
    case WM_SIZING: {     /* a windowed frame keeps the picture's shape */
        if (current_mode != MODE_WINDOWED) return 0;
        RECT *r = (RECT *)l, f = frame_of((DWORD)GetWindowLongPtrW(h, GWL_STYLE), GetDpiForWindow(h));
        int fw = f.right - f.left, fh = f.bottom - f.top;
        int cw = r->right - r->left - fw, ch = r->bottom - r->top - fh;
        if (w == WMSZ_TOP || w == WMSZ_BOTTOM) cw = ch * 16 / 9;
        else ch = cw * 9 / 16;
        if (w == WMSZ_TOP || w == WMSZ_TOPLEFT || w == WMSZ_TOPRIGHT) r->top = r->bottom - ch - fh;
        else r->bottom = r->top + ch + fh;
        if (w == WMSZ_LEFT || w == WMSZ_TOPLEFT || w == WMSZ_BOTTOMLEFT) r->left = r->right - cw - fw;
        else r->right = r->left + cw + fw;
        *result = TRUE;
        return 1;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)l;
        UINT dpi = GetDpiForWindow(h);
        RECT f = frame_of(WINDOWED_STYLE, dpi ? dpi : 96);
        mm->ptMinTrackSize.x = MulDiv(640, (int)(dpi ? dpi : 96), 96) + f.right - f.left;
        mm->ptMinTrackSize.y = MulDiv(360, (int)(dpi ? dpi : 96), 96) + f.bottom - f.top;
        *result = 0;
        return 1;
    }
    case WM_DPICHANGED: {
        const RECT *r = (const RECT *)l;
        if (current_mode == MODE_WINDOWED)
            SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        *result = 0;
        return 1;
    }
    case WM_SIZE:
        if (w != SIZE_MINIMIZED && LOWORD(l) && HIWORD(l)) InterlockedExchange(&pending_size, (LONG)((u32)LOWORD(l) << 16 | HIWORD(l)));
        return 0;
    case WM_MOVE:
    case WM_DISPLAYCHANGE:
        InterlockedExchange(&monitor_changed, 1);
        if (msg == WM_DISPLAYCHANGE && current_mode != MODE_WINDOWED) {   /* the monitor's resolution changed */
            RECT m = monitor_rect(h);
            SetWindowPos(h, NULL, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    case WM_MOUSEMOVE: {
        POINT p = {(short)LOWORD(l), (short)HIWORD(l)};
        if (p.x != last_mouse.x || p.y != last_mouse.y) {
            last_mouse = p;
            last_mouse_at = GetTickCount64();
            if (hidden_cursor) { hidden_cursor = 0; SetCursor(LoadCursor(NULL, IDC_ARROW)); }
        }
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT && hidden_cursor) { SetCursor(NULL); *result = TRUE; return 1; }
        return 0;
    case WM_TIMER:
        if (w != 1) return 0;
        if (cfg.hide_cursor && !hidden_cursor && GetTickCount64() - last_mouse_at > 2000) {
            POINT p;
            GetCursorPos(&p);
            if (WindowFromPoint(p) == h && GetForegroundWindow() == h) {
                RECT c;
                GetClientRect(h, &c);
                ScreenToClient(h, &p);
                if (PtInRect(&c, p)) { hidden_cursor = 1; SetCursor(NULL); }
            }
        }
        *result = 0;
        return 1;
    }
    return 0;
}
#else
/* Linux: linux/window.c makes the window with SDL, on the main thread, and asks here. */
static volatile LONG refresh_hz;

int display_window_mode(void) { load(); return cfg.mode; }
void display_window_size(int *width, int *height) { load(); *width = cfg.width; *height = cfg.height; }
int display_hide_cursor(void) { load(); return cfg.hide_cursor; }
void display_note_size(unsigned w, unsigned h) {
    if (w && h && w < 0x8000 && h < 0x10000) InterlockedExchange(&pending_size, (LONG)(w << 16 | h));
}
void display_note_refresh(int hz) { InterlockedExchange(&refresh_hz, hz); }
#endif

/* ---- pacing ----------------------------------------------------------------------------- */
static int tearing;

void display_set_tearing(int supported) { tearing = supported; }

unsigned display_present_flags(void) {
    load();
    return cfg.pacing == PACING_VRR && tearing ? 0x200u /* DXGI_PRESENT_ALLOW_TEARING */ : 0;
}

void *gfx_display_output(void);   /* gpu_d3d11.c: the swap chain's output (IDXGIOutput, referenced), or NULL */
void *gfx_window_handle(void);

/* The refresh rate of the window's monitor, in Hz (0 unknown). */
#ifdef _WIN32
static int monitor_hz(void) {
    HWND h = (HWND)gfx_window_handle();
    MONITORINFOEXW mi = {.cbSize = sizeof mi};
    DEVMODEW dm = {.dmSize = sizeof dm};
    if (!h || !GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), (MONITORINFO *)&mi) ||
        !EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm))
        return 0;
    return (int)dm.dmDisplayFrequency;
}

/* `display` pacing: the next vblank the game should see, or 0 to use the clock this time. */
static int vblank_tick(void) {
    static IDXGIOutput *output;
    static int divisor, failed;
    if (failed) return 0;
    if (InterlockedExchange(&monitor_changed, 0) || !output) {
        if (output) IDXGIOutput_Release(output);
        output = (IDXGIOutput *)gfx_display_output();
        int hz = monitor_hz();
        divisor = hz >= 58 && hz <= 61 ? 1 : hz >= 118 && hz <= 121 ? 2 : hz >= 238 && hz <= 241 ? 4 : 0;
        static int logged_hz = -1;
        if (hz != logged_hz && output) {
            logged_hz = hz;
            fprintf(stderr, "[display] %d Hz monitor: %s\n", hz, divisor ? "display pacing" : "clock pacing (display pacing needs 60, 120 or 240 Hz)");
        }
    }
    if (!output || !divisor) return 0;
    LARGE_INTEGER t0, t1, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < divisor; i++)
        if (FAILED(IDXGIOutput_WaitForVBlank(output))) { failed = 1; break; }
    QueryPerformanceCounter(&t1);
    if (!failed && (t1.QuadPart - t0.QuadPart) * 1000 / freq.QuadPart > 50 * divisor) failed = 1;
    if (failed) fprintf(stderr, "[display] waiting for the monitor's refresh failed: clock pacing from now on\n");
    return !failed;
}
#else
static int monitor_hz(void) { return (int)refresh_hz; }

static int vblank_tick(void) {
    static int logged;
    if (!logged++) fprintf(stderr, "[display] display pacing: no wait for the monitor's refresh on Linux, clock pacing instead\n");
    return 0;
}
#endif

void display_wait_tick(void) {
    static LARGE_INTEGER freq, base;
    static long long ticks;
    static HANDLE timer;
    static int logged;
    load();
    if (!freq.QuadPart) {
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&base);
        timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer) { timeBeginPeriod(1); timer = CreateWaitableTimerExW(NULL, NULL, 0, TIMER_ALL_ACCESS); }
    }
    if (!logged && gfx_window_handle()) {
        logged = 1;
        int hz = monitor_hz();
        fprintf(stderr, "[display] %d Hz monitor, %s pacing%s\n", hz,
                cfg.pacing == PACING_VRR ? "vrr" : cfg.pacing == PACING_DISPLAY ? "display" : cfg.pacing == PACING_VSYNC ? "vsync" : "clock",
                cfg.pacing == PACING_VRR && !tearing ? " (no tearing support: as clock)" : "");
    }
    if (cfg.pacing == PACING_DISPLAY && vblank_tick()) {   /* the clock restarts from here if it is needed later */
        QueryPerformanceCounter(&base);
        ticks = 0;
        return;
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    /* SSBU_BENCH_HZ=<hz>@<second> (benchmarks): from that second on, the clock runs at hz instead of
     * 60 - the game with it, as fast as the machine lets it, so that frames a second measure the
     * renderer's (or the game's) throughput instead of the clock */
    static long long hz = 60, bench_hz = -1;
    static double bench_at;
    if (bench_hz < 0) {
        const char *v = getenv("SSBU_BENCH_HZ");
        bench_hz = v ? atoll(v) : 0;
        const char *at = v ? strchr(v, '@') : NULL;
        bench_at = at ? atof(at + 1) : 0;
        if (bench_hz > 0) fprintf(stderr, "[display] benchmark: the clock at %lld Hz from %.0f s\n", bench_hz, bench_at);
    }
    if (bench_hz > 0 && hz != bench_hz && rt_now_ns() >= (u64)(bench_at * 1e9)) {
        hz = bench_hz;
        base = now;
        ticks = 0;
    }
    long long period = freq.QuadPart / hz;
    if (now.QuadPart - (base.QuadPart + ticks * freq.QuadPart / hz) > 2 * period) {   /* late by two refreshes: skip, don't burst */
        base = now;
        ticks = 0;
    }
    ticks++;
    long long due = base.QuadPart + ticks * freq.QuadPart / hz;
    for (;;) {
        QueryPerformanceCounter(&now);
        long long left = due - now.QuadPart;
        if (left <= 0) break;
        long long us = left * 1000000 / freq.QuadPart;
        if (us > 700 && timer) {
            LARGE_INTEGER wait = {.QuadPart = -(us - 500) * 10};   /* to half a millisecond before */
            if (SetWaitableTimer(timer, &wait, 0, NULL, NULL, FALSE)) { WaitForSingleObject(timer, 100); continue; }
        }
        YieldProcessor();
    }
}
