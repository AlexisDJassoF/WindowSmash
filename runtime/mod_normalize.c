/* The mods normalizer's analysis: see mod_normalize.h. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "mod_normalize.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(unsigned char *p, uint32_t v) { p[0] = (unsigned char)v, p[1] = (unsigned char)(v >> 8), p[2] = (unsigned char)(v >> 16), p[3] = (unsigned char)(v >> 24); }

/* ---- the sound files ------------------------------------------------------------------------- */

int nus3audio_count(const unsigned char *b, size_t n) {
    if (n < 24 || memcmp(b, "NUS3", 4) || memcmp(b + 8, "AUDIINDX", 8) || rd32(b + 16) < 4) return -1;
    uint32_t count = rd32(b + 20);
    const unsigned char *adof = NULL;
    uint32_t adof_size = 0;
    uint64_t pack = 0, pack_end = 0, p = 16 + 4 + (uint64_t)rd32(b + 16);
    while (p + 8 <= n) {   /* (TNID, NMOF, ADOF, TNNM, JUNK, PACK: a magic, a size, the data) */
        uint32_t size = rd32(b + p + 4);
        if (p + 8 + size > n) return -1;
        if (!memcmp(b + p, "ADOF", 4)) adof = b + p + 8, adof_size = size;
        if (!memcmp(b + p, "PACK", 4)) pack = p + 8, pack_end = p + 8 + size;
        p += 8 + (uint64_t)size;
    }
    if (count > 4096 || !adof || !pack || adof_size < 8ull * count) return -1;
    for (uint32_t i = 0; i < count; i++) {   /* (each sound where it says, inside PACK: offsets from the file's start) */
        uint64_t off = rd32(adof + 8 * i), size = rd32(adof + 8 * i + 4);
        if (size && (off < pack || off + size > pack_end)) return -1;
    }
    return (int)count;
}

typedef struct { const unsigned char *magic, *data; uint32_t size; } Sec;

/* A .nus3bank's sections ("NUS3", size, "BANKTOC ", TOC size, count, (magic, size) each, then each
 * section): their count, 0 not one; at most 16 */
static int bank_sections(const unsigned char *b, size_t n, Sec *out) {
    if (n < 24 || memcmp(b, "NUS3", 4) || memcmp(b + 8, "BANKTOC ", 8)) return 0;
    uint32_t tsize = rd32(b + 16), count = rd32(b + 20);
    if (count > 16 || 24 + 8ull * count > n) return 0;
    uint64_t p = 20 + (uint64_t)tsize;
    for (uint32_t i = 0; i < count; i++) {
        const unsigned char *e = b + 24 + 8ull * i;
        uint32_t size = rd32(e + 4);
        if (p + 8 + size > n || memcmp(b + p, e, 4)) return 0;
        out[i] = (Sec){e, b + p + 8, size};
        p += 8 + (uint64_t)size;
    }
    return (int)count;
}

/* BINF: 8 bytes, the name's length (with its NUL), the name, padding to 4, the ID */
static int binf_id_at(const Sec *s) {
    if (s->size < 9) return -1;
    uint32_t at = 9 + s->data[8];
    at += (4 - at % 4) % 4;
    return at + 4 <= s->size ? (int)at : -1;
}

int nus3bank_info(const unsigned char *b, size_t n, char *name, size_t nn, uint32_t *id, int *tones) {
    Sec s[16];
    int k = bank_sections(b, n, s), have = 0;
    *tones = -1;
    for (int i = 0; i < k; i++) {
        if (!memcmp(s[i].magic, "BINF", 4)) {
            int at = binf_id_at(&s[i]);
            if (at < 0) return 0;
            size_t l = strnlen((const char *)s[i].data + 9, s[i].data[8]);
            snprintf(name, nn, "%.*s", (int)l, (const char *)s[i].data + 9);
            *id = rd32(s[i].data + at);
            have = 1;
        } else if (!memcmp(s[i].magic, "TONE", 4) && s[i].size >= 4) *tones = (int)rd32(s[i].data);
    }
    return have;
}

unsigned char *nus3bank_with_binf(const unsigned char *b, size_t n, const char *name, uint32_t id, size_t *out_n) {
    Sec s[16];
    int k = bank_sections(b, n, s);
    if (!k) return NULL;
    size_t nl = strlen(name) + 1, total = 24 + 8 * (size_t)k;
    if (nl > 255) return NULL;
    uint32_t sizes[16];
    for (int i = 0; i < k; i++) {
        sizes[i] = s[i].size;
        if (!memcmp(s[i].magic, "BINF", 4)) {   /* (the same 8 bytes first, the new name, its padding, the ID, what followed) */
            int at = binf_id_at(&s[i]);
            if (at < 0) return NULL;
            uint32_t head = 9 + (uint32_t)nl;
            head += (4 - head % 4) % 4;
            sizes[i] = head + 4 + (s[i].size - (uint32_t)at - 4);
        }
        total += 8 + sizes[i];
    }
    unsigned char *o = calloc(1, total);
    if (!o) return NULL;
    memcpy(o, "NUS3", 4), wr32(o + 4, (uint32_t)(total - 8));
    memcpy(o + 8, "BANKTOC ", 8), wr32(o + 16, 4 + 8 * (uint32_t)k), wr32(o + 20, (uint32_t)k);
    size_t p = 24 + 8 * (size_t)k;
    for (int i = 0; i < k; i++) {
        memcpy(o + 24 + 8 * i, s[i].magic, 4), wr32(o + 28 + 8 * i, sizes[i]);
        memcpy(o + p, s[i].magic, 4), wr32(o + p + 4, sizes[i]);
        unsigned char *d = o + p + 8;
        if (!memcmp(s[i].magic, "BINF", 4)) {
            int at = binf_id_at(&s[i]);
            uint32_t head = 9 + (uint32_t)nl;
            head += (4 - head % 4) % 4;
            memcpy(d, s[i].data, 8);
            d[8] = (unsigned char)nl;
            memcpy(d + 9, name, nl);
            wr32(d + head, id);
            memcpy(d + head + 4, s[i].data + at + 4, s[i].size - (uint32_t)at - 4);
        } else memcpy(d, s[i].data, s[i].size);
        p += 8 + sizes[i];
    }
    *out_n = total;
    return o;
}

