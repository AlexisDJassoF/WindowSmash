/* Fighters' names per color from the mods (mod_names.c, openspec change mod-per-slot-names).
 *
 * The game names color X of fighter f by ui_chara_db.prc's nXX_index: the label nam_chr1_{nXX:02}_<f> of
 * ui/message/msg_name.msbt (and nam_chr2_, nam_chr3_, nam_stage_name_ with the same index). Nearly every
 * fighter has the 8 at 0. Mods name their skins three ways: a whole msg_name.msbt (every color of the
 * fighter renamed), or ARCropolis' msg_name.xmsbt with ui_chara_db.prcxml/.prcx (their own index for their
 * colors). Their name files are not loaded as files: what each one changes is taken, and each color a mod
 * has a skin in (as loaded: moved, not left out) gets an index of its own (64..99, free in the game), set in
 * a copy of the game's ui_chara_db.prc, with its labels added to a copy of the game's msg_name.msbt - every
 * mod's in the same two files, in cache/mods/names/. Labels with no index per color (nam_chr0_, the
 * specials, the Final Smash) only from a mod with all 8 colors. SSBU_MODS_NAMES=0: as before (the mods'
 * files loaded as they are). Linux; on Windows nothing (mod_load_list is not there yet). */
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "mod_scan.h"

struct ModArcFile;

#define MOD_NAMES_MSBT "ui/message/msg_name.msbt"
#define MOD_NAMES_DB "ui/param/database/ui_chara_db.prc"

/* Names per color on (SSBU_MODS_NAMES is not "0") */
int mod_names_on(void);
/* Whether a mod's path is a name file (msg_name[+<region>].msbt/.xmsbt, ui_chara_db.prcx/.prcxml): read
 * here, never loaded as a file */
int mod_names_path(const char *path);

/* While mod_load_list goes through the mods: each enabled one (as loaded) added, then the files made and
 * put in the list (*v, *n, *cap as mod_load_list's: appended, or a mod's whole ui_chara_db.prc served from
 * the copy). The game's files (mod_game_file_hook) not read: nothing made, the game's names stay (logged).
 * finish frees s; the files added (0 none). */
typedef struct ModNames ModNames;
ModNames *mod_names_new(void);
void mod_names_add(ModNames *s, const ModList *l, const ModInfo *m);
int mod_names_finish(ModNames *s, const ModList *l, struct ModArcFile **v, int *n, int *cap);

/* The menu's: the name each color of m gets, by the color it loads in (UTF-8 into out[c], "" none); how
 * many have one */
int mod_names_of(const ModList *l, const ModInfo *m, char out[MOD_COLORS][96]);

/* ---- the formats (the tests') -------------------------------------------------------------------- */
/* MSBT ("MsgStdBn", little endian, UTF-16): LBL1, ATR1, TXT2. A message per label; text: its UTF-16 bytes
 * with the 0 at the end. */
typedef struct MsbtMsg {
    char *label;
    unsigned char *text, *atr;   /* atr: its ATR1 entry (atr_size bytes), NULL zeros */
    size_t len;
    int index;                   /* its message's number in the file read (new ones: after all) */
    int order;                   /* its place in LBL1 read */
} MsbtMsg;
typedef struct Msbt {
    MsbtMsg *v;
    int n, cap;
    unsigned char head[0x20];
    unsigned buckets, atr_size;
    int has_atr;
    int *slot;                   /* label -> v index (open addressing), nslot entries, -1 empty */
    unsigned nslot;
} Msbt;
int msbt_read(Msbt *m, const unsigned char *b, size_t n);   /* 1 read */
unsigned char *msbt_write(const Msbt *m, size_t *size);     /* malloc'd */
void msbt_free(Msbt *m);
int msbt_find(const Msbt *m, const char *label);            /* its index in v, -1 none */
int msbt_set(Msbt *m, const char *label, const unsigned char *text, size_t len);   /* added or replaced: 1 */
/* .xmsbt (XML, UTF-16 or UTF-8): its entries into m (m from msbt_new_empty or read): how many */
int xmsbt_read(Msbt *m, const unsigned char *b, size_t n);
void msbt_empty(Msbt *m);
/* UTF-8 <-> the texts' UTF-16 (with its 0): malloc'd / into out */
unsigned char *mod_names_utf16(const char *s, size_t *len);
void mod_names_utf8(const unsigned char *t, size_t len, char *out, size_t n);

/* ui_chara_db's name indices: of the entry for ui_chara_id hash `id` (or, with none, at position pos of
 * db_root) of a .prc/.prcx (paracobn) or a .prcxml: n[c], group[c] (-1 not in it) and, for a .prc, where
 * each n byte's value is (at[c], 0 none). 1 found. */
uint64_t mod_names_hash40(const char *s);
int prc_chara(const unsigned char *b, size_t n, uint64_t id, int pos, int nidx[8], int group[8], size_t at[8], int *where);
int prcxml_chara(const unsigned char *b, size_t n, uint64_t id, int pos, int nidx[8], int group[8]);
