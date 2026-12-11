/* The mods normalizer (openspec change mod-normalizer): what each mod would need to load cleanly, found
 * by reading its files and the game's, and never written into mods/. A mod's report is a list of
 * findings, each about one of its files:
 *   applied   - a rule the loader always applies (it avoids a known hang or a silent voice)
 *   fixable   - a correction the player can take for the whole mod (Fix), or not (Leave as is)
 *   warning   - nothing to correct; said so the player can decide
 * and what the correction does: serve the file at another path (rename), serve new bytes at its path
 * (replace: a bank with the mod's own ID), add a path (a copy of the game's bank), or not serve it (hide).
 *
 * mod_normalize_analyze is pure: the same files, game and NORMALIZE_VERSION give the same report.
 * The game's files come through mod_game_file_hook (mod_scan.h). No window, no data.arc here
 * (tests/test_mod_normalize.py drives it with a made-up game). */
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "mod_scan.h"

#define NORMALIZE_VERSION 6   /* (raise it when a rule changes: the reports kept are made again; 2: game databases; 3: empty files, undeclared new textures, old-version .prc; 4: config.txt JSON fallback; 5: missing .numshexb with extra meshes; 6: a bank of its own always applied) */

enum { NF_APPLIED, NF_FIXABLE, NF_WARNING };
enum { NFIX_NONE, NFIX_RENAME, NFIX_REPLACE, NFIX_ADD, NFIX_HIDE };
enum {
    NR_REGION = 1,     /* vc_<f>_c0X+us_en.nus3audio: ARCropolis' region suffix -> the path without it */
    NR_NO_SLOT,        /* vc_<f>.nus3audio in a mod of one color -> vc_<f>_c0X (else: every color's voice) */
    NR_OWN_BANK,       /* a color's sound from the mod: its bank gets an ID of the mod's own - applied always
                        * (mod-room-consistency: a voice on an ID other colors share hung a room's match loading) */
    NR_TRACKS,         /* the sounds (AUDIINDX) fewer than the bank's (TONE) */
    NR_DAMAGED,        /* a .nus3audio/.nus3bank that cannot be read */
    NR_ALL_COLORS,     /* a file of the fighter of no color: it changes every color */
    NR_CHEER,          /* a crowd cheer: the game's stays (mod-support 1.4j) */
    NR_DATABASE,       /* a game database (music, series, stages...) naming what the mod brings that cannot load
                        * (stream: music, a series icon not in the game): the game waits for it at start */
    NR_EMPTY,          /* a 0-byte file (damaged/incomplete download): cannot load */
    NR_MISSING_TEX,    /* a .numatb naming a new .nutexb not listed in config.json: can hang match loading */
    NR_OLD_PRC,        /* a .prc missing keys from this game version: can hang match loading */
    NR_MISSING_MESHEX, /* a .numshb with more meshes than the game's .numshexb and no .numshexb of its own */
};
#define NR_LAST NR_MISSING_MESHEX

typedef struct ModFinding {
    int file;          /* the mod's path index (ModInfo.paths), -1 none */
    int rule, kind, fix;
    char served[256];  /* the path served (rename, replace, add), "" none */
    char text[200];    /* what to tell the player */
} ModFinding;

typedef struct ModReport {
    int n, fixable, warnings;
    ModFinding *v;
} ModReport;

/* Mod m's report (root: the mods folder its folder is in). 1 done (out filled: free with
 * mod_report_free), 0 out of memory. */
int mod_normalize_analyze(const ModInfo *m, const char *root, ModReport *out);
void mod_report_free(ModReport *r);

/* ---- what is kept: cache/mods next to mods/ (mod_data_root's cache/mods: a profile's the same) -----
 *   normalized/<hash>-v<NORMALIZE_VERSION>/report.txt     a mod's report ("<kind>\t<rule>\t<fix>\t<path>\t<served>\t<text>")
 *   normalized/<hash>-v<NORMALIZE_VERSION>/manifest.txt   its corrections, once Fix was chosen ("<fix>\t<rule>\t<path>\t<served>")
 *   normalized/<hash>-v<NORMALIZE_VERSION>/<served path>  the files it adds (a copy of the game's bank)
 *   verdicts.txt                                          "<hash>\t<fix|keep>\t<folder>" a line
 * Nothing is ever written into mods/. */