uint32_t normalize_bank_id(uint64_t mod_hash, const char *path) {
    char key[600];
    snprintf(key, sizeof key, "%016llx/%s", (unsigned long long)mod_hash, path);
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)key; *p; p++) h = (h ^ *p) * 16777619u;
    return NORMALIZE_ID_BASE + h % (65536u - NORMALIZE_ID_BASE);
}

/* ---- the paths ------------------------------------------------------------------------------- */

/* A fighter's sound: sound/bank/fighter_voice/vc_<f>[_cheer][_cXX][+xx_yy].<ext> or
 * sound/bank/fighter/se_<f>...; its parts, 0 not one */
typedef struct {
    int voice;                 /* vc_ (else se_) */
    char fighter[32];
    int cheer, color;          /* color -1: none */
    char region[8];            /* "us_en", "" none */
    char ext[12];              /* "nus3audio", "nus3bank", "tonelabel" */
} Sound;

static int sound_path(const char *p, Sound *s) {
    memset(s, 0, sizeof *s);
    s->color = -1;
    const char *q;
    if (!strncmp(p, "sound/bank/fighter_voice/vc_", 28)) s->voice = 1, q = p + 28;
    else if (!strncmp(p, "sound/bank/fighter/se_", 22)) q = p + 22;
    else return 0;
    size_t l = 0;
    while (q[l] && q[l] != '_' && q[l] != '+' && q[l] != '.' && l + 1 < sizeof s->fighter) l++;
    if (!l) return 0;
    memcpy(s->fighter, q, l);
    q += l;
    if (!strncmp(q, "_cheer", 6)) s->cheer = 1, q += 6;
    if (q[0] == '_' && q[1] == 'c' && q[2] >= '0' && q[2] <= '9' && q[3] >= '0' && q[3] <= '9') s->color = (q[2] - '0') * 10 + (q[3] - '0'), q += 4;
    if (q[0] == '+') {
        size_t r = 1;
        while (q[r] && q[r] != '.' && r < sizeof s->region) r++;
        if (q[r] != '.' || r != 6 || q[3] != '_') return 0;
        memcpy(s->region, q + 1, r - 1);
        q += r;
    }
    if (*q != '.' || strchr(q + 1, '/') || strlen(q + 1) >= sizeof s->ext) return 0;
    snprintf(s->ext, sizeof s->ext, "%s", q + 1);
    return 1;
}

static void sound_name(const Sound *s, int color, const char *ext, char *out, size_t n) {   /* its path: no region, at color (-1 none) */
    char c[16] = "";
    if (color >= 0) snprintf(c, sizeof c, "_c%02d", color);
    snprintf(out, n, "sound/bank/%s_%s%s%s.%s", s->voice ? "fighter_voice/vc" : "fighter/se", s->fighter, s->cheer ? "_cheer" : "", c, ext);
}

int mod_plan_line(const char *line, int *fix, int *rule, char *path, size_t pn, char *served, size_t sn) {
    char p[300], s[300];
    if (sscanf(line, "%d %d %299s %299s", fix, rule, p, s) != 4) return 0;
    if (*fix < NFIX_RENAME || *fix > NFIX_HIDE || *rule < NR_REGION || *rule > NR_LAST) return 0;
    if (strlen(p) >= pn || strlen(s) >= sn) return 0;
    if (!strcmp(s, "-")) s[0] = 0;
    if (*fix != NFIX_HIDE && !s[0]) return 0;
    if (*fix == NFIX_ADD || *fix == NFIX_REPLACE) {   /* (a bank: sound/bank/..., .nus3bank) */
        size_t l = strlen(s);
        if (strncmp(s, "sound/bank/", 11) || l < 10 || strcmp(s + l - 9, ".nus3bank")) return 0;
    }
    snprintf(path, pn, "%s", p);
    snprintf(served, sn, "%s", s);
    return 1;
}

#ifndef _WIN32   /* (the mods folder is read on Linux only, as mod_scan.c's) */
/* ---- the analysis ---------------------------------------------------------------------------- */

static unsigned char *read_all(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    unsigned char *b = NULL;
    long size = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    if (size >= 0 && size < (64l << 20) && !fseek(f, 0, SEEK_SET) && (b = malloc(size ? (size_t)size : 1)) &&
        fread(b, 1, (size_t)size, f) != (size_t)size) {
        free(b);
        b = NULL;
    }
    fclose(f);
    *n = b ? (size_t)size : 0;
    return b;
}

static unsigned char *mod_file(const ModInfo *m, const char *root, int k, size_t *n) {
    char p[4096];
    snprintf(p, sizeof p, "%s/%s/%s", root, m->dir, m->real[k]);
    return read_all(p, n);
}

static long mod_file_size(const ModInfo *m, const char *root, int k) {
    char p[4096];
    snprintf(p, sizeof p, "%s/%s/%s", root, m->dir, m->real[k]);
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    long sz = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    fclose(f);
    return sz;
}

