/* The input display (openspec change input-display-overlay): a small panel over the game's picture with
 * player 1's sticks, buttons and triggers - drawn every frame by the renderer (overlay_build_input,
 * gpu_overlay_quads.c), never taking the input. F10 shows or hides it (linux/window.c); its settings are
 * display.ini's input_display* keys (gpu_display.c), changed on the start-up menu's Controls page.
 *
 * Here, without a window: the settings' keys read and written, the view of a pad the panel draws
 * (hle_pad.c fills it in the game, pad_menu.c for the menu's preview), and the trail's ring of recent
 * stick positions. tests/test_input_display.py drives it. */
#pragma once

/* ---- the settings (display.ini) ---- */
enum { IDC_BOTTOM_LEFT, IDC_BOTTOM_RIGHT, IDC_TOP_LEFT, IDC_TOP_RIGHT, IDC_COUNT };   /* input_display_corner */
enum { IDS_SMALL, IDS_MEDIUM, IDS_LARGE, IDS_COUNT };                                 /* input_display_size */

typedef struct InputDisplaySettings {
    int on;          /* input_display: drawn in the game */
    int corner;      /* IDC_* */
    int size;        /* IDS_* */
    int opacity;     /* percent, 25-100 */
    int deadzone;    /* each stick's dead zone as a ring */
    int raw;         /* the stick as the pad reports it (a white dot) */
    int game;        /* what the game gets of it, past the snapback fix and the dead zone (a green dot) */
    int percent;     /* their percentages under each stick */
    int trail;       /* a trail of the last quarter second behind each dot */
    int buttons;     /* the console's buttons and the triggers */
} InputDisplaySettings;

#define INPUT_DISPLAY_KEYS 10
void input_display_defaults(InputDisplaySettings *s);
/* One display.ini line: 1 when key is one of the input display's (a bad value leaves the setting as it was) */
int input_display_parse(InputDisplaySettings *s, const char *key, const char *value);
/* The keys whose values differ from was's (was NULL: all of them), and their values as display.ini has
 * them: how many */
int input_display_changed(const InputDisplaySettings *s, const InputDisplaySettings *was, const char *keys[INPUT_DISPLAY_KEYS],
                          char values[INPUT_DISPLAY_KEYS][16]);
const char *input_display_corner_name(int corner);   /* "Bottom left"... (the menu's) */
const char *input_display_size_name(int size);       /* "Small"... */

/* ---- what the panel draws of one pad ---- */
typedef struct PadView {
    int connected;
    char name[48];
    int raw[4];          /* lx, ly, rx, ry as the pad reports them (before the snapback fix): -32768..32767, +y down */
    int game[4];         /* what the game gets (past the snapback fix and the dead zone), +y down as raw */
    int trigger[2];      /* the triggers as the pad reports them: 0..32767 */
    int deadzone[2];     /* percent */
    int threshold;       /* percent of a trigger's travel that presses ZL / ZR */
    unsigned buttons;    /* the console's buttons (nn::hid::NpadButton bits 0-15) as the game gets them */
} PadView;

/* A stick past a dead zone (percent), as hle_pad.c's stick() gives it to the game: nothing inside, the rest
 * stretched over the whole travel, inside the circle; y keeps its direction */
void input_display_stick(int deadzone, int x, int y, int *ox, int *oy);

/* ---- the trail: recent positions, oldest first ---- */
#define PAD_TRAIL_N 128   /* (a sample every 2 ms: 256 ms) */
typedef struct PadTrail { int count; short raw[PAD_TRAIL_N][4], game[PAD_TRAIL_N][4]; } PadTrail;
typedef struct PadTrailRing { unsigned head, filled; short raw[PAD_TRAIL_N][4], game[PAD_TRAIL_N][4]; } PadTrailRing;
void pad_trail_clear(PadTrailRing *r);
void pad_trail_push(PadTrailRing *r, const int raw[4], const int game[4]);
void pad_trail_copy(const PadTrailRing *r, PadTrail *out);
