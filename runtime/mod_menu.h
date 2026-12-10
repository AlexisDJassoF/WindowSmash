/* The start-up menu's Mods page (mod_menu.c). First a grid of the fighters (mod_roster.h), in the
 * order of Smash's character select, then Other: each tile in colour with a green frame and how many
 * of its mods are enabled, dimmed with only disabled ones, grey with none, marked for a problem of
 * colors (two enabled mods in one, c08+) or a warning (more than looks, music, config.json, files
 * another mod replaces too). The left stick moves a cursor freely over it (mod_menu_cursor), the
 * D-pad and the arrows go tile by tile, the mouse selects the tile under it; A (Enter) or a click
 * opens the tile's page: its eight colors, its mods as cards and the selected one's detail beside
 * them, and B (Esc) goes back to the grid. There, A enables or disables the mod, X (Delete) asks
 * whether to delete it - Cancel chosen when the question opens -, the right trigger (M) moves it to
 * another color of its fighter (left/right, A places it there, B cancels; placed on a color another
 * skin loads, a question asks what to do with that one - mod-slot-overlap-and-split). A mod of several
 * colors (a pack) has an accordion (mod-slot-accordion): right opens it (closing another), left closes
 * it; each of its colors is a row under its card - A turns that color on or off (mod-normalizer's
 * slots), the right trigger moves it alone (left/right, A places it, B cancels: back to its row), the
 * preview shows it. The left trigger (S)
 * shares it in the rooms hosted here or not (netplay-mod-sync); and Y (F) opens the folder on both.
 * Changes apply at the next Play.
 *
 * The model has no window (tests/test_mod_menu.py drives it); gpu_menu.c feeds it the menu's events
 * and the stick, and draws the rows it describes. */
#pragma once
#include "mod_cache.h"
#include "mod_profile.h"
#include "mod_recovery.h"
#include "mod_roster.h"
#include "mod_scan.h"

#define MENU_MAX_ROWS 256   /* the rows the menu scrolls, at most (an accordion that would pass them does not open) */

enum { MOD_EV_NONE, MOD_EV_BACK, MOD_EV_OPEN_FOLDER,
       MOD_EV_NO_MODS };   /* what mod_menu_event says to do (the recovery's: start without mods, this once) */
enum { REC_OPT_DISABLE, REC_OPT_LAST_GOOD, REC_OPT_NO_MODS, REC_OPT_IGNORE };   /* the recovery's choices */
enum { NORM_OPT_FIX, NORM_OPT_DISABLE, NORM_OPT_KEEP, NORM_OPT_FIX_ALL,           /* the normalizer's: a mod's question */
       NORM_OPT_SUM_FIX, NORM_OPT_SUM_REVIEW, NORM_OPT_SUM_KEEP };                  /* and the summary's, with many to ask */
#define NORM_SUMMARY 3    /* more mods than this to ask about: one question for them all first */
enum { NORM_NONE, NORM_PENDING, NORM_FIXED, NORM_KEPT,   /* a mod's check: nothing to say, not chosen yet, fixed, left as it is, */
       NORM_HOST };                                        /* the corrections its host plays it with (a room's mod: never asked) */
/* The placement's question (mod-slot-overlap-and-split): a skin placed on a color another enabled skin of
 * its fighter loads - leave that color of the other out (or disable it, if it is its only one), swap the
 * two, place it anyway (both there: the overlap's mark), cancel */
enum { PLACE_OPT_LEAVE_OUT, PLACE_OPT_DISABLE, PLACE_OPT_SWAP, PLACE_OPT_ANYWAY, PLACE_OPT_CANCEL };
#define PLACE_MAX 8       /* the other skins asked about for one placement, at most */
enum { MOVING_NO, MOVING_MOD, MOVING_COLOR };   /* ModMenu.moving */
/* The profile bar's actions (host-mod-profiles): New (a copy of My mods), Duplicate (of the one shown),
 * Rename, Delete - the ones its kind has - and the actions' question's Cancel */