static int cmp_u64_norm(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

/* Number of hash40 keys in the game's .prc ("paracobn") missing from the mod's (0 if not both .prc) */
static int prc_missing_count(const unsigned char *orig, size_t osz, const unsigned char *mine, size_t msz) {
    if (osz < 16 || msz < 16 || memcmp(orig, "paracobn", 8) || memcmp(mine, "paracobn", 8)) return 0;
    uint32_t on_bytes, mn_bytes;
    memcpy(&on_bytes, orig + 8, 4);
    memcpy(&mn_bytes, mine + 8, 4);
    size_t on = on_bytes / 8, mn = mn_bytes / 8;
    if (16 + on * 8 > osz || 16 + mn * 8 > msz) return 0;
    uint64_t *mk = malloc(sizeof *mk * (mn ? mn : 1));
    if (!mk) return 0;
    for (size_t i = 0; i < mn; i++) memcpy(&mk[i], mine + 16 + i * 8, 8);
    qsort(mk, mn, sizeof *mk, cmp_u64_norm);
    int missing = 0;
    for (size_t i = 0; i < on; i++) {
        uint64_t key;
        memcpy(&key, orig + 16 + i * 8, 8);
        size_t lo = 0, hi = mn;
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (mk[mid] < key) lo = mid + 1;
            else hi = mid;
        }
        if (lo >= mn || mk[lo] != key) missing++;
    }
    free(mk);
    return missing;
}

static int find_path(const ModInfo *m, const char *path) {
    for (int k = 0; k < m->npaths; k++) if (!strcmp(m->paths[k], path)) return k;
    return -1;
}

static int add(ModReport *r, int file, int rule, int kind, int fix, const char *served, const char *fmt, ...)
    __attribute__((format(printf, 7, 8)));
#include <stdarg.h>
static int add(ModReport *r, int file, int rule, int kind, int fix, const char *served, const char *fmt, ...) {
    ModFinding *v = realloc(r->v, sizeof *v * (size_t)(r->n + 1));
    if (!v) return 0;
    r->v = v;
    ModFinding *f = &v[r->n++];
    memset(f, 0, sizeof *f);
    f->file = file, f->rule = rule, f->kind = kind, f->fix = fix;
    snprintf(f->served, sizeof f->served, "%s", served ? served : "");
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(f->text, sizeof f->text, fmt, ap);
    va_end(ap);
    r->fixable += kind == NF_FIXABLE;
    r->warnings += kind == NF_WARNING;
    return 1;
}

/* The game's bank at path: its ID, and how many of the fighter's eight color banks have it (0 none) */
static int game_bank(const char *path, const Sound *s, uint32_t *id, int *tones) {
    if (!mod_game_file_hook) return 0;
    uint64_t n;
    unsigned char *b = mod_game_file_hook(path, &n);
    char name[256];
    int ok = b && nus3bank_info(b, (size_t)n, name, sizeof name, id, tones);
    free(b);
    if (!ok) return 0;
    int same = 0;
    for (int c = 0; c < MOD_COLORS; c++) {
        char p[300];
        uint32_t other;
        int t;
        sound_name(s, c, "nus3bank", p, sizeof p);
        unsigned char *o = mod_game_file_hook(p, &n);
        same += o && nus3bank_info(o, (size_t)n, name, sizeof name, &other, &t) && other == *id;
        free(o);
    }
    return same ? same : 1;
}

