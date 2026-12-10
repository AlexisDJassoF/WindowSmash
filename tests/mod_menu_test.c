/* runtime/mod_menu.c and mod_scan.c without a window: tests/test_mod_menu.py builds this with them.
 *   mod_menu_test <mods folder> <script>   one letter each: u d l r a b (up down left right accept back),
 *                                          x (delete: the west button), y (open the folder), v (the check: Select), n (a color's name: R3), o (Start), z (move: the
 *                                          right trigger), h (share or not: the left trigger), R (the folder read again);
 *                                          and for the grid, each ended by ';': C<cols> (the view's columns),
 *                                          S<ax>,<ay>,<frames> (the stick, frames of 1/60 s), W<x>,<y>,<deadzone>,<frames>
 *                                          (SDL's stick through the dead zone), H<tile> (the mouse over it),
 *                                          K<tile> (a click on it), k<row>,<tag> (a click on a row), T<fighter> (its tile opened),
 *                                          A<k> (a click on the detail's k-th action), P<c> (a click on a page's color c),
 *                                          t<ms> (that much time passes: the colors row's transitions);
 *                                          the profile bar (host-mod-profiles): B<k> (a click on it: 0 1 its arrows, 2.. its
 *                                          buttons), p<k> (the k-th profile shown), c<text> (typed), e (Backspace), Q<k> (a click on the on-screen keyboard's key k).
 *   TEST_HOST_PROFILE=<spec>              netplay.ini's host_profile, as the caller gives it.
 *   mod_menu_test --roster                 the tiles: "tile<N>=<name>:<internal names>:<portrait>", a line each.
 *   mod_menu_test --load <mods folder>     what the game would load: "load=<path as loaded>:<mod>", a line each.
 *   mod_menu_test --off <mods folder> <key> <color> <1|0>   that color of the mod left out or taken back
 *                                          ("ok" or "err=<why>"), then the --load lines.
 *   TEST_GAME_DIR=<dir>                   the game's files, each at <dir>/<its path> (mod_game_file_hook).
 * Prints, a line each: the level, tile, cursor, each tile's sum (name:on:off:mark:why), the selection, the question, the move and
 * the color moved (slot_at slot_to), the selected row's color and the open accordion (acc=<c> <key>), the selected row, the note, every mod (key:E|D:fighter:colors as loaded:conflicts:gameplay) and its
 * overlap (key:mask:with:shown), how many times the folder was asked opened,
 * how many times the page asked to go back; then the rows (control characters as \NN, '\t' as " | "). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu_menu.h"
#include "mod_arc.h"
#include "mod_menu.h"
#include "mod_roster.h"

const char *rt_data_dir = ".";

static void show(const char *v) {
    for (const unsigned char *p = (const unsigned char *)v; *p; p++) {
        if (*p == '\t') fputs(" | ", stdout);
        else if (*p < 32) printf("\\%02o", *p);
        else putchar(*p);
    }
    putchar('\n');
}

static const char *num(const char *p, double *v) {   /* a number at p, and where it ends */
    char *end;
    *v = strtod(p, &end);
    return end;
}

static uint64_t parity_body(const char *fighter, int color) {
    return (!strcmp(fighter, "inkling") || !strcmp(fighter, "wiifit")) ? 1 + (uint64_t)(color & 1) : 0;
}

