/* The mods folder: see mod_scan.h.
 *
 * mods/windowsmash.toml, which the Mods page writes, holds where each mod's colors go:
 *
 *   [mod."Frieren over Palutena"]
 *   palutena.c03 = "c06"
 *
 * A mod without an entry there, of one fighter and one color, whose folder's name ends in -c0Y goes
 * to c0Y. Entries of mods that are not in the folder any more are left out when it is written.
 * share = false in a mod's entry keeps it out of the rooms hosted here (netplay-mod-sync). */
#define _GNU_SOURCE
#include "mod_scan.h"
#include "mod_arc.h"
#include "mod_names.h"
#include "mod_normalize.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

extern const char *rt_data_dir;

#define SLOTS_FILE "windowsmash.toml"

const char *mod_root(char *out, size_t n) {
    const char *root = getenv("SSBU_DATA_ROOT");
    if (root) snprintf(out, n, "%s/mods", root);
    else snprintf(out, n, "%s/../../mods", rt_data_dir ? rt_data_dir : ".");
    return out;
}

const char *mod_data_root(const char *root, char *out, size_t n) {
    char p[1024];
    snprintf(p, sizeof p, "%s", root);
    size_t l = strlen(p);
    while (l > 1 && (p[l - 1] == '/' || p[l - 1] == '\\')) p[--l] = 0;
    char *slash = strrchr(p, '/');
    if (!slash) { snprintf(out, n, "."); return out; }
    *slash = 0;   /* (its parent) */
    const char *base = strrchr(p, '/');
    base = base ? base + 1 : p;
    if (!strcmp(base, "mods_profiles") || !strcmp(base, "mods_join")) {   /* (a profile's: beside mods/) */
        char *up = strrchr(p, '/');
        if (up) *up = 0;
        else snprintf(p, sizeof p, ".");
    }
    snprintf(out, n, "%s", p[0] ? p : "/");
    return out;
}

int mod_root_read_only(const char *root) {
    char p[1024];
    snprintf(p, sizeof p, "%s", root);
    size_t l = strlen(p);
    while (l > 1 && (p[l - 1] == '/' || p[l - 1] == '\\')) p[--l] = 0;
    char *slash = strrchr(p, '/');
    if (!slash) return 0;
    *slash = 0;
    const char *base = strrchr(p, '/');
    return !strcmp(base ? base + 1 : p, "mods_join");
}

/* A host's profile's (mods_join/<host>/): nothing of it changes - why into err */
static int read_only(const ModList *l, char *err, size_t n) {
    if (!mod_root_read_only(l->root)) return 0;
    snprintf(err, n, "Duplicate this profile to edit it");
    return 1;
}

void mod_root_tag(const char *root, char out[17]) {
    char real[4096];
    const char *p = root;
#ifndef _WIN32
    if (realpath(root, real)) p = real;
#else
    (void)real;
#endif
    uint64_t h = 1469598103934665603ull;
    for (; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211ull;
    snprintf(out, 17, "%016llx", (unsigned long long)h);
}

uint64_t (*mod_body_hook)(const char *fighter, int color);
void *(*mod_game_file_hook)(const char *path, uint64_t *size);

/* ---- param files of colors moved ------------------------------------------------------------ */
/* paracobn: "paracobn", u32 hash table size, u32 ref table size, the hashes (u64), the ref table, the
 * values: a type byte each (1-3: 1 byte, 4-5: 2, 6-10: 4 - 9 a hash's index, 10 a string's ref offset;
 * 11 list: count, offsets from it; 12 struct: count, ref table offset of (hash index, offset from it)
 * pairs). The mod's and the game's are matched by their names, not their bytes: a mod made on another
 * version has other indices (Splatsune Inku's effect.prc: one name fewer). */
typedef struct Prc { const unsigned char *b; size_t n, hashes, refs, root; } Prc;
static uint32_t prc32(const Prc *p, size_t o) { return o + 4 <= p->n ? (uint32_t)p->b[o] | (uint32_t)p->b[o + 1] << 8 | (uint32_t)p->b[o + 2] << 16 | (uint32_t)p->b[o + 3] << 24 : 0; }
static uint64_t prc_hash(const Prc *p, uint32_t index) {
    size_t o = 16 + 8ull * index;
    return o + 8 <= p->refs ? ((uint64_t)prc32(p, o) | (uint64_t)prc32(p, o + 4) << 32) & 0xFFFFFFFFFFull : 0;
}
static int prc_open(Prc *p, const unsigned char *b, size_t n) {
    p->b = b, p->n = n;
    if (n < 16 || memcmp(b, "paracobn", 8)) return 0;
    p->hashes = 16, p->refs = 16 + (size_t)prc32(p, 8), p->root = p->refs + (size_t)prc32(p, 12);
    return p->root < n && b[p->root] == 12;
}
static size_t prc_child(const Prc *p, size_t o, uint32_t i, uint64_t *hash) {   /* a list's or a struct's child i */
    if (p->b[o] == 11) { if (hash) *hash = 0; return o + prc32(p, o + 5 + 4ull * i); }
    size_t r = p->refs + prc32(p, o + 5) + 8ull * i;
    if (hash) *hash = prc_hash(p, prc32(p, r));
    return o + prc32(p, r + 4);
}
/* the end of the value at o (its last byte's next), 0 a bad one */
static size_t prc_end(const Prc *p, size_t o, int depth) {
    if (o >= p->n || depth > 32) return 0;
    unsigned t = p->b[o];
    if (t >= 1 && t <= 3) return o + 2;
    if (t == 4 || t == 5) return o + 3;
    if (t >= 6 && t <= 10) return o + 5;
    if (t != 11 && t != 12) return 0;
    uint32_t count = prc32(p, o + 1);
    if (count > p->n) return 0;
    size_t end = t == 11 ? o + 5 + 4ull * count : o + 9;
    for (uint32_t i = 0; i < count; i++) {
        size_t e = prc_end(p, prc_child(p, o, i, NULL), depth + 1);
        if (!e) return 0;
        if (e > end) end = e;
    }
    return end <= p->n ? end : 0;
}
static size_t prc_find(const Prc *p, size_t o, uint64_t hash) {   /* a struct's child by its name, 0 none */
    uint32_t count = prc32(p, o + 1);
    for (uint32_t i = 0; i < count; i++) {
        uint64_t h;
        size_t at = prc_child(p, o, i, &h);
        if (h == hash) return at;
    }
    return 0;
}
/* mine's value at a the same as game's at b (the numbers, the names; strings by their bytes) */
static int prc_same(const Prc *m, size_t a, const Prc *g, size_t b, int depth) {
    unsigned t = m->b[a];
    if (t != g->b[b] || depth > 32) return 0;
    if (t >= 1 && t <= 8) { size_t l = t <= 3 ? 1 : t <= 5 ? 2 : 4; return !memcmp(m->b + a + 1, g->b + b + 1, l); }
    if (t == 9) return prc_hash(m, prc32(m, a + 1)) == prc_hash(g, prc32(g, b + 1));
    if (t == 10) {
        size_t x = m->refs + prc32(m, a + 1), y = g->refs + prc32(g, b + 1);
        if (x >= m->n || y >= g->n) return 0;
        return !strncmp((const char *)m->b + x, (const char *)g->b + y, m->n - x < g->n - y ? m->n - x : g->n - y);
    }
    uint32_t count = prc32(m, a + 1);
    if (count != prc32(g, b + 1)) return 0;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t h;
        size_t x = prc_child(m, a, i, &h), y = t == 11 ? prc_child(g, b, i, NULL) : prc_find(g, b, h);
        if (!y || !prc_same(m, x, g, y, depth + 1)) return 0;
    }
    return 1;
}
/* game's numbers at b written into mine's at a, where both have them (the color left: the game's) */
static void prc_assign(unsigned char *mine, const Prc *m, size_t a, const Prc *g, size_t b, int depth) {
    unsigned t = m->b[a];
    if (t != g->b[b] || depth > 32) return;
    if (t >= 1 && t <= 8) { size_t l = t <= 3 ? 1 : t <= 5 ? 2 : 4; memcpy(mine + a + 1, g->b + b + 1, l); return; }
    if (t != 11 && t != 12) return;
    uint32_t count = prc32(m, a + 1), gcount = prc32(g, b + 1);
    for (uint32_t i = 0; i < count; i++) {
        uint64_t h;
        size_t x = prc_child(m, a, i, &h), y = t == 11 ? (i < gcount ? prc_child(g, b, i, NULL) : 0) : prc_find(g, b, h);
        if (y) prc_assign(mine, m, x, g, y, depth + 1);
    }
}
/* pass 0: the colors the mod changed in any list of the colors (owned); pass 1: all those lists' entries of
 * the owned colors moved (the ones it left as the game's color had too) */
