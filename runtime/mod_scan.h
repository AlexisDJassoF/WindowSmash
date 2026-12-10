/* The mods folder (mod_scan.c): mods/ next to save/ and cache/, a mod per folder in the ARCropolis
 * layout (files at data.arc's paths: fighter/mario/model/body/c03/...), '.' first for a disabled
 * one. What each mod is - its info.toml, the fighter and colors its paths are in, what kind of
 * files - which ones replace the same file (the first in alphabetical order wins), and the color
 * each one is moved to (mods/windowsmash.toml, or a folder name ending in -c0Y). And what the Mods
 * page does to them: enable, disable, delete, move, open the folder.
 *
 * No window here (tests/test_mod_menu.py drives it through mod_menu.c). Linux; on Windows the
 * folder is never read (no start-up menu there yet). */
#pragma once
#include <stdint.h>
#include <stddef.h>

#define MOD_MAX 240               /* (the menu scrolls 256 rows at most: the cards, the detail, the button) */
#define MOD_COLORS 8              /* c00..c07: the colors every fighter has */
#define MOD_SLOT_NAME_MAX 32      /* a color's name you give it, in bytes */

enum { MK_MODEL = 1, MK_PORTRAIT = 2, MK_VOICE = 4, MK_EFFECT = 8, MK_OTHER = 16 };   /* the kinds of its files */

typedef struct ModInfo {
    char dir[128];                /* its folder's name in mods/ ('.' first: disabled) */
    char key[128];                /* the name without the '.': what windowsmash.toml calls it */
    char name[96], authors[96], version[32], description[256];   /* info.toml's, the name else the folder's */
    int enabled;
    char fighter[24];             /* the fighter its files are of ("palutena"; the first one of several; "" none) */
    int fighters;                 /* how many fighters it touches */
    unsigned colors;              /* that fighter's colors it loads (bit i: c0i): those its paths are in, less the ones off */
    unsigned all_colors;          /* that fighter's colors it brings a skin for, off or not: a body (model/body/c0X) or portraits
                                   * the game has per color; of a mod of one fighter with none, every color its paths are in */
    unsigned dep_colors;          /* its fighter's other colors its paths are in (accessories, its boss, effects...): no skin,
                                   * their files go with its skins (mod_color_plan; mod-self-contained-colors) */
    unsigned off;                 /* its colors left out (windowsmash.toml's <f>.c0X = "off"): none of their files load */
    int high_colors;              /* paths in c08 or above (new colors: not supported) */
    int has_config, has_stream;   /* config.json; stream: files (music) */
    char preview[16];             /* its preview.png's name as on disk (its case kept), "" none */
    unsigned kinds;               /* MK_* */
    int gameplay;                 /* a file outside the visual paths: it can change how the game plays */
    int files;                    /* its data files (info.toml, preview.png, config.json... not counted) */
    signed char to[MOD_COLORS];   /* where each of its colors goes (-1: where it is) */
    /* the name you gave each of its own colors (windowsmash.toml's <f>.c0X.name; mod-per-slot-names): over
     * the one its name files give it, or the game's; by its own color, so it goes where the color goes. "" none */
    char slot_name[MOD_COLORS][MOD_SLOT_NAME_MAX + 1];
    int order;              /* windowsmash.toml's order = N (a room's: the host's order, 1 first; 0 none): the list in that order */
    int from_name;                /* the move comes from the folder's name (-c0Y), not windowsmash.toml */
    int conflicts;                /* its files that a mod before it replaces too (only enabled mods) */
    char conflict_with[96];       /* the first such mod's name */
    /* A skin over another (mod-slot-overlap-and-split): another enabled skin of the same single fighter
     * loads in one of its colors as loaded. The files of those colors are not counted in conflicts. */
    unsigned overlap;             /* its colors as loaded (bit i: c0i) that another enabled skin loads too */
    char overlap_with[96];        /* the first such mod's name */
    int overlap_shown;            /* 1: in at least one of them it is the one the game shows (first in order) */
    int no_share;                 /* windowsmash.toml's share = false: not given to those who join a room hosted here */
    char url[256], url_sha256[65];   /* info.toml's url and url_sha256: where the mod comes from (a .zip) and its SHA-256 */
    char **paths;                 /* its data files, lower case, '/' between */
    char **real;                  /* the same as they are on disk (case kept) */
    int npaths;
} ModInfo;

typedef struct ModList {
    char root[512];               /* the mods folder */
    int off;                      /* SSBU_MODS=0: the folder is not read */
    int n;
    ModInfo mods[MOD_MAX];        /* in alphabetical order (of key, ignoring case) */
} ModList;