int mod_normalize_analyze(const ModInfo *m, const char *root, ModReport *out) {
    memset(out, 0, sizeof *out);
    ModReport *r = out;
    int ok = 1, one = m->colors && !(m->colors & (m->colors - 1)) ? __builtin_ctz(m->colors) : -1;
    for (int k = 0; k < m->npaths && ok; k++) {
        const char *p = m->paths[k];
        Sound s;
        if (!sound_path(p, &s)) {
            char f[64];
            int c;
            if (m->fighter[0] && m->colors && !m->off && !mod_path_color(p, f, sizeof f, &c) && mod_path_fighter(p, f, sizeof f) &&
                !strcmp(f, m->fighter) && strncmp(p, "sound/", 6))
                ok = add(r, k, NR_ALL_COLORS, NF_WARNING, NFIX_NONE, NULL, "%s is of no color: it changes every color of %s", p,
                         mod_fighter_name(m->fighter));
            if (ok && strncmp(p, "stream;", 7) && strncmp(p, "stream:", 7) && !mod_path_off(m, p)) {
                size_t l = strlen(p);
                long sz = mod_file_size(m, root, k);
                if (sz == 0) {
                    ok = add(r, k, NR_EMPTY, NF_WARNING, NFIX_NONE, NULL, "%s is empty (0 bytes): it will not load (damaged download?)", p);
                } else if (sz > 0 && mod_game_file_hook) {
                    const char *slash = strrchr(p, '/');
                    if (!strncmp(p, "fighter/", 8) && strstr(p, "/model/") && slash && l > 7 && !strcmp(p + l - 7, ".nutexb")) {
                        uint64_t gn = 0;
                        void *gb = mod_game_file_hook(p, &gn);
                        int in_game = gb != NULL;
                        free(gb);
                        if (!in_game && !mod_config_has_new_file(root, m, p)) {
                            size_t dl = (size_t)(slash - p) + 1, nl = l - dl - 7;
                            int named = 0;
                            for (int j = 0; j < m->npaths && !named; j++) {
                                const char *e = m->paths[j];
                                size_t el = strlen(e);
                                if (strncmp(e, p, dl) || strchr(e + dl, '/') || el < 7 || strcmp(e + el - 7, ".numatb") || mod_path_off(m, e))
                                    continue;
                                size_t mn = 0;
                                unsigned char *mat = mod_file(m, root, j, &mn);
                                if (mat) {
                                    for (size_t i = 0; i + nl < mn && !named; i++)
                                        named = !memcmp(mat + i, slash + 1, nl) && mat[i + nl] == 0 &&
                                                (i == 0 || mat[i - 1] < 0x20 || mat[i - 1] >= 0x7F);
                                    free(mat);
                                }
                            }
                            if (named)
                                ok = add(r, k, NR_MISSING_TEX, NF_WARNING, NFIX_NONE, NULL,
                                         "%s: material needs this new texture, which config.json does not add (game's model kept to avoid a hang)", p);
                        }
                    } else if (l > 4 && !strcmp(p + l - 4, ".prc")) {
                        uint64_t gn = 0;
                        unsigned char *orig = mod_game_file_hook(p, &gn);
                        if (orig) {
                            size_t mn = 0;
                            unsigned char *mine = mod_file(m, root, k, &mn);
                            int missing = mine ? prc_missing_count(orig, (size_t)gn, mine, mn) : 0;
                            free(mine);
                            if (missing > 0)
                                ok = add(r, k, NR_OLD_PRC, NF_WARNING, NFIX_NONE, NULL,
                                         "%s was made for another version of the game (%d key%s missing): game's kept to avoid a hang",
                                         p, missing, missing == 1 ? "" : "s");
                            free(orig);
                        }
                    } else if (l > 7 && !strcmp(p + l - 7, ".numshb") && l + 3 < 300) {
                        char hx[300];
                        snprintf(hx, sizeof hx, "%.*s.numshexb", (int)(l - 7), p);
                        if (find_path(m, hx) < 0) {
                            uint64_t gn = 0;
                            unsigned char *orig = mod_game_file_hook(hx, &gn);
                            if (orig) {
                                if (gn >= 16) {
                                    uint32_t vcnt = rd32(orig + 8);
                                    size_t mn = 0;
                                    unsigned char *mine = mod_file(m, root, k, &mn);
                                    if (mine && mn >= 0x98 && !memcmp(mine, "HBSS", 4) && !memcmp(mine + 0x10, "HSEM", 4)) {
                                        uint64_t mcnt = (uint64_t)rd32(mine + 0x90) | ((uint64_t)rd32(mine + 0x94) << 32);
                                        if (mcnt > vcnt)
                                            ok = add(r, k, NR_MISSING_MESHEX, NF_WARNING, NFIX_NONE, NULL,
                                                     "%s has %llu meshes, more than the game's %s (%u), and no .numshexb: can hang match loading",
                                                     p, (unsigned long long)mcnt, hx, vcnt);
                                    }
                                    free(mine);
                                }
                                free(orig);
                            }
                        }
                    }
                }
            }
            continue;
        }
        char served[300];
        sound_name(&s, s.color, s.ext, served, sizeof served);
        if (s.region[0]) {   /* (several regions of one file: us_en's, else the first in the list) */
            int better = -1;
            for (int j = 0; j < m->npaths && better < 0; j++) {
                Sound o;
                char op[300];
                if (j == k || !sound_path(m->paths[j], &o) || !o.region[0]) continue;
                sound_name(&o, o.color, o.ext, op, sizeof op);
                if (strcmp(op, served)) continue;
                if (!strcmp(o.region, "us_en") || (strcmp(s.region, "us_en") && j < k)) better = j;
            }
            if (better >= 0) {
                ok = add(r, k, NR_REGION, NF_FIXABLE, NFIX_HIDE, NULL, "%s: another region of it is used (%s)", p, m->paths[better]);
                continue;
            }
            if (find_path(m, served) >= 0) {
                ok = add(r, k, NR_REGION, NF_FIXABLE, NFIX_HIDE, NULL, "%s: the mod has it without a region too", p);
                continue;
            }
            ok = add(r, k, NR_REGION, NF_FIXABLE, NFIX_RENAME, served, "%s: the region suffix +%s is ARCropolis'; served as %s", p,
                     s.region, served);
        }
        if (s.cheer) {
            ok = add(r, k, NR_CHEER, NF_APPLIED, NFIX_HIDE, NULL, "%s: a crowd cheer; the game's stays", p);
            continue;
        }
        if (s.color < 0) {
            if (strcmp(s.fighter, m->fighter) || one < 0) {
                ok = add(r, k, NR_NO_SLOT, NF_WARNING, NFIX_NONE, NULL, "%s has no color: it changes the %s of every color of %s", p,
                         s.voice ? "voice" : "sounds", mod_fighter_name(s.fighter));
                continue;
            }
            sound_name(&s, one, s.ext, served, sizeof served);
            ok = add(r, k, NR_NO_SLOT, NF_FIXABLE, NFIX_RENAME, served, "%s has no color: served as %s, the mod's only color", p, served);
            s.color = one;
        }
        if (s.color >= MOD_COLORS || strcmp(s.ext, "nus3audio")) {
            if (!strcmp(s.ext, "nus3bank")) {   /* (a bank: readable, or it would never play) */
                size_t n;
                unsigned char *b = mod_file(m, root, k, &n);
                char name[256];
                uint32_t id;
                int t;
                if (!b || !nus3bank_info(b, n, name, sizeof name, &id, &t))
                    ok = add(r, k, NR_DAMAGED, NF_WARNING, NFIX_HIDE, NULL, "%s cannot be read as a sound bank; the game's stays", p);
                free(b);
            }
            continue;
        }
        size_t n;
        unsigned char *b = mod_file(m, root, k, &n);
        int count = b ? nus3audio_count(b, n) : -1;
        free(b);
        if (count < 0) {
            ok = add(r, k, NR_DAMAGED, NF_WARNING, NFIX_HIDE, NULL, "%s cannot be read as sounds; the game's stays", p);
            continue;
        }
        /* its bank: the mod's (by the file's own name, region and all, or the served one), else the game's */
        char bank[300], own[300];
        sound_name(&s, s.color, "nus3bank", bank, sizeof bank);
        snprintf(own, sizeof own, "%.*snus3bank", (int)(strlen(p) - 9), p);
        int mb = find_path(m, own);
        if (mb < 0) mb = find_path(m, bank);
        uint32_t gid = 0, mid = 0;
        int tones = -1, shared = game_bank(bank, &s, &gid, &tones);
        if (mb >= 0) {
            size_t bn;
            unsigned char *bb = mod_file(m, root, mb, &bn);
            char name[256];
            if (!bb || !nus3bank_info(bb, bn, name, sizeof name, &mid, &tones)) tones = -2;
            free(bb);
            if (tones == -2) continue;   /* (said with the bank's own finding) */
        }
        if (tones >= 0 && count < tones)
            ok = add(r, k, NR_TRACKS, NF_WARNING, NFIX_NONE, NULL, "%s has %d sounds where its bank has %d: %d will not play", p, count,
                     tones, tones - count);
        char why[96] = "";
        if (shared > 1) snprintf(why, sizeof why, " (the game's ID %u is shared by %d colors)", gid, shared);
        ok = ok && add(r, mb >= 0 ? mb : k, NR_OWN_BANK, NF_APPLIED, mb >= 0 ? NFIX_REPLACE : NFIX_ADD, bank,
                       "%s: %s with an ID of the mod's own%s", bank, mb >= 0 ? "the mod's bank served" : "a copy of the game's bank served", why);
    }
    /* the game's databases a mod changes (music, series, stages, sound labels) while what they name cannot
     * load: "Scott Pilgrim (Complete)" - its music in stream:, its series' icons new files - left the game
     * on its loading screen at start. Those databases kept the game's (its skins still load). */
    static const char *const DB[] = {"ui/param/database/ui_bgm_db.prc", "ui/param/database/ui_series_db.prc",
                                     "ui/param/database/ui_gametitle_db.prc", "ui/param/database/ui_stage_db.prc",
                                     "ui/param/database/ui_layout_db.prc", "sound/config/bgm_property.bin", "sound/param/soundlabelinfo.sli"};
    char why[160] = "";
    for (int k = 0; k < m->npaths && ok && !why[0]; k++) {
        const char *p = m->paths[k];
        if (!strncmp(p, "stream;", 7) || !strncmp(p, "stream:", 7)) snprintf(why, sizeof why, "its music (stream:) does not load yet");
        else if (!strncmp(p, "ui/replace/series/", 18) && mod_game_file_hook) {
            uint64_t n = 0;
            void *b = mod_game_file_hook(p, &n);
            if (!b) snprintf(why, sizeof why, "its series icons are new files");
            free(b);
        }
    }
    for (int k = 0; k < m->npaths && ok && why[0]; k++)
        for (size_t d = 0; d < sizeof DB / sizeof DB[0]; d++)
            if (!strcmp(m->paths[k], DB[d])) {
                const char *name = strrchr(DB[d], '/') + 1;
                ok = add(r, k, NR_DATABASE, NF_FIXABLE, NFIX_HIDE, NULL, "%s names what the mod adds, but %s: the game's stays (else the game can wait for it at start)",
                         name, why);
            }
    if (!ok) mod_report_free(out);
    return ok;
}