static int prc_walk(unsigned char *mine, const Prc *m, size_t a, const Prc *g, size_t b, const signed char to[8], int depth,
                    int pass, int owned[8]) {
    unsigned t = m->b[a];
    if ((t != 11 && t != 12) || t != g->b[b] || depth > 32) return 0;
    uint32_t count = prc32(m, a + 1);
    int moved = 0;
    if (t == 11 && count == 8 && prc32(g, b + 1) == 8) {   /* a color an entry? (all of the same size) */
        size_t at[8], len[8];
        int same = 1;
        for (int i = 0; i < 8 && same; i++) {
            at[i] = prc_child(m, a, (uint32_t)i, NULL);
            size_t e = prc_end(m, at[i], depth + 1);
            len[i] = e > at[i] ? e - at[i] : 0;
            same = len[i] && len[i] == len[0] && len[i] <= 256;
        }
        if (same && !pass) {
            for (int c = 0; c < 8; c++)
                if (to[c] >= 0 && to[c] < 8 && to[c] != c && !prc_same(m, at[c], g, prc_child(g, b, (uint32_t)c, NULL), depth + 1)) owned[c] = 1;
            return 0;
        }
        if (same) {
            unsigned char was[8][256];
            int dest[8] = {0};
            for (int c = 0; c < 8; c++)
                if (owned[c]) memcpy(was[c], mine + at[c], len[c]), dest[(int)to[c]] = 1;
            for (int c = 0; c < 8; c++)
                if (owned[c] && !dest[c]) prc_assign(mine, m, at[c], g, prc_child(g, b, (uint32_t)c, NULL), depth + 1);
            for (int c = 0; c < 8; c++)
                if (owned[c]) memcpy(mine + at[(int)to[c]], was[c], len[c]), moved++;
            return moved;
        }
    }
    for (uint32_t i = 0; i < count; i++) {
        uint64_t h;
        size_t x = prc_child(m, a, i, &h), y = t == 11 ? (i < prc32(g, b + 1) ? prc_child(g, b, i, NULL) : 0) : prc_find(g, b, h);
        if (y) moved += prc_walk(mine, m, x, g, y, to, depth + 1, pass, owned);
    }
    return moved;
}
/* ---- layouts of colors moved (SARC, BFLAN) ---------------------------------------------------- */
static uint32_t le32(const unsigned char *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static uint16_t le16(const unsigned char *b) { return (uint16_t)(b[0] | b[1] << 8); }
/* SARC: file i's name and bytes; 0 none */
static int sarc_file(const unsigned char *b, size_t n, int i, const char **name, size_t *at, size_t *len) {
    if (n < 0x20 || memcmp(b, "SARC", 4) || le16(b + 6) != 0xFEFF || memcmp(b + 0x14, "SFAT", 4)) return 0;
    size_t data = le32(b + 0xC), count = le16(b + 0x1A), nodes = 0x20, sfnt = nodes + 16 * count;
    if ((size_t)i >= count || sfnt + 8 > n || memcmp(b + sfnt, "SFNT", 4)) return 0;
    const unsigned char *node = b + nodes + 16ull * (size_t)i;
    uint32_t attr = le32(node + 4), s = le32(node + 8), e = le32(node + 12);
    size_t no = sfnt + 8 + 4ull * (attr & 0xFFFF);
    if (!(attr >> 24) || no >= n || !memchr(b + no, 0, n - no) || e < s || data + e > n) return 0;
    *name = (const char *)b + no, *at = data + s, *len = e - s;
    return 1;
}
/* A BFLAN's curves (float keys: frame, value, slope): visited with their identity (pane name, tag, index,
 * target) */
typedef struct Curve { char pane[29], tag[5]; unsigned idx, target; size_t keys; unsigned nkeys; } Curve;
static int flan_curves(const unsigned char *b, size_t n, Curve *out, int max) {
    if (n < 0x14 || memcmp(b, "FLAN", 4) || le16(b + 4) != 0xFEFF) return 0;
    size_t o = le16(b + 6);   /* (the header's size; its sections after it) */
    unsigned sections = le16(b + 0x10);
    int k = 0;
    for (unsigned s = 0; s < sections && o + 8 <= n; s++) {
        size_t size = le32(b + o + 4);
        if (size < 8 || o + size > n) return k;
        if (!memcmp(b + o, "pai1", 4) && size >= 0x14) {
            unsigned entries = le16(b + o + 0xE);
            size_t table = o + le32(b + o + 0x10);
            for (unsigned e = 0; e < entries && table + 4ull * e + 4 <= n; e++) {
                size_t eo = o + le32(b + table + 4ull * e);
                if (eo + 32 > n) continue;
                unsigned ntag = b[eo + 28];
                for (unsigned t = 0; t < ntag && eo + 32 + 4ull * t + 4 <= n; t++) {
                    size_t to = eo + le32(b + eo + 32 + 4ull * t);
                    if (to + 8 > n) continue;
                    unsigned nc = b[to + 4];
                    for (unsigned c = 0; c < nc && to + 8 + 4ull * c + 4 <= n; c++) {
                        size_t co = to + le32(b + to + 8 + 4ull * c);
                        if (co + 12 > n || b[co + 2] != 2) continue;   /* (float keys only) */
                        unsigned nk = le16(b + co + 4);
                        size_t ko = co + le32(b + co + 8);
                        if (ko + 12ull * nk > n || k >= max) continue;
                        Curve *x = &out[k++];
                        memcpy(x->pane, b + eo, 28), x->pane[28] = 0;
                        memcpy(x->tag, b + to, 4), x->tag[4] = 0;
                        x->idx = b[co], x->target = b[co + 1], x->keys = ko, x->nkeys = nk;
                    }
                }
            }
        }
        o += size;
    }
    return k;
}
static float keyf(const unsigned char *b) { uint32_t u = le32(b); float f; memcpy(&f, &u, 4); return f; }
/* key i's color: a step curve's keys - frame c at the start of color c, frame c + 1 its end (the next
 * color's start at the same frame after it); -1 none */
static int key_color(const unsigned char *b, const Curve *c, unsigned i) {
    float f = keyf(b + c->keys + 12ull * i);
    int fr = (int)f;
    if ((float)fr != f || fr < 0 || fr > 8) return -1;
    int next_same = i + 1 < c->nkeys && keyf(b + c->keys + 12ull * (i + 1)) == f;
    int prev_less = i > 0 && keyf(b + c->keys + 12ull * (i - 1)) < f;
    int col = next_same && prev_less ? fr - 1 : fr;   /* (the end of the color before, a start after it) */
    return col >= 0 && col < 8 ? col : -1;
}
/* the value of color col in curve c, and whether one was found */
static int color_value(const unsigned char *b, const Curve *c, int col, float *v) {
    for (unsigned i = 0; i < c->nkeys; i++)
        if (key_color(b, c, i) == col) { *v = keyf(b + c->keys + 12ull * i + 4); return 1; }
    return 0;
}
static void set_color(unsigned char *b, const Curve *c, int col, float v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    for (unsigned i = 0; i < c->nkeys; i++)
        if (key_color(b, c, i) == col) {
            unsigned char *p = b + c->keys + 12ull * i + 4;
            p[0] = (unsigned char)u, p[1] = (unsigned char)(u >> 8), p[2] = (unsigned char)(u >> 16), p[3] = (unsigned char)(u >> 24);
        }
}
/* A color is the mod's in an animation when it changed any of its values there; then all of them move,
 * those it left as the game's color had too (Splatsune Inku's gauge: blue 255 as the game's c06, c00's
 * 28 - green when ink is spent) */
static int flan_move(unsigned char *mine, size_t n, const unsigned char *game, size_t gn, const signed char to[8]) {
    static Curve mc[2048], gc[2048];   /* (one at a time: the game's start-up) */
    static const Curve *pair[2048];
    int nm = flan_curves(mine, n, mc, 2048), ng = flan_curves(game, gn, gc, 2048), moved = 0;
    int owned[8] = {0}, dest[8] = {0};
    for (int i = 0; i < nm; i++) {   /* (the curves of the colors, each with the game's; the colors the mod changed) */
        const Curve *m = &mc[i];
        pair[i] = NULL;
        for (int j = 0; j < ng && !pair[i]; j++)
            if (!strcmp(gc[j].pane, m->pane) && !strcmp(gc[j].tag, m->tag) && gc[j].idx == m->idx && gc[j].target == m->target) pair[i] = &gc[j];
        int colors = 0;   /* (a key for each color - the last one's may hold to the end, c07 too) */
        for (int c = 0; c < 8; c++) { float v; colors += color_value(mine, m, c, &v); }
        if (!pair[i] || m->nkeys < 8 || colors < 7) { pair[i] = NULL; continue; }
        for (int c = 0; c < 8; c++) {
            float a, b;
            if (to[c] >= 0 && to[c] < 8 && to[c] != c && color_value(mine, m, c, &a) && color_value(game, pair[i], c, &b) && a != b) owned[c] = 1;
        }
    }
    for (int c = 0; c < 8; c++) if (owned[c]) dest[(int)to[c]] = 1;
    for (int i = 0; i < nm; i++) {
        const Curve *m = &mc[i];
        if (!pair[i]) continue;
        float was[8], theirs[8];
        int go[8] = {0};
        for (int c = 0; c < 8; c++) {
            float there;
            go[c] = owned[c] && color_value(mine, m, c, &was[c]) && color_value(game, pair[i], c, &theirs[c]) &&
                    color_value(mine, m, to[c], &there);   /* (where it goes has its own key) */
        }
        for (int c = 0; c < 8; c++) if (go[c] && !dest[c]) set_color(mine, m, c, theirs[c]);
        for (int c = 0; c < 8; c++) if (go[c]) set_color(mine, m, to[c], was[c]), moved++;
    }
    return moved;
}
int mod_layout_move(unsigned char *mine, size_t n, const unsigned char *game, size_t gn, const signed char to[8]) {
    int moved = 0;
    const char *name, *gname;
    size_t at, len, gat, glen;
    for (int i = 0; sarc_file(mine, n, i, &name, &at, &len); i++) {
        size_t l = strlen(name);
        if (l < 6 || strcmp(name + l - 6, ".bflan")) continue;
        for (int j = 0; sarc_file(game, gn, j, &gname, &gat, &glen); j++)
            if (!strcmp(gname, name)) { moved += flan_move(mine + at, len, game + gat, glen, to); break; }
    }
    return moved;
}

int mod_prc_move(unsigned char *mine, size_t n, const unsigned char *game, size_t gn, const signed char to[8]) {
    Prc m, g;
    if (!prc_open(&m, mine, n) || !prc_open(&g, game, gn)) return 0;
    if (prc_end(&m, m.root, 0) != n || prc_end(&g, g.root, 0) != gn) return 0;   /* (all of each in range) */
    int owned[8] = {0}, any = 0;
    prc_walk(mine, &m, m.root, &g, g.root, to, 0, 0, owned);
    for (int c = 0; c < 8; c++) any |= owned[c];
    return any ? prc_walk(mine, &m, m.root, &g, g.root, to, 0, 1, owned) : 0;
}

/* ---- fighters ------------------------------------------------------------------------------- */
static const char *const FIGHTERS[][2] = {
    {"mario", "Mario"}, {"donkey", "Donkey Kong"}, {"link", "Link"}, {"samus", "Samus"}, {"samusd", "Dark Samus"},
    {"yoshi", "Yoshi"}, {"kirby", "Kirby"}, {"fox", "Fox"}, {"pikachu", "Pikachu"}, {"luigi", "Luigi"}, {"ness", "Ness"},
    {"captain", "Captain Falcon"}, {"purin", "Jigglypuff"}, {"peach", "Peach"}, {"daisy", "Daisy"}, {"koopa", "Bowser"},
    {"ice_climber", "Ice Climbers"}, {"popo", "Ice Climbers"}, {"nana", "Ice Climbers"}, {"sheik", "Sheik"}, {"zelda", "Zelda"},
    {"mariod", "Dr. Mario"}, {"pichu", "Pichu"}, {"falco", "Falco"}, {"marth", "Marth"}, {"lucina", "Lucina"},
    {"younglink", "Young Link"}, {"ganon", "Ganondorf"}, {"mewtwo", "Mewtwo"}, {"roy", "Roy"}, {"chrom", "Chrom"},
    {"gamewatch", "Mr. Game & Watch"}, {"metaknight", "Meta Knight"}, {"pit", "Pit"}, {"pitb", "Dark Pit"},
    {"szerosuit", "Zero Suit Samus"}, {"wario", "Wario"}, {"snake", "Snake"}, {"ike", "Ike"}, {"ptrainer", "Pokemon Trainer"},
    {"pzenigame", "Squirtle"}, {"pfushigisou", "Ivysaur"}, {"plizardon", "Charizard"}, {"diddy", "Diddy Kong"},
    {"lucas", "Lucas"}, {"sonic", "Sonic"}, {"dedede", "King Dedede"}, {"pikmin", "Olimar"}, {"lucario", "Lucario"},
    {"robot", "R.O.B."}, {"toonlink", "Toon Link"}, {"wolf", "Wolf"}, {"murabito", "Villager"}, {"rockman", "Mega Man"},
    {"wiifit", "Wii Fit Trainer"}, {"rosetta", "Rosalina & Luma"}, {"littlemac", "Little Mac"}, {"gekkouga", "Greninja"},
    {"palutena", "Palutena"}, {"pacman", "Pac-Man"}, {"reflet", "Robin"}, {"shulk", "Shulk"}, {"koopajr", "Bowser Jr."},
    {"duckhunt", "Duck Hunt"}, {"ryu", "Ryu"}, {"ken", "Ken"}, {"cloud", "Cloud"}, {"kamui", "Corrin"},
    {"bayonetta", "Bayonetta"}, {"inkling", "Inkling"}, {"ridley", "Ridley"}, {"simon", "Simon"}, {"richter", "Richter"},
    {"krool", "King K. Rool"}, {"shizue", "Isabelle"}, {"gaogaen", "Incineroar"}, {"packun", "Piranha Plant"},
    {"jack", "Joker"}, {"brave", "Hero"}, {"buddy", "Banjo & Kazooie"}, {"dolly", "Terry"}, {"master", "Byleth"},
    {"tantan", "Min Min"}, {"pickel", "Steve"}, {"edge", "Sephiroth"}, {"eflame", "Pyra"}, {"elight", "Mythra"},
    {"element", "Pyra & Mythra"}, {"demon", "Kazuya"}, {"trail", "Sora"}, {"miifighter", "Mii Brawler"},
    {"miiswordsman", "Mii Swordfighter"}, {"miigunner", "Mii Gunner"},
};

const char *mod_fighter_name(const char *internal) {
    for (size_t i = 0; i < sizeof FIGHTERS / sizeof FIGHTERS[0]; i++)
        if (!strcmp(FIGHTERS[i][0], internal)) return FIGHTERS[i][1];
    return internal;
}

static int fighter_known(const char *f) {
    for (size_t i = 0; i < sizeof FIGHTERS / sizeof FIGHTERS[0]; i++)
        if (!strcmp(FIGHTERS[i][0], f)) return 1;
    return 0;
}

int mod_fighter_varied(const char *f) {
    static const char *const V[] = {"pickel", "brave", "master", "ptrainer", "pzenigame", "pfushigisou", "plizardon", "pikmin",
                                    "koopajr", "murabito", "inkling", "reflet", "kamui", "wiifit", "eflame", "elight", "element"};
    for (size_t i = 0; i < sizeof V / sizeof V[0]; i++)
        if (!strcmp(V[i], f)) return 1;
    return 0;
}

/* ---- paths ---------------------------------------------------------------------------------- */
static int is_color(const char *s, size_t len, int *c) {   /* "c03" (and c100...) */
    if (len < 3 || s[0] != 'c') return 0;
    int v = 0;
    for (size_t i = 1; i < len; i++) {
        if (!isdigit((unsigned char)s[i])) return 0;
        v = v * 10 + (s[i] - '0');
    }
    *c = v;
    return 1;
}

/* ui/replace/chara/chara_3/chara_3_palutena_03.bntx (or replace_patch): where the fighter's name and the
 * color are in the file's name; 1 if the path is one */
static int portrait(const char *path, const char **f, size_t *flen, const char **num) {
    const char *p;
    if (!strncmp(path, "ui/replace/chara/", 17)) p = path + 17;
    else if (!strncmp(path, "ui/replace_patch/chara/", 23)) p = path + 23;
    else return 0;
    const char *slash = strchr(p, '/');
    if (!slash || strncmp(p, "chara_", 6)) return 0;
    const char *file = slash + 1;
    if (strchr(file, '/') || strncmp(file, "chara_", 6)) return 0;
    const char *under = strchr(file + 6, '_'), *dot = strrchr(file, '.');
    if (!under || !dot || strcmp(dot, ".bntx")) return 0;
    const char *last = dot - 3;   /* "_03" */
    if (last <= under || last[0] != '_' || !isdigit((unsigned char)last[1]) || !isdigit((unsigned char)last[2])) return 0;
    *f = under + 1;
    *flen = (size_t)(last - *f);
    *num = last + 1;
    return 1;
}

/* The longest fighter's internal name s starts with, followed by '_', '/', '.' or '+' ("ice_climber_x":
 * "ice_climber", "gaogaen+us_en.nus3audio": "gaogaen"); its length, 0 none */
static size_t fighter_prefix(const char *s) {
    size_t best = 0;
    for (size_t i = 0; i < sizeof FIGHTERS / sizeof FIGHTERS[0]; i++) {
        size_t l = strlen(FIGHTERS[i][0]);
        if (l > best && !strncmp(s, FIGHTERS[i][0], l) && (s[l] == '_' || s[l] == '/' || s[l] == '.' || s[l] == '+')) best = l;
    }
    return best;
}

/* "cXX" (c00, c103...) at s, ended by '/', '_', '.' or the end: its length, 0 if not one */
static size_t color_token(const char *s, int *c) {
    size_t l = 1;
    if (s[0] != 'c') return 0;
    while (isdigit((unsigned char)s[l])) l++;
    if (l < 3 || (s[l] && s[l] != '/' && s[l] != '_' && s[l] != '.')) return 0;
    return is_color(s, l, c) ? l : 0;
}

/* The first directory of p (up to the file's name) that is a color: where it is, 0 none */
static const char *color_dir(const char *p, int *c) {
    for (const char *end; (end = strchr(p, '/')); p = end + 1)
        if (is_color(p, (size_t)(end - p), c)) return p;
    return NULL;
}

/* Where a path says whose color it is: the fighter, and the color's place in the path (the "cXX", or
 * a portrait's two digits: *digits 1). The forms (all as ARCropolis' reslotters move them):
 *   fighter/<f>/.../cXX/...                    the fighter's own (model, motion, camera...)
 *   fighter/kirby/model/copy_<f>_<part>/cXX/   Kirby's copy of <f>: <f>'s color
 *   camera/fighter/<f>/cXX/...                 victory cameras
 *   effect/fighter/<f>/trail_cXX/..., effect/fighter/<f>/ef_<f>_cXX.eff
 *   sound/bank/fighter_voice/vc_<f>[_cheer]_cXX.*, sound/bank/fighter/se_<f>_cXX.*
 *   ui/replace[_patch]/chara/chara_N/chara_N_<f>_XX.bntx
 *   boss/<f>boss/.../cXX/...                   the fighter's boss form (Ganondorf's beast: ganonboss) */
static const char *path_color(const char *path, char *fighter, size_t n, int *color, int *digits) {
    const char *f = NULL, *at = NULL, *num;
    size_t fl = 0;
    *digits = 0;
    if (!strncmp(path, "fighter/kirby/model/copy_", 25) && (fl = fighter_prefix(path + 25))) {
        f = path + 25;
        at = color_dir(strchr(f, '/') ? strchr(f, '/') + 1 : f + fl, color);
    } else if (!strncmp(path, "fighter/", 8)) {
        const char *slash = strchr(path + 8, '/');
        if (!slash) return NULL;
        f = path + 8, fl = (size_t)(slash - f);
        at = color_dir(slash + 1, color);
    } else if (!strncmp(path, "camera/fighter/", 15)) {
        const char *slash = strchr(path + 15, '/');
        if (!slash) return NULL;
        f = path + 15, fl = (size_t)(slash - f);
        at = color_dir(slash + 1, color);
    } else if (!strncmp(path, "effect/fighter/", 15)) {
        const char *slash = strchr(path + 15, '/'), *rest;
        if (!slash) return NULL;
        f = path + 15, fl = (size_t)(slash - f), rest = slash + 1;
        if (!strncmp(rest, "trail_", 6) && color_token(rest + 6, color)) at = rest + 6;
        else if (!strncmp(rest, "ef_", 3) && !strncmp(rest + 3, f, fl) && rest[3 + fl] == '_' && color_token(rest + 4 + fl, color))
            at = rest + 4 + fl;
    } else if (!strncmp(path, "sound/bank/fighter_voice/vc_", 28) || !strncmp(path, "sound/bank/fighter/se_", 22)) {
        f = path + (path[18] == '_' ? 28 : 22);
        if ((fl = fighter_prefix(f))) {
            const char *t = f + fl;
            if (!strncmp(t, "_cheer", 6)) t += 6;
            if (*t == '_' && color_token(t + 1, color)) at = t + 1;
        }
    } else if (portrait(path, &f, &fl, &num)) {
        *color = (num[0] - '0') * 10 + (num[1] - '0');
        *digits = 1;
        at = num;
    } else if (!strncmp(path, "boss/", 5)) {
        const char *slash = strchr(path + 5, '/');
        if (!slash || slash - (path + 5) <= 4 || strncmp(slash - 4, "boss", 4)) return NULL;
        f = path + 5, fl = (size_t)(slash - f) - 4;
        at = color_dir(slash + 1, color);
    }
    if (!at || !fl) return NULL;
    snprintf(fighter, n, "%.*s", (int)fl, f);
    return at;
}

int mod_path_color(const char *path, char *fighter, size_t n, int *color) {
    int digits;
    return path_color(path, fighter, n, color, &digits) != NULL;
}

int mod_color_to(const ModInfo *m, int c) { return c >= 0 && c < MOD_COLORS && m->to[c] >= 0 ? m->to[c] : c; }

void mod_dest_path(const ModInfo *m, const char *path, char *out, size_t n) {
    snprintf(out, n, "%s", path);
    char f[64];
    int c, digits;
    const char *at = path_color(path, f, sizeof f, &c, &digits);
    if (!at || strcmp(f, m->fighter) || c >= MOD_COLORS || mod_color_to(m, c) == c || (size_t)(at - path) + 3 > strlen(out)) return;
    int to = mod_color_to(m, c);
    char *o = out + (at - path) + (digits ? 0 : 1);   /* (the two digits: "_03" of a portrait, "c03") */
    if (!digits && !(isdigit((unsigned char)o[0]) && isdigit((unsigned char)o[1]) && !isdigit((unsigned char)o[2]))) return;
    o[0] = (char)('0' + to / 10), o[1] = (char)('0' + to % 10);
}

/* ---- info.toml ------------------------------------------------------------------------------ */
static void trim(char *s) {
    size_t l = strlen(s);
    while (l && isspace((unsigned char)s[l - 1])) s[--l] = 0;
    size_t i = 0;
    while (isspace((unsigned char)s[i])) i++;
    memmove(s, s + i, l - i + 1);
}

/* display_name, authors (or author), version, description: "...", '...' or """...""" */
static void read_info(ModInfo *m, const char *file) {
    FILE *fp = fopen(file, "rb");
    if (!fp) return;
    char line[1024], key[64];
    while (fgets(line, sizeof line, fp)) {
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '#' || line[0] == '[') continue;
        *eq = 0;
        snprintf(key, sizeof key, "%s", line);
        trim(key);
        char *v = eq + 1;
        while (isspace((unsigned char)*v)) v++;
        char val[512] = "";
        if (!strncmp(v, "\"\"\"", 3) || !strncmp(v, "'''", 3)) {   /* across lines, to the closing quotes */
            char q[4];
            memcpy(q, v, 3);
            q[3] = 0;
            v += 3;
            size_t o = 0;
            for (;;) {
                char *end = strstr(v, q);
                size_t take = end ? (size_t)(end - v) : strlen(v);
                for (size_t i = 0; i < take && o + 1 < sizeof val; i++) val[o++] = v[i] == '\n' || v[i] == '\r' ? ' ' : v[i];
                if (end || !fgets(line, sizeof line, fp)) break;
                v = line;
            }
            val[o] = 0;
        } else if (*v == '"' || *v == '\'') {
            char q = *v++;
            size_t o = 0;
            for (; *v && *v != q && o + 1 < sizeof val; v++) {
                if (*v == '\\' && q == '"' && v[1]) { v++; val[o++] = *v == 'n' ? ' ' : *v; }
                else val[o++] = *v;
            }
            val[o] = 0;
        } else continue;
        trim(val);
        if (!strcmp(key, "display_name") && *val) snprintf(m->name, sizeof m->name, "%s", val);
        else if (!strcmp(key, "authors") || !strcmp(key, "author")) snprintf(m->authors, sizeof m->authors, "%s", val);
        else if (!strcmp(key, "version")) snprintf(m->version, sizeof m->version, "%s", val);
        else if (!strcmp(key, "description")) snprintf(m->description, sizeof m->description, "%s", val);
        else if (!strcmp(key, "url") && !strncmp(val, "https://", 8)) snprintf(m->url, sizeof m->url, "%s", val);
        else if (!strcmp(key, "url_sha256") && strlen(val) == 64) {
            int hex = 1;
            for (const char *c = val; *c; c++) hex &= isxdigit((unsigned char)*c) != 0;
            if (hex) for (int i = 0; i < 65; i++) m->url_sha256[i] = (char)tolower((unsigned char)val[i]);
        }
    }
    if (!m->url_sha256[0]) m->url[0] = 0;   /* (an address without its hash is not used: nothing to check the download by) */
    fclose(fp);
}

