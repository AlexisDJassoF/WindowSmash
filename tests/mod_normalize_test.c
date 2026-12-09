/* runtime/mod_normalize.c without the game: tests/test_mod_normalize.py builds this with mod_scan.c.
 *   mod_normalize_test <mods folder> <game folder>   each enabled mod's report, the game's files read from
 *                                                     <game folder>/<data.arc path>: "mod=<key>", then
 *                                                     "find=<path>|<rule>|<kind>|<fix>|<served>|<text>" each
 *   mod_normalize_test --info <file>                 "audio=<count>" and "bank=<name>|<id>|<tones>" (0 0 -1 not one)
 *   mod_normalize_test --rebank <in> <name> <id> <out>   the bank with that BINF name and ID
 *   mod_normalize_test --id <hash hex> <path>        the candidate ID of the mod's bank at path
 *   mod_normalize_test --decide <mods> <game> <key> <fix|keep|none>   the player's choice for the mod ("ok")
 *   mod_normalize_test --load <mods> <game>          what loads: "load=<path>|<mod>|<source>|<bank ID>" (source:
 *                                                     mods or normalized), then "pending=<key>" each, "tidy=<folders gone>"
 *   mod_normalize_test --cache <root>...             each root's "cache=<mod_normalize_cache>"
 *   mod_normalize_test --hash <root> <key>           "hash=<mod_content_hash hex>" of the mod there */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mod_arc.h"
#include "mod_normalize.h"

const char *rt_data_dir = ".";
static const char *game_dir;

static unsigned char *slurp(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long s = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc(s > 0 ? (size_t)s : 1);
    *n = b ? fread(b, 1, (size_t)s, f) : 0;
    fclose(f);
    return b;
}

static void *game_file(const char *path, uint64_t *size) {
    char p[4096];
    snprintf(p, sizeof p, "%s/%s", game_dir, path);
    size_t n;
    unsigned char *b = slurp(p, &n);
    *size = n;
    return b;
}

int main(int argc, char **argv) {
    if (argc > 2 && !strcmp(argv[1], "--info")) {
        size_t n;
        unsigned char *b = slurp(argv[2], &n);
        char name[256] = "";
        uint32_t id = 0;
        int tones = -1;
        printf("audio=%d\n", b ? nus3audio_count(b, n) : -1);
        if (!b || !nus3bank_info(b, n, name, sizeof name, &id, &tones)) name[0] = 0, id = 0, tones = -1;
        printf("bank=%s|%u|%d\n", name, id, tones);
        free(b);
        return 0;
    }
    if (argc > 5 && !strcmp(argv[1], "--rebank")) {
        size_t n, on;
        unsigned char *b = slurp(argv[2], &n), *o = b ? nus3bank_with_binf(b, n, argv[3], (uint32_t)strtoul(argv[4], NULL, 10), &on) : NULL;
        if (!o) return 1;
        FILE *f = fopen(argv[5], "wb");
        fwrite(o, 1, on, f);
        fclose(f);
        return 0;
    }
    if (argc > 3 && !strcmp(argv[1], "--id")) {
        printf("%u\n", normalize_bank_id(strtoull(argv[2], NULL, 16), argv[3]));
        return 0;
    }
    if (argc > 5 && !strcmp(argv[1], "--decide")) {
        game_dir = argv[3];
        mod_game_file_hook = game_file;
        static ModList l;
        mod_scan(&l, argv[2]);
        int i = mod_find(&l, argv[4]), v = !strcmp(argv[5], "fix") ? VERDICT_FIX : !strcmp(argv[5], "keep") ? VERDICT_KEEP : VERDICT_NONE;
        char err[256];
        if (i < 0 || !mod_normalize_decide(&l.mods[i], l.root, v, err, sizeof err)) { printf("err=%s\n", i < 0 ? "no such mod" : err); return 0; }
        puts("ok");
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--cache")) {
        for (int i = 2; i < argc; i++) {
            char c[2048];
            mod_normalize_cache(argv[i], c, sizeof c);
            printf("cache=%s\n", c);
        }
        return 0;
    }
    if (argc > 3 && !strcmp(argv[1], "--hash")) {
        static ModList l;
        mod_scan(&l, argv[2]);
        int i = mod_find(&l, argv[3]);
        printf("hash=%016llx\n", i < 0 ? 0ull : (unsigned long long)mod_content_hash(&l.mods[i], l.root));
        return 0;
    }
    if (argc > 3 && !strcmp(argv[1], "--load")) {
        game_dir = argv[3];
        mod_game_file_hook = game_file;
        static ModList l;
        mod_scan(&l, argv[2]);
        ModArcFile *v;
        int n = mod_load_list(&l, &v);
        for (int i = 0; i < n; i++) printf("load=%s|%s|%s|%u\n", v[i].dest, v[i].mod, strstr(v[i].src, "/normalized/") ? "normalized" : "mods", v[i].bank_id);
        mod_load_free(v, n);
        int idx[64], k = mod_normalize_pending(&l, idx, 64);
        for (int i = 0; i < k; i++) printf("pending=%s\n", l.mods[idx[i]].key);
        printf("tidy=%d\n", mod_normalize_tidy(&l));
        return 0;
    }
    if (argc < 3) return 2;
    game_dir = argv[2];
    mod_game_file_hook = game_file;
    static ModList l;
    mod_scan(&l, argv[1]);
    for (int i = 0; i < l.n; i++) {
        const ModInfo *m = &l.mods[i];
        if (!m->enabled) continue;
        ModReport r;
        if (!mod_normalize_analyze(m, l.root, &r)) return 3;
        printf("mod=%s\n", m->key);
        for (int k = 0; k < r.n; k++) {
            const ModFinding *f = &r.v[k];
            printf("find=%s|%d|%d|%d|%s|%s\n", f->file >= 0 ? m->paths[f->file] : "", f->rule, f->kind, f->fix, f->served, f->text);
        }
        mod_report_free(&r);
    }
    mod_list_free(&l);
    return 0;
}