void mod_report_free(ModReport *r) {
    free(r->v);
    memset(r, 0, sizeof *r);
}

/* ---- what is kept ---------------------------------------------------------------------------- */

#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

void mod_normalize_cache(const char *mods_root, char *out, size_t n) {   /* (a profile's: the same as mods/'s, mod_data_root) */
    char data[1024];
    snprintf(out, n, "%s/cache/mods", mod_data_root(mods_root, data, sizeof data));
}

static void make_dirs(const char *path) {   /* every folder of path */
    char p[4096];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') { *s = 0; mkdir(p, 0755); *s = '/'; }
    mkdir(p, 0755);
}

static void mod_dir_of(const char *root, uint64_t hash, char *out, size_t n) {
    char cache[2048];
    mod_normalize_cache(root, cache, sizeof cache);
    snprintf(out, n, "%s/normalized/%016llx-v%d", cache, (unsigned long long)hash, NORMALIZE_VERSION);
}

static uint64_t fnv64(uint64_t h, const void *p, size_t n) {
    for (size_t i = 0; i < n; i++) h = (h ^ ((const unsigned char *)p)[i]) * 1099511628211ull;
    return h;
}

uint64_t mod_content_hash(const ModInfo *m, const char *root) {
    uint64_t sum = 0;
    for (int k = 0; k < m->npaths; k++) {   /* (a sum of each file's: the order they were found in does not matter) */
        char p[4096];
        struct stat st;
        snprintf(p, sizeof p, "%s/%s/%s", root, m->dir, m->real[k]);
        uint64_t h = fnv64(1469598103934665603ull, m->paths[k], strlen(m->paths[k]) + 1);
        if (!stat(p, &st)) {
            uint64_t size = (uint64_t)st.st_size, t = (uint64_t)st.st_mtim.tv_sec * 1000000000ull + (uint64_t)st.st_mtim.tv_nsec;
            h = fnv64(fnv64(h, &size, sizeof size), &t, sizeof t);
        }
        sum += h * 0x9e3779b97f4a7c15ull + (h >> 29);
    }
    return sum ? sum : 1;
}

static void verdicts_path(const char *root, char *out, size_t n) {
    char cache[2048];
    mod_normalize_cache(root, cache, sizeof cache);
    snprintf(out, n, "%s/verdicts.txt", cache);
}

int mod_verdict_get(const char *root, uint64_t hash) {
    char p[2100], line[512];
    verdicts_path(root, p, sizeof p);
    FILE *f = fopen(p, "r");
    int v = VERDICT_NONE;
    while (f && fgets(line, sizeof line, f)) {
        char word[8];
        unsigned long long h;
        if (sscanf(line, "%llx\t%7[a-z]", &h, word) == 2 && h == hash) v = !strcmp(word, "fix") ? VERDICT_FIX : !strcmp(word, "keep") ? VERDICT_KEEP : v;
    }
    if (f) fclose(f);
    return v;
}