unsigned mod_path_kind(const char *p) {
    if (!strncmp(p, "fighter/", 8)) return strstr(p, "/model/") ? MK_MODEL : MK_OTHER;
    if (!strncmp(p, "ui/replace/chara/", 17) || !strncmp(p, "ui/replace_patch/chara/", 23)) return MK_PORTRAIT;
    if (!strncmp(p, "sound/bank/fighter_voice/", 25)) return MK_VOICE;
    if (!strncmp(p, "effect/fighter/", 15)) return MK_EFFECT;
    return MK_OTHER;
}

#ifndef _WIN32
/* ---- reading the folder --------------------------------------------------------------------- */
static void add_path(ModInfo *m, const char *rel) {
    if (m->npaths % 64 == 0) {
        char **p = realloc(m->paths, sizeof *p * (size_t)(m->npaths + 64));
        if (!p) return;
        m->paths = p;
        p = realloc(m->real, sizeof *p * (size_t)(m->npaths + 64));
        if (!p) return;
        m->real = p;
    }
    char *s = strdup(rel), *r = strdup(rel);
    if (!s || !r) { free(s); free(r); return; }
    for (char *c = s; *c; c++) *c = (char)tolower((unsigned char)*c);
    m->real[m->npaths] = r;
    m->paths[m->npaths++] = s;
}

static void walk(ModInfo *m, const char *dir, const char *rel, int depth) {
    if (depth > 24) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;   /* (., .., and hidden files: .DS_Store, macOS's ._ copies - never the game's) */
        char full[4096], sub[2048];
        snprintf(full, sizeof full, "%s/%s", dir, e->d_name);
        snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", e->d_name);
        struct stat st;
        if (stat(full, &st)) continue;
        if (S_ISDIR(st.st_mode)) walk(m, full, sub, depth + 1);
        else if (S_ISREG(st.st_mode)) {
            if (!*rel) {   /* at the top: the mod's own files (info.toml, preview.png, config.json...) */
                if (!strcasecmp(e->d_name, "config.json") || !strcasecmp(e->d_name, "config.txt")) m->has_config = 1;
                if (!strcasecmp(e->d_name, "preview.png")) snprintf(m->preview, sizeof m->preview, "%s", e->d_name);
                continue;
            }
            add_path(m, sub);
        }
    }
    closedir(d);
}

int mod_path_fighter(const char *path, char *fighter, size_t n) {
    int c;
    if (mod_path_color(path, fighter, n, &c)) return 1;
    /* Colorless fighter paths (fighter/<f>/..., effect/fighter/<f>/..., camera/fighter/<f>/...,
     * sound/bank/fighter_voice/vc_<f>..., sound/bank/fighter/se_<f>...): still that fighter's. */
    const char *f = NULL, *slash = NULL;
    size_t fl = 0;
    if (!strncmp(path, "fighter/", 8)) f = path + 8;
    else if (!strncmp(path, "effect/fighter/", 15)) f = path + 15;
    else if (!strncmp(path, "camera/fighter/", 15)) f = path + 15;
    if (f) {
        slash = strchr(f, '/');
        if (slash) fl = (size_t)(slash - f);
    } else if (!strncmp(path, "sound/bank/fighter_voice/vc_", 28) || !strncmp(path, "sound/bank/fighter/se_", 22)) {
        f = path + (path[18] == '_' ? 28 : 22);
        fl = fighter_prefix(f);
    }
    if (!fl) return 0;
    snprintf(fighter, n, "%.*s", (int)fl, f);
    return 1;
}

/* fighter/<f>/model/body/cXX/...: a skin's body */
static int body_path(const char *p, const char *f) {
    size_t fl = strlen(f);
    return !strncmp(p, "fighter/", 8) && !strncmp(p + 8, f, fl) && !strncmp(p + 8 + fl, "/model/body/c", 13);
}

/* A portrait or icon of a kind the game has per color (chara_N_<name>_0Y for another Y): its color's
 * own, a skin's. Without the game (no mod_game_file_hook): every kind is. Kept per kind and name. */
static int ui_per_color(const char *p) {
    const char *name, *num;
    size_t nl;
    if (!portrait(p, &name, &nl, &num)) return 0;
    if (!mod_game_file_hook) return 1;
    const char *kind = strstr(p, "/chara_") + 1;   /* ("chara_3/chara_3_<name>_XX.bntx") */
    static struct { char key[96]; int per; } seen[256];
    static int nseen;
    static void *(*seen_hook)(const char *, uint64_t *);
    if (seen_hook != mod_game_file_hook) nseen = 0, seen_hook = mod_game_file_hook;
    char key[96];
    snprintf(key, sizeof key, "%.*s", (int)(num - kind), kind);   /* "chara_3/chara_3_<name>_" */
    int c = (num[0] - '0') * 10 + (num[1] - '0');
    for (int k = 0; k < nseen; k++)
        if (!strcmp(seen[k].key, key)) return seen[k].per;
    int per = 0;
    for (int y = 0; y < MOD_COLORS && !per; y++) {
        if (y == c) continue;
        char game[160];
        uint64_t size;
        snprintf(game, sizeof game, "ui/replace/chara/%s%02d.bntx", key, y);
        void *b = mod_game_file_hook(game, &size);
        per = b != NULL;
        free(b);
    }
    if (nseen < 256) snprintf(seen[nseen].key, sizeof seen[0].key, "%s", key), seen[nseen++].per = per;
    return per;
}

/* What the files are: the fighters, colors and kinds */
static void classify(ModInfo *m) {
    int nf = 0, count[16] = {0};
    char seen[16][32];
    for (int i = 0; i < m->npaths; i++) {
        const char *p = m->paths[i];
        if (!strncmp(p, "stream;", 7) || !strncmp(p, "stream:", 7)) { m->has_stream = 1; continue; }
        m->files++;
        char f[64];
        unsigned kind = mod_path_kind(p);
        m->kinds |= kind;
        if (kind == MK_OTHER) m->gameplay = 1;
        if (!mod_path_fighter(p, f, sizeof f)) continue;
        /* (fighter/common/ - shared params, effects -, Giga Bowser's koopag...: no fighter's colors, so a
         * skin with one of those is still its fighter's alone, and moves) */
        if (!fighter_known(f)) continue;
        int known = -1;
        for (int k = 0; k < nf && known < 0; k++) if (!strcmp(seen[k], f)) known = k;
        if (known < 0 && nf < 16) snprintf(seen[known = nf++], sizeof seen[0], "%s", f);
        if (known >= 0) count[known]++;
    }
    /* the fighter: the one most of its files are of (the first in alphabetical order of those) */
    int best = -1;
    for (int k = 0; k < nf; k++)
        if (best < 0 || count[k] > count[best] || (count[k] == count[best] && strcmp(seen[k], seen[best]) < 0)) best = k;
    snprintf(m->fighter, sizeof m->fighter, "%s", best >= 0 ? seen[best] : "");
    m->fighters = nf;
    unsigned skin = 0;   /* (the colors it brings a skin for: a body, or portraits the game has per color) */
    for (int i = 0; i < m->npaths; i++) {
        char f[64];
        int c;
        if (!mod_path_color(m->paths[i], f, sizeof f, &c) || strcmp(f, m->fighter)) continue;
        if (c >= MOD_COLORS) { m->high_colors = 1; continue; }
        m->colors |= 1u << c;
        if (body_path(m->paths[i], m->fighter) || ui_per_color(m->paths[i])) skin |= 1u << c;
    }
    /* mod-self-contained-colors: one fighter's skins are the colors occupied; the rest of its colors' files
     * (accessories, its boss, effects in c00...) go with them (mod_color_plan) */
    if (nf == 1 && skin) m->dep_colors = m->colors & ~skin, m->colors = skin;
    m->all_colors = m->colors;
}

void mod_utf8_whole(char *s) {   /* (mod_scan.h) */
    size_t o = strlen(s), lead = o;
    while (lead && ((unsigned char)s[lead - 1] & 0xC0) == 0x80) lead--;
    if (!lead) { if (o) s[0] = 0; return; }
    unsigned char b = (unsigned char)s[lead - 1];
    size_t want = b < 0x80 ? 1 : b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
    if (o - (lead - 1) < want) s[lead - 1] = 0;
}

/* A line "<f>.c0X.name = "<text>"" (\" and \\ in it): 1 read, f, *c and the text into out (cut to fit) */
static int slot_name_line(const char *line, char *f, size_t fn, int *c, char *out, size_t on) {
    const char *dot = strchr(line, '.'), *p;
    if (!dot || dot == line || (size_t)(dot - line) >= fn || dot[1] != 'c') return 0;
    int v = 0, digits = 0;
    for (p = dot + 2; isdigit((unsigned char)*p) && digits < 3; p++, digits++) v = v * 10 + (*p - '0');
    if (!digits || strncmp(p, ".name", 5)) return 0;
    for (p += 5; *p == ' ' || *p == '\t'; p++) {}
    if (*p++ != '=') return 0;
    while (*p == ' ' || *p == '\t') p++;
    if (*p++ != '"') return 0;
    size_t o = 0;
    for (; *p && *p != '"'; p++) {
        if (*p == '\\' && p[1]) p++;
        if (o + 1 < on) out[o++] = *p;
    }
    if (*p != '"') return 0;
    out[o] = 0;
    mod_utf8_whole(out);
    snprintf(f, fn, "%.*s", (int)(dot - line), line);
    *c = v;
    return 1;
}