/* data_root's mods/ (SSBU_DATA_ROOT, else next to save/) */
const char *mod_root(char *out, size_t n);
/* The folder a mods folder's caches go in (cache/mods there): a profile's (mods_profiles/<n>, mods_join/<n>,
 * openspec host-mod-profiles) the folder mods_profiles/ or mods_join/ is in, the same as mods/'s; any other
 * root's parent ("." for a bare name). The caches are keyed by the mods' content, so profiles share them. */
const char *mod_data_root(const char *root, char *out, size_t n);
/* A root's tag: 16 hex digits of FNV-1a of its path (made absolute when it exists), for what is kept per
 * mods folder in the shared cache (hashes-<tag>.txt, moved/<tag>/) */
void mod_root_tag(const char *root, char out[17]);
/* A host's profile (a folder right inside mods_join/): read only - the actions below refuse it
 * ("Duplicate this profile to edit it"); it is made again when that host's mods are accepted */
int mod_root_read_only(const char *root);
/* Reads root (created if missing): 1 read, 0 not (the list then empty). Frees what was there. */
int mod_scan(ModList *l, const char *root);
void mod_list_free(ModList *l);
int mod_find(const ModList *l, const char *key);   /* the index of the mod called key, or -1 */

/* The color c of the mod's fighter is loaded as (c itself when not moved) */
int mod_color_to(const ModInfo *m, int c);
/* A path of the mod as it is loaded: its color moved (fighter/<f>/.../c0X/..., chara_N_<f>_0X.bntx) */
void mod_dest_path(const ModInfo *m, const char *path, char *out, size_t n);
/* The fighter and color a path is of: 1 if it is one (color: its number, 8 and over too) */
int mod_path_color(const char *path, char *fighter, size_t n, int *color);
/* The fighter a path is of (its color's, or fighter/<f>/... without one): 1 if it is one's */
int mod_path_fighter(const char *path, char *fighter, size_t n);
/* Whether mod m's config.json lists path under "new-dir-files" (case-insensitive): 1 yes, 0 no */
int mod_config_has_new_file(const char *root, const ModInfo *m, const char *path);

/* The actions; each 1 done (and the list read again), else 0 with why into err */
int mod_set_enabled(ModList *l, int i, int on, char *err, size_t n);   /* the folder renamed, '.' added or taken off */
int mod_delete(ModList *l, int i, char *err, size_t n);                /* the folder and all in it (only inside its mods folder:
                                                                          * mods/ or a custom profile's, never a host's) */
/* Its colors moved by delta (all of them together, inside c00..c07). Another mod at the destination is
 * left as it is (the menu asks first: mod_occupants). Saved in windowsmash.toml. */
int mod_move(ModList *l, int i, int delta, char *err, size_t n);
/* One of its colors (c, loaded, not left out) moved alone to color to, the others where they are; if
 * another of its colors loads at to, the two swap. Each where the game's body is the one c (or the
 * swapped one) was made for. Saved in windowsmash.toml. */
int mod_can_move_slot(const ModList *l, int i, int c, int to);
int mod_move_slot(ModList *l, int i, int c, int to, char *err, size_t n);
/* The other enabled skins of mod i's fighter that load in any of the colors want (as loaded): their
 * indices into who and, in where, which of want each loads; how many (max at most) */
int mod_occupants(const ModList *l, int i, unsigned want, int *who, unsigned *where, int max);
/* delta keeps all its colors in c00..c07, each where the game's fighter has the body (skeleton) of the
 * color the mod was made for - Inkling's even colors are the girl and odd ones the boy, and a girl's model
 * on the boy's animations hangs the fight's loading */
int mod_can_move(const ModList *l, int i, int delta);
/* The game's body of fighter f's color c (a hash of its model.nusktb), 0 not known: the runtime's (the
 * game's data.arc); NULL, every color has the same */
extern uint64_t (*mod_body_hook)(const char *fighter, int color);
/* The game's own file of data.arc by its path (malloc'd, NULL none): the runtime's, for mod_prc_move */
extern void *(*mod_game_file_hook)(const char *path, uint64_t *size);
/* A param file (.prc) of a mod whose colors move, in a path with no color (fighter/common/param/effect.prc:
 * Inkling's ink, a color an entry of its lists): each list of 8 entries (a color each) that the mod changed
 * at a color it moves, that entry taken to where the color goes, and the color left given back the game's.
 * mine and game: the mod's file and the game's, the same layout (else nothing done). to: the colors' moves
 * (-1 none). The entries moved (mine changed in place), 0 none. */
int mod_prc_move(unsigned char *mine, size_t n, const unsigned char *game, size_t gn, const signed char to[8]);
/* The same for a layout (layout.arc, a SARC of BFLYT/BFLAN: the fight's HUD, Inkling's ink behind the
 * portrait): an animation whose frames 0-7 are the eight colors (a curve's value a color), the frames the
 * mod changed at a color it moves taken to where the color goes. The curves matched by their pane,
 * target and kind. The keys moved, 0 none. */