enum { PROF_ACT_NEW, PROF_ACT_DUPLICATE, PROF_ACT_RENAME, PROF_ACT_DELETE, PROF_ACT_CANCEL };
#define RO_NOTE "Duplicate this profile to edit it"   /* a host's profile: what any change says */
/* The colors row's transitions (mod-slot-overlap-and-split D9), in seconds: a box's slide (ease-out), the
 * chosen color's lift, the landing's flash */
#define ANIM_SLIDE 0.12f
#define ANIM_LIFT 0.12f
#define ANIM_FLASH 0.25f

/* A tile's mods, counted when the folder is read: the marks from the enabled ones alone */
typedef struct RosterSum {
    int on, off;              /* its mods (and rooms' mods, in Other) enabled, disabled */
    char mark;                /* 'x' a problem of colors (c08+), 'o' a skin over another, '!' a warning, 0 none (in that order) */
    char why[120];            /* the first one's reason */
} RosterSum;

/* The cursor: tiles a second with the stick all the way (its speed the tilt squared), slowed to
 * CURSOR_BRAKE times that within CURSOR_BRAKE_R of a tile's centre */
#define CURSOR_VEL 7.0f
#define CURSOR_BRAKE 0.55f
#define CURSOR_BRAKE_R 0.25f
#define CURSOR_MIN_DEADZONE 10   /* (percent: a stick at rest drifts, controllers.ini's 0 or not) */

typedef struct ModMenu {
    ModList *l;
    int level;                /* 0 the grid, 1 a tile's page */
    int tile;                 /* the tile selected (the grid) or open (its page) */
    float cur_x, cur_y;       /* the cursor, in tiles (0, 0 the first one's corner) */
    int cols;                 /* the grid's columns, as the view drew it last */
    int cursor_shown;         /* 0 while the mouse is used */
    unsigned char tile_of[MOD_MAX];
    RosterSum sum[ROSTER_TILES];
    int page[MOD_MAX], npage, pmods;   /* the page's items (its mods), how many mods */
    int sel;                  /* the mod selected (-1: none) */
    int sel_c;                /* its row: -1 its card, else one of its own colors (c of all_colors) in its accordion */
    int open;                 /* the mod whose accordion is open (-1 none); open_key: its key, kept over a reload */
    char open_key[128];
    uint64_t in_use;          /* the host whose room mods this start uses (SSBU_ROOM_MODS), 0 none */
    int in_use_mode;
    int on_button;            /* Open Mods Folder selected instead */
    int dialog, dialog_sel;   /* 1 the delete question open (0 Cancel, 1 Delete: a mod's, or the profile's when on_bar);
                               * 2 the recovery's (an option of rec_opts); 3 the normalizer's (an option of norm_opts);
                               * 4 the placement's (an option of place_opts); 5 renaming the profile (0 Cancel, 1 Rename;
                               * the text typed in prof_text); 6 the profile's actions (an option of prof_acts);
                               * 7 naming one of the selected mod's colors (0 Cancel, 1 Save; name_c, the text in name_text) */
    /* the profile bar (host-mod-profiles), above the grid: the profiles, the one shown (its folder is l->root) */
    ModProfile profs[PROFILES_MAX];
    int nprofs, prof;
    int on_bar;               /* the bar selected (the grid's level: up from its first row) */
    char own_root[512];       /* My mods' folder (mods/): the profiles' are beside it */
    int prof_acts[5], nprof_acts;
    char prof_text[PROFILE_NAME_MAX + 1];   /* the rename's text */
    int name_c;               /* dialog 7: the mod's own color named */
    char name_text[MOD_SLOT_NAME_MAX + 1];   /* its name typed (UTF-8) */
    char name_own[96];        /* the name its name files give it ("" none: the game's), what an empty one leaves */
    int name_key, name_col, name_shift;   /* the on-screen keyboard's key chosen (mod_menu_keyboard's order), the column
                                           * it came from, the letters in capitals */
    char host_profile[160];   /* netplay.ini's host_profile (the caller's; a profile renamed or deleted changes it) */
    int profiles_changed;     /* a profile made, renamed or deleted since the caller last looked (the Network page lists them again) */
    Recovery rec;             /* the recovery's: what happened last time (mod_recovery.h) */
    char rec_dir[1024];       /* (cache/mods: last_good.txt) */
    int rec_opts[4], nrec_opts;
    int norm_on;              /* the normalizer's checks shown (mod_menu_normalize) */
    unsigned char norm[MOD_MAX];                 /* each mod's check: NORM_* */
    unsigned short norm_fix[MOD_MAX], norm_warn[MOD_MAX];   /* its corrections, its warnings */
    char norm_q[MOD_MAX][128];                   /* the mods whose question is to come (their keys), in order */
    int norm_n, norm_at, norm_review;            /* how many, the one asked now; 1: asked from its detail */
    int norm_summary;                            /* 1: the summary's question comes (or is open) first */
    int norm_opts[4], nnorm_opts;
    char norm_text[700];      /* the question's title and text */
    int moving, delta;        /* MOVING_*: the selected mod, all its colors by delta so far; or one of them (slot_at) to slot_to */
    int slot_at;              /* MOVING_COLOR: the mod's own color moved alone (-1 otherwise) */
    int slot_to;              /* MOVING_COLOR: where that color goes (another of its own there: the two swap) */
    /* the placement waiting for its question's answers: the mod, all its colors by pend_delta or its color
     * pend_c to pend_to; the other skins there (keys) and which of their colors as loaded, the one asked now */
    char pend_key[128];
    int pend_color, pend_delta, pend_c, pend_to;
    char place_key[PLACE_MAX][128];
    unsigned place_where[PLACE_MAX];
    int place_n, place_at;
    int place_opts[4], nplace_opts;
    char place_done[160];     /* what the answers did so far (", B's color 7 left out"), for the note */
    /* the colors row's transitions: the selected mod's boxes, by its own color c (mod_menu_tick) */
    int anim_sel;             /* the mod they are of (another selected: they start where they are) */
    float anim_x[MOD_COLORS], anim_from[MOD_COLORS];   /* where box c is drawn and where its slide began (in colors) */
    int anim_to[MOD_COLORS];  /* where it goes (-1: no box) */
    float anim_t;             /* the slide's time so far (ANIM_SLIDE and over: done) */
    float anim_lift;          /* 0-1: the chosen color's box lifted, the others dimmed (MOVING_COLOR) */
    int anim_lift_c;          /* the color lifted */
    float anim_flash;         /* the landing's time left; anim_flash_mask: its colors */
    unsigned anim_flash_mask;
    char note[200];           /* what the last action did, for the footer ('!' first: it failed) */
} ModMenu;