/* windowsmash.toml's entries for the mods in the list */
static void read_slots(ModList *l) {
    char file[1024];
    snprintf(file, sizeof file, "%s/" SLOTS_FILE, l->root);
    FILE *fp = fopen(file, "rb");
    if (!fp) return;
    char line[1024];
    int cur = -1;
    while (fgets(line, sizeof line, fp)) {
        trim(line);
        if (!strncmp(line, "[mod.\"", 6)) {   /* [mod."name"] */
            char key[256];
            size_t o = 0;
            for (const char *p = line + 6; *p && *p != '"' && o + 1 < sizeof key; p++) {
                if (*p == '\\' && p[1]) p++;
                key[o++] = *p;
            }
            key[o] = 0;
            cur = mod_find(l, key);
            continue;
        }
        if (line[0] == '[') { cur = -1; continue; }
        if (cur < 0 || line[0] == '#') continue;
        if (!strncmp(line, "share", 5)) {   /* share = false */
            const char *v = line + 5;
            while (*v == ' ' || *v == '=') v++;
            l->mods[cur].no_share = !strncmp(v, "false", 5);
            continue;
        }
        if (!strncmp(line, "order", 5) && (line[5] == ' ' || line[5] == '=')) {   /* order = 3 (a room's: the host's order) */
            const char *v = line + 5;
            while (*v == ' ' || *v == '=') v++;
            long o = strtol(v, NULL, 10);
            l->mods[cur].order = o > 0 && o < 100000 ? (int)o : 0;
            continue;
        }
        char f[64], from[16], to[16];
        int nc;
        char nm[MOD_SLOT_NAME_MAX + 1];
        if (slot_name_line(line, f, sizeof f, &nc, nm, sizeof nm)) {   /* ganon.c02.name = "Big Smoke" */
            ModInfo *m = &l->mods[cur];
            if (strcmp(f, m->fighter) || nc >= MOD_COLORS || !(m->all_colors & 1u << nc))
                fprintf(stderr, "[mods] %s: %s.c%02d.name: it has no skin in that color; ignored\n", m->key, f, nc);
            else snprintf(m->slot_name[nc], sizeof m->slot_name[nc], "%s", nm);
            continue;
        }
        /* palutena.c03 = "c06" */
        if (sscanf(line, "%63[^.].%15[^ =] = \"%15[^\"]\"", f, from, to) != 3) continue;
        int a, b;
        ModInfo *m = &l->mods[cur];
        if (!is_color(from, strlen(from), &a) || a >= MOD_COLORS) continue;
        if (!strcmp(f, m->fighter) && !(m->all_colors & 1u << a)) {   /* (not one of its skins: its files there go with them) */
            fprintf(stderr, "[mods] %s: %s.%s = \"%s\": it has no skin in that color; ignored\n", m->key, f, from, to);
            continue;
        }
        if (!strcmp(to, "off")) {   /* palutena.c03 = "off": that color left out */
            if (!strcmp(f, l->mods[cur].fighter)) l->mods[cur].off |= 1u << a;
            continue;
        }
        if (!is_color(to, strlen(to), &b)) continue;
        if (b >= MOD_COLORS) { fprintf(stderr, "[mods] %s: %s.%s = \"%s\": only c00-c07; left where it is\n", m->key, f, from, to); continue; }
        if (strcmp(f, m->fighter)) continue;
        if (m->from_name) {   /* (the file wins over the name: its colors, not share = false alone) */
            memset(m->to, -1, sizeof m->to);
            m->from_name = 0;
        }
        m->to[a] = (signed char)b;
    }
    fclose(fp);
    for (int i = 0; i < l->n; i++) {   /* (the colors off are not its colors any more: moves, places and conflicts go by the rest) */
        ModInfo *m = &l->mods[i];
        m->off &= m->all_colors;
        m->colors = m->all_colors & ~m->off;
        for (int c = 0; c < MOD_COLORS; c++) if (m->off & 1u << c) m->to[c] = -1;
    }
}

int mod_path_off(const ModInfo *m, const char *path) {
    if (!m->off) return 0;
    char f[64];
    int c;
    if (mod_path_color(path, f, sizeof f, &c)) return !strcmp(f, m->fighter) && c < MOD_COLORS && (m->off & 1u << c);
    return mod_path_fighter(path, f, sizeof f) && !strcmp(f, m->fighter);
}

/* A mod's colors as loaded (moved, the ones left out not) */
static unsigned loaded_colors(const ModInfo *m) {
    unsigned out = 0;
    for (int c = 0; c < MOD_COLORS; c++)
        if (m->colors & 1u << c) {
            int to = mod_color_to(m, c);
            if (to >= 0 && to < MOD_COLORS) out |= 1u << to;
        }
    return out;
}

static int is_skin(const ModInfo *m) { return m->enabled && m->fighters == 1 && m->fighter[0] && m->colors; }

/* Which enabled skins load in a color another one of the same fighter loads too, and which of them the
 * game shows there (the first in the list's order, as mod_load_list) */
static void find_overlaps(ModList *l) {
    for (int i = 0; i < l->n; i++) {
        ModInfo *m = &l->mods[i];
        m->overlap = 0, m->overlap_shown = 0, m->overlap_with[0] = 0;
        if (!is_skin(m)) continue;
        unsigned mine = loaded_colors(m), first_here = mine;
        for (int k = 0; k < l->n; k++) {
            const ModInfo *o = &l->mods[k];
            if (k == i || !is_skin(o) || strcmp(o->fighter, m->fighter)) continue;
            unsigned both = mine & loaded_colors(o);
            if (!both) continue;
            if (!m->overlap) snprintf(m->overlap_with, sizeof m->overlap_with, "%s", o->name);
            m->overlap |= both;
            if (k < i) first_here &= ~both;   /* (a mod before it wins those) */
        }
        m->overlap_shown = !!(first_here & m->overlap);
    }
}

/* Whether the same path of two mods comes from a skin over another: of their fighter, in a color both load */
static int overlap_path(const ModInfo *a, const ModInfo *b, const char *dest) {
    if (!(a->overlap & b->overlap) || strcmp(a->fighter, b->fighter)) return 0;
    char f[64];
    int c;
    return mod_path_color(dest, f, sizeof f, &c) && c < MOD_COLORS && !strcmp(f, a->fighter) && (a->overlap & b->overlap & 1u << c);
}

int mod_has_shared_files(const ModInfo *m) {
    char f[64];
    int c;
    for (int k = 0; k < m->npaths; k++)
        if (!mod_path_color(m->paths[k], f, sizeof f, &c) && mod_path_fighter(m->paths[k], f, sizeof f) && !strcmp(f, m->fighter)) return 1;
    return 0;
}

/* Which files of each enabled mod a mod before it already replaces (not those of a skin over another:
 * find_overlaps says those) */
static void find_conflicts(ModList *l) {
    size_t cap = 1;
    for (int i = 0; i < l->n; i++) cap += (size_t)l->mods[i].npaths;
    size_t size = 16;
    while (size < cap * 2) size <<= 1;
    struct Slot { const char *path; int mod; } *table = calloc(size, sizeof *table);
    char **owned = calloc(cap, sizeof *owned);
    if (!table || !owned) { free(table); free(owned); return; }
    size_t nowned = 0;
    for (int i = 0; i < l->n; i++) {
        ModInfo *m = &l->mods[i];
        m->conflicts = 0;
        m->conflict_with[0] = 0;
        if (!m->enabled) continue;
        for (int k = 0; k < m->npaths; k++) {
            char dest[2048];
            if (mod_path_off(m, m->paths[k])) continue;
            mod_dest_path(m, m->paths[k], dest, sizeof dest);
            unsigned long h = 5381;
            for (const char *c = dest; *c; c++) h = h * 33 + (unsigned char)*c;
            size_t at = h & (size - 1);
            while (table[at].path && strcmp(table[at].path, dest)) at = (at + 1) & (size - 1);
            if (table[at].path) {
                ModInfo *o = &l->mods[table[at].mod];
                if (overlap_path(m, o, dest)) continue;
                if (!m->conflicts++) snprintf(m->conflict_with, sizeof m->conflict_with, "%s", o->name);
                if (!o->conflicts++) snprintf(o->conflict_with, sizeof o->conflict_with, "%s", m->name);
                continue;
            }
            char *copy = strdup(dest);
            if (!copy) continue;
            owned[nowned++] = copy;
            table[at].path = copy, table[at].mod = i;
        }
    }
    for (size_t i = 0; i < nowned; i++) free(owned[i]);
    free(owned);
    free(table);
}

static int by_key(const void *a, const void *b) { return strcasecmp(((const ModInfo *)a)->key, ((const ModInfo *)b)->key); }
static int by_order(const void *a, const void *b) {   /* (the ones with an order first, by it; then by key) */
    const ModInfo *x = a, *y = b;
    unsigned ox = x->order > 0 ? (unsigned)x->order : ~0u, oy = y->order > 0 ? (unsigned)y->order : ~0u;
    return ox != oy ? (ox < oy ? -1 : 1) : by_key(a, b);
}

int mod_scan(ModList *l, const char *root) {
    mod_list_free(l);
    snprintf(l->root, sizeof l->root, "%s", root);
    const char *v = getenv("SSBU_MODS");
    l->off = v && !strcmp(v, "0");
    if (l->off) return 0;
    mkdir(root, 0755);
    DIR *d = opendir(root);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) && l->n < MOD_MAX) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || !strcmp(e->d_name, ".netplay")) continue;
        char full[1024];
        snprintf(full, sizeof full, "%s/%s", root, e->d_name);
        struct stat st;
        if (stat(full, &st) || !S_ISDIR(st.st_mode)) continue;
        ModInfo *m = &l->mods[l->n++];
        memset(m, 0, sizeof *m);
        memset(m->to, -1, sizeof m->to);
        snprintf(m->dir, sizeof m->dir, "%s", e->d_name);
        snprintf(m->key, sizeof m->key, "%s", e->d_name + (e->d_name[0] == '.'));
        snprintf(m->name, sizeof m->name, "%s", m->key);
        m->enabled = e->d_name[0] != '.';
        char info[1100];
        snprintf(info, sizeof info, "%s/info.toml", full);
        read_info(m, info);
        walk(m, full, "", 0);
        classify(m);
        /* a name ending in -c0Y: one fighter, one color, moved there */
        size_t kl = strlen(m->key);
        int c;
        if (kl > 4 && m->key[kl - 4] == '-' && is_color(m->key + kl - 3, 3, &c) && m->fighters == 1 && m->colors &&
            !(m->colors & (m->colors - 1))) {
            if (c < MOD_COLORS) {
                int from = __builtin_ctz(m->colors);
                if (from != c) { m->to[from] = (signed char)c; m->from_name = 1; }
            } else fprintf(stderr, "[mods] %s: only c00-c07; left where it is\n", m->key);
        }
    }
    closedir(d);
    qsort(l->mods, (size_t)l->n, sizeof l->mods[0], by_key);
    read_slots(l);
    int ordered = 0;
    for (int i = 0; i < l->n; i++) ordered |= l->mods[i].order > 0;
    if (ordered) qsort(l->mods, (size_t)l->n, sizeof l->mods[0], by_order);   /* (a room's: the host's order - the first mod wins where two clash) */
    find_overlaps(l);
    find_conflicts(l);
    return 1;
}

void mod_list_free(ModList *l) {
    for (int i = 0; i < l->n; i++) {
        for (int k = 0; k < l->mods[i].npaths; k++) free(l->mods[i].paths[k]), free(l->mods[i].real[k]);
        free(l->mods[i].paths);
        free(l->mods[i].real);
        l->mods[i].paths = NULL;
        l->mods[i].real = NULL;
        l->mods[i].npaths = 0;
    }
    l->n = 0;
}

int mod_find(const ModList *l, const char *key) {
    for (int i = 0; i < l->n; i++)
        if (!strcmp(l->mods[i].key, key)) return i;
    return -1;
}

/* ---- config.json ---------------------------------------------------------------------------- */
/* ARCropolis' config.json: of it, "new-dir-files" - {"<data.arc directory>": ["<new file's path>", ...]}:
 * files that are not in data.arc, added to the game as children of that directory (mod-support 1.4c).
 * The other keys (new-shared-files, new-dir-infos...) are not read. A small reader of JSON: strings,
 * objects, arrays and the rest skipped. */
typedef struct { const char *p, *end; } Json;

static void json_ws(Json *j) { while (j->p < j->end && isspace((unsigned char)*j->p)) j->p++; }

/* A string into out (lower case, '\\' as '/' for paths): 1, 0 not a string */
static int json_str(Json *j, char *out, size_t n) {
    json_ws(j);
    if (j->p >= j->end || *j->p != '"') return 0;
    size_t w = 0;
    for (j->p++; j->p < j->end && *j->p != '"'; j->p++) {
        char c = *j->p;
        if (c == '\\' && j->p + 1 < j->end) {
            c = *++j->p;
            if (c == 'u') { j->p += j->p + 4 < j->end ? 4 : 0; c = '?'; }   /* (not in paths) */
            else if (c == '\\') c = '/';
            else if (c == 'n' || c == 't' || c == 'r') c = ' ';
        }
        if (w + 1 < n) out[w++] = (char)tolower((unsigned char)c);
    }
    if (j->p < j->end) j->p++;
    out[w] = 0;
    return 1;
}

static void json_skip(Json *j, int depth) {   /* any value */
    char tmp[8];
    json_ws(j);
    if (j->p >= j->end || depth > 32) { j->p = j->end; return; }
    if (*j->p == '"') { json_str(j, tmp, sizeof tmp); return; }
    if (*j->p == '{' || *j->p == '[') {
        char close = *j->p == '{' ? '}' : ']';
        j->p++;
        for (;;) {
            json_ws(j);
            if (j->p >= j->end) return;
            if (*j->p == close) { j->p++; return; }
            if (*j->p == ',' || *j->p == ':') { j->p++; continue; }
            json_skip(j, depth + 1);
        }
    }
    while (j->p < j->end && !strchr(",}]", *j->p) && !isspace((unsigned char)*j->p)) j->p++;
}

typedef struct { char *path, *dir; } NewFile;

/* config.json's new-dir-files of mod m: *out malloc'd pairs (path, directory), their count */
static int read_new_files_root(const char *root, const ModInfo *m, NewFile **out) {
    *out = NULL;
    if (!m->has_config) return 0;
    char dirname[4096], file[4352], fallback[4352];
    snprintf(dirname, sizeof dirname, "%s/%s", root, m->dir);
    file[0] = fallback[0] = 0;
    DIR *d = opendir(dirname);
    for (struct dirent *e; d && (e = readdir(d));) {
        if (!strcasecmp(e->d_name, "config.json")) snprintf(file, sizeof file, "%s/%s", dirname, e->d_name);
        else if (!strcasecmp(e->d_name, "config.txt")) snprintf(fallback, sizeof fallback, "%s/%s", dirname, e->d_name);
    }
    if (d) closedir(d);
    if (!*file && *fallback) snprintf(file, sizeof file, "%s", fallback);
    FILE *f = *file ? fopen(file, "rb") : NULL;
    if (!f) return 0;
    char *text = NULL;
    long len = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    if (len > 0 && len < (16 << 20) && !fseek(f, 0, SEEK_SET) && (text = malloc((size_t)len))) {
        if (fread(text, 1, (size_t)len, f) != (size_t)len) { free(text); text = NULL; }
    }
    fclose(f);
    if (!text) return 0;
    Json j = {text, text + len};
    int n = 0, cap = 0, bad = 0;
    NewFile *v = NULL;
    char key[1024], dir[1024], path[2048];
    json_ws(&j);
    if (j.p < j.end && *j.p == '{') {
        j.p++;
        while (!bad) {
            json_ws(&j);
            if (j.p >= j.end || *j.p == '}') break;
            if (*j.p == ',') { j.p++; continue; }
            if (!json_str(&j, key, sizeof key)) { bad = 1; break; }
            json_ws(&j);
            if (j.p < j.end && *j.p == ':') j.p++;
            json_ws(&j);
            if (strcmp(key, "new-dir-files") || j.p >= j.end || *j.p != '{') { json_skip(&j, 0); continue; }
            j.p++;
            for (;;) {   /* "dir": [paths] */
                json_ws(&j);
                if (j.p >= j.end || *j.p == '}') { if (j.p < j.end) j.p++; break; }
                if (*j.p == ',') { j.p++; continue; }
                if (!json_str(&j, dir, sizeof dir)) { bad = 1; break; }
                json_ws(&j);
                if (j.p < j.end && *j.p == ':') j.p++;
                json_ws(&j);
                if (j.p >= j.end || *j.p != '[') { json_skip(&j, 0); continue; }
                j.p++;
                for (;;) {
                    json_ws(&j);
                    if (j.p >= j.end || *j.p == ']') { if (j.p < j.end) j.p++; break; }
                    if (*j.p == ',') { j.p++; continue; }
                    if (!json_str(&j, path, sizeof path)) { json_skip(&j, 0); continue; }
                    size_t dl = strlen(dir);
                    while (dl && dir[dl - 1] == '/') dir[--dl] = 0;
                    if (n == cap) {
                        NewFile *q = realloc(v, sizeof *v * (size_t)(cap = cap ? cap * 2 : 32));
                        if (!q) { bad = 1; break; }
                        v = q;
                    }
                    v[n].path = strdup(path), v[n].dir = strdup(dir);
                    if (!v[n].path || !v[n].dir) { free(v[n].path); free(v[n].dir); bad = 1; break; }
                    n++;
                }
            }
        }
    }
    if (bad) fprintf(stderr, "[mods] %s: config.json could not be read whole; %d new files from it\n", m->key, n);
    free(text);
    *out = v;
    return n;
}

