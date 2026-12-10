/* The start-up settings menu (gpu_menu.c): before the shaders' screen and the game, the window
 * shows display.ini's main settings to change with the keyboard, the mouse or a controller. */
#pragma once
#include "display.h"

/* On the start-up thread, first: returns when Start (F5), a click on Play or the 10 s without input started the game.
 * display.ini's menu = 0 or SSBU_MENU=0: returns at once. Linux only (Windows has no start-up phase). */
void menu_run(void);

/* The window's thread: while menu_active, its input, here instead of to the game. */
enum { MENU_UP, MENU_DOWN, MENU_LEFT, MENU_RIGHT, MENU_ACCEPT, MENU_BACK, MENU_CLICK,
       MENU_TAB,     /* the next page: Display, Network, Controls (Tab, a controller's right shoulder button) */
       MENU_CHAR,    /* a typed character (x), for the Network page's text rows */
       MENU_ERASE,   /* Backspace */
       MENU_TAB_PREV,   /* the page before (Shift+Tab, the left shoulder button) */
       MENU_PADKEY,     /* a pad's control pressed (x: pad_menu.h's PC_*) while the Controls page listens (menu_listening) */
       MENU_DELETE,     /* the Mods page's actions: Delete / the pad's west button, */
       MENU_FOLDER,     /* the north button (open the mods folder), */
       MENU_MOVE,       /* the right trigger (move a mod to another color); F and M typed come as MENU_CHAR */
       MENU_START,      /* play (Start / OPTIONS / +, F5): the only key that starts the game, besides a click on Play */
       MENU_SHARE,      /* the Mods page: shared in rooms hosted here or not (the left trigger; S typed comes as MENU_CHAR) */
       MENU_HOVER,      /* the mouse moved (x, y: its pixel in the window's drawable): the Mods page's grid selects the tile under it */
       MENU_REVIEW,     /* the Mods page: the selected mod's check (the normalizer) - a pad's Select / View / -, N typed comes as MENU_CHAR */
       MENU_NAME };     /* the Mods page: a color of the selected mod named (mod-per-slot-names) - R typed, as MENU_CHAR */
extern volatile int menu_active;
extern volatile int menu_typing;            /* the selected row takes text: Space types, not plays */
void menu_input(int event, int x, int y);   /* x, y: a click's pixel in the window's drawable */

/* In the game (F8 twice): the program started again on the Network page, its menu shown. Linux;
 * returns only if it cannot. */
void menu_restart_network(void);

/* After Play and before the game's thread starts (the shaders' screen): menu_prestart is set, and
 * Select+Start (or Esc) held for a second asks for the menu again - menu_back is set, the shaders
 * stop, and menu_restart_menu starts the program again on the menu, without its countdown. Linux. */
extern volatile int menu_prestart, menu_back;
extern volatile int menu_back_hold;   /* how long it is held so far, in ms (0: not), for the shaders' screen to say so */
void menu_restart_menu(void);   /* (also in the game: L + R + Select + Start held, hle_pad.c - the room left as F8 leaves it) */
#define MENU_BACK_HOLD_MS 1000
/* What the menus were used with last (the window's thread, and hle_pad.c in the game): the keyboard
 * or the mouse, or a pad of a kind - their hints name its buttons (the south one plays, the east one
 * goes back, the shoulders change pages). */
enum { MENU_KEYS, MENU_PAD_XBOX, MENU_PAD_PS, MENU_PAD_NINTENDO };
extern volatile int menu_device;

/* The Controls page's view of the pads (linux/window.c fills it while the menu is open): the pad used
 * last, its sticks (lx, ly, rx, ry), and whether the page waits for a control pressed - the pads then
 * press nothing in the menu, their next control going to it as MENU_PADKEY */
extern char menu_pad_name[96];
extern volatile int menu_axes[4];
extern volatile int menu_listening;
extern volatile int menu_sticks_still;
extern volatile int menu_stick_free;
extern volatile int menu_safe_held;     /* Shift or a pad's L+R held while the menu is up (linux/window.c): its first moments ask for the safe mode */    /* the Mods page's grid: the left stick moves its cursor (gpu_menu.c reads it), no direction pressed by it - the D-pad's still are */
/* The stick test's snapback fix (pad_snap.h), as the game will have it: on for the left, right stick (the
 * page sets it), the sticks after it (linux/window.c), and how many bounces it has ignored on each */
extern volatile int menu_snapback[2], menu_axes_game[4], menu_snap_count[2];   /* the sticks move nothing in the menu, the D-pad alone does (the dead zones' page: the sticks are tested there) */
extern volatile int menu_pad_kind_seen;   /* the kind of the pad seen last (MENU_PAD_*), keyboard in use or not */
/* The input display's preview (the Controls page): every pad's controls held (bits by pad_menu.h's PC_*), and the
 * triggers of the pad whose sticks are drawn (0..32767) - linux/window.c's, while the menu is open */
extern volatile unsigned long long menu_controls;
extern volatile int menu_triggers[2];

/* In the game, F9: the Network page in a window over the picture, to change the room - or host one,
 * or go offline - without leaving the game (net_switch; started again only for LAN mode). While it
 * is open the keyboard and the pads are its (menu_input), not the game's. Linux. */
extern volatile int menu_modal;
void menu_modal_toggle(void);                    /* F9 (the window's thread) */
int menu_modal_build(unsigned w, unsigned h);    /* the renderer, every frame: 1 when its quads are built (overlay_quads), w x h at 0, 0 */

/* ---- the model, without a window (tests/test_gpu_menu.py drives it) ---------------------- */
enum { ROW_MODE, ROW_SCALE, ROW_UPSCALE, ROW_SHARPNESS, ROW_VSYNC, ROW_WINDOW, ROW_RENDERER, ROW_PLAY, ROWS };
enum { MENU_OPEN, MENU_PLAY, MENU_KEEP };   /* MENU_KEEP: started as display.ini was (no input in time) */
typedef struct Menu {
    DisplaySettings s, initial;
    unsigned locked;
    int row, state, touched;
    double deadline;   /* seconds (now_s's clock) until it starts by itself, while untouched */
    double hint_until; /* accept on Play: "Press Start to play" shown until then */
} Menu;
typedef struct MenuRect { float x, y, w, h; } MenuRect;   /* a row's place on screen, from the last frame */
/* The Network page's list, as overlay_build_menu draws it: a room's Join button, from its row's right
 * end; the heading's Refresh button, the same */
#define MENU_JOIN_BUTTON 170
#define MENU_ICON_BUTTON 64

void menu_init(Menu *m, const DisplaySettings *now, unsigned locked, double now_s);
int menu_visible(const Menu *m, int row);                     /* Sharpness only with FSR */
const char *menu_label(int row);
void menu_value(const Menu *m, int row, char *out, unsigned n);   /* "Handheld (720p)", "75% (960 x 540)", "(set by SSBU_MODE)" ... */
int menu_recommends_fsr(const Menu *m);                      /* below 100% with linear upscaling */
int menu_changed(const Menu *m);                             /* a setting differs from the one it opened with */
/* The Play button's label: the key that plays ("^XM" a pad's Start, or "F5"), '\t', then "Play", or
 * "Apply and Play" when changed (any page's settings differ from what they were) */
void menu_play_label(int device, int changed, char *out, unsigned n);
void menu_event(Menu *m, int event, double now_s);
/* A click at (x, y) against the rows drawn (rects[row], value_x: where values start): the events it is */
void menu_click(Menu *m, const MenuRect rects[ROWS], float value_x, float x, float y, double now_s);
void menu_tick(Menu *m, double now_s);                        /* the countdown */
