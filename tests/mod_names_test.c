/* runtime/mod_names.c, driven by tests/test_mod_names.py:
 *   mod_names_test roundtrip <msbt>                 "same" when written back it is the same bytes, else "diff <n>"
 *   mod_names_test set <msbt> <out> <label> <text>  the label set (UTF-8 text), written to out
 *   mod_names_test dump <msbt|xmsbt> [needle]       "label=text" a line each (labels with needle only)
 *   mod_names_test prc <prc|prcx|prcxml> <ui_chara_id name|-> <pos>   "found n=... group=... at=..."
 *   mod_names_test --load <mods folder>             what the game would load: "load=<dest>|<src>|<mod>"
 *   mod_names_test --names <mods folder> <key>      the name each color of the mod gets: "name<c>=<text>"
 *   TEST_GAME_DIR=<dir>                             the game's files, each at <dir>/<its path> (mod_game_file_hook) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mod_arc.h"
#include "mod_names.h"
#include "mod_scan.h"

const char *rt_data_dir = ".";

static unsigned char *slurp(const char *path, size_t *n) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long size = ftell(fp);
    rewind(fp);
    unsigned char *b = malloc((size_t)size + 1);
    if (b && fread(b, 1, (size_t)size, fp) != (size_t)size) { free(b); b = NULL; }
    fclose(fp);
    *n = (size_t)size;
    return b;
}

static void *game_file(const char *path, uint64_t *size) {
    char file[4096];
    size_t n;
    snprintf(file, sizeof file, "%s/%s", getenv("TEST_GAME_DIR"), path);
    void *b = slurp(file, &n);
    *size = n;
    return b;
}

static int is_x(const char *p) { size_t l = strlen(p); return l > 6 && !strcmp(p + l - 6, ".xmsbt"); }

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    if (getenv("TEST_GAME_DIR")) mod_game_file_hook = game_file;
    size_t n;
    if (!strcmp(argv[1], "roundtrip") && argc > 2) {
        unsigned char *b = slurp(argv[2], &n);
        Msbt m;
        if (!b || !msbt_read(&m, b, n)) { puts("unreadable"); return 1; }
        size_t wn;
        unsigned char *w = msbt_write(&m, &wn);
        size_t at = 0;
        while (at < n && at < wn && b[at] == w[at]) at++;
        if (wn == n && at == n) puts("same");
        else printf("diff %zu (sizes %zu %zu)\n", at, n, wn);
        printf("count=%d\n", m.n);
        return 0;
    }
    if (!strcmp(argv[1], "set") && argc > 5) {
        unsigned char *b = slurp(argv[2], &n);
        Msbt m;
        if (!b || !msbt_read(&m, b, n)) { puts("unreadable"); return 1; }
        size_t tl, wn;
        unsigned char *t = mod_names_utf16(argv[5], &tl);
        msbt_set(&m, argv[4], t, tl);
        unsigned char *w = msbt_write(&m, &wn);
        FILE *o = fopen(argv[3], "wb");
        fwrite(w, 1, wn, o);
        fclose(o);
        puts("ok");
        return 0;
    }
    if (!strcmp(argv[1], "dump") && argc > 2) {
        unsigned char *b = slurp(argv[2], &n);
        Msbt m;
        if (!b) return 1;
        if (is_x(argv[2])) msbt_empty(&m), xmsbt_read(&m, b, n);
        else if (!msbt_read(&m, b, n)) { puts("unreadable"); return 1; }
        for (int i = 0; i < m.n; i++) {
            if (argc > 3 && !strstr(m.v[i].label, argv[3])) continue;
            char t[512];
            mod_names_utf8(m.v[i].text, m.v[i].len, t, sizeof t);
            printf("%s=%s\n", m.v[i].label, t);
        }
        return 0;
    }
    if (!strcmp(argv[1], "prc") && argc > 4) {
        unsigned char *b = slurp(argv[2], &n);
        if (!b) return 1;
        int ni[8], gi[8], where = -1, ok;
        size_t at[8] = {0};
        uint64_t id = strcmp(argv[3], "-") ? mod_names_hash40(argv[3]) : 0;
        size_t l = strlen(argv[2]);
        if (l > 4 && !strcmp(argv[2] + l - 4, ".xml")) ok = prcxml_chara(b, n, id, atoi(argv[4]), ni, gi);
        else if (l > 7 && !strcmp(argv[2] + l - 7, ".prcxml")) ok = prcxml_chara(b, n, id, atoi(argv[4]), ni, gi);
        else ok = prc_chara(b, n, id, atoi(argv[4]), ni, gi, at, &where);
        printf("%s n=", ok ? "found" : "none");
        for (int c = 0; c < 8; c++) printf("%s%d", c ? "," : "", ni[c]);
        printf(" group=");
        for (int c = 0; c < 8; c++) printf("%s%d", c ? "," : "", gi[c]);
        printf(" at=%d where=%d\n", at[0] != 0, where);
        return 0;
    }
    static ModList l;
    if (!strcmp(argv[1], "--load") && argc > 2) {
        mod_scan(&l, argv[2]);
        ModArcFile *v;
        int k = mod_load_list(&l, &v);
        for (int i = 0; i < k; i++) printf("load=%s|%s|%s\n", v[i].dest, v[i].src, v[i].mod);
        mod_load_free(v, k);
        mod_list_free(&l);
        return 0;
    }
    if (!strcmp(argv[1], "--names") && argc > 3) {
        mod_scan(&l, argv[2]);
        int i = mod_find(&l, argv[3]);
        if (i < 0) { puts("no mod"); return 1; }
        char out[MOD_COLORS][96];
        int k = mod_names_of(&l, &l.mods[i], out);
        printf("named=%d\n", k);
        for (int c = 0; c < MOD_COLORS; c++) if (out[c][0]) printf("name%d=%s\n", c, out[c]);
        mod_list_free(&l);
        return 0;
    }
    return 2;
}