static int read_new_files(const ModList *l, const ModInfo *m, NewFile **out) {
    return read_new_files_root(l->root, m, out);
}

int mod_config_has_new_file(const char *root, const ModInfo *m, const char *path) {
    NewFile *v = NULL;
    int n = read_new_files_root(root, m, &v), found = 0;
    for (int i = 0; i < n; i++) {
        if (!found && !strcasecmp(v[i].path, path)) found = 1;
        free(v[i].path);
        free(v[i].dir);
    }
    free(v);
    return found;
}

/* ---- what the game loads -------------------------------------------------------------------- */
static int by_dest_name(const void *a, const void *b) { return strcmp(((const ModArcFile *)a)->dest, ((const ModArcFile *)b)->dest); }

/* A fighter's file a color move took elsewhere ("fighter/inkling/model/body/c05/def_inkling_c06_001_col.nutexb"):
 * its color's data.arc directory ("fighter/inkling/c05"), into dir; else "" left. Some fighters' files are
 * named by their color (Inkling's textures), and the color it goes to has none of those names: there
 * they are new files of that directory - what a reslotter's config.json says (mod_arc only adds a
 * file of a directory when data.arc does not have it already) */
static void moved_dir(const char *dest, char *dir, size_t n) {
    if (strncmp(dest, "fighter/", 8)) return;
    const char *name = dest + 8, *slash = strchr(name, '/');
    if (!slash) return;
    for (const char *c = slash; (c = strstr(c, "/c")) != NULL; c++)
        if (isdigit((unsigned char)c[2]) && isdigit((unsigned char)c[3]) && c[4] == '/') {
            snprintf(dir, n, "fighter/%.*s/c%c%c", (int)(slash - name), name, c[2], c[3]);
            return;
        }
}

/* Fighters whose cross-body color moves are supported by cloning the source color's vanilla body,
 * motion, camera, and voice in mod_arc.c (e.g. Inkling girl c00/2/4/6 <-> boy c01/3/5/7). */
static int cross_body_ok(const char *fighter) {
    return fighter && !strcmp(fighter, "inkling");
}

static uint8_t cross_body_source(const ModInfo *m, int from, int to) {
    if (!cross_body_ok(m->fighter) || from < 0 || from >= MOD_COLORS || to < 0 || to >= MOD_COLORS || from == to) return 0;
    if (mod_body_hook) {
        uint64_t a = mod_body_hook(m->fighter, from), b = mod_body_hook(m->fighter, to);
        if (a && b) return a != b ? (uint8_t)(from + 1) : 0;
    }
    return ((from ^ to) & 1) ? (uint8_t)(from + 1) : 0;
}

/* A move of mod m that puts a color where the game's fighter has another body (unsupported fighter):
 * the first such color, else -1 */
static int other_body(const ModInfo *m) {
    if (!mod_body_hook || !m->fighter[0] || m->fighters != 1 || cross_body_ok(m->fighter)) return -1;
    for (int c = 0; c < MOD_COLORS; c++) {
        int to = mod_color_to(m, c);
        if (!(m->colors & 1u << c) || to == c) continue;
        uint64_t a = mod_body_hook(m->fighter, c), b = mod_body_hook(m->fighter, to);
        if (a && b && a != b) return c;
    }
    return -1;
}

static int mkdirs(char *path) {   /* path's folders (its last part a file) */
    for (char *s = strchr(path + 1, '/'); s; s = strchr(s + 1, '/')) {
        *s = 0;
        int ok = !mkdir(path, 0755) || errno == EEXIST;
        *s = '/';
        if (!ok) return 0;
    }
    return 1;
}

/* A param file of a color-less path (fighter/common/param/effect.prc) of moved mod m: its entries of the
 * colors moved taken along (mod_prc_move), written to cache/mods/moved/<mod>/<path> - src then that
 * one. 0 nothing to do (src left). */
/* bytes written to file (its folders made; the same bytes there already: left, its date too) - 1 done */
static int write_same(const char *file, const unsigned char *b, size_t n) {
    FILE *had = fopen(file, "rb");
    if (had) {
        unsigned char *old = malloc(n + 1);
        int same = old && fread(old, 1, n + 1, had) == n && !memcmp(old, b, n);
        free(old);
        fclose(had);
        if (same) return 1;
    }
    char path[4200], tmp[4300];
    snprintf(path, sizeof path, "%s", file);
    snprintf(tmp, sizeof tmp, "%s.new", file);
    FILE *w = mkdirs(path) ? fopen(tmp, "wb") : NULL;
    int ok = w && fwrite(b, 1, n, w) == n;
    if (w) ok &= fclose(w) == 0;
    if (ok && !rename(tmp, file)) return 1;
    unlink(tmp);
    return 0;
}

/* cache/mods/moved/<mod>/<path> (mods/'s), moved/<its root's tag>/<mod>/<path> (a profile's: its colors its own): into out */
static void moved_file(const ModList *l, const ModInfo *m, const char *path, char *out, size_t n) {
    char cache[2048], own[1024], tag[17];
    mod_normalize_cache(l->root, cache, sizeof cache);
    mod_root(own, sizeof own);
    const char *base = strrchr(l->root, '/');
    if (!strcmp(l->root, own) || (base && !strcmp(base, "/mods"))) snprintf(out, n, "%s/moved/%s/%s", cache, m->key, path);
    else {
        mod_root_tag(l->root, tag);
        snprintf(out, n, "%s/moved/%s/%s/%s", cache, tag, m->key, path);
    }
}

static int moved_prc(const ModList *l, const ModInfo *m, const char *path, char *src, size_t n) {
    size_t pl = strlen(path);
    int layout = pl >= 11 && !strcmp(path + pl - 11, "/layout.arc");
    if (!mod_game_file_hook || ((pl < 5 || strcmp(path + pl - 4, ".prc")) && !layout)) return 0;
    char f[64];
    int c;
    if (mod_path_color(path, f, sizeof f, &c)) return 0;   /* (a color's own: its path moves instead) */
    signed char to[8];
    int any = 0;
    for (int k = 0; k < 8; k++) to[k] = (signed char)(m->colors & 1u << k ? mod_color_to(m, k) : -1), any |= to[k] >= 0 && to[k] != k;
    if (!any) return 0;
    FILE *fp = fopen(src, "rb");
    if (!fp) return 0;
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    rewind(fp);
    unsigned char *mine = size > 0 && size < (64 << 20) ? malloc((size_t)size) : NULL;
    int ok = mine && fread(mine, 1, (size_t)size, fp) == (size_t)size;
    fclose(fp);
    uint64_t gsize = 0;
    unsigned char *game = ok ? mod_game_file_hook(path, &gsize) : NULL;
    int moved = !game ? 0 : layout ? mod_layout_move(mine, (size_t)size, game, (size_t)gsize, to) : mod_prc_move(mine, (size_t)size, game, (size_t)gsize, to);
    free(game);
    if (moved) {
        char out[4096];
        moved_file(l, m, path, out, sizeof out);   /* (the same as last time: left as it is, its date too - the table's cache keeps) */
        if (write_same(out, mine, (size_t)size)) {
            fprintf(stderr, "[mods] %s: %s: %d of its colors' entries moved with them\n", m->key, path, moved);
            snprintf(src, n, "%s", out);
        } else {
            moved = 0;
            fprintf(stderr, "[mods] %s: %s: cannot write %s; its colors' entries stay where they were\n", m->key, path, out);
        }
    }
    free(mine);
    return moved;
}

/* The game's textures a moved mod's material names and the mod does not bring: a reslotter copies them.
 * Its material (a .numatb of a color it moves) names textures of its color, the mod's own or the game's
 * there ("alp_inkling_c06_002_col": Splatsune Inku's hair, the game's c06 one); the color it goes to has
 * none of those names, and without them the hair is black. Each: the game's file of the color it was
 * made for, written to cache/mods/moved/<mod>/, a new file of the color it goes to. Appended to *v. */
static int dep_path(const ModInfo *m, const char *p);
static void moved_texture_of(const ModList *l, const ModInfo *m, const char *p, const char *src, ModArcFile **v, int *n, int *cap) {
    {
        size_t pl = strlen(p);
        char f[64], mdest[2048], dir[1100] = "";
        int c;
        if (pl < 7 || strcmp(p + pl - 7, ".numatb") || !mod_path_color(p, f, sizeof f, &c) || strcmp(f, m->fighter)) return;
        mod_dest_path(m, p, mdest, sizeof mdest);
        if (!strcmp(mdest, p)) return;   /* (not moved) */
        moved_dir(mdest, dir, sizeof dir);
        const char *slash = strrchr(p, '/');
        if (!*dir || !slash) return;
        size_t dl = (size_t)(slash - p) + 1;
        FILE *fp = fopen(src, "rb");
        if (!fp) return;
        fseek(fp, 0, SEEK_END);
        long size = ftell(fp);
        rewind(fp);
        unsigned char *mat = size > 0 && size < (16 << 20) ? malloc((size_t)size + 1) : NULL;
        int ok = mat && fread(mat, 1, (size_t)size, fp) == (size_t)size;
        fclose(fp);
        if (!ok) { free(mat); return; }
        mat[size] = 0;
        int copied = 0;
        for (long i = 0; i < size; i++) {   /* (its names: a string after a byte that is not a letter, ended by a 0) */
            if (!(isalnum(mat[i]) || mat[i] == '_') || (i && (isalnum(mat[i - 1]) || mat[i - 1] == '_'))) continue;
            long e = i;
            while (e < size && (isalnum(mat[e]) || mat[e] == '_')) e++;
            if (e >= size || mat[e] || e - i < 4 || e - i > 120) { i = e; continue; }
            char name[128], path[2048], dest[2048];
            for (long j = i; j < e; j++) name[j - i] = (char)tolower(mat[j]);
            name[e - i] = 0;
            i = e;
            snprintf(path, sizeof path, "%.*s%s.nutexb", (int)dl, p, name);
            int has = 0;
            for (int q = 0; q < m->npaths && !has; q++) has = !strcmp(m->paths[q], path);
            if (has) continue;   /* (the mod's own) */
            mod_dest_path(m, path, dest, sizeof dest);
            for (int q = 0; q < *n && !has; q++) has = !strcmp((*v)[q].dest, dest);
            if (has) continue;   /* (another material named it first, or its color got it: mod_color_plan) */
            uint64_t gsize = 0;
            void *there = mod_game_file_hook(dest, &gsize);
            if (there) { free(there); continue; }   /* (the color it goes to has it: that one) */
            unsigned char *game = mod_game_file_hook(path, &gsize);
            if (!game) continue;   /* (not a texture of the game's there either) */
            char file[4096];
            moved_file(l, m, dest, file, sizeof file);
            int wrote = write_same(file, game, (size_t)gsize);
            free(game);
            struct stat st;
            if (!wrote || stat(file, &st)) continue;
            if (*n == *cap) {
                ModArcFile *q = realloc(*v, sizeof **v * (size_t)(*cap = *cap ? *cap * 2 : 256));
                if (!q) break;
                *v = q;
            }
            ModArcFile *x = &(*v)[*n];
            memset(x, 0, sizeof *x);
            x->dest = strdup(dest), x->src = strdup(file), x->mod = strdup(m->key), x->dir = strdup(dir);
            if (!x->dest || !x->src || !x->mod || !x->dir) { free(x->dest); free(x->src); free(x->mod); free(x->dir); break; }
            x->size = (uint64_t)st.st_size;
            x->mtime = (uint64_t)st.st_mtim.tv_sec * 1000000000ull + (uint64_t)st.st_mtim.tv_nsec;
            (*n)++, copied++;
        }
        free(mat);
        if (copied) fprintf(stderr, "[mods] %s: %s: %d of the game's textures it names copied with it\n", m->key, mdest, copied);
    }
}

/* Its own materials', and those its colors got (mod_color_plan: on ones only) */
static void moved_textures(const ModList *l, const ModInfo *m, const ModColorFile *got, int ngot, ModArcFile **v, int *n, int *cap) {
    if (!mod_game_file_hook) return;
    char src[4096];
    for (int k = 0; k < m->npaths; k++) {
        if (dep_path(m, m->paths[k])) continue;
        snprintf(src, sizeof src, "%s/%s/%s", l->root, m->dir, m->real[k]);
        moved_texture_of(l, m, m->paths[k], src, v, n, cap);
    }
    for (int i = 0; i < ngot; i++) {
        if (!(m->colors & 1u << got[i].color)) continue;
        snprintf(src, sizeof src, "%s/%s/%s", l->root, m->dir, m->real[got[i].src]);
        moved_texture_of(l, m, got[i].dest, src, v, n, cap);
    }
}

/* ---- each color whole (mod-self-contained-colors): what each of a mod's skins gets from the others ---- */
#define COLOR_PLAN_VERSION 1
static int sound_half(const char *dest, size_t *base);
static int remove_tree(const char *path);

/* p (fighter f's, of a color) with its color made to: into out, 1 done */
static int recolor(const char *f, const char *p, int to, char *out, size_t n) {
    char pf[64];
    int c, digits;
    const char *at = path_color(p, pf, sizeof pf, &c, &digits);
    snprintf(out, n, "%s", p);
    if (!at || strcmp(pf, f) || c >= MOD_COLORS || (size_t)(at - p) + 3 > strlen(out)) return 0;
    char *o = out + (at - p) + (digits ? 0 : 1);
    if (!digits && !(isdigit((unsigned char)o[0]) && isdigit((unsigned char)o[1]) && !isdigit((unsigned char)o[2]))) return 0;
    o[0] = (char)('0' + to / 10), o[1] = (char)('0' + to % 10);
    return 1;
}