/* verdicts.txt again: hash's line set (or gone: verdict NONE), and the lines whose hash keep() refuses gone */
static int verdicts_rewrite(const char *root, uint64_t hash, int verdict, const char *key, int (*keep)(void *, uint64_t), void *ctx) {
    char p[2100], tmp[2200], line[512];
    verdicts_path(root, p, sizeof p);
    snprintf(tmp, sizeof tmp, "%s.new", p);
    char dir[2100];
    snprintf(dir, sizeof dir, "%s", p);
    *strrchr(dir, '/') = 0;
    make_dirs(dir);
    FILE *in = fopen(p, "r"), *out = fopen(tmp, "w");
    if (!out) { if (in) fclose(in); return 0; }
    fprintf(out, "# WindowSmash: what was chosen for each mod the normalizer had something to say about (its files' hash).\n");
    while (in && fgets(line, sizeof line, in)) {
        unsigned long long h;
        if (line[0] == '#' || sscanf(line, "%llx", &h) != 1 || h == hash || (keep && !keep(ctx, h))) continue;
        fputs(line, out);
    }
    if (in) fclose(in);
    if (verdict != VERDICT_NONE) fprintf(out, "%016llx\t%s\t%s\n", (unsigned long long)hash, verdict == VERDICT_FIX ? "fix" : "keep", key ? key : "");
    int ok = !ferror(out);
    ok &= fclose(out) == 0;
    if (!ok || rename(tmp, p)) { unlink(tmp); return 0; }
    return 1;
}

int mod_verdict_set(const char *root, uint64_t hash, int verdict, const char *key) {
    return verdicts_rewrite(root, hash, verdict, key, NULL, NULL);
}

static int report_save(const ModInfo *m, const char *file, const ModReport *r) {
    FILE *f = fopen(file, "w");
    if (!f) return 0;
    for (int i = 0; i < r->n; i++) {
        const ModFinding *x = &r->v[i];
        fprintf(f, "%d\t%d\t%d\t%s\t%s\t%s\n", x->kind, x->rule, x->fix, x->file >= 0 ? m->paths[x->file] : "", x->served, x->text);
    }
    int ok = !ferror(f);
    return (fclose(f) == 0) & ok;
}

/* A report or manifest file of mod m (fields as report_save's; a manifest's: fix, rule, path, served) */
static int report_load(const ModInfo *m, const char *file, int manifest, ModReport *out) {
    memset(out, 0, sizeof *out);
    FILE *f = fopen(file, "r");
    if (!f) return 0;
    char line[2048];
    int ok = 1;
    while (ok && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        char *field[6] = {0};
        int nf = 0;
        for (char *s = line; nf < (manifest ? 4 : 6); ) {
            field[nf++] = s;
            char *tab = nf < (manifest ? 4 : 6) ? strchr(s, '\t') : NULL;
            if (!tab) break;
            *tab = 0, s = tab + 1;
        }
        if (nf < (manifest ? 4 : 6)) continue;
        int kind = manifest ? NF_FIXABLE : atoi(field[0]), rule = atoi(field[1]), fix = atoi(field[manifest ? 0 : 2]);
        const char *path = field[manifest ? 2 : 3], *served = field[manifest ? 3 : 4];
        ok = add(out, *path ? find_path(m, path) : -1, rule, kind, fix, served, "%s", manifest ? "" : field[5]);
    }
    fclose(f);
    if (!ok) mod_report_free(out);
    return ok;
}

int mod_report_get(const ModInfo *m, const char *root, uint64_t hash, ModReport *out) {
    char dir[2200], file[2400];
    mod_dir_of(root, hash, dir, sizeof dir);
    snprintf(file, sizeof file, "%s/report.txt", dir);
    if (report_load(m, file, 0, out)) return 1;
    if (!mod_normalize_analyze(m, root, out)) return 0;
    make_dirs(dir);
    if (!report_save(m, file, out)) fprintf(stderr, "[mods] %s: cannot keep its report in %s\n", m->key, file);
    return 1;
}

/* The files of the manifest that are copies (added): made if missing; 0 one could not be */
static int make_copies(const ModInfo *m, const char *dir, const ModReport *plan) {
    int ok = 1;
    for (int i = 0; i < plan->n; i++) {
        const ModFinding *x = &plan->v[i];
        if (x->fix != NFIX_ADD || !x->served[0]) continue;
        char p[4096];
        struct stat st;
        snprintf(p, sizeof p, "%s/%s", dir, x->served);
        if (!stat(p, &st) && st.st_size > 0) continue;
        uint64_t n = 0;
        unsigned char *b = mod_game_file_hook ? mod_game_file_hook(x->served, &n) : NULL;
        if (!b) { fprintf(stderr, "[mods] %s: %s: the game's file to copy could not be read\n", m->key, x->served); ok = 0; continue; }
        char d[4096];
        snprintf(d, sizeof d, "%s", p);
        *strrchr(d, '/') = 0;
        make_dirs(d);
        FILE *f = fopen(p, "wb");
        int w = f && fwrite(b, 1, (size_t)n, f) == n;
        if (f) w &= fclose(f) == 0;
        if (!w) { unlink(p); ok = 0; }
        free(b);
    }
    return ok;
}

static int remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st)) return errno == ENOENT ? 0 : -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            char p[4096];
            snprintf(p, sizeof p, "%s/%s", path, e->d_name);
            remove_tree(p);
        }
        if (d) closedir(d);
        return rmdir(path);
    }
    return unlink(path);
}