int mod_layout_move(unsigned char *mine, size_t n, const unsigned char *game, size_t gn, const signed char to[8]);
/* The other enabled mod of the same fighter at the mod's colors moved by delta, or -1 */
int mod_occupant(const ModList *l, int i, int delta);
/* Whether mod m has files of its fighter in no color (fighter/<f>/param/..., effects...): those that stop
 * loading while any of its colors is left out (mod_path_off) */
int mod_has_shared_files(const ModInfo *m);
int mod_open_folder(const char *path);   /* the system's file manager on it, not waited for */
/* Shared in a room hosted here (on) or not: windowsmash.toml's share = false */
int mod_set_shared(ModList *l, int i, int on, char *err, size_t n);
int mod_slots_save(const ModList *l);    /* windowsmash.toml from the list: 1 written */
/* Color c of the mod (one its paths are in) left out (off) or taken back; saved in windowsmash.toml */
int mod_set_slot_off(ModList *l, int i, int c, int off, char *err, size_t n);
/* The name of its own color c (one of its skins) as you give it ("" or only spaces: none, its own or the
 * game's again), its spaces at the ends taken off; saved in windowsmash.toml (<f>.c0X.name) */
int mod_set_slot_name(ModList *l, int i, int c, const char *name, char *err, size_t n);
/* A UTF-8 text cut to fit: a character cut in two at its end left out */
void mod_utf8_whole(char *s);
/* Whether path, one of the mod's, does not load because of the colors left out: one of an off color, or
 * of its fighter but of no color (it would change the colors left out too) while any color is off */
int mod_path_off(const ModInfo *m, const char *path);

/* Each color whole (mod-self-contained-colors): for a mod of one fighter with more than one skin, or with
 * files in colors it has no skin in, what each of its skins X gets as its own - the files of its reference
 * color (its skin with the most model files) it does not bring in X that the game has the same in both
 * (a color's sound: both halves or neither; "shared"), and the files of its colors with no skin at X's
 * place ("dep"). Worked out from the mod and the game (mod_game_file_hook), kept in
 * cache/mods/colors/<its hash>/plan.txt ("c0X\t<dest, not moved>\t<its path>\tshared|dep", a line each);
 * the mod's folder is never written. *out malloc'd (mod_color_plan_free), *ref its reference color; the
 * count, 0 none. mod_load_list loads them as files of X: moved with it, off with it. */
typedef struct ModColorFile { int color; char *dest; int src; int dep; } ModColorFile;   /* src: its index in paths */
int mod_color_plan(const ModList *l, const ModInfo *m, ModColorFile **out, int *ref);
void mod_color_plan_free(ModColorFile *v, int n);
/* cache/mods/colors/ of mods no longer in the folder (or changed since) removed: how many */
int mod_colors_tidy(const ModList *l);
/* The same against the mods' content hashes given (every profile's), root any of them */
int mod_colors_tidy_known(const char *root, const uint64_t *hashes, int n);

/* What the game loads (mod_arc.h): every enabled mod's data files at their paths as loaded, each
 * path once, the first mod in order winning (the others' logged); *out malloc'd, mod_load_free
 * frees it. The count, 0 with none. */
struct ModArcFile;
int mod_load_list(const ModList *l, struct ModArcFile **out);
/* The same with the fighters' names (mod_names.h) of two lists made together (a room's and the player's own):
 * l's name files read into names, not loaded - the caller's mod_names_finish makes them, after both (the
 * first list added naming a color first wins). names NULL: as mod_load_list with mod_names_on() off. */
struct ModNames;
int mod_load_list_names(const ModList *l, struct ModArcFile **out, struct ModNames *names);
void mod_load_free(struct ModArcFile *files, int n);
/* The banks of a mod's own in the list (bank_id set): their IDs given again, in its order, none twice
 * (two lists put together: the room's and the player's own) */
void mod_load_bank_ids(struct ModArcFile *files, int n);
/* Each color's sound whole: a .nus3audio and its .nus3bank served from two different mods - neither
 * loads (logged), the game's stays. The files left (in place, in order); their count */
int mod_load_audio_pairs(struct ModArcFile *files, int n);

/* The netplay warning (mod-loading's "Aviso de netplay"): the enabled mods that change more than looks,
 * named, into out - 1 if there is one, else 0 and out "" */
int mod_gameplay_warning(const ModList *l, char *out, size_t n);

/* What kind of file a mod's path is (MK_*): MK_OTHER is one that can change how the game plays */
unsigned mod_path_kind(const char *path);

/* The fighter's name to show ("murabito": "Villager"); the internal one when not known */
const char *mod_fighter_name(const char *internal);
/* A fighter whose colors are different characters (Steve and Alex, the Koopalings...): moving a
 * skin between them can leave the voice or the effects of the other */
int mod_fighter_varied(const char *internal);