/* Its paths sorted, to tell whether it has one */
typedef struct { const ModInfo *m; int *by; } PathIndex;
static const ModInfo *index_of;
static int by_path(const void *a, const void *b) { return strcmp(index_of->paths[*(const int *)a], index_of->paths[*(const int *)b]); }
static int path_index_make(PathIndex *x, const ModInfo *m) {
    x->m = m, x->by = malloc(sizeof(int) * (size_t)(m->npaths ? m->npaths : 1));
    if (!x->by) return 0;
    for (int k = 0; k < m->npaths; k++) x->by[k] = k;
    index_of = m;
    qsort(x->by, (size_t)m->npaths, sizeof(int), by_path);
    return 1;
}
static int path_find(const PathIndex *x, const char *p) {   /* its index, -1 none */
    int lo = 0, hi = x->m->npaths - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, d = strcmp(x->m->paths[x->by[mid]], p);
        if (!d) return x->by[mid];
        if (d < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

/* The game's files at a and b the same (both there): 1 */
static int game_same(const char *a, const char *b) {
    uint64_t na = 0, nb = 0;
    unsigned char *x = mod_game_file_hook ? mod_game_file_hook(a, &na) : NULL, *y = x ? mod_game_file_hook(b, &nb) : NULL;
    int same = x && y && na == nb && !memcmp(x, y, (size_t)na);
    free(x), free(y);
    return same;
}

static int plan_add(ModColorFile **v, int *n, int *cap, int color, const char *dest, int src, int dep) {
    for (int i = 0; i < *n; i++)
        if ((*v)[i].color == color && !strcmp((*v)[i].dest, dest)) return 1;   /* (the first wins) */
    if (*n == *cap) {
        ModColorFile *q = realloc(*v, sizeof **v * (size_t)(*cap = *cap ? *cap * 2 : 64));
        if (!q) return 0;
        *v = q;
    }
    char *d = strdup(dest);
    if (!d) return 0;
    (*v)[(*n)++] = (ModColorFile){color, d, src, dep};
    return 1;
}

void mod_color_plan_free(ModColorFile *v, int n) {
    for (int i = 0; i < n; i++) free(v[i].dest);
    free(v);
}

/* Whether mod m gets a plan: one fighter's skins, more than one, or with files of other colors */
static int plan_wanted(const ModInfo *m) {
    return m->fighters == 1 && m->fighter[0] && m->all_colors && (m->dep_colors || (m->all_colors & (m->all_colors - 1)));
}

/* Its skin with the most model files of the fighter (the lowest of a tie): what the others take after */
static int plan_ref(const ModInfo *m) {
    int count[MOD_COLORS] = {0}, best = -1;
    char pre[96];
    snprintf(pre, sizeof pre, "fighter/%s/model/", m->fighter);
    for (int k = 0; k < m->npaths; k++) {
        char f[64];
        int c;
        if (!strncmp(m->paths[k], pre, strlen(pre)) && mod_path_color(m->paths[k], f, sizeof f, &c) && !strcmp(f, m->fighter) && c < MOD_COLORS)
            count[c]++;
    }
    for (int c = 0; c < MOD_COLORS; c++)
        if (m->all_colors & 1u << c && (best < 0 || count[c] > count[best])) best = c;
    return best;
}

/* The plan worked out: for each of its skins X, the files of its reference color R it does not bring in X
 * that the game has the same in R and X (a color's sound: both halves or neither), then the files of its
 * colors with no skin, each at X's place */
static int plan_compute(const ModInfo *m, int ref, const PathIndex *ix, ModColorFile **out) {
    ModColorFile *v = NULL;
    int n = 0, cap = 0;
    char px[2048], f[64];
    int c;
    for (int k = 0; k < m->npaths && mod_game_file_hook; k++) {
        const char *p = m->paths[k];
        if (!mod_path_color(p, f, sizeof f, &c) || strcmp(f, m->fighter) || c != ref) continue;
        uint64_t gs = 0;
        unsigned char *g = NULL;
        int tried = 0;
        for (int x = 0; x < MOD_COLORS; x++) {
            if (x == ref || !(m->all_colors & 1u << x) || !recolor(m->fighter, p, x, px, sizeof px) || path_find(ix, px) >= 0) continue;
            if (!tried) g = mod_game_file_hook(p, &gs), tried = 1;
            if (!g) break;
            uint64_t xs = 0;
            unsigned char *gx = mod_game_file_hook(px, &xs);
            if (gx && xs == gs && !memcmp(gx, g, (size_t)gs)) plan_add(&v, &n, &cap, x, px, k, 0);
            free(gx);
        }
        free(g);
    }
    /* a color's sound whole: a half only with the other (given too, or the game's the same in both colors) */
    for (int i = 0; i < n; i++) {
        size_t base;
        int h = sound_half(v[i].dest, &base);
        if (!h) continue;
        char other[2048], other_ref[2048];
        snprintf(other, sizeof other, "%.*s%s", (int)base, v[i].dest, h == 1 ? ".nus3bank" : ".nus3audio");
        int with = 0;
        for (int j = 0; j < n && !with; j++) with = j != i && v[j].color == v[i].color && !strcmp(v[j].dest, other);
        if (with) continue;
        recolor(m->fighter, other, ref, other_ref, sizeof other_ref);
        if (path_find(ix, other_ref) >= 0 || path_find(ix, other) >= 0 || !game_same(other_ref, other)) v[i].dep = -1;   /* (dropped below) */
    }
    int w = 0;
    for (int i = 0; i < n; i++) {
        if (v[i].dep < 0) { free(v[i].dest); continue; }
        v[w++] = v[i];
    }
    n = w;
    /* the files of its colors with no skin: with each skin (a portrait of no color's kind stays where it is) */
    for (int k = 0; k < m->npaths && m->dep_colors; k++) {
        const char *p = m->paths[k];
        int digits;
        if (!path_color(p, f, sizeof f, &c, &digits) || strcmp(f, m->fighter) || c >= MOD_COLORS || !(m->dep_colors & 1u << c) || digits) continue;
        for (int x = 0; x < MOD_COLORS; x++)
            if (m->all_colors & 1u << x && recolor(m->fighter, p, x, px, sizeof px) && path_find(ix, px) < 0) plan_add(&v, &n, &cap, x, px, k, 1);
    }
    *out = v;
    return n;
}

/* cache/mods/colors/<its hash>: into out */
static void plan_dir(const ModList *l, const ModInfo *m, char *out, size_t n) {
    char cache[2048];
    mod_normalize_cache(l->root, cache, sizeof cache);
    uint64_t h = mod_content_hash(m, l->root) ^ (0x9e3779b97f4a7c15ull * COLOR_PLAN_VERSION);
    snprintf(out, n, "%s/colors/%016llx", cache, (unsigned long long)h);
}

static int plan_read(const char *file, const PathIndex *ix, ModColorFile **out, int *ref) {
    FILE *fp = fopen(file, "rb");
    if (!fp) return -1;
    ModColorFile *v = NULL;
    int n = 0, cap = 0, ok = 1;
    char line[4400];
    *ref = -1;
    while (ok && fgets(line, sizeof line, fp)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "# reference c", 13)) { *ref = atoi(line + 13); continue; }
        if (!line[0] || line[0] == '#') continue;
        char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL, *t3 = t2 ? strchr(t2 + 1, '\t') : NULL;
        if (!t3 || line[0] != 'c') { ok = 0; break; }
        *t1 = *t2 = *t3 = 0;
        int k = path_find(ix, t2 + 1);
        ok = k >= 0 && plan_add(&v, &n, &cap, atoi(line + 1), t1 + 1, k, !strcmp(t3 + 1, "dep"));
    }
    fclose(fp);
    if (!ok) { mod_color_plan_free(v, n); return -1; }   /* (not this mod's any more: made again) */
    *out = v;
    return n;
}

int mod_color_plan(const ModList *l, const ModInfo *m, ModColorFile **out, int *ref) {
    *out = NULL, *ref = -1;
    if (!plan_wanted(m)) return 0;
    PathIndex ix;
    if (!path_index_make(&ix, m)) return 0;
    char dir[2300], file[2400];
    plan_dir(l, m, dir, sizeof dir);
    snprintf(file, sizeof file, "%s/plan.txt", dir);
    int n = plan_read(file, &ix, out, ref);
    if (n < 0) {
        *ref = plan_ref(m);
        n = plan_compute(m, *ref, &ix, out);
        if (mod_game_file_hook) {   /* (without the game: worked out for now, not kept) */
            size_t cap = 256 + (size_t)n * 4400, o = 0;
            char *text = malloc(cap);
            if (text) {
                o += (size_t)snprintf(text + o, cap - o, "# mod-self-contained-colors v%d: %s\n# reference c%02d\n", COLOR_PLAN_VERSION, m->key, *ref);
                for (int i = 0; i < n && o < cap; i++)
                    o += (size_t)snprintf(text + o, cap - o, "c%02d\t%s\t%s\t%s\n", (*out)[i].color, (*out)[i].dest, m->paths[(*out)[i].src],
                                          (*out)[i].dep ? "dep" : "shared");
                if (o >= cap || !write_same(file, (unsigned char *)text, o)) fprintf(stderr, "[mods] %s: cannot write %s\n", m->key, file);
                else fprintf(stderr, "[mods] %s: each color whole: %d file%s given to its colors (%s)\n", m->key, n, n == 1 ? "" : "s", file);
                free(text);
            }
        }
    }
    free(ix.by);
    return n;
}

int mod_colors_tidy(const ModList *l) {
    if (l->off || !l->n) return 0;
    uint64_t *h = calloc((size_t)l->n + 1, sizeof(uint64_t));
    if (!h) return 0;
    for (int i = 0; i < l->n; i++) h[i] = mod_content_hash(&l->mods[i], l->root);
    int gone = mod_colors_tidy_known(l->root, h, l->n);
    free(h);
    return gone;
}

int mod_colors_tidy_known(const char *root, const uint64_t *hashes, int nh) {
    if (nh <= 0) return 0;
    char cache[2048], dir[2200];
    mod_normalize_cache(root, cache, sizeof cache);
    snprintf(dir, sizeof dir, "%s/colors", cache);
    DIR *d = opendir(dir);
    if (!d) return 0;
    int gone = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        int known = 0;
        unsigned long long x = strtoull(e->d_name, NULL, 16);
        for (int i = 0; i < nh && !known; i++) known = (hashes[i] ^ (0x9e3779b97f4a7c15ull * COLOR_PLAN_VERSION)) == x;   /* (plan_dir's) */
        if (known) continue;
        char p[4096];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        gone += !remove_tree(p);
    }
    closedir(d);
    return gone;
}

/* One of its paths that does not load where it is: a file of a color with no skin (it goes with its
 * skins: mod_color_plan), not a portrait */
static int dep_path(const ModInfo *m, const char *p) {
    char f[64];
    int c, digits;
    return m->dep_colors && m->fighters == 1 && path_color(p, f, sizeof f, &c, &digits) && !digits && !strcmp(f, m->fighter) && c < MOD_COLORS &&
           (m->dep_colors & 1u << c);
}

/* A per-color effect or trail texture (effect/fighter/<f>/ef_<f>_cXX.eff or
 * effect/fighter/<f>/trail_cXX/*.nutexb) not listed in config.json's new-dir-files still needs
 * to load with that fighter color's directory so the native one-slot-effect runtime can register it. */
static void one_slot_eff_dir(const char *dest, char *dir, size_t n) {
    if (strncmp(dest, "effect/fighter/", 15)) return;
    const char *f = dest + 15, *slash = strchr(f, '/');
    if (!slash || slash == f) return;
    size_t fl = (size_t)(slash - f);
    const char *rest = slash + 1;
    int c = -1;
    if (!strncmp(rest, "ef_", 3) && !strncmp(rest + 3, f, fl) && rest[3 + fl] == '_') {
        size_t tl = color_token(rest + 4 + fl, &c);
        if (!tl || strcmp(rest + 4 + fl + tl, ".eff")) return;
    } else if (!strncmp(rest, "trail_", 6)) {
        size_t tl = color_token(rest + 6, &c);
        const char *file = rest + 6 + tl;
        size_t flen = tl ? strlen(file) : 0;
        if (!tl || file[0] != '/' || strchr(file + 1, '/') || flen < 8 || strcmp(file + flen - 7, ".nutexb")) return;
    } else return;
    if (c < 0) return;
    if (c < 100) snprintf(dir, n, "fighter/%.*s/c%02d", (int)fl, f, c);
    else snprintf(dir, n, "fighter/%.*s/c%d", (int)fl, f, c);
}

/* A model's folder (fighter/<f>/model/<part>/<color>/) whose mesh (model.numdlb or model.numshb) a mod
 * brings: its length in dest, 0 for another file */
static size_t mesh_folder(const char *dest) {
    if (strncmp(dest, "fighter/", 8) || !strstr(dest, "/model/")) return 0;
    const char *base = strrchr(dest, '/');
    if (!base || (strcmp(base + 1, "model.numdlb") && strcmp(base + 1, "model.numshb"))) return 0;
    return (size_t)(base - dest);
}

/* One mod per model folder: a mesh, its materials and its textures go together, and one mod's mesh with
 * another's materials comes out black or not at all. The first mod (in order) that brings a mesh for a
 * folder has it; another that brings a mesh there too puts nothing in it. A mod with no mesh there (its
 * textures only, a recolor) still goes in file by file. v in mod order; the files kept, in order: their count */
static int model_folders_once(ModArcFile *v, int n) {
    typedef struct { const char *dest; size_t len; const char *mod; int owner, said; } Mesh;
    Mesh *mesh = NULL;
    int nmesh = 0;
    for (int i = 0; i < n; i++) {   /* (each mod's mesh folders, once; owner: the folder's first) */
        size_t len = mesh_folder(v[i].dest);
        if (!len) continue;
        int mine = 0, first = 1;
        for (int k = 0; k < nmesh; k++) {
            if (mesh[k].len != len || strncmp(mesh[k].dest, v[i].dest, len)) continue;
            first = 0;
            mine |= !strcmp(mesh[k].mod, v[i].mod);
        }
        if (mine) continue;
        Mesh *q = realloc(mesh, sizeof *q * (size_t)(nmesh + 1));
        if (!q) break;
        mesh = q;
        mesh[nmesh++] = (Mesh){v[i].dest, len, v[i].mod, first, 0};
    }
    unsigned char *drop = nmesh ? calloc((size_t)n, 1) : NULL;
    for (int i = 0; drop && i < n; i++) {
        if (strncmp(v[i].dest, "fighter/", 8)) continue;
        const char *slash = strrchr(v[i].dest, '/');
        size_t len = (size_t)(slash - v[i].dest);
        int owner = -1, loser = -1;   /* (the folder's owner; this mod's mesh there, not the owner's) */
        for (int k = 0; k < nmesh; k++) {
            if (mesh[k].len != len || strncmp(mesh[k].dest, v[i].dest, len)) continue;
            if (mesh[k].owner) owner = k;
            else if (!strcmp(mesh[k].mod, v[i].mod)) loser = k;
        }
        if (owner < 0 || loser < 0) continue;
        drop[i] = 1;
        if (!mesh[loser].said++)
            fprintf(stderr, "[mods] %s: %.*s left out - its model is %s's (that mod comes first; one mod per model folder)\n",
                    v[i].mod, (int)len, v[i].dest, mesh[owner].mod);
    }
    int w = 0;
    for (int i = 0; i < n; i++) {
        if (drop && drop[i]) { free(v[i].dest); free(v[i].src); free(v[i].mod); free(v[i].dir); continue; }
        v[w++] = v[i];
    }
    free(drop);
    free(mesh);
    return w;
}