void mod_menu_init(ModMenu *m, ModList *l);
/* The colors row's transitions moved on by dt seconds (each frame, before the rows are asked for): 1 while
 * something still moves */
int mod_menu_tick(ModMenu *m, float dt);
void mod_menu_reload(ModMenu *m);   /* the folder read again, the same mod selected */
/* MENU_UP/DOWN/LEFT/RIGHT/ACCEPT/BACK/DELETE/FOLDER/MOVE/SHARE/REVIEW, or MENU_CHAR c (f, m, s, n): a MOD_EV_* */
int mod_menu_event(ModMenu *m, int event, int c);

/* The grid (level 0): the stick, as controllers.ini's dead zone (percent,
 * CURSOR_MIN_DEADZONE at least) leaves SDL's x, y (y down), into ax, ay in [-1, 1]; the cursor moved
 * by it for dt seconds, the tile under it selected; the mouse over a tile (it selects it, the cursor
 * hidden until the stick or the D-pad); a click on one (its page opened: a MOD_EV_*); the columns
 * the view drew */
int mod_menu_grid(const ModMenu *m);
void mod_menu_stick(int x, int y, int deadzone, float *ax, float *ay);
void mod_menu_cursor(ModMenu *m, float ax, float ay, float dt);
void mod_menu_hover(ModMenu *m, int tile);
int mod_menu_click_tile(ModMenu *m, int tile);
void mod_menu_set_cols(ModMenu *m, int cols);

/* The rows gfx_menu draws (keys: 8, the seventh the review's, the eighth naming a color). The grid: '\23' (every tile, the cursor, the label), then the button. A
 * tile's page: its colors ('\24', not in Other's), a card per mod (or a note when there are none) - the
 * open accordion's colors ('\25') under its card -, the detail (a picture beside them), then the button. keys: what the hints name - accept, delete, move, open the folder,
 * back, share (a pad's "^XS"... or a key) */