enum { VERDICT_NONE, VERDICT_FIX, VERDICT_KEEP };
void mod_normalize_cache(const char *mods_root, char *out, size_t n);
/* A mod's identity for the normalizer: its files' paths, sizes and dates (not its folder's name, nor
 * its colors left out or moved) */
uint64_t mod_content_hash(const ModInfo *m, const char *root);
int mod_verdict_get(const char *mods_root, uint64_t hash);
/* VERDICT_NONE forgets it. 1 written */
int mod_verdict_set(const char *mods_root, uint64_t hash, int verdict, const char *key);
/* The mod's report: the one kept for its hash, else analyzed now and kept. 1 done (free with mod_report_free) */
int mod_report_get(const ModInfo *m, const char *root, uint64_t hash, ModReport *out);
/* The player chose for the mod: its verdict kept, and its corrections written (FIX) or taken away. 1 done */
int mod_normalize_decide(const ModInfo *m, const char *root, int verdict, char *err, size_t n);
/* The corrections the loader applies to mod m: its verdict FIX's fixable findings (or its room's plan), and
 * always its banks of its own (NR_OWN_BANK, applied whatever the verdict or the host's plan), the files it
 * adds at <dir>/<served>, made now if missing (the game's files through mod_game_file_hook). 1 there are
 * some (free with mod_report_free), 0 none: the mod loads as it is */
int mod_plan_get(const ModInfo *m, const char *root, uint64_t hash, ModReport *plan, char *dir, size_t n);
/* A room's plan (openspec room-mod-normalization): the corrections a host plays mod m with, as the
 * manifest carries them - a line each, "<fix> <rule> <path> <served>" (served "-" for none), only for
 * paths it loads (its colors left out are not). Its length, 0 none (not fixed, nothing to correct).
 * Who joins writes it as <mod's view>/.normalize: mod_plan_get then uses it in place of a verdict, and so
 * does this - a room's mod hosted again (a host's profile, a copy of it) carries its host's plan on. */
int mod_plan_text(const ModInfo *m, const char *root, char *out, size_t n);
#define NORMALIZE_PLAN_FILE ".normalize"
/* Whether mod m (in root) has its host's plan in its folder: a room's mod, its corrections the host's (never asked) */
int mod_room_plan_has(const ModInfo *m, const char *root);
/* One line of a plan, read and checked as far as the normalizer knows (fix and rule known, a served
 * path when the fix needs one): 1 */
int mod_plan_line(const char *line, int *fix, int *rule, char *path, size_t pn, char *served, size_t sn);

/* The enabled mods with something to say (a fixable finding or a warning) and no verdict yet: their indexes
 * into idx (at most max), how many */
int mod_normalize_pending(const ModList *l, int *idx, int max);
/* normalized/ folders and verdicts.txt lines of no mod of l any more: gone. How many folders */
int mod_normalize_tidy(const ModList *l);
/* The same against the mods' content hashes given (every profile's: their caches are shared), root any of them */
int mod_normalize_tidy_known(const char *root, const uint64_t *hashes, int n);

/* The parts of the sound files the rules read; exposed for the tests and the loader */
/* A .nus3audio's sounds (AUDIINDX), -1 not one or damaged (a sound past PACK) */
int nus3audio_count(const unsigned char *b, size_t n);
/* A .nus3bank's BINF name (into name, NUL ended), ID and TONE count: 1, 0 not one or damaged */
int nus3bank_info(const unsigned char *b, size_t n, char *name, size_t nn, uint32_t *id, int *tones);
/* A copy of bank b with BINF's name and ID changed (malloc'd, size into *out_n), NULL not a bank */
unsigned char *nus3bank_with_binf(const unsigned char *b, size_t n, const char *name, uint32_t id, size_t *out_n);

/* The candidate ID of the mod's bank at path (mod_hash: the mod's content hash) in
 * [NORMALIZE_ID_BASE, 65536): FNV-1a of "<hash>/<path>" (design decision 6) */
#define NORMALIZE_ID_BASE 12288u
uint32_t normalize_bank_id(uint64_t mod_hash, const char *path);