static int load_list(const ModList *l, ModArcFile **out, ModNames *shared, int own_names) {
    *out = NULL;
    int n = 0, cap = 0;
    ModArcFile *v = NULL;
    /* the fighters' names per color (mod-per-slot-names): the mods' name files read, not loaded; made into
     * the game's msg_name and ui_chara_db after them all (without the game's files: the game's names). */
    ModNames *names = own_names ? (mod_names_on() ? mod_names_new() : NULL) : shared;
    for (int i = 0; i < l->n; i++) {
        if (!l->mods[i].enabled) continue;
        if (l->mods[i].all_colors && !l->mods[i].colors) {   /* (every color off: as if disabled) */
            fprintf(stderr, "[mods] %s: every color left out; not loaded\n", l->mods[i].key);
            continue;
        }
        ModInfo own = l->mods[i];   /* (a copy: its move may be undone for this load) */
        const ModInfo *m = &own;
        int bad = other_body(m);
        if (bad >= 0) {
            fprintf(stderr, "[mods] %s: moved to color %d, where %s has another body (skeleton); loaded at its own colors\n",
                    m->key, mod_color_to(m, bad) + 1, mod_fighter_name(m->fighter));
            for (int c = 0; c < MOD_COLORS; c++) own.to[c] = -1;
        }
        NewFile *nf;
        int nnf = read_new_files(l, m, &nf);
        /* the normalizer's corrections, when Fix was chosen for it (mod_normalize.h): its paths hidden or
         * served elsewhere, its banks with an ID of its own, the files it adds */
        uint64_t mh = mod_content_hash(m, l->root);
        ModReport plan;
        char pdir[2300] = "";
        int planned = mod_plan_get(m, l->root, mh, &plan, pdir, sizeof pdir);
        for (int k = 0; k < m->npaths + (planned ? plan.n : 0); k++) {
            const char *p;
            int own_bank = 0, added = k >= m->npaths, hidden = 0;
            char added_src[4096] = "";
            if (!added) {
                p = m->paths[k];
                for (int x = 0; planned && x < plan.n; x++) {
                    const ModFinding *y = &plan.v[x];
                    if (y->file != k) continue;
                    if (y->fix == NFIX_HIDE) hidden = 1;
                    else if (y->fix == NFIX_RENAME && y->served[0]) p = y->served;
                    else if (y->fix == NFIX_REPLACE) own_bank = 1;
                }
                if (hidden) continue;
            } else {
                const ModFinding *y = &plan.v[k - m->npaths];
                if (y->fix != NFIX_ADD || !y->served[0]) continue;
                p = y->served, own_bank = 1;
                snprintf(added_src, sizeof added_src, "%s/%s", pdir, y->served);
            }
            if (!strncmp(p, "stream;", 7) || !strncmp(p, "stream:", 7)) continue;
            if (names && mod_names_path(p)) continue;   /* (its names: mod_names_add, below) */
            if (mod_path_off(m, p) || dep_path(m, p)) continue;   /* (a color with no skin: its files go with the skins, below) */
            char dest[2048], src[4096], dir[1100] = "";
            mod_dest_path(m, p, dest, sizeof dest);
            for (int x = 0; x < nnf && !*dir; x++)
                if (!strcmp(nf[x].path, p)) {   /* (the directory moves with the color: "fighter/lucina/c03" read as a path) */
                    char probe[1100];
                    snprintf(probe, sizeof probe, "%s/x", nf[x].dir);
                    mod_dest_path(m, probe, dir, sizeof dir);
                    dir[strlen(dir) > 2 ? strlen(dir) - 2 : 0] = 0;
                }
            if (!*dir && strcmp(dest, p)) moved_dir(dest, dir, sizeof dir);
            if (!*dir) one_slot_eff_dir(dest, dir, sizeof dir);
            if (added) snprintf(src, sizeof src, "%s", added_src);
            else {
                snprintf(src, sizeof src, "%s/%s/%s", l->root, m->dir, m->real[k]);
                moved_prc(l, m, p, src, sizeof src);
            }
            struct stat st;
            if (stat(src, &st) || !S_ISREG(st.st_mode)) continue;
            if (!st.st_size) {   /* (an unfinished download: an empty file would replace the game's) */
                fprintf(stderr, "[mods] %s: %s is empty; not loaded\n", m->key, p);
                continue;
            }
            if (n == cap) {
                ModArcFile *q = realloc(v, sizeof *v * (size_t)(cap = cap ? cap * 2 : 256));
                if (!q) break;
                v = q;
            }
            ModArcFile *f = &v[n];
            memset(f, 0, sizeof *f);
            f->dest = strdup(dest), f->src = strdup(src), f->mod = strdup(m->key), f->dir = *dir ? strdup(dir) : NULL;
            if (!f->dest || !f->src || !f->mod || (*dir && !f->dir)) { free(f->dest); free(f->src); free(f->mod); free(f->dir); break; }
            f->mod_hash = mh, f->bank_id = own_bank;   /* (1: one of its own wanted; the ID is given below) */
            {
                char cf[64];
                int orig_c = -1;
                if (m->fighter[0] && mod_path_color(p, cf, sizeof cf, &orig_c) && !strcmp(cf, m->fighter))
                    f->body_from = cross_body_source(m, orig_c, mod_color_to(m, orig_c));
            }
            f->size = (uint64_t)st.st_size;
            f->mtime = (uint64_t)st.st_mtim.tv_sec * 1000000000ull + (uint64_t)st.st_mtim.tv_nsec;
            n++;
        }
        /* what each of its skins gets from its other colors (mod-self-contained-colors): files of their own,
         * after the ones the mod brings */
        ModColorFile *got;
        int ref, ngot = mod_color_plan(l, m, &got, &ref);
        for (int g = 0; g < ngot; g++) {
            const ModColorFile *x = &got[g];
            if (!(m->colors & 1u << x->color) || mod_path_off(m, x->dest)) continue;
            int hidden = 0, own_bank = 0;
            for (int y = 0; planned && y < plan.n; y++)
                if (plan.v[y].file == x->src) hidden |= plan.v[y].fix == NFIX_HIDE, own_bank |= plan.v[y].fix == NFIX_REPLACE;
            if (hidden) continue;
            char dest[2048], src[4096], dir[1100] = "";
            mod_dest_path(m, x->dest, dest, sizeof dest);
            if (strcmp(dest, x->dest)) moved_dir(dest, dir, sizeof dir);
            if (!*dir) one_slot_eff_dir(dest, dir, sizeof dir);
            snprintf(src, sizeof src, "%s/%s/%s", l->root, m->dir, m->real[x->src]);
            struct stat st;
            if (stat(src, &st) || !S_ISREG(st.st_mode) || !st.st_size) continue;
            if (n == cap) {
                ModArcFile *q = realloc(v, sizeof *v * (size_t)(cap = cap ? cap * 2 : 256));
                if (!q) break;
                v = q;
            }
            ModArcFile *f = &v[n];
            memset(f, 0, sizeof *f);
            f->dest = strdup(dest), f->src = strdup(src), f->mod = strdup(m->key), f->dir = *dir ? strdup(dir) : NULL;
            if (!f->dest || !f->src || !f->mod || (*dir && !f->dir)) { free(f->dest); free(f->src); free(f->mod); free(f->dir); break; }
            f->mod_hash = mh, f->bank_id = own_bank;
            f->body_from = cross_body_source(m, x->color, mod_color_to(m, x->color));
            f->size = (uint64_t)st.st_size;
            f->mtime = (uint64_t)st.st_mtim.tv_sec * 1000000000ull + (uint64_t)st.st_mtim.tv_nsec;
            n++;
        }
        if (planned) mod_report_free(&plan);
        moved_textures(l, m, got, ngot, &v, &n, &cap);
        mod_color_plan_free(got, ngot);
        for (int x = 0; x < nnf; x++) free(nf[x].path), free(nf[x].dir);
        free(nf);
        mod_names_add(names, l, m);   /* (as loaded: its colors moved, the ones off left out) */
    }
    if (own_names) mod_names_finish(names, l, &v, &n, &cap);
    n = model_folders_once(v, n);
    /* each path once: the first mod in order (a stable pass: the list is in mod order) */
    int w = 0;
    for (int i = 0; i < n; i++) {
        int dup = -1;
        for (int j = 0; j < w && dup < 0; j++) if (!strcmp(v[j].dest, v[i].dest)) dup = j;
        if (dup >= 0) {
            fprintf(stderr, "[mods] %s: %s is %s's (that mod comes first)\n", v[i].mod, v[i].dest, v[dup].mod);
            free(v[i].dest); free(v[i].src); free(v[i].mod); free(v[i].dir);
            continue;
        }
        v[w++] = v[i];
    }
    w = mod_load_audio_pairs(v, w);
    mod_load_bank_ids(v, w);
    qsort(v, (size_t)w, sizeof *v, by_dest_name);
    *out = v;
    return w;
}

int mod_load_list(const ModList *l, ModArcFile **out) { return load_list(l, out, NULL, 1); }
int mod_load_list_names(const ModList *l, ModArcFile **out, ModNames *names) { return load_list(l, out, names, 0); }

/* A fighter's sound served at dest (sound/bank/fighter_voice/vc_..., sound/bank/fighter/se_...): the length
 * of its name without the extension, and 1 its samples (.nus3audio) or 2 its bank (.nus3bank); 0 not one */
static int sound_half(const char *dest, size_t *base) {
    if (strncmp(dest, "sound/bank/fighter_voice/vc_", 28) && strncmp(dest, "sound/bank/fighter/se_", 22)) return 0;
    size_t l = strlen(dest);
    if (l > 10 && !strcmp(dest + l - 10, ".nus3audio")) { *base = l - 10; return 1; }
    if (l > 9 && !strcmp(dest + l - 9, ".nus3bank")) { *base = l - 9; return 2; }
    return 0;
}

int mod_load_audio_pairs(ModArcFile *v, int w) {
    /* each color's sound whole (mod-normalizer, mod-encapsulation): its samples and its bank from one mod,
     * or both the game's - the samples of one mod with another's bank (the bank says where each sound is
     * in the samples) play the wrong sounds, or none */
    unsigned char *gone = calloc((size_t)(w ? w : 1), 1);
    if (!gone) return w;
    for (int i = 0; i < w; i++) {
        size_t bi, bj;
        if (sound_half(v[i].dest, &bi) != 1) continue;
        for (int j = 0; j < w; j++) {
            if (sound_half(v[j].dest, &bj) != 2 || bi != bj || strncmp(v[i].dest, v[j].dest, bi)) continue;
            if (!strcmp(v[i].mod, v[j].mod)) break;
            fprintf(stderr, "[mods] %s and %s: %.*s's samples are %s's and its bank %s's; neither is loaded (the game's sound stays)\n",
                    v[i].mod, v[j].mod, (int)bi, v[i].dest, v[i].mod, v[j].mod);
            gone[i] = gone[j] = 1;
            break;
        }
    }
    int k = 0;
    for (int i = 0; i < w; i++) {
        if (gone[i]) { free(v[i].dest); free(v[i].src); free(v[i].mod); free(v[i].dir); continue; }
        v[k++] = v[i];
    }
    free(gone);
    return k;
}

void mod_load_bank_ids(ModArcFile *v, int w) {
    /* the banks of a mod's own: an ID each, from its mod and path, the next free one if another took it
     * (in the list's order: the conflicts'). None of the game's is that high (mod-normalizer design, §10). */
    for (int i = 0; i < w; i++) {
        if (!v[i].bank_id) continue;
        uint32_t id = normalize_bank_id(v[i].mod_hash, v[i].dest);
        for (int tries = 0, taken = 1; taken && tries < 65536; tries++) {
            taken = 0;
            for (int j = 0; j < i && !taken; j++) taken = v[j].bank_id == id;   /* (the ones before: given already) */
            if (taken) id = id + 1 < 65536 ? id + 1 : NORMALIZE_ID_BASE;
        }
        v[i].bank_id = id;
    }
}

void mod_load_free(ModArcFile *files, int n) {
    for (int i = 0; i < n; i++) free(files[i].dest), free(files[i].src), free(files[i].mod), free(files[i].dir);
    free(files);
}

/* ---- the actions ---------------------------------------------------------------------------- */
static void rescan_keep(ModList *l) {
    char root[512];
    snprintf(root, sizeof root, "%s", l->root);
    mod_scan(l, root);
}

int mod_set_enabled(ModList *l, int i, int on, char *err, size_t n) {
    if (read_only(l, err, n)) return 0;
    if (i < 0 || i >= l->n) { snprintf(err, n, "No mod selected"); return 0; }
    ModInfo *m = &l->mods[i];
    if (m->enabled == !!on) return 1;
    char from[1024], to[1024];
    snprintf(from, sizeof from, "%s/%s", l->root, m->dir);
    snprintf(to, sizeof to, "%s/%s%s", l->root, on ? "" : ".", m->key);
    struct stat st;
    if (!lstat(to, &st)) { snprintf(err, n, "Cannot rename: %s%s already exists", on ? "" : ".", m->key); return 0; }
    if (rename(from, to)) { snprintf(err, n, "Cannot rename %s: %s", m->dir, strerror(errno)); return 0; }
    fprintf(stderr, "[mods] %s %s\n", m->key, on ? "enabled" : "disabled");
    rescan_keep(l);
    return 1;
}

/* Everything under path, links themselves (never what they point to) */
static int remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st)) return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode)) return unlink(path);
    DIR *d = opendir(path);
    if (!d) return -1;
    struct dirent *e;
    int bad = 0;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char sub[4096];
        snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
        if (remove_tree(sub)) bad = 1;
    }
    closedir(d);
    return bad ? -1 : rmdir(path);
}