/* TEST_GAME_DIR: the game's files (mod_game_file_hook), each at <dir>/<its path> */
static void *game_file(const char *path, uint64_t *size) {
    char file[4096];
    snprintf(file, sizeof file, "%s/%s", getenv("TEST_GAME_DIR"), path);
    FILE *fp = fopen(file, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    rewind(fp);
    unsigned char *b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, fp) != (size_t)n) { free(b); b = NULL; }
    fclose(fp);
    *size = (uint64_t)n;
    return b;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    if (getenv("TEST_GAME_DIR")) mod_game_file_hook = game_file;   /* (before any scan: its skins' colors ask the game) */
    if (!strcmp(argv[1], "--roster")) {
        for (int t = 0; t < ROSTER_TILES; t++) {
            const RosterTile *r = mod_roster(t);
            printf("tile%d=%s:", t, mod_roster_name(t));
            for (int k = 0; r && k < ROSTER_NAMES && r->names[k]; k++) printf("%s%s", k ? "," : "", r->names[k]);
            printf(":%s\n", r ? r->portrait : "");
        }
        return 0;
    }
    static ModList l;
    static ModMenu m;
    if ((!strcmp(argv[1], "--load") && argc > 2) || (!strcmp(argv[1], "--off") && argc > 5)) {
        mod_scan(&l, argv[2]);
        if (!strcmp(argv[1], "--off")) {
            char err[256];
            if (mod_set_slot_off(&l, mod_find(&l, argv[3]), atoi(argv[4]), atoi(argv[5]), err, sizeof err)) puts("ok");
            else printf("err=%s\n", err);
        }
        mod_colors_tidy(&l);   /* (as the game's start: hle_fs.c) */
        ModArcFile *v;
        int n = mod_load_list(&l, &v);
        for (int i = 0; i < n; i++) printf("load=%s:%s\n", v[i].dest, v[i].mod);
        mod_load_free(v, n);
        mod_list_free(&l);
        return 0;
    }
    mod_scan(&l, argv[1]);
    mod_menu_init(&m, &l);
    if (getenv("TEST_HOST_PROFILE")) snprintf(m.host_profile, sizeof m.host_profile, "%s", getenv("TEST_HOST_PROFILE"));
    int folder = 0, backs = 0, no_mods = 0;
    if (getenv("TEST_BODY_PARITY")) mod_body_hook = parity_body;   /* (Inkling's: the even colors one body, the odd ones another) */
    const char *rec_dir = getenv("TEST_RECOVERY_DIR");   /* (the recovery's question: its last session there) */
    if (rec_dir) {
        Recovery r;
        mod_recovery_read(rec_dir, &r);
        r.safe = getenv("TEST_RECOVERY_SAFE") != NULL;
        if (r.failed || r.safe) mod_menu_recovery(&m, &r, rec_dir);
    }
    if (getenv("TEST_NORMALIZE")) printf("normalize=%d\n", mod_menu_normalize(&m));   /* (the normalizer's questions, as the menu opens) */
    mod_menu_tick(&m, 0);
    for (const char *p = argc > 2 ? argv[2] : ""; *p; p++, mod_menu_tick(&m, 0)) {   /* (each step a frame, as the menu's loop) */
        int ev = -1, c = 0;
        switch (*p) {
        case 'u': ev = MENU_UP; break;
        case 'd': ev = MENU_DOWN; break;
        case 'l': ev = MENU_LEFT; break;
        case 'r': ev = MENU_RIGHT; break;
        case 'a': ev = MENU_ACCEPT; break;
        case 'b': ev = MENU_BACK; break;
        case 'x': ev = MENU_DELETE; break;
        case 'y': ev = MENU_FOLDER; break;
        case 'z': ev = MENU_MOVE; break;
        case 'h': ev = MENU_SHARE; break;
        case 'v': ev = MENU_REVIEW; break;
        case 'n': ev = MENU_NAME; break;   /* (R3: a color's name) */
        case 'o': ev = MENU_START; break;
        case 'e': ev = MENU_ERASE; break;
        case 'R': mod_menu_reload(&m); continue;
        case 'c': {   /* (text typed, up to ';') */
            for (p++; *p && *p != ';'; p++) mod_menu_event(&m, MENU_CHAR, *p);
            if (!*p) p--;
            continue;
        }
        case 'C': case 'S': case 'W': case 'H': case 'K': case 'k': case 'T': case 'A': case 'P': case 't': case 'B': case 'p': case 'Q': {
            char cmd = *p, arg[64];
            const char *end = strchr(p + 1, ';');
            if (!end) end = p + strlen(p);
            snprintf(arg, sizeof arg, "%.*s", (int)(end - p - 1), p + 1);
            double v[4] = {0};
            const char *q = arg;
            for (int k = 0; k < 4 && *q; k++) { q = num(q, &v[k]); if (*q == ',') q++; else break; }
            if (cmd == 'C') mod_menu_set_cols(&m, (int)v[0]);
            else if (cmd == 'S') for (int f = 0; f < (int)v[2]; f++) mod_menu_cursor(&m, (float)v[0], (float)v[1], 1.0f / 60);
            else if (cmd == 'W') {
                float ax, ay;
                mod_menu_stick((int)v[0], (int)v[1], (int)v[2], &ax, &ay);
                for (int f = 0; f < (int)v[3]; f++) mod_menu_cursor(&m, ax, ay, 1.0f / 60);
            } else if (cmd == 'H') mod_menu_hover(&m, (int)v[0]);
            else if (cmd == 'K') mod_menu_click_tile(&m, (int)v[0]);
            else if (cmd == 'k') folder += mod_menu_click_row(&m, (int)v[0], (int)v[1]) == MOD_EV_OPEN_FOLDER;
            else if (cmd == 'A') folder += mod_menu_click_action(&m, (int)v[0]) == MOD_EV_OPEN_FOLDER;
            else if (cmd == 'P') mod_menu_click_color(&m, (int)v[0]);
            else if (cmd == 't') mod_menu_tick(&m, (float)v[0] / 1000);
            else if (cmd == 'B') folder += mod_menu_click_bar(&m, (int)v[0]) == MOD_EV_OPEN_FOLDER;
            else if (cmd == 'p') mod_menu_set_profile(&m, (int)v[0]);
            else if (cmd == 'Q') mod_menu_click_key(&m, (int)v[0]);
            else mod_menu_click_tile(&m, mod_roster_tile(arg));
            p = *end ? end : end - 1;
            continue;
        }
        default: continue;
        }
        int r = mod_menu_event(&m, ev, c);
        no_mods += r == MOD_EV_NO_MODS;
        folder += r == MOD_EV_OPEN_FOLDER;
        backs += r == MOD_EV_BACK;
    }
    printf("level=%d\ntile=%d:%s\ncursor=%.3f,%.3f,%d\n", m.level, m.tile, mod_roster_name(m.tile), m.cur_x, m.cur_y, m.cursor_shown);
    for (int t = 0; t < ROSTER_TILES; t++)
        if (m.sum[t].on || m.sum[t].off)
            printf("sum=%s:%d:%d:%c:%s\n", mod_roster_name(t), m.sum[t].on, m.sum[t].off, m.sum[t].mark ? m.sum[t].mark : '-', m.sum[t].why);
    const char *sel = m.on_button ? "(button)" : m.on_bar && mod_menu_grid(&m) ? "(bar)" : mod_menu_grid(&m) ? "(grid)" : m.sel >= 0 ? l.mods[m.sel].key : "(none)";
    printf("sel=%s\n", sel);
    printf("acc=%d %s\n", m.sel_c, m.open >= 0 && m.open < l.n ? l.mods[m.open].key : "-");
    printf("selrow=%d\n", mod_menu_selected_row(&m));
    printf("dialog=%d %d\nmoving=%d %d\nslot=%d %d\n", m.dialog, m.dialog_sel, m.moving, m.delta, m.slot_at, m.slot_to);
    printf("note=%s\n", m.note);
    printf("root=%s\nhost_profile=%s\nprofiles_changed=%d\n", l.root, m.host_profile, m.profiles_changed);
    for (int k = 0; k < m.nprofs; k++)
        printf("profile=%s%s:%c\n", k == m.prof ? "*" : "", m.profs[k].name, "OCHN"[m.profs[k].kind]);
    for (int i = 0; i < l.n; i++) {
        const ModInfo *x = &l.mods[i];
        char colors[64] = "";
        unsigned o = 0;
        for (int k = 0; k < MOD_COLORS; k++)
            if (x->colors & 1u << k) o += (unsigned)snprintf(colors + o, sizeof colors - o, "%sc%02d", o ? "," : "", mod_color_to(x, k));
        printf("mod=%s:%c:%s:%s:%d:%d:%s%s\n", x->key, x->enabled ? 'E' : 'D', x->fighter, colors, x->conflicts, x->gameplay, x->name,
               x->no_share ? ":noshare" : "");
        if (x->overlap) printf("overlap=%s:%02x:%s:%d\n", x->key, x->overlap, x->overlap_with, x->overlap_shown);
    }
    printf("folder=%d\nbacks=%d\nno_mods=%d\n", folder, backs, no_mods);
    char warn[200];
    mod_gameplay_warning(&l, warn, sizeof warn);
    printf("gameplay=%s\n", warn);
    const char *keys[8] = {"A", "X", "RT", "Y", "B", "LT", "View", "RS"};
    char kb[400];
    int kb_sel = mod_menu_keyboard(&m, kb, sizeof kb);
    if (kb_sel >= 0) {
        for (char *p = kb; *p; p++) if (*p == '\n') *p = '/';
        printf("keyboard=%d %s\n", kb_sel, kb);
    }
    for (int r = 0; r < mod_menu_rows(&m); r++) {
        char label[64], value[4096];
        mod_menu_row(&m, r, keys, label, sizeof label, value, sizeof value);
        printf("row%d=%s: ", r, label);
        show(value);
    }
    if (m.dialog) {
        char q[1400];
        mod_menu_dialog_text(&m, q, sizeof q);
        printf("question=");
        show(q);
    }
    mod_list_free(&l);
    return 0;
}