int mod_menu_rows(const ModMenu *m);
int mod_menu_button_row(const ModMenu *m);
int mod_menu_selected_row(const ModMenu *m);
void mod_menu_row(const ModMenu *m, int row, const char *const keys[8], char *label, unsigned ln, char *value, unsigned vn);
/* The recovery (mod_recovery.h): after a failed session (or the safe mode) its question opens over the
 * page, on the suspect's tile - disable the suspect (chosen at first, when there is one), back to the
 * last mods that worked (those enabled since are disabled), start without mods this once
 * (MOD_EV_NO_MODS; chosen at first in the safe mode), ignore (B, Esc). dir: cache/mods. */
void mod_menu_recovery(ModMenu *m, const Recovery *r, const char *dir);
/* The normalizer (mod_normalize.h): each mod's check shown (its detail, its tile's mark), and a question
 * for each enabled mod with something to fix or say and nothing chosen yet, one after the other (after the
 * recovery's) - Fix (chosen at first, when there is something to fix), Disable, Leave as is, and Fix all
 * with more than three; B (Esc) leaves it as it is this once, unsaid. With more than NORM_SUMMARY mods
 * to ask about, one question first: Fix all (the ones with fixes fixed, the ones with warnings only left as
 * they are), Review one by one (then each one's), Leave all as is; B: all as they are this once. The selected mod's (MENU_REVIEW, N)
 * asks again. 1 a question is open or to come. */
int mod_menu_normalize(ModMenu *m);
/* The question open, for overlay_menu_dialog: its text ('\t' between the title and the question, then
 * '\t' and its buttons' labels with '|' between them: none, Cancel and Delete) */
void mod_menu_dialog_text(const ModMenu *m, char *out, unsigned n);
/* A click on row (its card or color selected; on its tag, toggled; on a pack's card already selected, its
 * accordion opened or closed) or on the question's
 * buttons (which: 0 Cancel, 1 Delete): a MOD_EV_* */
int mod_menu_click_row(ModMenu *m, int row, int on_tag);
int mod_menu_click_dialog(ModMenu *m, int which);
/* Naming a color (dialog 7): the on-screen keyboard, for overlay_menu_keyboard - its rows ('\n' between them,
 * '|' between the keys: 4 of 10 characters, then Shift, Space, Erase, Save) and the key chosen; -1 none open.
 * A click on its key k (in that order): pressed. */
int mod_menu_keyboard(const ModMenu *m, char *out, unsigned n);
int mod_menu_click_key(ModMenu *m, int k);
/* A click on the detail's k-th action (in the order its hints name them) or on a page's color c (the
 * selected mod moved there: A or "place it here" leaves it) */
int mod_menu_click_action(ModMenu *m, int k);
int mod_menu_click_color(ModMenu *m, int c);
/* The selected mod's accordion, for the footer's hint: 0 none (one color, moving, a question), 1 closed
 * (right opens it), 2 open (left closes it) */
int mod_menu_accordion(const ModMenu *m);
/* The profile bar (level 0, its row 0 - '\26'; mod_menu_row): left/right or its arrows show another profile (the
 * folder read: the grid, the pages and the checks are of it); A its actions (a question), X deletes it (a question,
 * Cancel chosen). A click on it: k 0 the left arrow, 1 the right one, 2.. its buttons in the order the row names
 * them. A host's profile is read only: changing a mod of it says RO_NOTE. */
int mod_menu_click_bar(ModMenu *m, int k);
/* The profile shown: v's index (the folder read again); 1 changed */
int mod_menu_set_profile(ModMenu *m, int k);
/* The bar's profile's detail line, as the Network page's Room mods row says it too: "12 mods, 340 MB, 2 affect
 * gameplay"; the warning (a host's not joined for HOST_WARN_DAYS: "41 days since you joined - deleting frees 120 MB"),
 * "" none */
void mod_profile_summary(const ModProfile *p, char *out, unsigned n);
void mod_profile_warning(const ModProfile *p, long long now, char *out, unsigned n);
/* text as the overlay's font draws it (printable ASCII: accented letters without their accents) */
void mod_ascii(const char *text, char *out, unsigned n);