int mod_delete(ModList *l, int i, char *err, size_t n) {
    if (read_only(l, err, n)) return 0;
    if (i < 0 || i >= l->n) { snprintf(err, n, "No mod selected"); return 0; }
    ModInfo *m = &l->mods[i];
    char path[1024], real_root[PATH_MAX], real[PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", l->root, m->dir);
    /* only a folder right inside mods/ (its own place, not where a link leads) */
    if (!realpath(l->root, real_root) || !m->dir[0] || strchr(m->dir, '/') || !strcmp(m->dir, ".") || !strcmp(m->dir, "..")) {
        snprintf(err, n, "Cannot delete %s: not inside the mods folder", m->dir);
        return 0;
    }
    struct stat st;
    if (lstat(path, &st)) { snprintf(err, n, "Cannot delete %s: %s", m->dir, strerror(errno)); return 0; }
    if (S_ISLNK(st.st_mode)) {   /* a link to a mod elsewhere: the link goes, not the files */
        if (unlink(path)) { snprintf(err, n, "Cannot delete %s: %s", m->dir, strerror(errno)); return 0; }
    } else {
        char parent[PATH_MAX];
        if (!realpath(path, real)) { snprintf(err, n, "Cannot delete %s", m->dir); return 0; }
        snprintf(parent, sizeof parent, "%s", real);
        char *slash = strrchr(parent, '/');
        if (!slash || (*slash = 0, strcmp(parent, real_root))) { snprintf(err, n, "Cannot delete %s: not inside the mods folder", m->dir); return 0; }
        if (remove_tree(path)) { snprintf(err, n, "Could not delete all of %s", m->dir); rescan_keep(l); return 0; }
    }
    fprintf(stderr, "[mods] %s deleted\n", m->key);
    rescan_keep(l);
    mod_slots_save(l);   /* (its entry left out) */
    return 1;
}

int mod_can_move(const ModList *l, int i, int delta) {
    if (i < 0 || i >= l->n) return 0;
    const ModInfo *m = &l->mods[i];
    if (!m->colors || !m->fighter[0] || m->fighters != 1) return 0;
    for (int c = 0; c < MOD_COLORS; c++)
        if (m->colors & 1u << c) {
            int to = mod_color_to(m, c) + delta;
            if (to < 0 || to >= MOD_COLORS) return 0;
            if (mod_body_hook && to != c && !cross_body_ok(m->fighter)) {   /* (another body there: not that color) */
                uint64_t a = mod_body_hook(m->fighter, c), b = mod_body_hook(m->fighter, to);
                if (a && b && a != b) return 0;
            }
        }
    return 1;
}

static unsigned dest_colors(const ModInfo *m, int delta) {
    unsigned out = 0;
    for (int c = 0; c < MOD_COLORS; c++)
        if (m->colors & 1u << c) {
            int to = mod_color_to(m, c) + delta;
            if (to >= 0 && to < MOD_COLORS) out |= 1u << to;
        }
    return out;
}

int mod_occupant(const ModList *l, int i, int delta) {
    const ModInfo *m = &l->mods[i];
    unsigned want = dest_colors(m, delta);
    for (int k = 0; k < l->n; k++) {
        const ModInfo *o = &l->mods[k];
        if (k == i || !o->enabled || o->fighters != 1 || strcmp(o->fighter, m->fighter)) continue;
        if (dest_colors(o, 0) & want) return k;
    }
    return -1;
}

int mod_move(ModList *l, int i, int delta, char *err, size_t n) {
    if (read_only(l, err, n)) return 0;
    if (!mod_can_move(l, i, delta)) { snprintf(err, n, "It cannot go there: only colors 1 to 8 of the same body"); return 0; }
    if (!delta) return 1;
    ModInfo *m = &l->mods[i];   /* (a mod already there stays: the menu asked what to do with it) */
    for (int c = 0; c < MOD_COLORS; c++)
        if (m->colors & 1u << c) {
            int to = mod_color_to(m, c) + delta;
            m->to[c] = (signed char)(to == c ? -1 : to);
        }
    m->from_name = 0;
    if (!mod_slots_save(l)) { snprintf(err, n, "Cannot write %s", SLOTS_FILE); return 0; }
    fprintf(stderr, "[mods] %s moved %+d\n", m->key, delta);
    rescan_keep(l);
    return 1;
}

/* Whether the game's body of the fighter's color to is the one color from was made for */
static int same_body(const char *fighter, int from, int to) {
    if (!mod_body_hook || from == to || cross_body_ok(fighter)) return 1;
    uint64_t a = mod_body_hook(fighter, from), b = mod_body_hook(fighter, to);
    return !a || !b || a == b;
}

/* Its color (loaded, not left out) that loads at dest, or -1 */
static int color_at(const ModInfo *m, int dest) {
    for (int c = 0; c < MOD_COLORS; c++)
        if (m->colors & 1u << c && mod_color_to(m, c) == dest) return c;
    return -1;
}

int mod_can_move_slot(const ModList *l, int i, int c, int to) {
    if (i < 0 || i >= l->n || c < 0 || c >= MOD_COLORS || to < 0 || to >= MOD_COLORS) return 0;
    const ModInfo *m = &l->mods[i];
    if (!m->fighter[0] || m->fighters != 1 || !(m->colors & 1u << c)) return 0;
    if (!same_body(m->fighter, c, to)) return 0;
    int k = color_at(m, to);   /* (another of its own there: it goes where c loads now) */
    return k < 0 || k == c || same_body(m->fighter, k, mod_color_to(m, c));
}

int mod_move_slot(ModList *l, int i, int c, int to, char *err, size_t n) {
    if (read_only(l, err, n)) return 0;
    if (!mod_can_move_slot(l, i, c, to)) { snprintf(err, n, "It cannot go there: only colors 1 to 8 of the same body"); return 0; }
    ModInfo *m = &l->mods[i];
    int at = mod_color_to(m, c);
    if (at == to) return 1;
    int k = color_at(m, to);
    if (k >= 0) m->to[k] = (signed char)(at == k ? -1 : at);   /* (its own color there: the two swap) */
    m->to[c] = (signed char)(to == c ? -1 : to);
    m->from_name = 0;
    if (!mod_slots_save(l)) { snprintf(err, n, "Cannot write %s", SLOTS_FILE); return 0; }
    fprintf(stderr, "[mods] %s: color %d moved to %d%s\n", m->key, c + 1, to + 1, k >= 0 ? " (swapped)" : "");
    rescan_keep(l);
    return 1;
}

int mod_occupants(const ModList *l, int i, unsigned want, int *who, unsigned *where, int max) {
    if (i < 0 || i >= l->n) return 0;
    const ModInfo *m = &l->mods[i];
    int k = 0;
    for (int j = 0; j < l->n && k < max; j++) {
        const ModInfo *o = &l->mods[j];
        if (j == i || !is_skin(o) || strcmp(o->fighter, m->fighter)) continue;
        unsigned both = loaded_colors(o) & want;
        if (both) who[k] = j, where[k] = both, k++;
    }
    return k;
}

int mod_set_slot_off(ModList *l, int i, int c, int off, char *err, size_t n) {
    if (read_only(l, err, n)) return 0;
    if (i < 0 || i >= l->n) { snprintf(err, n, "No mod selected"); return 0; }
    ModInfo *m = &l->mods[i];
    if (c < 0 || c >= MOD_COLORS || !(m->all_colors & 1u << c)) { snprintf(err, n, "The mod has no color %d", c + 1); return 0; }
    if (!!(m->off & 1u << c) == !!off) return 1;
    if (off) m->off |= 1u << c, m->to[c] = -1;
    else m->off &= ~(1u << c);
    if (!mod_slots_save(l)) { snprintf(err, n, "Cannot write %s", SLOTS_FILE); return 0; }
    fprintf(stderr, "[mods] %s: color %d %s\n", m->key, c + 1, off ? "left out" : "taken back");
    rescan_keep(l);
    return 1;
}

int mod_set_slot_name(ModList *l, int i, int c, const char *name, char *err, size_t n) {
    if (read_only(l, err, n)) return 0;
    if (i < 0 || i >= l->n) { snprintf(err, n, "No mod selected"); return 0; }
    ModInfo *m = &l->mods[i];
    if (!m->fighter[0] || c < 0 || c >= MOD_COLORS || !(m->all_colors & 1u << c)) { snprintf(err, n, "The mod has no color %d", c + 1); return 0; }
    char want[MOD_SLOT_NAME_MAX + 1], was[MOD_SLOT_NAME_MAX + 1];
    snprintf(want, sizeof want, "%s", name ? name : "");
    mod_utf8_whole(want);
    trim(want);
    for (char *p = want; *p; p++) if ((unsigned char)*p < 32) *p = ' ';   /* (one line in the file) */
    if (!strcmp(want, m->slot_name[c])) return 1;
    snprintf(was, sizeof was, "%s", m->slot_name[c]);
    snprintf(m->slot_name[c], sizeof m->slot_name[c], "%s", want);
    if (!mod_slots_save(l)) { snprintf(m->slot_name[c], sizeof m->slot_name[c], "%s", was); snprintf(err, n, "Cannot write %s", SLOTS_FILE); return 0; }
    if (want[0]) fprintf(stderr, "[mods] %s: color %d named \"%s\"\n", m->key, c + 1, want);
    else fprintf(stderr, "[mods] %s: color %d with its own name again\n", m->key, c + 1);
    rescan_keep(l);
    return 1;
}

int mod_slots_save(const ModList *l) {
    char file[1024], tmp[1100];
    snprintf(file, sizeof file, "%s/" SLOTS_FILE, l->root);
    snprintf(tmp, sizeof tmp, "%s.new", file);
    int any = 0;
    for (int i = 0; i < l->n; i++) {
        any |= l->mods[i].no_share || l->mods[i].off;
        for (int c = 0; c < MOD_COLORS; c++) any |= (l->mods[i].to[c] >= 0 && !l->mods[i].from_name) || l->mods[i].slot_name[c][0];
    }
    if (!any) { unlink(file); return 1; }
    FILE *fp = fopen(tmp, "wb");
    if (!fp) return 0;
    fprintf(fp, "# WindowSmash: the color each mod is loaded into (the start-up menu's Mods page writes this).\n"
                "# [mod.\"<its folder, without the dot>\"]  <fighter>.c0X = \"c0Y\" (moved) or \"off\" (left out)\n"
                "# share = false: not given to those who join a room you host.\n"
                "# <fighter>.c0X.name = \"...\": the name you gave that color of the mod (it goes where the color goes).\n");
    for (int i = 0; i < l->n; i++) {
        const ModInfo *m = &l->mods[i];
        int has = m->off != 0, named = m->from_name && !m->off;   /* (with colors off, a move from the name is written too) */
        for (int c = 0; c < MOD_COLORS; c++) has |= (m->to[c] >= 0 && !m->from_name) || m->slot_name[c][0];
        if (!has && !m->no_share) continue;
        fprintf(fp, "\n[mod.\"");
        for (const char *p = m->key; *p; p++) { if (*p == '"' || *p == '\\') fputc('\\', fp); fputc(*p, fp); }
        fprintf(fp, "\"]\n");
        if (m->no_share) fprintf(fp, "share = false\n");
        for (int c = 0; c < MOD_COLORS && !named; c++)
            if (m->off & 1u << c) fprintf(fp, "%s.c%02d = \"off\"\n", m->fighter, c);
            else if (m->to[c] >= 0) fprintf(fp, "%s.c%02d = \"c%02d\"\n", m->fighter, c, m->to[c]);
        for (int c = 0; c < MOD_COLORS; c++) {
            if (!m->slot_name[c][0]) continue;
            fprintf(fp, "%s.c%02d.name = \"", m->fighter, c);
            for (const char *p = m->slot_name[c]; *p; p++) { if (*p == '"' || *p == '\\') fputc('\\', fp); fputc(*p, fp); }
            fprintf(fp, "\"\n");
        }
    }
    int ok = !ferror(fp);
    ok &= fclose(fp) == 0;
    if (!ok || rename(tmp, file)) { unlink(tmp); return 0; }
    return 1;
}

int mod_set_shared(ModList *l, int i, int on, char *err, size_t n) {
    if (read_only(l, err, n)) return 0;
    if (i < 0 || i >= l->n) { snprintf(err, n, "No such mod"); return 0; }
    ModInfo *m = &l->mods[i];
    int was = m->no_share;
    m->no_share = !on;
    if (!mod_slots_save(l)) { m->no_share = was; snprintf(err, n, "Cannot write %s", SLOTS_FILE); return 0; }
    fprintf(stderr, "[mods] %s: %s in rooms hosted here\n", m->key, on ? "shared" : "not shared");
    return 1;
}

int mod_open_folder(const char *path) {
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {   /* a grandchild runs it, so nothing waits for it and it leaves no zombie */
        setsid();
        if (fork() == 0) {
            int null = open("/dev/null", O_RDWR);
            if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
            execlp("xdg-open", "xdg-open", path, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    int status;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return 1;
}
#else
int mod_scan(ModList *l, const char *root) { mod_list_free(l); snprintf(l->root, sizeof l->root, "%s", root); return 0; }
void mod_list_free(ModList *l) { l->n = 0; }
int mod_find(const ModList *l, const char *key) { (void)l; (void)key; return -1; }
int mod_set_enabled(ModList *l, int i, int on, char *err, size_t n) { (void)l; (void)i; (void)on; snprintf(err, n, "Not on Windows"); return 0; }
int mod_delete(ModList *l, int i, char *err, size_t n) { (void)l; (void)i; snprintf(err, n, "Not on Windows"); return 0; }
int mod_move(ModList *l, int i, int delta, char *err, size_t n) { (void)l; (void)i; (void)delta; snprintf(err, n, "Not on Windows"); return 0; }
int mod_can_move(const ModList *l, int i, int delta) { (void)l; (void)i; (void)delta; return 0; }
int mod_occupant(const ModList *l, int i, int delta) { (void)l; (void)i; (void)delta; return -1; }
int mod_open_folder(const char *path) { (void)path; return 0; }
int mod_set_shared(ModList *l, int i, int on, char *err, size_t n) { (void)l; (void)i; (void)on; snprintf(err, n, "Not on Windows"); return 0; }
int mod_slots_save(const ModList *l) { (void)l; return 0; }
int mod_load_list(const ModList *l, ModArcFile **out) { (void)l; *out = NULL; return 0; }
int mod_load_list_names(const ModList *l, ModArcFile **out, struct ModNames *names) { (void)l; (void)names; *out = NULL; return 0; }
void mod_load_free(ModArcFile *files, int n) { (void)n; free(files); }
void mod_load_bank_ids(ModArcFile *v, int w) { (void)v; (void)w; }
int mod_load_audio_pairs(ModArcFile *v, int w) { (void)v; return w; }
int mod_set_slot_off(ModList *l, int i, int c, int off, char *err, size_t n) { (void)l; (void)i; (void)c; (void)off; snprintf(err, n, "Not on Windows"); return 0; }
int mod_set_slot_name(ModList *l, int i, int c, const char *name, char *err, size_t n) { (void)l; (void)i; (void)c; (void)name; snprintf(err, n, "Not on Windows"); return 0; }
int mod_path_off(const ModInfo *m, const char *path) { (void)m; (void)path; return 0; }
int mod_can_move_slot(const ModList *l, int i, int c, int to) { (void)l; (void)i; (void)c; (void)to; return 0; }
int mod_move_slot(ModList *l, int i, int c, int to, char *err, size_t n) { (void)l; (void)i; (void)c; (void)to; snprintf(err, n, "Not on Windows"); return 0; }
int mod_occupants(const ModList *l, int i, unsigned want, int *who, unsigned *where, int max) { (void)l; (void)i; (void)want; (void)who; (void)where; (void)max; return 0; }
int mod_has_shared_files(const ModInfo *m) { (void)m; return 0; }
int mod_color_plan(const ModList *l, const ModInfo *m, ModColorFile **out, int *ref) { (void)l; (void)m; *out = NULL; *ref = -1; return 0; }
void mod_color_plan_free(ModColorFile *v, int n) { (void)n; free(v); }
int mod_colors_tidy(const ModList *l) { (void)l; return 0; }
int mod_colors_tidy_known(const char *r, const uint64_t *h, int n) { (void)r; (void)h; (void)n; return 0; }
int mod_config_has_new_file(const char *root, const ModInfo *m, const char *path) { (void)root; (void)m; (void)path; return 0; }
#endif

int mod_gameplay_warning(const ModList *l, char *out, size_t n) {
    int count = 0, first = -1;
    if (n) out[0] = 0;
    for (int i = 0; i < l->n; i++)
        if (l->mods[i].enabled && l->mods[i].gameplay) { if (first < 0) first = i; count++; }
    if (!count || !n) return 0;
    if (count == 1) snprintf(out, n, "Online play can desync: %s changes more than looks", l->mods[first].name);
    else snprintf(out, n, "Online play can desync: %d mods change more than looks, like %s", count, l->mods[first].name);
    return 1;
}