int mod_normalize_decide(const ModInfo *m, const char *root, int verdict, char *err, size_t n) {
    uint64_t hash = mod_content_hash(m, root);
    char dir[2200], file[2400];
    mod_dir_of(root, hash, dir, sizeof dir);
    snprintf(file, sizeof file, "%s/manifest.txt", dir);
    if (verdict == VERDICT_FIX) {
        ModReport r;
        if (!mod_report_get(m, root, hash, &r)) { snprintf(err, n, "Cannot read %s", m->key); return 0; }
        make_dirs(dir);
        FILE *f = fopen(file, "w");
        for (int i = 0; f && i < r.n; i++) {
            const ModFinding *x = &r.v[i];
            if (x->kind == NF_FIXABLE) fprintf(f, "%d\t%d\t%s\t%s\n", x->fix, x->rule, x->file >= 0 ? m->paths[x->file] : "", x->served);
        }
        int ok = f && !ferror(f);
        if (f) ok &= fclose(f) == 0;
        mod_report_free(&r);
        if (!ok) { unlink(file); snprintf(err, n, "Cannot write %s", file); return 0; }
    } else {   /* (not fixed: its manifest and copies gone, its report kept) */
        DIR *d = opendir(dir);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || !strcmp(e->d_name, "report.txt")) continue;
            char p[4096];
            snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
            remove_tree(p);
        }
        if (d) closedir(d);
    }
    if (!mod_verdict_set(root, hash, verdict, m->key)) { snprintf(err, n, "Cannot write verdicts.txt"); return 0; }
    fprintf(stderr, "[mods] %s: %s\n", m->key, verdict == VERDICT_FIX ? "fixed (cache/mods/normalized)" : verdict == VERDICT_KEEP ? "left as it is" : "to be asked again");
    return 1;
}

/* A room's plan (<view>/.normalize, the host's): into plan, 1 there is one (a line that cannot be read
 * leaves the whole plan out) */
static int room_plan(const ModInfo *m, const char *root, ModReport *plan) {
    char p[4096], line[700];
    snprintf(p, sizeof p, "%s/%s/" NORMALIZE_PLAN_FILE, root, m->dir);
    FILE *f = fopen(p, "r");
    if (!f) return 0;
    int ok = 1;
    while (ok && fgets(line, sizeof line, f)) {
        int fix, rule;
        char path[300], served[300];
        if (!mod_plan_line(line, &fix, &rule, path, sizeof path, served, sizeof served)) { ok = 0; break; }
        int k = find_path(m, path);
        if (k < 0) continue;   /* (a file it does not have: not one of the room's) */
        ok = add(plan, k, rule, NF_FIXABLE, fix, served, "%s", "");
    }
    fclose(f);
    if (!ok) { fprintf(stderr, "[mods] %s: the room's corrections cannot be read; loaded as it is\n", m->key); mod_report_free(plan); return 0; }
    return plan->n > 0;
}

/* Up to its extension: "a/vc_lucas_c04.nus3audio" and "a/vc_lucas_c04.nus3bank" are one sound's */
static int same_stem(const char *a, const char *b) {
    const char *da = strrchr(a, '.'), *db = strrchr(b, '.');
    size_t la = da ? (size_t)(da - a) : strlen(a), lb = db ? (size_t)(db - b) : strlen(b);
    return la == lb && !strncmp(a, b, la);
}

/* The banks of its own the analysis always applies (NR_OWN_BANK) added to plan - after the room's plan or
 * the verdict's manifest, which may have one for the same bank already (a host on version 5: kept once).
 * Only where its sound is served at the bank's path: a voice the plan hides, or left at a path the game
 * does not read (+us_en undecided), gets none. 0 out of memory */
static int add_own_banks(const ModInfo *m, const char *root, uint64_t hash, ModReport *plan) {
    ModReport r;
    if (!mod_report_get(m, root, hash, &r)) return 1;   /* (cannot be read: loaded as it is, as before) */
    int ok = 1, given = plan->n;
    for (int i = 0; i < r.n && ok; i++) {
        const ModFinding *x = &r.v[i];
        if (x->rule != NR_OWN_BANK || x->kind != NF_APPLIED || x->file < 0 || !x->served[0]) continue;
        const char *at = m->paths[x->file];
        int skip = 0;
        for (int k = 0; k < given && !skip; k++) {
            const ModFinding *y = &plan->v[k];
            if (y->rule == NR_OWN_BANK && !strcmp(y->served, x->served)) skip = 1;   /* (the host's already) */
            else if (y->file == x->file && y->fix == NFIX_HIDE) skip = 1;
            else if (y->file == x->file && y->fix == NFIX_RENAME && y->served[0]) at = y->served;
        }
        if (!skip && same_stem(at, x->served)) ok = add(plan, x->file, NR_OWN_BANK, NF_APPLIED, x->fix, x->served, "%s", "");
    }
    mod_report_free(&r);
    return ok;
}

int mod_plan_get(const ModInfo *m, const char *root, uint64_t hash, ModReport *plan, char *dir, size_t n) {
    memset(plan, 0, sizeof *plan);
    const char *off = getenv("SSBU_MODS_NORMALIZE");
    if (off && !strcmp(off, "0")) return 0;
    char file[2400];
    mod_dir_of(root, hash, dir, n);
    /* the room's corrections (the host's, whatever is kept here), else the player's Fix */
    if (!room_plan(m, root, plan) && mod_verdict_get(root, hash) == VERDICT_FIX) {
        snprintf(file, sizeof file, "%s/manifest.txt", dir);
        if (!report_load(m, file, 1, plan)) {   /* (fixed, but its folder gone: written again) */
            char err[256];
            if (!mod_normalize_decide(m, root, VERDICT_FIX, err, sizeof err) || !report_load(m, file, 1, plan)) memset(plan, 0, sizeof *plan);
        }
    }
    if (!add_own_banks(m, root, hash, plan)) { mod_report_free(plan); return 0; }
    if (!make_copies(m, dir, plan)) {   /* (an added file missing: that correction is left out) */
        int w = 0;
        for (int i = 0; i < plan->n; i++) {
            char p[4096];
            struct stat st;
            snprintf(p, sizeof p, "%s/%s", dir, plan->v[i].served);
            if (plan->v[i].fix == NFIX_ADD && stat(p, &st)) continue;
            plan->v[w++] = plan->v[i];
        }
        plan->n = w;
    }
    if (!plan->n) { mod_report_free(plan); return 0; }
    return 1;
}

int mod_room_plan_has(const ModInfo *m, const char *root) {
    char p[4096];
    struct stat st;
    snprintf(p, sizeof p, "%s/%s/" NORMALIZE_PLAN_FILE, root, m->dir);
    return !stat(p, &st);
}

int mod_plan_text(const ModInfo *m, const char *root, char *out, size_t n) {
    if (n) out[0] = 0;
    ModReport plan;
    memset(&plan, 0, sizeof plan);
    if (!room_plan(m, root, &plan)) {   /* (a room's mod, hosted again: its host's corrections travel on - host-mod-profiles D4) */
        uint64_t hash = mod_content_hash(m, root);
        if (mod_verdict_get(root, hash) != VERDICT_FIX) return 0;
        char dir[2200], file[2400];
        mod_dir_of(root, hash, dir, sizeof dir);
        snprintf(file, sizeof file, "%s/manifest.txt", dir);
        if (!report_load(m, file, 1, &plan)) return 0;
        /* (its banks of its own: applied anyway by who joins on this version, sent for one on an older) */
        if (!add_own_banks(m, root, hash, &plan)) { mod_report_free(&plan); return 0; }
    }
    size_t o = 0;
    for (int i = 0; i < plan.n && o < n; i++) {
        const ModFinding *x = &plan.v[i];
        if (x->file < 0 || mod_path_off(m, m->paths[x->file])) continue;
        int w = snprintf(out + o, n - o, "%d %d %s %s\n", x->fix, x->rule, m->paths[x->file], x->served[0] ? x->served : "-");
        if (w < 0 || (size_t)w >= n - o) { out[o] = 0; break; }   /* (a whole line or none) */
        o += (size_t)w;
    }
    mod_report_free(&plan);
    return (int)o;
}

int mod_normalize_pending(const ModList *l, int *idx, int max) {
    int k = 0;
    for (int i = 0; i < l->n && k < max; i++) {
        const ModInfo *m = &l->mods[i];
        if (!m->enabled || mod_room_plan_has(m, l->root)) continue;   /* (its host's corrections: nothing to ask) */
        uint64_t h = mod_content_hash(m, l->root);
        if (mod_verdict_get(l->root, h) != VERDICT_NONE) continue;
        ModReport r;
        if (!mod_report_get(m, l->root, h, &r)) continue;
        if (r.fixable || r.warnings) idx[k++] = i;
        mod_report_free(&r);
    }
    return k;
}

typedef struct { uint64_t *h; int n; } Known;
static int known(void *ctx, uint64_t h) {
    const Known *k = ctx;
    for (int i = 0; i < k->n; i++) if (k->h[i] == h) return 1;
    return 0;
}

int mod_normalize_tidy(const ModList *l) {
    if (l->off || !l->n) return 0;   /* (nothing read: nothing to tell what is not a mod's any more) */
    uint64_t *h = calloc((size_t)l->n + 1, sizeof(uint64_t));
    if (!h) return 0;
    for (int i = 0; i < l->n; i++) h[i] = mod_content_hash(&l->mods[i], l->root);
    int gone = mod_normalize_tidy_known(l->root, h, l->n);
    free(h);
    return gone;
}

int mod_normalize_tidy_known(const char *root, const uint64_t *hashes, int nh) {
    if (nh <= 0) return 0;
    Known k = {(uint64_t *)hashes, nh};
    char cache[2048], dir[2200];
    mod_normalize_cache(root, cache, sizeof cache);
    snprintf(dir, sizeof dir, "%s/normalized", cache);
    int gone = 0;
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        unsigned long long h;
        int v;
        if (e->d_name[0] == '.') continue;
        char p[4096];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (sscanf(e->d_name, "%llx-v%d", &h, &v) != 2 || v != NORMALIZE_VERSION || !known(&k, h)) gone += !remove_tree(p);
    }
    if (d) closedir(d);
    char vp[2100];
    verdicts_path(root, vp, sizeof vp);
    struct stat st;
    if (!stat(vp, &st)) verdicts_rewrite(root, 0, VERDICT_NONE, NULL, known, &k);
    return gone;
}
#else
int mod_normalize_analyze(const ModInfo *m, const char *root, ModReport *out) { (void)m; (void)root; memset(out, 0, sizeof *out); return 1; }
void mod_report_free(ModReport *r) { memset(r, 0, sizeof *r); }
void mod_normalize_cache(const char *mods_root, char *out, size_t n) { (void)mods_root; snprintf(out, n, "cache/mods"); }
uint64_t mod_content_hash(const ModInfo *m, const char *root) { (void)m; (void)root; return 1; }
int mod_verdict_get(const char *r, uint64_t h) { (void)r; (void)h; return VERDICT_NONE; }
int mod_verdict_set(const char *r, uint64_t h, int v, const char *k) { (void)r; (void)h; (void)v; (void)k; return 0; }
int mod_report_get(const ModInfo *m, const char *r, uint64_t h, ModReport *o) { (void)h; return mod_normalize_analyze(m, r, o); }
int mod_normalize_decide(const ModInfo *m, const char *r, int v, char *err, size_t n) { (void)m; (void)r; (void)v; snprintf(err, n, "Not on Windows"); return 0; }
int mod_plan_get(const ModInfo *m, const char *r, uint64_t h, ModReport *p, char *d, size_t n) { (void)m; (void)r; (void)h; (void)d; (void)n; memset(p, 0, sizeof *p); return 0; }
int mod_normalize_pending(const ModList *l, int *idx, int max) { (void)l; (void)idx; (void)max; return 0; }
int mod_normalize_tidy(const ModList *l) { (void)l; return 0; }
int mod_normalize_tidy_known(const char *r, const uint64_t *h, int n) { (void)r; (void)h; (void)n; return 0; }
int mod_plan_text(const ModInfo *m, const char *root, char *out, size_t n) { (void)m; (void)root; if (n) out[0] = 0; return 0; }
int mod_room_plan_has(const ModInfo *m, const char *root) { (void)m; (void)root; return 0; }
#endif
