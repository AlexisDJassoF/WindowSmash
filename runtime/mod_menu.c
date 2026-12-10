/* The start-up menu's Mods page: see mod_menu.h. */
#include "mod_menu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

#include "gpu_menu.h"
#include "mod_names.h"
#include "mod_normalize.h"

void mod_ascii(const char *s, char *out, unsigned n) {
    /* UTF-8's Latin-1 letters (U+00C0..U+00FF), their accents dropped */
    static const char L1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    unsigned o = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p && o + 1 < n; p++) {
        if (*p >= 32 && *p < 127) out[o++] = (char)*p;
        else if (*p == 0xC3 && p[1] >= 0x80 && p[1] <= 0xBF) out[o++] = L1[p[1] - 0x80], p++;
        else if (*p == 0xC2 && p[1]) { if (p[1] == 0xA0) out[o++] = ' '; p++; }
        else if (*p == '\t' || *p == '\n' || *p == '\r') out[o++] = ' ';
        else if (*p >= 0xC0) {   /* another character: one '?' for all its bytes */
            out[o++] = '?';
            while ((p[1] & 0xC0) == 0x80) p++;
        }
    }
    out[o] = 0;
}

static void read_hosts(ModMenu *m) {   /* the host whose room mods this start uses */
    if (!mod_room_chosen(&m->in_use, &m->in_use_mode)) m->in_use = 0;
}

static int on_page(const ModMenu *m) { return m->level == 1; }   /* (a page of cards, not the grid) */
static const ModProfile *shown_prof(const ModMenu *m) { return m->nprofs ? &m->profs[m->prof] : NULL; }
/* The profile shown is a host's: nothing of it changes (RO_NOTE said) */
static int ro(const ModMenu *m) { const ModProfile *p = shown_prof(m); return p && mod_profile_read_only(p); }
static int pos_of(const ModMenu *m, int item) {   /* its place in the page, -1 none */
    for (int k = 0; k < m->npage; k++) if (m->page[k] == item) return k;
    return -1;
}

static void say(ModMenu *m, int bad, const char *text);
static int refuse(ModMenu *m) { if (!ro(m)) return 0; say(m, 1, RO_NOTE); return 1; }

/* A pack: a skin of one fighter in more than one of its own colors (left out ones counted) - an accordion */
static int several(const ModInfo *x) { return x->fighter[0] && x->fighters == 1 && x->all_colors & (x->all_colors - 1); }

/* ---- the grid's tiles ---------------------------------------------------------------------- */
static unsigned dest_colors(const ModInfo *x) {   /* its colors as loaded */
    unsigned out = 0;
    for (int c = 0; c < MOD_COLORS; c++)
        if (x->colors & 1u << c) { int to = mod_color_to(x, c); if (to >= 0 && to < MOD_COLORS) out |= 1u << to; }
    return out;
}

/* The first other enabled skin of mod i's fighter (list order: the one the game shows first) that loads
 * in color dest, or -1 */
static int skin_at(const ModList *l, int i, int dest) {
    const ModInfo *x = &l->mods[i];
    for (int k = 0; k < l->n; k++) {
        const ModInfo *y = &l->mods[k];
        if (k != i && y->enabled && y->fighters == 1 && !strcmp(y->fighter, x->fighter) && dest_colors(y) & 1u << dest) return k;
    }
    return -1;
}

static int mark_rank(char k) { return k == 'x' ? 3 : k == 'o' ? 2 : k == '!' ? 1 : 0; }
static void mark(RosterSum *s, char kind, const char *why) {   /* (the first reason of the worst kind: x, then o, then !) */
    if (mark_rank(s->mark) >= mark_rank(kind)) return;
    s->mark = kind;
    mod_ascii(why, s->why, sizeof s->why);
}

/* Each mod's check (the normalizer: its report, kept for its files' hash, and what was chosen) */
static void norm_refresh(ModMenu *m) {
    memset(m->norm, 0, sizeof m->norm);
    memset(m->norm_fix, 0, sizeof m->norm_fix);
    memset(m->norm_warn, 0, sizeof m->norm_warn);
    if (!m->norm_on) return;
    for (int i = 0; i < m->l->n && i < MOD_MAX; i++) {
        const ModInfo *x = &m->l->mods[i];
        uint64_t h = mod_content_hash(x, m->l->root);
        ModReport r;
        if (!mod_report_get(x, m->l->root, h, &r)) continue;
        m->norm_fix[i] = (unsigned short)r.fixable, m->norm_warn[i] = (unsigned short)r.warnings;
        mod_report_free(&r);
        if (!m->norm_fix[i] && !m->norm_warn[i]) continue;
        if (mod_room_plan_has(x, m->l->root)) { m->norm[i] = NORM_HOST; continue; }   /* (its host's plan: nothing to ask) */
        int v = mod_verdict_get(m->l->root, h);
        m->norm[i] = v == VERDICT_FIX ? NORM_FIXED : v == VERDICT_KEEP ? NORM_KEPT : NORM_PENDING;
    }
}

/* The tiles' mods counted, the page's items listed again: after the folder is read (any action) */
static void regroup(ModMenu *m) {
    const ModList *l = m->l;
    norm_refresh(m);
    memset(m->sum, 0, sizeof m->sum);
    for (int i = 0; i < l->n; i++) m->tile_of[i] = (unsigned char)mod_roster_of(&l->mods[i]);
    for (int i = 0; i < l->n; i++) {
        const ModInfo *x = &l->mods[i];
        RosterSum *s = &m->sum[m->tile_of[i]];
        if (!x->enabled) { s->off++; continue; }
        s->on++;
        char why[240];
        if (x->high_colors) { snprintf(why, sizeof why, "%s has new colors (c08 and up): those files are left out", x->name); mark(s, 'x', why); }
        if (x->overlap) {   /* (a skin over another: mod_scan's find_overlaps) */
            int c = __builtin_ctz(x->overlap), k = skin_at(l, i, c);
            const char *y = k >= 0 ? l->mods[k].name : x->overlap_with;
            snprintf(why, sizeof why, "%s and %s are both in color %d", k >= 0 && k < i ? y : x->name, k >= 0 && k < i ? x->name : y, c + 1);
            mark(s, 'o', why);
        }
        if (x->gameplay) { snprintf(why, sizeof why, "%s changes more than looks", x->name); mark(s, '!', why); }
        if (x->has_stream) { snprintf(why, sizeof why, "%s has music (stream:), not supported yet", x->name); mark(s, '!', why); }
        if (x->has_config) { snprintf(why, sizeof why, "%s has a config.json", x->name); mark(s, '!', why); }
        if (x->conflicts) { snprintf(why, sizeof why, "%s has files %s also has", x->name, x->conflict_with); mark(s, '!', why); }
        if (m->norm[i] == NORM_PENDING) { snprintf(why, sizeof why, "%s: its check has something to choose", x->name); mark(s, '!', why); }
    }
    m->npage = m->pmods = 0;   /* (the hosts' kept mods are profiles of the bar: not in Other) */
    for (int i = 0; i < l->n; i++)
        if (m->tile_of[i] == m->tile) m->page[m->npage++] = i;
    m->pmods = m->npage;
    m->open = m->open_key[0] ? mod_find(l, m->open_key) : -1;   /* (the open accordion: its mod by key, still a pack of this page) */
    if (m->open >= 0 && (m->tile_of[m->open] != m->tile || !several(&l->mods[m->open]))) m->open = -1;
    if (m->open < 0) m->open_key[0] = 0;
}

static int grid_rows(const ModMenu *m) { return (ROSTER_TILES + m->cols - 1) / m->cols; }
static void center(ModMenu *m) {   /* the cursor on the selected tile's centre */
    m->cur_x = (float)(m->tile % m->cols) + 0.5f;
    m->cur_y = (float)(m->tile / m->cols) + 0.5f;
}

/* The bar's list again, the one shown the one want names (NULL: the one shown kept, by its spec), else My mods;
 * its folder read when it is another one */
static void profiles_read(ModMenu *m, const char *want) {
    char spec[160] = "own";
    if (want) snprintf(spec, sizeof spec, "%s", want);
    else if (m->nprofs) mod_profile_spec(&m->profs[m->prof], spec, sizeof spec);
    m->nprofs = m->l->off ? 0 : mod_profiles(m->own_root, m->profs, PROFILES_MAX);
    int k = m->nprofs ? mod_profile_find(m->profs, m->nprofs, spec) : -1;
    m->prof = k < 0 ? 0 : k;
    if (!m->nprofs) return;
    mod_profile_sum(m->own_root, &m->profs[m->prof]);
    if (strcmp(m->profs[m->prof].root, m->l->root)) mod_scan(m->l, m->profs[m->prof].root);
}
static int bar_rows(const ModMenu *m) { return !on_page(m) && m->nprofs ? 1 : 0; }   /* (the grid's level: the bar, row 0) */

void mod_menu_init(ModMenu *m, ModList *l) {
    memset(m, 0, sizeof *m);
    m->l = l;
    m->cols = 12;
    snprintf(m->own_root, sizeof m->own_root, "%s", l->root);
    snprintf(m->host_profile, sizeof m->host_profile, "own");
    profiles_read(m, NULL);
    read_hosts(m);
    regroup(m);
    m->sel = -1;
    m->cursor_shown = 1;
    m->anim_sel = -2;   /* (the first tick: every box where it is) */
    m->sel_c = -1, m->open = -1, m->slot_at = -1;
    center(m);
}

/* The selection after the folder was read: the mod called key, else the page's item at pos */
static void select_key(ModMenu *m, const char *key, int pos) {
    regroup(m);
    if (!on_page(m)) return;
    int i = key && *key ? mod_find(m->l, key) : -1;
    if (i >= 0 && pos_of(m, i) < 0) i = -1;
    if (i < 0 && m->pmods) i = m->page[pos < 0 ? 0 : pos < m->pmods ? pos : m->pmods - 1];   /* (a mod's card, as before) */
    m->sel = i;
    m->on_button = i < 0;
    if (i < 0 || i != m->open || m->sel_c < 0 || !(m->l->mods[i].all_colors & 1u << m->sel_c)) m->sel_c = -1;   /* (its color's row, if still there) */
}

void mod_menu_reload(ModMenu *m) {
    char key[128] = "", root[512];
    if (m->sel >= 0 && m->sel < m->l->n) snprintf(key, sizeof key, "%s", m->l->mods[m->sel].key);
    snprintf(root, sizeof root, "%s", m->l->root);
    int pos = pos_of(m, m->sel), button = m->on_button;
    mod_scan(m->l, root);
    read_hosts(m);
    profiles_read(m, NULL);   /* (the one shown gone: My mods) */
    select_key(m, key, pos);
    if (button && on_page(m)) m->on_button = 1;
}

static ModInfo *selected(ModMenu *m) { return on_page(m) && !m->on_button && m->sel >= 0 && m->sel < m->l->n ? &m->l->mods[m->sel] : NULL; }


/* ---- the page's rows (mod-slot-accordion): the cards, the open pack's colors under its own ---- */
static int colors_rows(const ModMenu *m) { return m->tile == ROSTER_OTHER ? 0 : 1; }
/* Where its own color c is in its accordion: as loaded, one left out at its own */
static int row_color(const ModInfo *x, int c) { return x->off & 1u << c ? c : mod_color_to(x, c); }
/* Its own colors (left out ones too) in the accordion's order: how many, into cs */
static int acc_list(const ModInfo *x, int cs[MOD_COLORS]) {
    int k = 0;
    for (int c = 0; c < MOD_COLORS; c++)
        if (x->all_colors & 1u << c) cs[k++] = c;
    for (int i = 1; i < k; i++)
        for (int j = i; j > 0 && row_color(x, cs[j - 1]) > row_color(x, cs[j]); j--) { int t = cs[j]; cs[j] = cs[j - 1]; cs[j - 1] = t; }
    return k;
}
#define PAGE_ROWS (MOD_MAX + 1 + MOD_COLORS)
/* The rows under the colors' row: item (-1 the note, when there are no mods) and its color (-1 a card) */
static int page_rows(const ModMenu *m, int *item, int *col) {
    int k = 0;
    if (!m->pmods) item[k] = -1, col[k++] = -1;
    for (int p = 0; p < m->npage; p++) {
        int i = m->page[p];
        item[k] = i, col[k++] = -1;
        if (i != m->open) continue;
        int cs[MOD_COLORS], n = acc_list(&m->l->mods[i], cs);
        for (int j = 0; j < n; j++) item[k] = i, col[k++] = cs[j];
    }
    return k;
}

/* The selected pack's accordion opened (the other one closed): not past the rows the menu scrolls */
static void acc_open(ModMenu *m) {
    ModInfo *x = selected(m);
    if (!x || !several(x) || m->open == m->sel) return;
    int item[PAGE_ROWS], col[PAGE_ROWS];
    m->open = -1;
    if (colors_rows(m) + page_rows(m, item, col) + __builtin_popcount(x->all_colors) + 2 > MENU_MAX_ROWS) {
        m->open_key[0] = 0;
        say(m, 1, "Too many mods on this page to show its colors");
        return;
    }
    m->open = m->sel;
    snprintf(m->open_key, sizeof m->open_key, "%s", x->key);
}
static void acc_close(ModMenu *m) { m->open = -1, m->open_key[0] = 0, m->sel_c = -1; }

static void say(ModMenu *m, int bad, const char *text) {
    char clean[190];
    mod_ascii(text, clean, sizeof clean);
    snprintf(m->note, sizeof m->note, "%s%s", bad ? "!" : "", clean);
}

/* Why a mod cannot be moved, or NULL */
static const char *unmovable(const ModInfo *x) {
    if (!x->fighter[0] || !x->colors) return "It is not a skin of a fighter's colors";
    if (x->fighters != 1) return "It changes more than one fighter";
    return NULL;
}

static void act_toggle(ModMenu *m) {
    ModInfo *x = selected(m);
    if (!x || refuse(m)) return;
    char key[128], err[200], text[240];
    snprintf(key, sizeof key, "%s", x->key);
    int on = !x->enabled, pos = pos_of(m, m->sel);
    if (mod_set_enabled(m->l, m->sel, on, err, sizeof err)) {
        select_key(m, key, pos);
        ModInfo *now = selected(m);
        snprintf(text, sizeof text, "%s %s - at the next Play", now ? now->name : key, on ? "enabled" : "disabled");
        say(m, 0, text);
    } else say(m, 1, err);
}

static void act_share(ModMenu *m) {
    ModInfo *x = selected(m);
    if (!x || refuse(m)) return;
    char err[200], text[240];
    int on = x->no_share;
    if (mod_set_shared(m->l, m->sel, on, err, sizeof err)) {
        regroup(m);
        snprintf(text, sizeof text, on ? "%s shared in the rooms you host" : "%s not shared in the rooms you host", x->name);
        say(m, 0, text);
    } else say(m, 1, err);
}

static void act_delete(ModMenu *m) {
    ModInfo *x = selected(m);
    if (!x) return;
    char name[96], err[200], text[240];
    snprintf(name, sizeof name, "%s", x->name);
    int at = pos_of(m, m->sel);
    if (mod_delete(m->l, m->sel, err, sizeof err)) {
        select_key(m, NULL, at);
        snprintf(text, sizeof text, "%s deleted", name);
        say(m, 0, text);
    } else { select_key(m, NULL, at); say(m, 1, err); }
}

/* ---- the profile bar (host-mod-profiles) ------------------------------------------------------ */
static void to_grid(ModMenu *m) {   /* the grid's level, nothing open (the bar's actions) */
    m->level = 0, m->sel = -1, m->sel_c = -1, m->on_button = 0;
    m->open = -1, m->open_key[0] = 0;
    m->moving = MOVING_NO, m->delta = 0, m->slot_at = -1;
}

int mod_menu_set_profile(ModMenu *m, int k) {
    if (k < 0 || k >= m->nprofs || k == m->prof || m->dialog || m->moving) return 0;
    char spec[160];
    mod_profile_spec(&m->profs[k], spec, sizeof spec);
    profiles_read(m, spec);
    to_grid(m);
    m->note[0] = 0;
    regroup(m);
    return 1;
}

/* New (a copy of My mods) or Duplicate (of the one shown): the bar on it */
static void act_prof_copy(ModMenu *m, int dup) {
    const ModProfile *p = shown_prof(m);
    if (!p) return;
    char name[96], from[96], src[1024], err[200], text[300], spec[160];
    snprintf(from, sizeof from, "%s", dup ? p->name : PROFILE_OWN_NAME);
    snprintf(src, sizeof src, "%s", dup ? p->root : m->own_root);
    if (dup) mod_profile_name_copy(m->own_root, p->name, name, sizeof name);
    else mod_profile_name_new(m->own_root, name, sizeof name);
    if (!mod_profile_copy(m->own_root, src, name, err, sizeof err)) { say(m, 1, err); return; }
    snprintf(spec, sizeof spec, "profile:%s", name);
    profiles_read(m, spec);
    to_grid(m);
    m->on_bar = 1;
    regroup(m);
    m->profiles_changed++;
    snprintf(text, sizeof text, "%s made - a copy of %s", name, from);
    say(m, 0, text);
}

static void act_prof_rename(ModMenu *m) {
    const ModProfile *p = shown_prof(m);
    if (!p || p->kind != PROF_CUSTOM) return;
    char old[96], err[200], text[300], spec[160];
    snprintf(old, sizeof old, "%s", p->name);
    if (!strcmp(old, m->prof_text)) return;   /* (the same name: nothing) */
    if (!mod_profile_name_check(m->own_root, m->prof_text, old, err, sizeof err) ||
        !mod_profile_rename(m->own_root, old, m->prof_text, err, sizeof err)) { say(m, 1, err); return; }
    char was[160];
    snprintf(was, sizeof was, "profile:%s", old);
    snprintf(spec, sizeof spec, "profile:%s", m->prof_text);
    int hosted = !strcmp(m->host_profile, was);
    if (hosted) snprintf(m->host_profile, sizeof m->host_profile, "%s", spec);   /* (the rooms you host: still it) */
    profiles_read(m, spec);
    regroup(m);
    m->profiles_changed++;
    snprintf(text, sizeof text, "%s renamed to %s", old, m->prof_text);
    say(m, 0, text);
}

static void act_prof_delete(ModMenu *m) {
    const ModProfile *p = shown_prof(m);
    if (!p) return;
    ModProfile was = *p;
    char err[200], text[300], spec[160];
    if (!mod_profile_delete(m->own_root, &was, err, sizeof err)) { say(m, 1, err); return; }
    mod_profile_spec(&was, spec, sizeof spec);
    int hosted = !strcmp(m->host_profile, spec);
    if (hosted) snprintf(m->host_profile, sizeof m->host_profile, "own");   /* (the rooms you host: My mods now) */
    profiles_read(m, "own");
    to_grid(m);
    m->on_bar = 1;
    read_hosts(m);
    regroup(m);
    m->profiles_changed++;
    snprintf(text, sizeof text, hosted ? "%s deleted - the rooms you host use My mods now" : "%s deleted", was.name);
    say(m, 0, text);
}

/* Its actions (the question's, the bar's buttons): New, Duplicate, Rename, Delete - its kind's */
static int prof_acts(const ModProfile *p, int acts[5]) {
    int n = 0;
    acts[n++] = PROF_ACT_NEW;
    acts[n++] = PROF_ACT_DUPLICATE;   /* (of any kind: My mods too) */
    if (p->kind == PROF_CUSTOM) acts[n++] = PROF_ACT_RENAME;
    if (p->kind != PROF_OWN) acts[n++] = PROF_ACT_DELETE;
    return n;
}

static void prof_act(ModMenu *m, int act) {
    const ModProfile *p = shown_prof(m);
    m->dialog = 0, m->dialog_sel = 0;
    if (!p) return;
    switch (act) {
    case PROF_ACT_NEW: act_prof_copy(m, 0); break;
    case PROF_ACT_DUPLICATE: act_prof_copy(m, 1); break;
    case PROF_ACT_RENAME:
        if (p->kind != PROF_CUSTOM) break;
        snprintf(m->prof_text, sizeof m->prof_text, "%.*s", PROFILE_NAME_MAX, p->name);
        m->dialog = 5, m->dialog_sel = 1;
        break;
    case PROF_ACT_DELETE:
        if (p->kind == PROF_OWN) { say(m, 1, "My mods cannot be deleted"); break; }
        m->dialog = 1, m->dialog_sel = 0;   /* (Cancel chosen) */
        break;
    }
}

static int prof_dialog_event(ModMenu *m, int ev) {   /* dialog 6: the bar's actions */
    switch (ev) {
    case MENU_UP: case MENU_LEFT: m->dialog_sel = (m->dialog_sel + m->nprof_acts - 1) % m->nprof_acts; break;
    case MENU_DOWN: case MENU_RIGHT: m->dialog_sel = (m->dialog_sel + 1) % m->nprof_acts; break;
    case MENU_BACK: m->dialog = 0, m->dialog_sel = 0; break;
    case MENU_ACCEPT: prof_act(m, m->prof_acts[m->dialog_sel]); break;
    }
    return MOD_EV_NONE;
}

static int rename_event(ModMenu *m, int ev, int c) {   /* dialog 5: the name typed */
    size_t k = strlen(m->prof_text);
    switch (ev) {
    case MENU_CHAR: if (c >= 32 && c < 127 && k < PROFILE_NAME_MAX) m->prof_text[k] = (char)c, m->prof_text[k + 1] = 0; break;
    case MENU_ERASE: if (k) m->prof_text[k - 1] = 0; break;
    case MENU_LEFT: case MENU_RIGHT: case MENU_UP: case MENU_DOWN: m->dialog_sel = !m->dialog_sel; break;
    case MENU_BACK: m->dialog = 0, m->dialog_sel = 0; break;
    case MENU_ACCEPT:
        m->dialog = 0;
        if (m->dialog_sel) act_prof_rename(m);
        m->dialog_sel = 0;
        break;
    }
    return MOD_EV_NONE;
}

static int bar_event(ModMenu *m, int ev) {   /* the bar selected (the grid's level) */
    const ModProfile *p = shown_prof(m);
    switch (ev) {
    case MENU_LEFT: mod_menu_set_profile(m, m->prof - 1); break;
    case MENU_RIGHT: mod_menu_set_profile(m, m->prof + 1); break;
    case MENU_DOWN: m->on_bar = 0, m->cursor_shown = 1; center(m); break;   /* (the grid, where it was) */
    case MENU_ACCEPT:
        if (!p) break;
        m->nprof_acts = prof_acts(p, m->prof_acts);
        if (m->nprof_acts < 4) m->prof_acts[m->nprof_acts++] = PROF_ACT_CANCEL;   /* (the question shows 4 at most: B cancels) */
        m->dialog = 6, m->dialog_sel = 0;
        break;
    case MENU_DELETE: if (p) prof_act(m, PROF_ACT_DELETE); break;
    case MENU_FOLDER: return MOD_EV_OPEN_FOLDER;
    case MENU_BACK: return MOD_EV_BACK;
    }
    return MOD_EV_NONE;
}

int mod_menu_click_bar(ModMenu *m, int k) {
    const ModProfile *p = shown_prof(m);
    if (m->dialog || on_page(m) || !p || k < 0) return MOD_EV_NONE;
    m->on_bar = 1, m->on_button = 0;
    if (k < 2) { mod_menu_set_profile(m, m->prof + (k ? 1 : -1)); return MOD_EV_NONE; }
    int acts[5], n = prof_acts(p, acts);
    if (k - 2 < n) prof_act(m, acts[k - 2]);
    return MOD_EV_NONE;
}

/* ---- placing a skin (mod-slot-overlap-and-split): the move, after asking about each other skin there ---- */
/* "color 3", "colors 3 and 5" of a mask of colors */
static void mask_text(unsigned mask, char *out, unsigned n) {
    int k = __builtin_popcount(mask), i = 0;
    unsigned o = (unsigned)snprintf(out, n, "color%s ", k > 1 ? "s" : "");
    for (int c = 0; c < MOD_COLORS && o < n; c++)
        if (mask & 1u << c) {
            o += (unsigned)snprintf(out + o, n - o, "%s%d", i == 0 ? "" : i == k - 1 ? " and " : ", ", c + 1);
            i++;
        }
}

/* Its color (loaded) that loads at dest, -1 none */
static int own_at(const ModInfo *x, int dest) {
    for (int c = 0; c < MOD_COLORS; c++)
        if (x->colors & 1u << c && mod_color_to(x, c) == dest) return c;
    return -1;
}

/* Where the placement asked about takes the mod's colors (as loaded) */
static unsigned pend_want(const ModMenu *m, const ModInfo *x) {
    if (m->pend_color) return 1u << m->pend_to;
    unsigned want = 0;
    for (int c = 0; c < MOD_COLORS; c++)
        if (x->colors & 1u << c) { int to = mod_color_to(x, c) + m->pend_delta; if (to >= 0 && to < MOD_COLORS) want |= 1u << to; }
    return want;
}

/* Whether the other skin o (its colors where, there) can take the moved one's place instead: one color
 * each, the moved one's color free of every other skin and of o's own, and o's body there */
static int can_swap(const ModMenu *m, int i, int o, unsigned where) {
    const ModInfo *x = &m->l->mods[i], *y = &m->l->mods[o];
    if (where & (where - 1)) return 0;
    int from;   /* (the color the moved one leaves) */
    if (m->pend_color) {
        from = mod_color_to(x, m->pend_c);
        if (own_at(x, m->pend_to) >= 0) return 0;   /* (another of its own goes there) */
    } else {
        unsigned d = dest_colors(x);
        if (!d || d & (d - 1)) return 0;
        from = __builtin_ctz(d);
    }
    if (dest_colors(y) & 1u << from) return 0;
    for (int k = 0; k < m->l->n; k++) {
        const ModInfo *z = &m->l->mods[k];
        if (k != i && k != o && z->enabled && z->fighters == 1 && !strcmp(z->fighter, x->fighter) && dest_colors(z) & 1u << from) return 0;
    }
    return mod_can_move_slot(m->l, o, own_at(y, __builtin_ctz(where)), from);
}

static void place_ask(ModMenu *m);

/* Out of moving one color: the selection on its row (mod-slot-accordion) */
static void end_color(ModMenu *m, int c) {
    m->moving = MOVING_NO, m->delta = 0, m->slot_at = -1;
    const ModInfo *x = selected(m);
    m->sel_c = x && m->sel == m->open && c >= 0 && x->all_colors & 1u << c ? c : -1;
}

static void place_finish(ModMenu *m) {
    char err[200], text[300];
    m->dialog = 0, m->dialog_sel = 0;
    int i = mod_find(m->l, m->pend_key);
    if (i < 0) { m->moving = MOVING_NO; return; }
    int ok = m->pend_color ? mod_move_slot(m->l, i, m->pend_c, m->pend_to, err, sizeof err) : mod_move(m->l, i, m->pend_delta, err, sizeof err);
    select_key(m, m->pend_key, pos_of(m, i));
    if (!ok) { say(m, 1, err); return; }
    ModInfo *now = selected(m);
    m->anim_flash = ANIM_FLASH;   /* (it lands: the colors placed flash) */
    m->anim_flash_mask = m->pend_color ? 1u << m->pend_c : now ? now->colors : 0;
    if (m->pend_color) {
        snprintf(text, sizeof text, "Its color %d moved to color %d%s - at the next Play", m->pend_c + 1, m->pend_to + 1, m->place_done);
        end_color(m, m->pend_c);   /* (out of moving, on that color's row) */
    } else {
        int c = now && now->colors ? mod_color_to(now, __builtin_ctz(now->colors)) : 0;
        snprintf(text, sizeof text, "Moved to color %d%s - at the next Play", c + 1, m->place_done);
        m->moving = MOVING_NO, m->delta = 0;
    }
    say(m, 0, text);
}

/* The placement of the selected mod (MOVING_MOD: all its colors by delta; MOVING_COLOR: slot_at to
 * slot_to): straight away onto free colors, else after the question about each other skin there */
static void place(ModMenu *m) {
    ModInfo *x = selected(m);
    if (!x) return;
    m->pend_color = m->moving == MOVING_COLOR;
    if (m->pend_color) {
        if (m->slot_to == mod_color_to(x, m->slot_at)) { end_color(m, m->slot_at); return; }   /* (where it was) */
        m->pend_c = m->slot_at, m->pend_to = m->slot_to;
    } else {
        if (!m->delta) { m->moving = MOVING_NO; return; }
        m->pend_delta = m->delta;
    }
    snprintf(m->pend_key, sizeof m->pend_key, "%s", x->key);
    int who[PLACE_MAX];
    m->place_n = mod_occupants(m->l, m->sel, pend_want(m, x), who, m->place_where, PLACE_MAX);
    for (int k = 0; k < m->place_n; k++) snprintf(m->place_key[k], sizeof m->place_key[k], "%s", m->l->mods[who[k]].key);
    m->place_at = 0;
    m->place_done[0] = 0;
    place_ask(m);
}

/* The next other skin to ask about (those an earlier answer took away skipped), else the move */
static void place_ask(ModMenu *m) {
    int i = mod_find(m->l, m->pend_key);
    for (; m->place_at < m->place_n && i >= 0; m->place_at++) {
        int o = mod_find(m->l, m->place_key[m->place_at]);
        const ModInfo *y = o >= 0 ? &m->l->mods[o] : NULL;
        unsigned still = y && y->enabled ? dest_colors(y) & pend_want(m, &m->l->mods[i]) : 0;
        if (!still) continue;
        m->place_where[m->place_at] = still;
        m->nplace_opts = 0;
        m->place_opts[m->nplace_opts++] = still == dest_colors(y) ? PLACE_OPT_DISABLE : PLACE_OPT_LEAVE_OUT;   /* (its only colors: the mod) */
        if (can_swap(m, i, o, still)) m->place_opts[m->nplace_opts++] = PLACE_OPT_SWAP;
        m->place_opts[m->nplace_opts++] = PLACE_OPT_ANYWAY;
        m->place_opts[m->nplace_opts++] = PLACE_OPT_CANCEL;
        m->dialog = 4, m->dialog_sel = 0;
        return;
    }
    place_finish(m);
}

static int place_event(ModMenu *m, int ev) {
    switch (ev) {
    case MENU_UP: case MENU_LEFT: if (m->dialog_sel > 0) m->dialog_sel--; return MOD_EV_NONE;
    case MENU_DOWN: case MENU_RIGHT: if (m->dialog_sel + 1 < m->nplace_opts) m->dialog_sel++; return MOD_EV_NONE;
    case MENU_BACK: break;
    case MENU_ACCEPT: break;
    default: return MOD_EV_NONE;
    }
    int opt = ev == MENU_BACK ? PLACE_OPT_CANCEL : m->place_opts[m->dialog_sel];
    int o = mod_find(m->l, m->place_key[m->place_at]), i = mod_find(m->l, m->pend_key);
    if (opt == PLACE_OPT_CANCEL || o < 0 || i < 0) {
        m->dialog = 0, m->dialog_sel = 0;
        select_key(m, m->pend_key, pos_of(m, i));
        say(m, 0, *m->place_done ? "Not moved - what was chosen for the others stays" : "Not moved");
        return MOD_EV_NONE;
    }
    char err[200] = "", name[96], colors[48];
    unsigned where = m->place_where[m->place_at];
    mod_ascii(m->l->mods[o].name, name, sizeof name);
    mask_text(where, colors, sizeof colors);
    unsigned d = (unsigned)strlen(m->place_done);
    int ok = 1;
    switch (opt) {
    case PLACE_OPT_LEAVE_OUT:
        for (int c = 0; c < MOD_COLORS && ok; c++)
            if (where & 1u << c) {
                int own = own_at(&m->l->mods[o], c);
                ok = own >= 0 && mod_set_slot_off(m->l, o, own, 1, err, sizeof err);
                o = mod_find(m->l, m->place_key[m->place_at]);
            }
        snprintf(m->place_done + d, sizeof m->place_done - d, ", %s's %s left out", name, colors);
        break;
    case PLACE_OPT_DISABLE:
        ok = mod_set_enabled(m->l, o, 0, err, sizeof err);
        snprintf(m->place_done + d, sizeof m->place_done - d, ", %s disabled", name);
        break;
    case PLACE_OPT_SWAP: {
        const ModInfo *x = &m->l->mods[i];
        int from = m->pend_color ? mod_color_to(x, m->pend_c) : __builtin_ctz(dest_colors(x));
        ok = mod_move_slot(m->l, o, own_at(&m->l->mods[o], __builtin_ctz(where)), from, err, sizeof err);
        snprintf(m->place_done + d, sizeof m->place_done - d, ", %s to its place", name);
        break;
    }
    case PLACE_OPT_ANYWAY:
        snprintf(m->place_done + d, sizeof m->place_done - d, ", over %s", name);
        break;
    }
    if (!ok) {
        m->dialog = 0, m->dialog_sel = 0;
        select_key(m, m->pend_key, pos_of(m, i));
        say(m, 1, *err ? err : "Cannot change the other mod");
        return MOD_EV_NONE;
    }
    m->place_at++;
    place_ask(m);
    return MOD_EV_NONE;
}

/* The selected mod's colors as loaded, in order: how many, into list */
static int dest_list(const ModInfo *x, int list[MOD_COLORS]) {
    int k = 0;
    for (int c = 0; c < MOD_COLORS; c++)
        if (x->colors & 1u << c) list[k++] = mod_color_to(x, c);
    for (int i = 1; i < k; i++)
        for (int j = i; j > 0 && list[j - 1] > list[j]; j--) { int t = list[j]; list[j] = list[j - 1]; list[j - 1] = t; }
    return k;
}

/* ---- the pictures' keys (gpu_menu_pics.h: "arc:<data.arc path>", "file:<path>") ---- */
/* The name a fighter's portraits and icons go by in ui/replace/chara/: Pyra's and Mythra's "eflame_first"
 * and "elight_first", the rest of a tile's (Pokemon Trainer's Pokemon, Popo and Nana) its own */
static const char *pic_name(const char *fighter) {
    if (!strcmp(fighter, "eflame")) return "eflame_first";
    if (!strcmp(fighter, "elight")) return "elight_first";
    const RosterTile *r = mod_roster(mod_roster_tile(fighter));
    return r ? r->portrait : fighter;
}

/* The mod's own ui/replace[_patch]/chara/chara_<kind>/ file for its original color orig_c: its
 * key ("file:<path>") into out, 1 if it has one */
static int mod_picture_orig(const ModMenu *m, const ModInfo *x, int kind, int orig_c, char *out, unsigned n) {
    char want[16];
    snprintf(want, sizeof want, "/chara_%d/", kind);
    for (int i = 0; i < x->npaths; i++) {
        const char *p = x->paths[i];
        char f[64];
        int c;
        if (!strstr(p, want) || !mod_path_color(p, f, sizeof f, &c) || strcmp(f, x->fighter) || c != orig_c) continue;
        snprintf(out, n, "file:%s/%s/%s", m->l->root, x->dir, x->real ? x->real[i] : p);
        return 1;
    }
    return 0;
}

/* The mod's own ui/replace[_patch]/chara/chara_<kind>/ file for the enabled color that loads at
 * destination slot dest (skipping colors turned off so a moved color never collides with an off one) */
static int mod_picture(const ModMenu *m, const ModInfo *x, int kind, int dest, char *out, unsigned n) {
    char want[16];
    snprintf(want, sizeof want, "/chara_%d/", kind);
    for (int i = 0; i < x->npaths; i++) {
        const char *p = x->paths[i];
        char f[64];
        int c;
        if (!strstr(p, want) || !mod_path_color(p, f, sizeof f, &c) || strcmp(f, x->fighter) || c >= MOD_COLORS) continue;
        if (!(x->colors & 1u << c) || mod_color_to(x, c) != dest) continue;
        snprintf(out, n, "file:%s/%s/%s", m->l->root, x->dir, x->real ? x->real[i] : p);
        return 1;
    }
    return 0;
}

/* ---- the recovery ----------------------------------------------------------------------------- */
void mod_menu_recovery(ModMenu *m, const Recovery *r, const char *dir) {
    m->rec = *r;
    snprintf(m->rec_dir, sizeof m->rec_dir, "%s", dir);
    if (r->root[0] && strcmp(r->root, m->l->root))   /* (the session loaded a profile: the question over it) */
        for (int k = 0; k < m->nprofs; k++)
            if (!strcmp(m->profs[k].root, r->root)) {
                char spec[160];
                mod_profile_spec(&m->profs[k], spec, sizeof spec);
                profiles_read(m, spec);
                to_grid(m);
                regroup(m);
                break;
            }
    m->nrec_opts = 0;
    int i = r->suspect[0] ? mod_find(m->l, r->suspect) : -1;
    if (i >= 0 && m->l->mods[i].enabled && !ro(m)) m->rec_opts[m->nrec_opts++] = REC_OPT_DISABLE;   /* (a host's profile: nothing of it changes) */
    if (r->failed && !ro(m)) m->rec_opts[m->nrec_opts++] = REC_OPT_LAST_GOOD;
    m->rec_opts[m->nrec_opts++] = REC_OPT_NO_MODS;
    m->rec_opts[m->nrec_opts++] = REC_OPT_IGNORE;
    m->dialog = 2;
    m->dialog_sel = 0;
    if (r->safe && !r->failed) m->dialog_sel = m->nrec_opts - 2;   /* (the safe mode: without mods) */
    if (i >= 0) {   /* (the grid on the suspect's tile) */
        m->tile = m->tile_of[i];
        center(m);
    }
}

static void act_last_good(ModMenu *m) {   /* the mods enabled since the last start that worked: disabled */
    static char good[256][128];
    int ngood = mod_recovery_last_good(m->rec_dir, good, 256), off = 0, bad = 0;
    char err[200], keys[MOD_MAX][128];
    int nk = 0;
    for (int i = 0; i < m->l->n; i++) {   /* (by name: each change reads the folder again) */
        int known = 0;
        for (int k = 0; k < ngood && !known; k++) known = !strcmp(good[k], m->l->mods[i].key);
        if (m->l->mods[i].enabled && !known) snprintf(keys[nk++], sizeof keys[0], "%s", m->l->mods[i].key);
    }
    for (int k = 0; k < nk; k++) {
        int i = mod_find(m->l, keys[k]);
        if (i >= 0 && mod_set_enabled(m->l, i, 0, err, sizeof err)) off++;
        else bad++;
    }
    regroup(m);
    char text[200];
    if (bad) snprintf(text, sizeof text, "%d mod%s disabled, %d could not be", off, off == 1 ? "" : "s", bad);
    else snprintf(text, sizeof text, off ? "%d mod%s added since the last start that worked disabled" : "No mod was added since the last start that worked",
                  off, off == 1 ? "" : "s");
    say(m, bad != 0, text);
}

static int recovery_choice(ModMenu *m, int ev);
static int norm_open(ModMenu *m);
static int recovery_event(ModMenu *m, int ev) {
    int r = recovery_choice(m, ev);
    if (!m->dialog && m->norm_at < m->norm_n && r != MOD_EV_NO_MODS) { regroup(m); norm_open(m); }   /* (the normalizer's questions after it) */
    return r;
}

static int recovery_choice(ModMenu *m, int ev) {
    switch (ev) {
    case MENU_UP: case MENU_LEFT: m->dialog_sel = (m->dialog_sel + m->nrec_opts - 1) % m->nrec_opts; return MOD_EV_NONE;
    case MENU_DOWN: case MENU_RIGHT: m->dialog_sel = (m->dialog_sel + 1) % m->nrec_opts; return MOD_EV_NONE;
    case MENU_BACK: m->dialog = 0; mod_recovery_chosen(); return MOD_EV_NONE;
    case MENU_ACCEPT: break;
    default: return MOD_EV_NONE;
    }
    m->dialog = 0;
    mod_recovery_chosen();
    switch (m->rec_opts[m->dialog_sel]) {
    case REC_OPT_DISABLE: {
        int i = mod_find(m->l, m->rec.suspect);
        char err[200], text[240];
        if (i >= 0 && mod_set_enabled(m->l, i, 0, err, sizeof err)) {
            snprintf(text, sizeof text, "%s disabled - the others stay", m->rec.suspect);
            regroup(m);
            say(m, 0, text);
        } else say(m, 1, i < 0 ? "That mod is not in the folder any more" : err);
        return MOD_EV_NONE;
    }
    case REC_OPT_LAST_GOOD: act_last_good(m); return MOD_EV_NONE;
    case REC_OPT_NO_MODS: say(m, 0, "This start goes without mods - they stay as they are"); return MOD_EV_NO_MODS;
    }
    return MOD_EV_NONE;
}

/* ---- the colors a mod loads (mod_set_slot_off): A on one of its accordion's rows ----------------- */
static void act_slot(ModMenu *m, int c) {
    ModInfo *x = selected(m);
    if (!x || c < 0 || c >= MOD_COLORS || !(x->all_colors & 1u << c) || refuse(m)) return;
    int off = !(x->off & 1u << c), first = off && !x->off && mod_has_shared_files(x);
    char err[200], text[240], key[128], who[64];
    if (off && !(x->colors & ~(1u << c))) { say(m, 1, "It is its only color on: disable the mod instead"); return; }
    snprintf(key, sizeof key, "%s", x->key);
    snprintf(who, sizeof who, "%s", mod_fighter_name(x->fighter));
    if (!mod_set_slot_off(m->l, m->sel, c, off, err, sizeof err)) { say(m, 1, err); return; }
    select_key(m, key, pos_of(m, m->sel));
    if (first) snprintf(text, sizeof text, "Its color %d off - its shared %s files (no color) stop loading too, in all its colors", c + 1, who);
    else snprintf(text, sizeof text, off ? "Its color %d off - at the next Play" : "Its color %d on - at the next Play", c + 1);
    say(m, 0, text);
}

/* ---- a color's name (mod-per-slot-names): R / R3 on one of its accordion's rows, or a card of one skin;
 * typed, or the on-screen keyboard ---- */

/* The on-screen keyboard (a pad has no keys): 4 rows of 10 characters, then Shift, Space, Erase and Save,
 * key k (KB_*) chosen with the D-pad, pressed with A. name_col: the column it came from (the last row's keys
 * are wider). The letters in capitals while name_shift: on at the start of each word. */
static const char KB[4][11] = {"1234567890", "qwertyuiop", "asdfghjkl'", "zxcvbnm-.&"};
enum { KB_COLS = 10, KB_SHIFT = 40, KB_SPACE, KB_ERASE, KB_SAVE, KB_KEYS };

static void name_shift_auto(ModMenu *m) {
    size_t k = strlen(m->name_text);
    m->name_shift = !k || m->name_text[k - 1] == ' ';
}

static int names_shown(const ModMenu *m, const ModInfo *x, char out[MOD_COLORS][96]);

/* The color of x that R names: its row's, or the one skin of its card; -1 none */
static int name_color(const ModMenu *m, const ModInfo *x) {
    if (!x || !x->fighter[0] || x->fighters != 1) return -1;
    if (m->sel_c >= 0) return x->all_colors & 1u << m->sel_c ? m->sel_c : -1;
    return x->all_colors && !(x->all_colors & (x->all_colors - 1)) ? __builtin_ctz(x->all_colors) : -1;
}

static void act_name(ModMenu *m) {
    ModInfo *x = selected(m);
    if (!x || refuse(m)) return;
    int c = name_color(m, x);
    if (c < 0) { say(m, 1, several(x) ? "Choose one of its colors (Right) to name it" : "Only the colors of a skin can be named"); return; }
    ModInfo own = *x;   /* (its name files' alone, the one you gave it left out) */
    memset(own.slot_name, 0, sizeof own.slot_name);
    char nm[MOD_COLORS][96];
    int d = mod_color_to(x, c);
    mod_names_of(m->l, &own, nm);
    snprintf(m->name_own, sizeof m->name_own, "%s", !(x->off & 1u << c) && d >= 0 && d < MOD_COLORS ? nm[d] : "");
    snprintf(m->name_text, sizeof m->name_text, "%s", x->slot_name[c][0] ? x->slot_name[c] : m->name_own);
    mod_utf8_whole(m->name_text);
    m->name_c = c;
    m->name_key = KB_SAVE, m->name_col = KB_COLS - 1;   /* (Enter: what is typed saved) */
    name_shift_auto(m);
    m->dialog = 7, m->dialog_sel = 1;   /* (Save shown chosen) */
}

static void name_save(ModMenu *m) {
    ModInfo *x = selected(m);
    if (!x) return;
    char err[200], text[240], key[128], shown[96];
    int c = m->name_c;
    snprintf(key, sizeof key, "%s", x->key);
    if (!mod_set_slot_name(m->l, m->sel, c, m->name_text, err, sizeof err)) { say(m, 1, err); return; }
    select_key(m, key, pos_of(m, m->sel));
    x = selected(m);
    if (x && x->slot_name[c][0]) {
        mod_ascii(x->slot_name[c], shown, sizeof shown);
        snprintf(text, sizeof text, "Its color %d named \"%s\" - at the next Play", c + 1, shown);
    } else snprintf(text, sizeof text, "Its color %d with its own name again - at the next Play", c + 1);
    say(m, 0, text);
}

static void name_put(ModMenu *m, int c) {
    size_t k = strlen(m->name_text);
    if (c < 32 || c >= 127 || k >= MOD_SLOT_NAME_MAX) return;
    m->name_text[k] = (char)c, m->name_text[k + 1] = 0;
    name_shift_auto(m);
}

static void name_erase(ModMenu *m) {   /* (a whole character) */
    size_t k = strlen(m->name_text);
    if (k) {
        k--;
        while (k && ((unsigned char)m->name_text[k] & 0xC0) == 0x80) k--;
        m->name_text[k] = 0;
    }
    name_shift_auto(m);
}

static void name_close(ModMenu *m, int save) {
    m->dialog = 0, m->dialog_sel = 0;
    if (save) name_save(m);
}

static void name_press(ModMenu *m, int k) {
    if (k >= 0 && k < KB_SHIFT) {
        int ch = KB[k / KB_COLS][k % KB_COLS];
        name_put(m, m->name_shift ? toupper(ch) : ch);
    } else if (k == KB_SHIFT) m->name_shift = !m->name_shift;
    else if (k == KB_SPACE) name_put(m, ' ');
    else if (k == KB_ERASE) name_erase(m);
    else if (k == KB_SAVE) name_close(m, 1);
}

static void name_step(ModMenu *m, int ev) {   /* the key chosen: around each row, and the rows */
    int k = m->name_key, row = k < KB_SHIFT ? k / KB_COLS : 4;
    if (ev == MENU_LEFT || ev == MENU_RIGHT) {
        int d = ev == MENU_LEFT ? -1 : 1;
        if (row < 4) k = row * KB_COLS + (k % KB_COLS + d + KB_COLS) % KB_COLS, m->name_col = k % KB_COLS;
        else k = KB_SHIFT + (k - KB_SHIFT + d + 4) % 4, m->name_col = (k - KB_SHIFT) * KB_COLS / 4 + 1;
    } else {
        row = (row + (ev == MENU_UP ? 4 : 1)) % 5;
        k = row < 4 ? row * KB_COLS + m->name_col : KB_SHIFT + m->name_col * 4 / KB_COLS;
    }
    m->name_key = k;
}

/* dialog 7: the color's name - typed, or the on-screen keyboard's keys. A presses the key chosen (Save
 * at first: Enter saves what is typed); Start saves; the west button (Del) erases, the north one a space */
static int name_event(ModMenu *m, int ev, int c) {
    switch (ev) {
    case MENU_CHAR: name_put(m, c); break;
    case MENU_ERASE: case MENU_DELETE: name_erase(m); break;
    case MENU_FOLDER: name_put(m, ' '); break;
    case MENU_LEFT: case MENU_RIGHT: case MENU_UP: case MENU_DOWN: name_step(m, ev); break;
    case MENU_ACCEPT: name_press(m, m->name_key); break;
    case MENU_START: name_close(m, 1); break;
    case MENU_BACK: name_close(m, 0); break;
    }
    return MOD_EV_NONE;
}

int mod_menu_keyboard(const ModMenu *m, char *out, unsigned n) {
    if (!n) return -1;
    out[0] = 0;
    if (m->dialog != 7) return -1;
    unsigned o = 0;
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < KB_COLS && o + 4 < n; k++) {
            out[o++] = (char)(m->name_shift ? toupper(KB[r][k]) : KB[r][k]);
            out[o++] = k + 1 < KB_COLS ? '|' : '\n';
        }
    if (o < n) snprintf(out + o, n - o, "%s|Space|Erase|Save", m->name_shift ? "abc" : "ABC");
    return m->name_key;
}

int mod_menu_click_key(ModMenu *m, int k) {
    if (m->dialog != 7 || k < 0 || k >= KB_KEYS) return MOD_EV_NONE;
    m->name_key = k;
    if (k < KB_SHIFT) m->name_col = k % KB_COLS;
    name_press(m, k);
    return MOD_EV_NONE;
}

/* ---- the normalizer's question ---------------------------------------------------------------- */
static void open_tile(ModMenu *m, int tile);

/* "own sound bank x2, region suffix" - its report's findings of kind (fixable or warning), by rule */
static void findings_list(const ModReport *r, int kind, char *out, unsigned n) {
    static const char *const RULE[] = {"", "region suffix (+us_en...)", "voice of no color", "a sound bank of its own", "sounds missing",
                                       "a damaged sound file", "files for every color", "a crowd cheer", "game databases it cannot fill",
                                       "an empty file", "a texture missing from config.json", "a param file for another game version",
                                       "a model missing .numshexb"};
    _Static_assert(sizeof RULE / sizeof RULE[0] == NR_LAST + 1, "RULE table out of sync with NR_LAST");
    int count[NR_LAST + 1] = {0};
    for (int i = 0; i < r->n; i++)
        if (r->v[i].kind == kind && r->v[i].rule > 0 && r->v[i].rule <= NR_LAST) count[r->v[i].rule]++;
    unsigned o = 0;
    out[0] = 0;
    for (int k = 1; k <= NR_LAST && o < n; k++)
        if (count[k]) o += (unsigned)snprintf(out + o, n - o, "%s%s%s", o ? ", " : "", RULE[k], count[k] > 1 ? (char[8]){' ', 'x', (char)('0' + (count[k] > 9 ? 9 : count[k])), 0} : "");
}

static int norm_left(const ModMenu *m) {   /* the questions to come after this one, still to ask */
    int k = 0;
    for (int q = m->norm_at + 1; q < m->norm_n; q++) {
        int i = mod_find(m->l, m->norm_q[q]);
        k += i >= 0 && m->norm[i] == NORM_PENDING && m->l->mods[i].enabled;
    }
    return k;
}

/* The next question of the queue (from norm_at), its mod's page under it; 0 none left */
static int norm_open(ModMenu *m) {
    if (m->norm_summary && m->norm_at < m->norm_n) {   /* many to ask about: one question for them all first */
        int fixes = 0, warns = 0;
        for (int q = m->norm_at; q < m->norm_n; q++) {
            int i = mod_find(m->l, m->norm_q[q]);
            if (i < 0 || m->norm[i] != NORM_PENDING) continue;
            if (m->norm_fix[i]) fixes++;
            else warns++;
        }
        if (fixes + warns > NORM_SUMMARY) {
            m->level = 0, m->sel = -1, m->sel_c = -1, m->on_button = 0;   /* (the grid under it: the tiles marked) */
            unsigned o = (unsigned)snprintf(m->norm_text, sizeof m->norm_text, "Check your mods\t");
            if (fixes && o < sizeof m->norm_text)
                o += (unsigned)snprintf(m->norm_text + o, sizeof m->norm_text - o,
                                        "%d mod%s load%s better with fixes (most often a voice bank of its own, so it does not take over the "
                                        "fighter's other colors). The fixed files go to cache/mods; the mods' folders are not changed. ",
                                        fixes, fixes == 1 ? "" : "s", fixes == 1 ? "s" : "");
            if (warns && o < sizeof m->norm_text)
                snprintf(m->norm_text + o, sizeof m->norm_text - o, "%d more %s warnings only. ", warns, warns == 1 ? "has" : "have");
            m->nnorm_opts = 0;
            if (fixes) m->norm_opts[m->nnorm_opts++] = NORM_OPT_SUM_FIX;
            m->norm_opts[m->nnorm_opts++] = NORM_OPT_SUM_REVIEW;
            m->norm_opts[m->nnorm_opts++] = NORM_OPT_SUM_KEEP;
            m->dialog = 3, m->dialog_sel = 0;
            return 1;
        }
        m->norm_summary = 0;   /* (few enough: one by one) */
    }
    for (; m->norm_at < m->norm_n; m->norm_at++) {
        int i = mod_find(m->l, m->norm_q[m->norm_at]);
        if (i < 0 || (!m->norm_review && (m->norm[i] != NORM_PENDING || !m->l->mods[i].enabled)) || m->norm[i] == NORM_NONE) continue;
        const ModInfo *x = &m->l->mods[i];
        open_tile(m, m->tile_of[i]);
        m->sel = i, m->sel_c = -1, m->on_button = 0;
        ModReport r;
        if (!mod_report_get(x, m->l->root, mod_content_hash(x, m->l->root), &r)) continue;
        char name[96], fix[300], warn[300], where[96] = "";
        mod_ascii(x->name, name, sizeof name);
        findings_list(&r, NF_FIXABLE, fix, sizeof fix);
        findings_list(&r, NF_WARNING, warn, sizeof warn);
        mod_report_free(&r);
        if (x->fighter[0] && x->colors) snprintf(where, sizeof where, " (%s)", mod_fighter_name(x->fighter));
        unsigned o = (unsigned)snprintf(m->norm_text, sizeof m->norm_text, "Check %s\t%s%s", m->norm_review ? "again" : "a mod", name, where);
        if (*fix && o < sizeof m->norm_text)
            o += (unsigned)snprintf(m->norm_text + o, sizeof m->norm_text - o, " loads better with fixes: %s. The fixed files go to cache/mods; its folder is not changed.", fix);
        else if (o < sizeof m->norm_text) o += (unsigned)snprintf(m->norm_text + o, sizeof m->norm_text - o, ": nothing to fix.");
        if (*warn && o < sizeof m->norm_text) o += (unsigned)snprintf(m->norm_text + o, sizeof m->norm_text - o, " Warnings: %s.", warn);
        if (m->norm[i] == NORM_FIXED && o < sizeof m->norm_text) snprintf(m->norm_text + o, sizeof m->norm_text - o, " Now: fixed.");
        else if (m->norm[i] == NORM_KEPT && o < sizeof m->norm_text) snprintf(m->norm_text + o, sizeof m->norm_text - o, " Now: left as it is.");
        m->nnorm_opts = 0;
        if (m->norm_fix[i]) m->norm_opts[m->nnorm_opts++] = NORM_OPT_FIX;
        m->norm_opts[m->nnorm_opts++] = NORM_OPT_DISABLE;
        m->norm_opts[m->nnorm_opts++] = NORM_OPT_KEEP;
        if (!m->norm_review && m->norm_fix[i] && norm_left(m) >= 3) m->norm_opts[m->nnorm_opts++] = NORM_OPT_FIX_ALL;
        m->dialog = 3;
        m->dialog_sel = m->norm_fix[i] ? 0 : 1;   /* (Fix; else Leave as is, after Disable) */
        return 1;
    }
    m->norm_n = m->norm_at = m->norm_review = 0;
    return 0;
}

int mod_menu_normalize(ModMenu *m) {
    m->norm_on = 1;
    regroup(m);
    m->norm_n = m->norm_at = m->norm_review = 0;
    for (int i = 0; i < m->l->n && m->norm_n < MOD_MAX && !ro(m); i++)   /* (a host's profile: nothing asked) */
        if (m->l->mods[i].enabled && m->norm[i] == NORM_PENDING) snprintf(m->norm_q[m->norm_n++], sizeof m->norm_q[0], "%s", m->l->mods[i].key);
    if (!m->norm_n) return 0;
    m->norm_summary = m->norm_n > NORM_SUMMARY;
    if (!m->dialog) norm_open(m);   /* (the recovery's first: this one after it) */
    return 1;
}

static int norm_decide(ModMenu *m, const char *key, int verdict) {
    int i = mod_find(m->l, key);
    char err[200];
    if (i < 0 || refuse(m)) return 0;
    if (!mod_normalize_decide(&m->l->mods[i], m->l->root, verdict, err, sizeof err)) { say(m, 1, err); return 0; }
    return 1;
}

static int norm_summary_event(ModMenu *m, int ev) {
    if (ev == MENU_UP || ev == MENU_LEFT) { m->dialog_sel = (m->dialog_sel + m->nnorm_opts - 1) % m->nnorm_opts; return MOD_EV_NONE; }
    if (ev == MENU_DOWN || ev == MENU_RIGHT) { m->dialog_sel = (m->dialog_sel + 1) % m->nnorm_opts; return MOD_EV_NONE; }
    if (ev != MENU_ACCEPT && ev != MENU_BACK) return MOD_EV_NONE;
    int opt = ev == MENU_BACK ? -1 : m->norm_opts[m->dialog_sel];
    m->dialog = 0, m->dialog_sel = 0, m->norm_summary = 0;
    if (opt == NORM_OPT_SUM_REVIEW) { norm_open(m); return MOD_EV_NONE; }
    int fixed = 0, kept = 0;
    if (opt == NORM_OPT_SUM_FIX || opt == NORM_OPT_SUM_KEEP)
        for (int q = m->norm_at; q < m->norm_n; q++) {   /* (by name: each decision reads nothing again, but keep to keys) */
            int i = mod_find(m->l, m->norm_q[q]);
            if (i < 0 || m->norm[i] != NORM_PENDING) continue;
            if (opt == NORM_OPT_SUM_FIX && m->norm_fix[i]) fixed += norm_decide(m, m->norm_q[q], VERDICT_FIX);
            else kept += norm_decide(m, m->norm_q[q], VERDICT_KEEP);
        }
    char text[200];
    if (opt < 0) snprintf(text, sizeof text, "Mods loaded as they are this time - asked again next time");
    else if (fixed && kept) snprintf(text, sizeof text, "%d mods fixed, %d left as they are - their folders are as they were", fixed, kept);
    else if (fixed) snprintf(text, sizeof text, "%d mods fixed - their folders are as they were", fixed);
    else snprintf(text, sizeof text, "%d mods left as they are", kept);
    say(m, 0, text);
    m->norm_n = m->norm_at = m->norm_review = 0;
    regroup(m);
    return MOD_EV_NONE;
}

static int norm_event(ModMenu *m, int ev) {
    if (m->norm_summary) return norm_summary_event(m, ev);
    switch (ev) {
    case MENU_UP: case MENU_LEFT: m->dialog_sel = (m->dialog_sel + m->nnorm_opts - 1) % m->nnorm_opts; return MOD_EV_NONE;
    case MENU_DOWN: case MENU_RIGHT: m->dialog_sel = (m->dialog_sel + 1) % m->nnorm_opts; return MOD_EV_NONE;
    case MENU_BACK: break;   /* (as it is this once: nothing kept, asked again next time) */
    case MENU_ACCEPT: {
        char key[128], name[96], text[240];
        snprintf(key, sizeof key, "%s", m->norm_q[m->norm_at]);
        int i = mod_find(m->l, key);
        mod_ascii(i >= 0 ? m->l->mods[i].name : key, name, sizeof name);
        switch (m->norm_opts[m->dialog_sel]) {
        case NORM_OPT_FIX:
            if (norm_decide(m, key, VERDICT_FIX)) { snprintf(text, sizeof text, "%s fixed - its folder is as it was", name); say(m, 0, text); }
            break;
        case NORM_OPT_KEEP:
            if (norm_decide(m, key, VERDICT_KEEP)) { snprintf(text, sizeof text, "%s left as it is", name); say(m, 0, text); }
            break;
        case NORM_OPT_DISABLE: {
            char err[200];
            if (i >= 0 && mod_set_enabled(m->l, i, 0, err, sizeof err)) { snprintf(text, sizeof text, "%s disabled", name); say(m, 0, text); }
            else say(m, 1, i < 0 ? "That mod is not in the folder any more" : err);
            break;
        }
        case NORM_OPT_FIX_ALL: {
            int done = 0;
            for (int q = m->norm_at; q < m->norm_n; q++) {
                int k = mod_find(m->l, m->norm_q[q]);
                if (k >= 0 && m->norm[k] == NORM_PENDING && m->norm_fix[k]) done += norm_decide(m, m->norm_q[q], VERDICT_FIX);
            }
            snprintf(text, sizeof text, "%d mods fixed - their folders are as they were", done);
            say(m, 0, text);
            m->norm_at = m->norm_n;
            break;
        }
        }
        break;
    }
    default: return MOD_EV_NONE;
    }
    m->dialog = 0, m->dialog_sel = 0;
    char key[128] = "";
    if (m->norm_at < m->norm_n) snprintf(key, sizeof key, "%s", m->norm_q[m->norm_at]);
    regroup(m);
    m->norm_at++;
    if (m->norm_review) m->norm_at = m->norm_n;
    if (!norm_open(m)) {   /* (the last one: its page stays, it selected) */
        int i = mod_find(m->l, key);
        if (i >= 0) { open_tile(m, m->tile_of[i]); m->sel = i; m->sel_c = -1; m->on_button = 0; }
    }
    return MOD_EV_NONE;
}

static void norm_review(ModMenu *m, const ModInfo *x) {   /* the selected mod's question again */
    int i = (int)(x - m->l->mods);
    if (m->norm[i] == NORM_HOST) { say(m, 0, "Its host's corrections are used: nothing to choose"); return; }
    if (refuse(m)) return;
    if (!m->norm_on || m->norm[i] == NORM_NONE) { say(m, 0, m->norm_on ? "Its check found nothing to fix or say" : "No check here"); return; }
    snprintf(m->norm_q[0], sizeof m->norm_q[0], "%s", x->key);
    m->norm_n = 1, m->norm_at = 0, m->norm_review = 1;
    norm_open(m);
}

/* ---- the grid ------------------------------------------------------------------------------ */
static void open_tile(ModMenu *m, int tile) {   /* its page, its first mod selected */
    m->tile = tile;
    m->level = 1;
    m->on_bar = 0;
    m->moving = 0, m->delta = 0, m->slot_at = -1;
    m->sel_c = -1, m->open = -1, m->open_key[0] = 0;   /* (every accordion closed) */
    regroup(m);
    m->sel = m->npage ? m->page[0] : -1;
    m->on_button = !m->npage;
}

static void step(ModMenu *m, int tile) {   /* the D-pad's: the cursor shown, on its centre */
    m->tile = tile;
    m->on_button = 0, m->on_bar = 0;
    m->cursor_shown = 1;
    center(m);
}

static int grid_event(ModMenu *m, int ev) {
    int t = m->tile, cols = m->cols;
    if (m->on_bar) return bar_event(m, ev);
    switch (ev) {
    case MENU_LEFT: if (!m->on_button) step(m, t > 0 ? t - 1 : t); break;
    case MENU_RIGHT: if (!m->on_button) step(m, t + 1 < ROSTER_TILES ? t + 1 : t); break;
    case MENU_UP:
        if (m->on_button) step(m, t);   /* (back to the grid, where it was) */
        else if (t >= cols) step(m, t - cols);
        else if (m->nprofs) m->on_bar = 1;   /* (its first row: the profile bar) */
        else step(m, t);
        break;
    case MENU_DOWN:
        if (m->on_button) break;
        if (t + cols < ROSTER_TILES) step(m, t + cols);
        else if (t / cols < grid_rows(m) - 1) step(m, ROSTER_TILES - 1);   /* (nothing under it: the last tile) */
        else m->on_button = 1;   /* (the last row: the button) */
        break;
    case MENU_ACCEPT:
        if (m->on_button) return MOD_EV_OPEN_FOLDER;
        open_tile(m, t);
        break;
    case MENU_FOLDER: return MOD_EV_OPEN_FOLDER;
    case MENU_BACK: return MOD_EV_BACK;
    }
    return MOD_EV_NONE;
}

int mod_menu_grid(const ModMenu *m) { return !on_page(m); }

void mod_menu_stick(int x, int y, int deadzone, float *ax, float *ay) {
    double max = 32767.0, r = sqrt((double)x * x + (double)y * y);
    double dz = (deadzone < CURSOR_MIN_DEADZONE ? CURSOR_MIN_DEADZONE : deadzone) / 100.0 * max;
    *ax = *ay = 0;
    if (r <= dz) return;
    double scale = (r - dz) / (max - dz) / r;   /* (as hle_pad.c's stick: the rest of the travel stretched to all of it) */
    if (r * scale > 1) scale = 1 / r;
    *ax = (float)(x * scale), *ay = (float)(y * scale);
}

void mod_menu_cursor(ModMenu *m, float ax, float ay, float dt) {
    if (on_page(m) || m->dialog || dt <= 0) return;
    float mag = sqrtf(ax * ax + ay * ay);
    if (mag <= 0) return;
    if (m->on_button) {   /* (up: back to the grid; the rest, nothing) */
        if (ay < -0.5f) step(m, m->tile);
        return;
    }
    if (m->on_bar) {   /* (down: back to the grid) */
        if (ay > 0.5f) step(m, m->tile);
        return;
    }
    if (!m->cursor_shown) { center(m); m->cursor_shown = 1; }   /* (after the mouse: from the tile selected) */
    if (mag > 1) ax /= mag, ay /= mag, mag = 1;
    float v = mag * mag * CURSOR_VEL;   /* (the curve: t squared) */
    float fx = m->cur_x - floorf(m->cur_x) - 0.5f, fy = m->cur_y - floorf(m->cur_y) - 0.5f;
    if (fx * fx + fy * fy < CURSOR_BRAKE_R * CURSOR_BRAKE_R) v *= CURSOR_BRAKE;
    m->cur_x += ax / mag * v * dt;
    m->cur_y += ay / mag * v * dt;
    /* inside the grid: its rectangle, less the last row's empty end (the row above instead) */
    int rows = grid_rows(m), last = ROSTER_TILES - (rows - 1) * m->cols;
    const float in = 0.001f;
    if (m->cur_x < 0) m->cur_x = 0;
    if (m->cur_x > m->cols - in) m->cur_x = m->cols - in;
    if (m->cur_y < 0) m->cur_y = 0;
    if (m->cur_y > rows - in) m->cur_y = rows - in;
    if ((int)m->cur_y == rows - 1 && m->cur_x >= last) {
        if (rows > 1) m->cur_y = rows - 1 - in;
        else m->cur_x = last - in;
    }
    m->tile = (int)m->cur_y * m->cols + (int)m->cur_x;
}

void mod_menu_hover(ModMenu *m, int tile) {
    if (on_page(m) || m->dialog || tile < 0 || tile >= ROSTER_TILES) return;
    m->tile = tile;
    m->on_button = 0, m->on_bar = 0;
    m->cursor_shown = 0;
}

int mod_menu_click_tile(ModMenu *m, int tile) {
    if (on_page(m) || m->dialog || tile < 0 || tile >= ROSTER_TILES) return MOD_EV_NONE;
    m->cursor_shown = 0, m->on_bar = 0;
    open_tile(m, tile);
    return MOD_EV_NONE;
}

void mod_menu_set_cols(ModMenu *m, int cols) {
    if (cols < 1 || cols == m->cols) return;
    m->cols = cols;
    center(m);   /* (the tile kept, where it is now) */
}

int mod_menu_event(ModMenu *m, int ev, int c) {
    if (m->dialog == 2) return recovery_event(m, ev);
    if (m->dialog == 3) return norm_event(m, ev);
    if (m->dialog == 4) return place_event(m, ev);
    if (m->dialog == 5) return rename_event(m, ev, c);
    if (m->dialog == 6) return prof_dialog_event(m, ev);
    if (m->dialog == 7) return name_event(m, ev, c);
    if (m->dialog) {
        switch (ev) {
        case MENU_LEFT: case MENU_RIGHT: case MENU_UP: case MENU_DOWN: m->dialog_sel = !m->dialog_sel; break;
        case MENU_ACCEPT: m->dialog = 0; if (m->dialog_sel) { if (!on_page(m) && m->on_bar) act_prof_delete(m); else act_delete(m); } break;
        case MENU_BACK: case MENU_DELETE: m->dialog = 0; break;   /* (nothing deleted) */
        }
        return MOD_EV_NONE;
    }
    if (m->moving == MOVING_COLOR) {   /* (one of its colors alone: from its row, back to it) */
        switch (ev) {
        case MENU_LEFT: case MENU_RIGHT: {   /* (the next color it can go to: one of another body is passed over) */
            int step = ev == MENU_LEFT ? -1 : 1;
            for (int t = m->slot_to + step; t >= 0 && t < MOD_COLORS; t += step)
                if (mod_can_move_slot(m->l, m->sel, m->slot_at, t)) { m->slot_to = t; break; }
            break;
        }
        case MENU_ACCEPT: place(m); break;
        case MENU_BACK: case MENU_MOVE: end_color(m, m->slot_at); break;   /* (that color where it was) */
        case MENU_CHAR: if (c == 'm' || c == 'M') end_color(m, m->slot_at); break;
        }
        return MOD_EV_NONE;
    }
    if (m->moving) {   /* (all its colors: up/down and X do nothing) */
        switch (ev) {
        case MENU_LEFT: case MENU_RIGHT: {   /* (the next color they can go to: one of another body is passed over) */
            int step = ev == MENU_LEFT ? -1 : 1;
            for (int d = m->delta + step; d > -MOD_COLORS && d < MOD_COLORS; d += step)
                if (mod_can_move(m->l, m->sel, d)) { m->delta = d; break; }
            break;
        }
        case MENU_ACCEPT: place(m); break;
        case MENU_BACK: case MENU_MOVE: m->moving = MOVING_NO; m->delta = 0; break;
        case MENU_CHAR: if (c == 'm' || c == 'M') { m->moving = MOVING_NO; m->delta = 0; } break;
        }
        return MOD_EV_NONE;
    }
    if (ev == MENU_CHAR) ev = c == 'f' || c == 'F' ? MENU_FOLDER : c == 'm' || c == 'M' ? MENU_MOVE : c == 's' || c == 'S' ? MENU_SHARE :
                              c == 'n' || c == 'N' ? MENU_REVIEW : c == 'r' || c == 'R' ? MENU_NAME : -1;
    if (!on_page(m)) return grid_event(m, ev);
    ModInfo *x = selected(m);
    switch (ev) {
    case MENU_RIGHT: if (x) acc_open(m); break;          /* (a pack's colors shown, another's hidden) */
    case MENU_LEFT: if (x && m->open == m->sel) acc_close(m); break;
    case MENU_UP: case MENU_DOWN: {   /* (the cards and the open pack's rows, around through the button) */
        int item[PAGE_ROWS], col[PAGE_ROWS], k = page_rows(m, item, col), step = ev == MENU_UP ? -1 : 1, at = -1;
        for (int j = 0; j < k && !m->on_button; j++)
            if (item[j] >= 0 && item[j] == m->sel && col[j] == m->sel_c) at = j;
        int j = m->on_button || at < 0 ? (step > 0 ? 0 : k - 1) : at + step;
        while (j >= 0 && j < k && item[j] < 0) j += step;
        if (j < 0 || j >= k) m->on_button = 1;
        else m->on_button = 0, m->sel = item[j], m->sel_c = col[j];
        break;
    }
    case MENU_ACCEPT:
        if (m->on_button) return MOD_EV_OPEN_FOLDER;
        if (m->sel_c >= 0) act_slot(m, m->sel_c);   /* (its color's row: that color on or off) */
        else act_toggle(m);
        break;
    case MENU_DELETE:
        if (x && !refuse(m)) { m->dialog = 1; m->dialog_sel = 0; }
        break;
    case MENU_FOLDER: return MOD_EV_OPEN_FOLDER;
    case MENU_SHARE: act_share(m); break;
    case MENU_REVIEW: if (x) norm_review(m, x); break;
    case MENU_NAME: act_name(m); break;
    case MENU_MOVE:
        if (!x || refuse(m)) break;
        if (unmovable(x)) { say(m, 1, unmovable(x)); break; }
        m->delta = 0;
        m->note[0] = 0;
        if (m->sel_c >= 0) {   /* (its color's row: that one alone) */
            if (x->off & 1u << m->sel_c) {
                char text[120];
                snprintf(text, sizeof text, "Its color %d is off: turn it on first to move it", m->sel_c + 1);
                say(m, 1, text);
                break;
            }
            m->moving = MOVING_COLOR;
            m->slot_at = m->sel_c;
            m->slot_to = mod_color_to(x, m->sel_c);
            break;
        }
        m->moving = MOVING_MOD;
        m->slot_at = -1;
        break;
    case MENU_BACK:
        m->level = 0;   /* (the grid, the cursor on the tile it came from) */
        m->on_button = 0;
        m->sel = -1;
        acc_close(m);
        m->cursor_shown = 1;
        center(m);
        break;
    }
    return MOD_EV_NONE;
}

/* The page's card or color row at row (past the colors' row): its item, -1 none (the note), and in *c its
 * color (-1 the card) */
static int card_item(const ModMenu *m, int row, int *c) {
    int item[PAGE_ROWS], col[PAGE_ROWS], k = page_rows(m, item, col);
    row -= colors_rows(m);
    *c = row >= 0 && row < k ? col[row] : -1;
    return row >= 0 && row < k ? item[row] : -1;
}

int mod_menu_click_row(ModMenu *m, int row, int on_tag) {
    if (m->dialog) return MOD_EV_NONE;
    if (row == mod_menu_button_row(m)) {
        m->moving = 0, m->slot_at = -1;
        m->on_button = 1, m->on_bar = 0;
        return MOD_EV_OPEN_FOLDER;
    }
    if (!on_page(m)) {   /* (the grid's tiles: mod_menu_click_tile; the bar's arrows and buttons: mod_menu_click_bar) */
        if (row < bar_rows(m)) m->on_bar = 1, m->on_button = 0;
        return MOD_EV_NONE;
    }
    int c, item = card_item(m, row, &c);
    if (item < 0) return MOD_EV_NONE;
    if (m->moving && (item != m->sel || c != m->sel_c)) m->moving = 0, m->delta = 0, m->slot_at = -1;   /* (another row: the move left) */
    int again = !m->on_button && m->sel == item && m->sel_c == c;
    m->on_button = 0;
    m->sel = item, m->sel_c = c;
    if (!again || m->moving) return MOD_EV_NONE;
    if (on_tag) { if (c >= 0) act_slot(m, c); else act_toggle(m); }   /* (its tag: on or off) */
    else if (c < 0 && several(&m->l->mods[item])) { if (m->open == item) acc_close(m); else acc_open(m); }   /* (a pack's card again) */
    return MOD_EV_NONE;
}

int mod_menu_click_action(ModMenu *m, int k) {
    if (m->dialog || !on_page(m) || k < 0) return MOD_EV_NONE;
    int ev = -1;
    if (m->moving) ev = k == 0 ? MENU_ACCEPT : k == 1 ? MENU_BACK : -1;          /* place it here, cancel */
    else if (!selected(m)) ev = k == 0 ? MENU_FOLDER : -1;                         /* Open the mods folder */
    else if (m->sel_c >= 0) ev = k == 0 ? MENU_ACCEPT : k == 1 ? MENU_MOVE : k == 2 ? MENU_DELETE : k == 3 ? MENU_NAME : -1;   /* a color's row: On/Off, Move this color, Delete, Name */
    else {   /* (detail's order: Enable/Disable, Move, Share, Delete, Name (a skin of one color), Check) */
        int acts[6] = {MENU_ACCEPT, MENU_MOVE, MENU_SHARE, MENU_DELETE}, na = 4;
        if (name_color(m, selected(m)) >= 0) acts[na++] = MENU_NAME;
        acts[na++] = MENU_REVIEW;
        ev = k < na ? acts[k] : -1;
    }
    if (ev < 0) return MOD_EV_NONE;
    if (ev == MENU_ACCEPT && !m->moving) m->on_button = 0;
    return mod_menu_event(m, ev, 0);
}

int mod_menu_click_color(ModMenu *m, int c) {
    ModInfo *x = selected(m);
    if (m->dialog || !x || c < 0 || c >= MOD_COLORS || refuse(m)) return MOD_EV_NONE;
    int list[MOD_COLORS];
    if (!dest_list(x, list)) return MOD_EV_NONE;
    if (!m->moving && m->sel_c >= 0) {   /* (a color's row selected: that color alone) */
        mod_menu_event(m, MENU_MOVE, 0);
        if (m->moving != MOVING_COLOR) return MOD_EV_NONE;
    }
    if (m->moving == MOVING_COLOR) {
        if (mod_can_move_slot(m->l, m->sel, m->slot_at, c)) m->slot_to = c;
        return MOD_EV_NONE;
    }
    int want = c - list[0];   /* (all its colors together, the first one to c) */
    if (!m->moving) {
        if (unmovable(x)) { say(m, 1, unmovable(x)); return MOD_EV_NONE; }
        m->moving = MOVING_MOD, m->delta = 0, m->note[0] = 0, m->slot_at = -1;
    }
    if (mod_can_move(m->l, m->sel, want)) m->delta = want;
    return MOD_EV_NONE;
}

int mod_menu_click_dialog(ModMenu *m, int which) {
    if (!m->dialog) return MOD_EV_NONE;
    if (m->dialog == 7) { name_close(m, which == 1); return MOD_EV_NONE; }   /* (Cancel, Save: A is the keyboard's) */
    m->dialog_sel = which;
    return mod_menu_event(m, MENU_ACCEPT, 0);
}

int mod_menu_accordion(const ModMenu *m) {
    const ModInfo *x = on_page(m) && !m->on_button && !m->moving && !m->dialog && m->sel >= 0 && m->sel < m->l->n ? &m->l->mods[m->sel] : NULL;
    return !x || !several(x) ? 0 : m->open == m->sel ? 2 : 1;
}

/* ---- the rows ------------------------------------------------------------------------------- */
int mod_menu_rows(const ModMenu *m) {
    if (!on_page(m)) return bar_rows(m) + 2;   /* (the bar, the grid, the button) */
    int item[PAGE_ROWS], col[PAGE_ROWS];
    return colors_rows(m) + page_rows(m, item, col) + 2;
}
int mod_menu_button_row(const ModMenu *m) { return mod_menu_rows(m) - 1; }
static int detail_row(const ModMenu *m) { return on_page(m) ? mod_menu_rows(m) - 2 : -1; }
int mod_menu_selected_row(const ModMenu *m) {
    if (m->on_button) return mod_menu_button_row(m);
    if (!on_page(m)) return m->on_bar && bar_rows(m) ? 0 : bar_rows(m);
    int item[PAGE_ROWS], col[PAGE_ROWS], k = page_rows(m, item, col);
    for (int j = 0; j < k; j++)
        if (item[j] >= 0 && item[j] == m->sel && col[j] == m->sel_c) return colors_rows(m) + j;
    for (int j = 0; j < k; j++)
        if (item[j] >= 0 && item[j] == m->sel) return colors_rows(m) + j;   /* (its row gone: its card) */
    return mod_menu_button_row(m);
}

static void ago(long long last, long long now, char *out, size_t n) {
    long long d = now - last;
    if (d < 3600) snprintf(out, n, "last joined just now");
    else if (d < 86400) snprintf(out, n, "last joined %lld hour%s ago", d / 3600, d / 3600 == 1 ? "" : "s");
    else snprintf(out, n, "last joined %lld day%s ago", d / 86400, d / 86400 == 1 ? "" : "s");
}

static void size_text(uint64_t b, char *out, size_t n) {
    if (b >= 1 << 20) snprintf(out, n, "%llu MB", (unsigned long long)((b + (1 << 19)) >> 20));
    else snprintf(out, n, "%llu KB", (unsigned long long)((b + 1023) >> 10));
}

void mod_profile_summary(const ModProfile *p, char *out, unsigned n) {
    out[0] = 0;
    if (p->kind == PROF_NONE) { snprintf(out, n, "Nothing announced or loaded"); return; }
    if (!p->summed) return;
    char size[32];
    size_text(p->total, size, sizeof size);
    unsigned o = (unsigned)snprintf(out, n, "%d mod%s, %s", p->mods, p->mods == 1 ? "" : "s", size);
    if (p->gameplay && o < n) snprintf(out + o, n - o, ", %d affect%s gameplay", p->gameplay, p->gameplay == 1 ? "s" : "");
}

void mod_profile_warning(const ModProfile *p, long long now, char *out, unsigned n) {
    out[0] = 0;
    if (p->kind != PROF_HOST || !p->last || now - p->last < (long long)HOST_WARN_DAYS * 86400) return;
    long long days = (now - p->last) / 86400;
    unsigned o = (unsigned)snprintf(out, n, "%lld days since you joined", days);
    if (p->summed && p->own && o < n) {
        char size[32];
        size_text(p->own, size, sizeof size);
        snprintf(out + o, n - o, " - deleting frees %s", size);
    }
}

/* The profile bar ('\26'), fields with '\t' between them: its kind (O My mods, C a custom one, H a host's),
 * L read only (else ' '), H the rooms you host use it (else ' '), 1 selected (else 0); its name; what it is;
 * "k/n" (its place in the list); the line under it (mod_profile_summary, a host's last join and use); the
 * warning (mod_profile_warning, "" none); its buttons with '|' between them (mod_menu_click_bar's order) */
static void bar_row(const ModMenu *m, char *v, unsigned n) {
    const ModProfile *p = shown_prof(m);
    char name[96], sub[300], warn[160], spec[160], buttons[80] = "";
    static const char *const ACT[] = {"New", "Duplicate", "Rename", "Delete"};
    mod_ascii(p->name, name, sizeof name);
    mod_profile_summary(p, sub, sizeof sub);
    long long now = (long long)time(NULL);
    if (p->kind == PROF_HOST) {
        char when[64];
        unsigned o = (unsigned)strlen(sub);
        ago(p->last, now, when, sizeof when);
        if (o < sizeof sub) o += (unsigned)snprintf(sub + o, sizeof sub - o, "%s%s", o ? " - " : "", when);
        if (m->in_use == p->host_id && o < sizeof sub)
            snprintf(sub + o, sizeof sub - o, " - in use this start (%s)", m->in_use_mode == ROOM_OVERLAY ? "overlay" : "mirror");
    }
    mod_profile_warning(p, now, warn, sizeof warn);
    mod_profile_spec(p, spec, sizeof spec);
    int acts[5], k = prof_acts(p, acts);
    for (int i = 0; i < k; i++) snprintf(buttons + strlen(buttons), sizeof buttons - strlen(buttons), "%s%s", i ? "|" : "", ACT[acts[i]]);
    const char *what = p->kind == PROF_OWN ? "Your mods folder" : p->kind == PROF_CUSTOM ? "Your profile" : "Host's mods - read only";
    snprintf(v, n, "\26%c%c%c%d\t%s\t%s\t%d/%d\t%s\t%s\t%s", p->kind == PROF_OWN ? 'O' : p->kind == PROF_CUSTOM ? 'C' : 'H',
             mod_profile_read_only(p) ? 'L' : ' ', !strcmp(spec, m->host_profile) ? 'H' : ' ', m->on_bar, name, what, m->prof + 1, m->nprofs,
             sub, warn, buttons);
}

/* Where color c of mod x shows: as loaded, the selected one's move under way taken into account (all its
 * colors by delta; or one of them to slot_to, another of its own there swapped) */
static int view_to(const ModMenu *m, const ModInfo *x, int c) {
    int to = mod_color_to(x, c);
    if (!m->moving || m->sel < 0 || m->sel >= m->l->n || x != &m->l->mods[m->sel]) return to;
    if (m->moving == MOVING_MOD) return to + m->delta;
    if (c == m->slot_at) return m->slot_to;
    return to == m->slot_to ? mod_color_to(x, m->slot_at) : to;
}

/* ---- the colors row's transitions (D9) ---- */
static float ease_out(float t) { t = t < 0 ? 0 : t > 1 ? 1 : t; float u = 1 - t; return 1 - u * u * u; }

static const ModInfo *anim_mod(const ModMenu *m) {
    return on_page(m) && !m->on_button && m->sel >= 0 && m->sel < m->l->n ? &m->l->mods[m->sel] : NULL;
}

int mod_menu_tick(ModMenu *m, float dt) {
    const ModInfo *x = anim_mod(m);
    int to[MOD_COLORS];
    for (int c = 0; c < MOD_COLORS; c++) {
        to[c] = x && x->colors & 1u << c ? view_to(m, x, c) : -1;
        if (to[c] >= MOD_COLORS) to[c] = -1;
    }
    if (m->sel != m->anim_sel) {   /* (another mod: its boxes where they are, nothing lifted) */
        for (int c = 0; c < MOD_COLORS; c++) m->anim_x[c] = m->anim_from[c] = (float)to[c], m->anim_to[c] = to[c];
        m->anim_t = ANIM_SLIDE, m->anim_lift = 0, m->anim_flash = 0, m->anim_sel = m->sel;
    } else if (memcmp(to, m->anim_to, sizeof to)) {   /* (a new place: from where each one is seen now) */
        for (int c = 0; c < MOD_COLORS; c++) {
            m->anim_from[c] = m->anim_to[c] < 0 || to[c] < 0 ? (float)to[c] : m->anim_x[c];
            m->anim_to[c] = to[c];
        }
        m->anim_t = 0;
    }
    m->anim_t = m->anim_t + dt < ANIM_SLIDE ? m->anim_t + dt : ANIM_SLIDE;
    float k = ease_out(m->anim_t / ANIM_SLIDE);
    for (int c = 0; c < MOD_COLORS; c++)
        m->anim_x[c] = to[c] < 0 ? -1 : m->anim_from[c] + ((float)to[c] - m->anim_from[c]) * k;
    if (m->moving == MOVING_COLOR) m->anim_lift_c = m->slot_at;
    float lift = m->moving == MOVING_COLOR ? 1 : 0, step = dt / ANIM_LIFT;
    m->anim_lift = m->anim_lift < lift ? fminf(lift, m->anim_lift + step) : fmaxf(lift, m->anim_lift - step);
    m->anim_flash = m->anim_flash > dt ? m->anim_flash - dt : 0;
    return m->anim_t < ANIM_SLIDE || (m->anim_lift > 0 && m->anim_lift < 1) || m->anim_flash > 0;
}

/* "color 4", "colors 1, 2 and 5" (as shown: view_to) */
static void colors_text(const ModMenu *m, const ModInfo *x, char *out, unsigned n) {
    int list[MOD_COLORS], k = 0;
    for (int c = 0; c < MOD_COLORS; c++)
        if (x->colors & 1u << c) list[k++] = view_to(m, x, c);
    for (int i = 1; i < k; i++)   /* (in order) */
        for (int j = i; j > 0 && list[j - 1] > list[j]; j--) { int t = list[j]; list[j] = list[j - 1]; list[j - 1] = t; }
    if (!k) { snprintf(out, n, "no colors"); return; }
    if (k == MOD_COLORS) { snprintf(out, n, "all colors"); return; }
    unsigned o = (unsigned)snprintf(out, n, "color%s ", k > 1 ? "s" : "");
    for (int i = 0; i < k && o < n; i++)
        o += (unsigned)snprintf(out + o, n - o, "%s%d", i == 0 ? "" : i == k - 1 ? " and " : ", ", list[i] + 1);
}

static int moved(const ModInfo *x) {
    for (int c = 0; c < MOD_COLORS; c++)
        if (x->colors & 1u << c && mod_color_to(x, c) != c) return 1;
    return 0;
}

static void what_text(const ModInfo *x, char *out, unsigned n) {
    static const char *const KIND[] = {"model", "portraits", "voice", "effects", "other files"};
    unsigned o = 0;
    out[0] = 0;
    for (int k = 0; k < 5 && o < n; k++)
        if (x->kinds & 1u << k) o += (unsigned)snprintf(out + o, n - o, "%s%s", o ? ", " : "", KIND[k]);
}

static void card(const ModMenu *m, int i, char *v, unsigned n) {
    const ModInfo *x = &m->l->mods[i];
    char name[96], sub[200], colors[64];
    mod_ascii(x->name, name, sizeof name);
    int warn = x->conflicts || x->high_colors || x->has_stream || x->gameplay || m->norm[i] == NORM_PENDING;   /* (conflicts: not the overlap's) */
    if (x->fighter[0] && x->colors) {
        colors_text(m, x, colors, sizeof colors);
        snprintf(sub, sizeof sub, "%s%s - %s", mod_fighter_name(x->fighter), x->fighters > 1 ? " and others" : "", colors);
    } else if (x->description[0]) mod_ascii(x->description, sub, sizeof sub);
    else snprintf(sub, sizeof sub, "%d file%s", x->files, x->files == 1 ? "" : "s");
    char initials[4] = "?";
    if (x->fighter[0]) {
        const char *f = mod_fighter_name(x->fighter);
        initials[0] = f[0] >= 'a' && f[0] <= 'z' ? (char)(f[0] - 32) : f[0];
        initials[1] = 0;
    }
    /* its icon: the mod's own stock icon of its first color as loaded, else the game's */
    char icon[600] = "";
    if (x->fighter[0] && x->colors) {
        int first = __builtin_ctz(x->colors), dest = view_to(m, x, first);
        if (dest >= 0 && dest < MOD_COLORS && !mod_picture_orig(m, x, 2, first, icon, sizeof icon))
            snprintf(icon, sizeof icon, "arc:ui/replace/chara/chara_2/chara_2_%s_%02d.bntx", pic_name(x->fighter), dest);
    }
    /* '\17', then: enabled (E/D), a warning (!), a skin over another (o), being moved (>), its accordion
     * (+ closed, - open, ' ' none), the fighter's initial; '\t', the name, '\t', the line under it, '\t',
     * the tag, '\t', its icon's key (none: the initial), '\t', its colors in the accordion (0 none) */
    int acc = several(x);
    snprintf(v, n, "\17%c%c%c%c%c%s\t%s\t%s\t%s\t%s\t%d", x->enabled ? 'E' : 'D', warn ? '!' : ' ', x->overlap ? 'o' : ' ',
             m->moving == MOVING_MOD && i == m->sel ? '>' : ' ', !acc ? ' ' : m->open == i ? '-' : '+', initials, name, sub,
             x->enabled ? "Enabled" : "Disabled", icon, acc ? __builtin_popcount(x->all_colors) : 0);
}

/* What its colors get from each other (mod_color_plan): per color, how many; the reference; the kinds of
 * files of its colors with no skin ("championbelt, rope", "boss") into deps */
static int plan_counts(const ModMenu *m, const ModInfo *x, int got[MOD_COLORS], int *shared, int *ref, char *deps, unsigned dn) {
    ModColorFile *v;
    int n = mod_color_plan(m->l, x, &v, ref);
    memset(got, 0, sizeof(int) * MOD_COLORS);
    *shared = 0;
    if (deps) deps[0] = 0;
    unsigned o = 0;
    for (int i = 0; i < n; i++) {
        got[v[i].color]++;
        int again = 0;   /* (its reference's files, each once) */
        for (int j = 0; j < i && !again; j++) again = !v[j].dep && v[j].src == v[i].src;
        *shared += !v[i].dep && !again;
        if (!v[i].dep || !deps) continue;
        const char *p = x->paths[v[i].src], *part = "other files";
        char buf[48];
        size_t fl = strlen(x->fighter);
        if (!strncmp(p, "boss/", 5)) part = "boss";
        else if (!strncmp(p, "fighter/", 8) && !strncmp(p + 8, x->fighter, fl) && !strncmp(p + 8 + fl, "/model/", 7)) {
            const char *a = p + 15 + fl, *e = strchr(a, '/');
            snprintf(buf, sizeof buf, "%.*s", e ? (int)(e - a) : 0, a);
            part = buf;
        }
        if (!strstr(deps, part) && o + strlen(part) + 3 < dn) o += (unsigned)snprintf(deps + o, dn - o, "%s%s", o ? ", " : "", part);
    }
    mod_color_plan_free(v, n);
    return n;
}

/* A row of a pack's accordion, its own color c: '\25', then on or off (E/D), a skin over another there
 * (o), being moved (>); '\t' "Color N" (its own color), '\t' the line beside it ("in slot M" moved: where it
 * loads, or would while moved; "left out" off; how many files it gets), '\t' the tag (On/Off), '\t' its
 * icon's key */
static void color_row(const ModMenu *m, int i, int c, char *v, unsigned n) {
    const ModInfo *x = &m->l->mods[i];
    int off = !!(x->off & 1u << c), at = off ? c : view_to(m, x, c);
    if (at < 0 || at >= MOD_COLORS) at = row_color(x, c);
    int over = !off && x->enabled && skin_at(m->l, i, at) >= 0;
    char sub[160] = "", icon[600] = "";
    int got[MOD_COLORS], shared, ref;
    plan_counts(m, x, got, &shared, &ref, NULL, 0);
    if (off) snprintf(sub, sizeof sub, "left out");
    else if (at != c) snprintf(sub, sizeof sub, "in slot %d%s", at + 1, got[c] ? " - " : "");   /* (moved: where it loads) */
    if (!off && got[c]) snprintf(sub + strlen(sub), sizeof sub - strlen(sub), "gets %d file%s", got[c], got[c] == 1 ? "" : "s");
    if (x->slot_name[c][0]) {   /* (the name you gave it, first) */
        char nm[80], rest[160];
        mod_ascii(x->slot_name[c], nm, sizeof nm);
        snprintf(rest, sizeof rest, "%s", sub);
        snprintf(sub, sizeof sub, "\"%s\"%s%s", nm, rest[0] ? " - " : "", rest);
    }
    if (!mod_picture_orig(m, x, 2, c, icon, sizeof icon))
        snprintf(icon, sizeof icon, "arc:ui/replace/chara/chara_2/chara_2_%s_%02d.bntx", pic_name(x->fighter), at);
    snprintf(v, n, "\25%c%c%c\tColor %d\t%s\t%s\t%s", off ? 'D' : 'E', over ? 'o' : ' ', m->moving == MOVING_COLOR && i == m->sel && c == m->slot_at ? '>' : ' ',
             c + 1, sub, off ? "Off" : "On", icon);
}

/* The preview (mod-preview): the game's portrait of the color shown and the mod's (its chara_3 of that
 * color, else its preview.png) - "<game's key>|<the mod's key, none: the game's again>|<a note under
 * the mod's side>|<the caption>"; nothing for a mod of no fighter's colors */
static void preview_field(const ModMenu *m, const ModInfo *x, char *out, unsigned n) {
    out[0] = 0;
    if (!x->fighter[0] || x->fighters != 1) return;
    int orig = -1, dest = -1, list[MOD_COLORS];
    if (m->moving == MOVING_COLOR) orig = m->slot_at, dest = m->slot_to;   /* (the color moved alone) */
    else if (m->sel_c >= 0 && x->all_colors & 1u << m->sel_c) orig = m->sel_c, dest = row_color(x, m->sel_c);   /* (its row's) */
    else if (dest_list(x, list)) dest = list[0] + (m->moving == MOVING_MOD ? m->delta : 0);   /* (its card: its first color) */
    if (dest < 0 || dest >= MOD_COLORS) return;
    char mine[600] = "", caption[96];
    int has = orig >= 0 ? mod_picture_orig(m, x, 3, orig, mine, sizeof mine) : mod_picture(m, x, 3, list[0], mine, sizeof mine);
    if (!has && x->preview[0]) snprintf(mine, sizeof mine, "file:%s/%s/%s", m->l->root, x->dir, x->preview), has = 1;   /* (its preview.png instead) */
    snprintf(caption, sizeof caption, "%s - color %d", mod_fighter_name(x->fighter), dest + 1);
    snprintf(out, n, "arc:ui/replace/chara/chara_3/chara_3_%s_%02d.bntx|%s|%s|%s", pic_name(x->fighter), dest, mine, has ? "" : "No portrait", caption);
}

/* The names mod x's colors get (mod_names_of: its name files read), kept while it stays the same - the detail
 * is made again every frame */
static int names_shown(const ModMenu *m, const ModInfo *x, char out[MOD_COLORS][96]) {
    static char key[1200];
    static char got[MOD_COLORS][96];
    static int k;
    char now[1200];
    int o = snprintf(now, sizeof now, "%s|%s|%d|%x|%x|%x|", m->l->root, x->key, x->enabled, x->colors, x->all_colors, x->off);
    for (int c = 0; c < MOD_COLORS && o > 0 && o < (int)sizeof now; c++) o += snprintf(now + o, sizeof now - (size_t)o, "%d,%s|", x->to[c], x->slot_name[c]);
    if (strcmp(now, key)) {
        k = mod_names_of(m->l, x, got);
        snprintf(key, sizeof key, "%s", now);
    }
    memcpy(out, got, sizeof got);
    return k;
}

/* The detail: '\22', then fields with '\t' between them - the name; E or D; the description; author
 * and version; what it changes; visual or not; notes ('|' between them, '!' first a warning); the
 * preview (preview_field); the actions' hints */
static void detail(const ModMenu *m, const char *const keys[8], char *v, unsigned n) {
    const ModInfo *x = m->sel >= 0 && m->sel < m->l->n ? &m->l->mods[m->sel] : NULL;
    if (!x) {
        char none[80] = "No mods yet";
        if (m->tile != ROSTER_OTHER) snprintf(none, sizeof none, "No %s mods yet", mod_roster_name(m->tile));
        snprintf(v, n, "\22%s\tD\t%s\t\t\t\t\t\t%s=Open the mods folder", m->l->off ? "Mods are off" : none,
                 m->l->off ? "SSBU_MODS=0: the mods folder is not read." :
                             "Put each mod in a folder of its own inside the mods folder, as for ARCropolis "
                             "(fighter/..., ui/...). A folder whose name starts with a dot is disabled.",
                 keys[3]);
        return;
    }
    char name[96], desc[256], meta[200], what[96], change[240], notes[1400], acts[200], colors[64];
    mod_ascii(x->name, name, sizeof name);
    mod_ascii(x->description, desc, sizeof desc);
    char a[96], ver[32];
    mod_ascii(x->authors, a, sizeof a);
    mod_ascii(x->version, ver, sizeof ver);
    snprintf(meta, sizeof meta, "%s%s%s%s%s", *a ? "Author: " : "", a, *a && *ver ? "     " : "", *ver ? "Version: " : "", ver);
    what_text(x, what, sizeof what);
    if (x->fighter[0] && x->colors) {
        colors_text(m, x, colors, sizeof colors);
        snprintf(change, sizeof change, "%s%s - %s - %s", mod_fighter_name(x->fighter), x->fighters > 1 ? " and others" : "", colors, what);
    } else snprintf(change, sizeof change, "%s (%d file%s)", *what ? what : "nothing", x->files, x->files == 1 ? "" : "s");
    unsigned o = 0;
    notes[0] = 0;
#define NOTE(...) do { if (o < sizeof notes) o += (unsigned)snprintf(notes + o, sizeof notes - o, "%s", o ? "|" : ""); \
                       if (o < sizeof notes) o += (unsigned)snprintf(notes + o, sizeof notes - o, __VA_ARGS__); } while (0)
    char other[96];
    if (x->conflicts) {
        mod_ascii(x->conflict_with, other, sizeof other);
        NOTE("!%d file%s also in %s: the first in alphabetical order is used", x->conflicts, x->conflicts == 1 ? "" : "s", other);
    }
    if (x->overlap) {   /* (a skin over another: which one the game shows, the first in order) */
        char where[48], shown[96];
        mask_text(x->overlap, where, sizeof where);
        where[0] = 'C';
        int w = skin_at(m->l, m->sel, __builtin_ctz(x->overlap));
        mod_ascii(x->overlap_with, other, sizeof other);
        mod_ascii(w >= 0 && w < m->sel ? m->l->mods[w].name : x->name, shown, sizeof shown);
        NOTE("o%s shared with %s: the game shows %s", where, other, shown);
    }
    if (x->fighters == 1 && x->fighter[0]) {   /* (each of its colors whole: mod-self-contained-colors) */
        int got[MOD_COLORS], shared, ref;
        char deps[120], dc[48];
        if (plan_counts(m, x, got, &shared, &ref, deps, sizeof deps)) {
            if (shared) NOTE("-Each color loads whole: %d file%s of its color %d go with its other colors", shared, shared == 1 ? "" : "s", ref + 1);
            if (*deps) {
                mask_text(x->dep_colors, dc, sizeof dc);
                NOTE("-Its %s (%s) go with each of its colors", deps, dc);
            }
        }
    }
    if (x->fighter[0]) {   /* (the name each of its colors gets: mod-per-slot-names) */
        char nm[MOD_COLORS][96], shown[96];
        if (names_shown(m, x, nm))
            for (int c = 0; c < MOD_COLORS; c++)
                if (nm[c][0]) {
                    int yours = 0;   /* (the name you gave the color that loads there) */
                    for (int o = 0; o < MOD_COLORS; o++) yours |= x->slot_name[o][0] && (x->colors & 1u << o) && mod_color_to(x, o) == c;
                    mod_ascii(nm[c], shown, sizeof shown);
                    NOTE("-Named \"%s\" in color %d%s", shown, c + 1, yours ? " (your name)" : "");
                }
    }
    if (x->high_colors) NOTE("!New colors (c08 and up) are not supported yet: those files are left out");
    if (x->has_stream) NOTE("!Music (stream:) is not supported yet");
    if (x->has_config) NOTE("-It has a config.json: its extra files may not load yet");
    if (moved(x) && !m->moving) {
        char was[64];
        int from = __builtin_ctz(x->colors);
        snprintf(was, sizeof was, "%d", from + 1);
        NOTE("-Its own color %s, moved here%s", was, x->from_name ? " by its folder's name" : "");
    }
    if (x->no_share) NOTE(x->gameplay ? "-Not shared: who joins your room is told its name, not given its files"
                                      : "-Not shared: who joins your room does not get it");
    if (x->fighter[0] && x->fighters == 1 && mod_fighter_varied(x->fighter))
        NOTE("-%s's colors are different characters: moved, its voice or effects may not match", mod_fighter_name(x->fighter));
    if ((m->moving == MOVING_MOD && m->delta) || (m->moving == MOVING_COLOR && m->slot_to != mod_color_to(x, m->slot_at))) {
        unsigned want = 0;   /* (the other skins where it goes: placing it asks about each) */
        if (m->moving == MOVING_COLOR) want = 1u << m->slot_to;
        else for (int c = 0; c < MOD_COLORS; c++) if (x->colors & 1u << c) { int t = view_to(m, x, c); if (t >= 0 && t < MOD_COLORS) want |= 1u << t; }
        int who[PLACE_MAX];
        unsigned where[PLACE_MAX];
        int k = mod_occupants(m->l, m->sel, want, who, where, PLACE_MAX);
        for (int j = 0; j < k && j < 2; j++) {
            char cs[48];
            mask_text(where[j], cs, sizeof cs);
            mod_ascii(m->l->mods[who[j]].name, other, sizeof other);
            NOTE("o%s loads in %s: placing it here asks what to do with it", other, cs);
        }
    }
    if (!m->moving && several(x) && m->open != m->sel)
        NOTE("-%d colors: right shows them, each one on its own row (on, off, moved alone)", __builtin_popcount(x->all_colors));
    if (x->off) {
        int k = 0;
        for (int c = 0; c < MOD_COLORS; c++) k += !!(x->off & 1u << c);
        NOTE("-%d of its colors left out: their files, and its files for every color, do not load", k);
    }
    int ns = m->norm[m->sel];
    if (ns != NORM_NONE) {   /* its check (the normalizer): what was chosen, then each finding */
        int fx = m->norm_fix[m->sel], wn = m->norm_warn[m->sel];
        if (ns == NORM_PENDING) NOTE("!Check: %d fix%s, %d warning%s - not chosen yet (%s)", fx, fx == 1 ? "" : "es", wn, wn == 1 ? "" : "s", keys[6]);
        else if (ns == NORM_FIXED) NOTE("-Check: fixed (%d fix%s; the fixed files in cache/mods)", fx, fx == 1 ? "" : "es");
        else if (ns == NORM_HOST) NOTE("-Check: played with its host's corrections");
        else NOTE("-Check: left as it is (%d fix%s not used)", fx, fx == 1 ? "" : "es");
        ModReport r;
        if (mod_report_get(x, m->l->root, mod_content_hash(x, m->l->root), &r)) {
            int shown = 0;
            for (int k = 0; k < r.n && shown < 4; k++) {
                if (r.v[k].kind == NF_APPLIED) continue;
                char t[200];
                mod_ascii(r.v[k].text, t, sizeof t);
                NOTE("%c%s", r.v[k].kind == NF_WARNING ? '!' : '-', t);
                shown++;
            }
            mod_report_free(&r);
        }
    }
#undef NOTE
    if (m->moving == MOVING_COLOR)   /* (one of its colors alone) */
        snprintf(acts, sizeof acts, "%s=place color %d here\t%s=cancel", keys[0], m->slot_at + 1, keys[4]);
    else if (m->moving) snprintf(acts, sizeof acts, "%s=place it here\t%s=cancel", keys[0], keys[4]);
    else if (m->sel_c >= 0)   /* (its color's row: that color; deleting is the mod's) */
        snprintf(acts, sizeof acts, "%s=Turn color %d %s\t%s=Move this color\t%s=Delete\t%s=Name this color", keys[0], m->sel_c + 1,
                 x->off & 1u << m->sel_c ? "on" : "off", keys[2], keys[1], keys[7]);
    else {
        char name_it[48] = "";
        if (name_color(m, x) >= 0) snprintf(name_it, sizeof name_it, "\t%s=Name it", keys[7]);
        snprintf(acts, sizeof acts, "%s=%s\t%s=Move\t%s=%s\t%s=Delete%s%s%s%s", keys[0], x->enabled ? "Disable" : "Enable", keys[2], keys[5],
                 x->no_share ? "Share" : "Don't share", keys[1], name_it, ns != NORM_NONE ? "\t" : "", ns != NORM_NONE ? keys[6] : "",
                 ns != NORM_NONE ? "=Check" : "");
    }
    if (ro(m) && !m->moving) snprintf(acts, sizeof acts, "%s", RO_NOTE);   /* (a host's profile: no actions) */
    char preview[1400];
    preview_field(m, x, preview, sizeof preview);
    snprintf(v, n, "\22%s\t%c\t%s\t%s\t%s\t%s\t%s\t%s\t%s", name, x->enabled ? 'E' : 'D', desc, meta, change,
             x->gameplay ? "!It changes more than looks: it can desync online play" : "Visual only", notes, preview, acts);
}

/* The grid ('\23'), fields with '\t' between them: the tile selected; 1 if the button is; the
 * cursor's x and y (in tiles); 1 if it is shown; the label - the tile's name, its mods, its mark's
 * reason ('x' or '!' first); then a field per tile: its state (A enabled mods, D only disabled ones,
 * N none), its mark ('x', '!' or ' '), how many enabled, ',', its portrait's name (chara_7_<it>_00:
 * none for Other), ',', its name */
static void grid_row(const ModMenu *m, char *v, unsigned n) {
    const RosterSum *s = &m->sum[m->tile];
    char sub[96], why[130] = "";
    int all = s->on + s->off;
    if (m->l->off) snprintf(sub, sizeof sub, "Mods are off (SSBU_MODS=0)");
    else if (!all) snprintf(sub, sizeof sub, "No mods");
    else snprintf(sub, sizeof sub, "%d mod%s, %d enabled", all, all == 1 ? "" : "s", s->on);
    if (s->mark) snprintf(why, sizeof why, "%c%s", s->mark, s->why);
    unsigned o = (unsigned)snprintf(v, n, "\23%d\t%d\t%.3f\t%.3f\t%d\t%s\t%s\t%s", m->tile, m->on_button || m->on_bar, m->cur_x, m->cur_y, m->cursor_shown,
                                    mod_roster_name(m->tile), sub, why);
    for (int t = 0; t < ROSTER_TILES && o < n; t++) {
        const RosterSum *k = &m->sum[t];
        char name[40];
        mod_ascii(mod_roster_name(t), name, sizeof name);
        const RosterTile *r = mod_roster(t);
        o += (unsigned)snprintf(v + o, n - o, "\t%c%c%d,%s,%s", k->on ? 'A' : k->off ? 'D' : 'N', k->mark ? k->mark : ' ', k->on, r ? r->portrait : "", name);
    }
}

/* The fighter the page's colors are of: the selected mod's (one of the tile's), else the tile's */
static const char *page_fighter(const ModMenu *m) {
    const ModInfo *x = m->sel >= 0 && m->sel < m->l->n ? &m->l->mods[m->sel] : NULL;
    if (x && x->fighters == 1 && x->fighter[0] && mod_roster_tile(x->fighter) == m->tile) return x->fighter;
    const RosterTile *r = mod_roster(m->tile);
    return r ? r->names[0] : "";
}

/* A mod's name as short as it still says which, for under a color's box: what is in () and [] left out, and
 * the words every mod of the page has - "over", the fighter's name, its slots (c01, c00-c07), versions (v4,
 * 1.0.2); the whole name when nothing else is left. "Floragato over Ness" -> "Floragato" */
static int name_noise(const char *w, const char *fighter) {
    size_t n = strlen(w);
    if (!strcasecmp(w, "over") || !strcasecmp(w, "on") || !strcasecmp(w, "slot") || !strcasecmp(w, "slots")) return 1;
    if (!strcasecmp(w, fighter)) return 1;
    char fw[64];   /* (a word of a longer fighter's name, "Bowser" of "Bowser Jr.": at least 4 letters) */
    snprintf(fw, sizeof fw, "%s", fighter);
    for (char *t = strtok(fw, " "); t; t = strtok(NULL, " ")) if (strlen(t) >= 4 && !strcasecmp(w, t)) return 1;
    if ((w[0] == 'c' || w[0] == 'C') && n >= 3 && isdigit((unsigned char)w[1]) && isdigit((unsigned char)w[2])) {   /* c01, c00-c07 */
        const char *p = w + 3;
        if (*p == '-' || *p == ',') p++;
        if (*p == 'c' || *p == 'C') p++;
        while (isdigit((unsigned char)*p)) p++;
        if (!*p) return 1;
    }
    const char *p = w + ((w[0] == 'v' || w[0] == 'V') && isdigit((unsigned char)w[1]));
    if (p == w && !isdigit((unsigned char)*p)) return 0;
    int dots = 0;   /* v4, 1.0.2 (a plain number stays: "Mother 3") */
    for (; *p; p++) if (*p == '.') dots++; else if (!isdigit((unsigned char)*p)) return 0;
    return p > w && (w[0] == 'v' || w[0] == 'V' || dots);
}

static void short_name(const char *name, const char *fighter, char *out, unsigned n) {
    char a[128], b[128], f[64];
    mod_ascii(name, a, sizeof a);
    mod_ascii(fighter, f, sizeof f);
    unsigned o = 0;
    int depth = 0;
    for (const char *p = a; *p; p++) {
        if (*p == '(' || *p == '[') depth++;
        else if ((*p == ')' || *p == ']') && depth) depth--;
        else if (!depth && o + 1 < sizeof b) b[o++] = *p;
    }
    b[o] = 0;
    unsigned w = 0;
    out[0] = 0;
    char *save = NULL;
    for (char *t = strtok_r(b, " _-~", &save); t; t = strtok_r(NULL, " _-~", &save))
        if (!name_noise(t, f) && w + strlen(t) + 2 < n) w += (unsigned)snprintf(out + w, n - w, "%s%s", w ? " " : "", t);
    if (!w) snprintf(out, n, "%s", a);
}

/* The page's colors ('\24'): the fighter's name '|' eight letters - M the selected mod's, o another
 * enabled mod's, s two or more others', W the selected one's and another's, . none - '|' 1 while
 * moving '|' the name its icons go by (chara_2_<it>_0X) '|' then eight: each color's icon brought by a
 * mod there ("file:<path>"), or nothing (the game's); then who is in each color ("|^...", below); then, while
 * it moves, the transitions' field (below) */
static void colors_row(const ModMenu *m, char *v, unsigned n) {
    const char *f = page_fighter(m);
    const ModInfo *x = !m->on_button && m->sel >= 0 && m->sel < m->l->n ? &m->l->mods[m->sel] : NULL;
    unsigned mine = 0;
    int others[MOD_COLORS] = {0};
    if (x && x->fighters == 1 && !strcmp(x->fighter, f))
        for (int c = 0; c < MOD_COLORS; c++)
            if (x->colors & 1u << c) {
                int to = view_to(m, x, c);
                if (to >= 0 && to < MOD_COLORS) mine |= 1u << to;
            }
    for (int k = 0; k < m->l->n; k++) {
        const ModInfo *y = &m->l->mods[k];
        if (y == x || !y->enabled || y->fighters != 1 || strcmp(y->fighter, f)) continue;
        for (int c = 0; c < MOD_COLORS; c++)
            if (y->colors & 1u << c) { int to = mod_color_to(y, c); if (to >= 0 && to < MOD_COLORS) others[to]++; }
    }
    char row[MOD_COLORS + 1];
    for (int c = 0; c < MOD_COLORS; c++)
        row[c] = mine & 1u << c ? (others[c] ? 'W' : 'M') : others[c] > 1 ? 's' : others[c] ? 'o' : '.';
    row[MOD_COLORS] = 0;
    int cursor = -1;   /* (a pack's color: its row's, or the one moved alone, where it is) */
    if (x && x->fighters == 1 && !strcmp(x->fighter, f)) {
        for (int c = 0; c < MOD_COLORS; c++)   /* (its colors left out: x where they are, if nothing of its is there) */
            if (x->off & 1u << c && row[c] != 'M' && row[c] != 'W') row[c] = 'x';
        int at = m->moving == MOVING_COLOR ? m->slot_at : m->moving ? -1 : m->sel_c;
        if (at >= 0 && x->all_colors & 1u << at) {
            cursor = x->off & 1u << at ? at : view_to(m, x, at);
            if (cursor < 0 || cursor >= MOD_COLORS) cursor = -1;
        }
    }
    unsigned o = (unsigned)snprintf(v, n, "\24%s|%s|%d", mod_fighter_name(f), row, m->moving);
    if (cursor >= 0) o += (unsigned)snprintf(v + o, n - o, ":%d", cursor);
    o += (unsigned)snprintf(v + o, n - o, "|%s", pic_name(f));
    for (int c = 0; c < MOD_COLORS && o < n; c++) {   /* each color's icon: an enabled mod's own there (the selected one's first) */
        char key[600] = "";
        /* (only a mod that loads there: one of its colors off, or moved away, leaves its icon to the next) */
        if (x && x->fighters == 1 && !strcmp(x->fighter, f) && !m->moving && dest_colors(x) & 1u << c) mod_picture(m, x, 2, c, key, sizeof key);
        for (int k = 0; k < m->l->n && !key[0]; k++) {
            const ModInfo *y = &m->l->mods[k];
            if (y->enabled && y->fighters == 1 && !strcmp(y->fighter, f) && (y != x || !m->moving) && dest_colors(y) & 1u << c)
                mod_picture(m, y, 2, c, key, sizeof key);
        }
        o += (unsigned)snprintf(v + o, n - o, "|%s", key);
    }
    /* who is in each color: "|^" then, for each, the (short) names of the mods that load there in list order (the
     * one the game shows first), '\37' between them ('\35' before the selected one's), '\36' between colors */
    if (o < n) o += (unsigned)snprintf(v + o, n - o, "|^");
    for (int c = 0; c < MOD_COLORS && o < n; c++) {
        if (c) o += (unsigned)snprintf(v + o, n - o, "\36");
        int said = 0;
        for (int k = 0; k < m->l->n && o < n; k++) {
            const ModInfo *y = &m->l->mods[k];
            int there = y == x ? (mine & 1u << c) != 0
                               : y->enabled && y->fighters == 1 && !strcmp(y->fighter, f) && dest_colors(y) & 1u << c;
            if (!there) continue;
            char nm[40];
            short_name(y->name[0] ? y->name : y->key, mod_fighter_name(f), nm, sizeof nm);
            for (char *p = nm; *p; p++) if (*p == '|') *p = '/';
            o += (unsigned)snprintf(v + o, n - o, "%s%s%s", said++ ? "\37" : "", y == x ? "\35" : "", nm);
        }
    }
    if (o >= n) o = n - 1;   /* (cut short: what follows is left out, never written past the end) */
    /* the transitions (D9), while there is one: "|~<ghosts>" (the colors it loads now that none of its boxes
     * shows while it is moved: a mask, 2 hex digits), then a box of the selected mod's each, " <target>,<x as
     * drawn>,<lift>,<dim>,<flash>" (0-1) */
    if (x && x->fighters == 1 && !strcmp(x->fighter, f) && m->anim_sel == m->sel) {
        unsigned ghost = 0;
        if (m->moving)
            for (int c = 0; c < MOD_COLORS; c++)
                if (x->colors & 1u << c) { int p = mod_color_to(x, c); if (p >= 0 && p < MOD_COLORS && !(mine & 1u << p)) ghost |= 1u << p; }
        if (ghost || m->anim_lift > 0 || m->anim_flash > 0 || m->anim_t < ANIM_SLIDE) {
            o += (unsigned)snprintf(v + o, n - o, "|~%02x", ghost);
            for (int c = 0; c < MOD_COLORS && o < n; c++) {
                if (m->anim_to[c] < 0) continue;
                float lift = c == m->anim_lift_c ? m->anim_lift : 0, dim = c == m->anim_lift_c ? 0 : m->anim_lift;
                float flash = m->anim_flash_mask & 1u << c ? m->anim_flash / ANIM_FLASH : 0;
                o += (unsigned)snprintf(v + o, n - o, " %d,%.2f,%.2f,%.2f,%.2f", m->anim_to[c], m->anim_x[c], lift, dim, flash);
            }
        }
    }
}

void mod_menu_row(const ModMenu *m, int row, const char *const keys[8], char *label, unsigned ln, char *value, unsigned vn) {
    label[0] = value[0] = 0;
    if (row == mod_menu_button_row(m)) { snprintf(label, ln, "Open Mods Folder"); return; }
    if (!on_page(m)) {
        if (row < bar_rows(m)) bar_row(m, value, vn);
        else if (row == bar_rows(m)) grid_row(m, value, vn);
        return;
    }
    if (row == detail_row(m)) { detail(m, keys, value, vn); return; }
    if (row < colors_rows(m)) { colors_row(m, value, vn); return; }
    int c, item = card_item(m, row, &c);
    if (item >= 0 && c >= 0) { color_row(m, item, c, value, vn); return; }
    if (item >= 0) { card(m, item, value, vn); return; }
    if (row != colors_rows(m)) return;
    if (m->l->off) snprintf(value, vn, "\3Mods are off (SSBU_MODS=0)");
    else if (m->tile == ROSTER_OTHER) snprintf(value, vn, "\5No mods of several fighters, stages, music or menus yet");
    else snprintf(value, vn, "\5No %s mods yet - Open Mods Folder, then copy them there", mod_roster_name(m->tile));
}

/* "Link color 6" for the suspect's last file read, "" when it names no fighter's color */
static void suspect_where(const Recovery *r, char *out, unsigned n) {
    char f[64];
    int c;
    out[0] = 0;
    if (r->suspect_path[0] && mod_path_color(r->suspect_path, f, sizeof f, &c)) snprintf(out, n, "%s color %d", mod_fighter_name(f), c + 1);
}

static void recovery_text(const ModMenu *m, char *out, unsigned n) {
    const Recovery *r = &m->rec;
    static const char *const TITLE[] = {"Safe mode", "The game did not start", "The game crashed", "The game stopped", "The game froze",
                                        "The game stayed loading"};
    char name[64], where[64], text[700], buttons[300];
    mod_ascii(r->suspect, name, sizeof name);
    if (strlen(name) > 28) strcpy(name + 25, "...");
    suspect_where(r, where, sizeof where);
    unsigned o = 0;
    if (!r->failed) o = (unsigned)snprintf(text, sizeof text, "Starting without mods this time is chosen. Your mods stay as they are.");
    else {
        o = (unsigned)snprintf(text, sizeof text, "%s%s with mods. ", r->failed == REC_UNCLEAN ? (r->was_running ? "Last time the game closed unexpectedly" : "Last time the game did not finish starting")
                                                                  : r->failed == REC_FROZEN ? "Last time the game froze"
                                                                  : r->failed == REC_STUCK ? "Last time the game stayed on its loading screen" : "Last time the game crashed",
                                 r->was_running && r->failed != REC_UNCLEAN ? " while playing" : "");
        if (r->suspect[0] && !r->suspect_new) o += (unsigned)snprintf(text + o, sizeof text - o, "It was loading %s%s%s%s: the likely cause.", name, where[0] ? " (" : "", where, where[0] ? ")" : "");
        else if (r->suspect_new && r->nnews == 1) o += (unsigned)snprintf(text + o, sizeof text - o, "No mod file was being loaded; %s is new since the last start that worked.", name);
        else if (r->suspect_new) o += (unsigned)snprintf(text + o, sizeof text - o, "No mod file was being loaded; %d mods are new since the last start that worked.", r->nnews);
        else o += (unsigned)snprintf(text + o, sizeof text - o, "No mod file was being loaded and no mod is new: probably not the mods.");
        if (r->no_mods && o < sizeof text)
            snprintf(text + o, sizeof text - o, " It failed twice in a row with these mods: unless you choose, this start goes without them.");
    }
    unsigned b = 0;
    buttons[0] = 0;
    for (int k = 0; k < m->nrec_opts && b < sizeof buttons; k++) {
        const char *sep = k ? "|" : "";
        switch (m->rec_opts[k]) {
        case REC_OPT_DISABLE: b += (unsigned)snprintf(buttons + b, sizeof buttons - b, "%sDisable %s", sep, name); break;
        case REC_OPT_LAST_GOOD: b += (unsigned)snprintf(buttons + b, sizeof buttons - b, "%sBack to the mods that last worked", sep); break;
        case REC_OPT_NO_MODS: b += (unsigned)snprintf(buttons + b, sizeof buttons - b, "%sStart without mods this time", sep); break;
        default: b += (unsigned)snprintf(buttons + b, sizeof buttons - b, "%sIgnore", sep); break;
        }
    }
    snprintf(out, n, "%s	%s	%s", TITLE[r->failed], text, buttons);
}

/* The placement's question: '\1' first in its title (the overlap's icon, not the warning's) */
static void place_text(const ModMenu *m, char *out, unsigned n) {
    int i = mod_find(m->l, m->pend_key), o = m->place_at < m->place_n ? mod_find(m->l, m->place_key[m->place_at]) : -1;
    if (i < 0 || o < 0) { snprintf(out, n, "\1Place it\t\tCancel"); return; }
    const ModInfo *x = &m->l->mods[i], *y = &m->l->mods[o];
    char me[64], it[64], colors[48], text[600], buttons[300];
    unsigned where = m->place_where[m->place_at];
    mod_ascii(x->name, me, sizeof me);
    mod_ascii(y->name, it, sizeof it);
    if (strlen(me) > 28) strcpy(me + 25, "...");
    if (strlen(it) > 28) strcpy(it + 25, "...");
    mask_text(where, colors, sizeof colors);
    unsigned t = (unsigned)snprintf(text, sizeof text, "%s already loads in %s, where you are placing %s.", it, colors, me);
    unsigned b = 0;
    for (int k = 0; k < m->nplace_opts && b < sizeof buttons; k++) {
        const char *sep = k ? "|" : "";
        switch (m->place_opts[k]) {
        case PLACE_OPT_LEAVE_OUT:
            b += (unsigned)snprintf(buttons + b, sizeof buttons - b, "%sLeave out %s's %s", sep, it, colors);
            if (mod_has_shared_files(y) && t < sizeof text)
                t += (unsigned)snprintf(text + t, sizeof text - t, " Leaving a color out also stops %s's shared %s files (no color) from loading, in all its colors.",
                                        it, mod_fighter_name(y->fighter));
            break;
        case PLACE_OPT_DISABLE:
            b += (unsigned)snprintf(buttons + b, sizeof buttons - b, "%sDisable %s", sep, it);
            if (t < sizeof text) t += (unsigned)snprintf(text + t, sizeof text - t, " It is its only color: leaving it out is disabling it.");
            break;
        case PLACE_OPT_SWAP: {
            int from = m->pend_color ? mod_color_to(x, m->pend_c) : __builtin_ctz(dest_colors(x));
            b += (unsigned)snprintf(buttons + b, sizeof buttons - b, "%sSwap: %s to color %d", sep, it, from + 1);
            break;
        }
        case PLACE_OPT_ANYWAY: b += (unsigned)snprintf(buttons + b, sizeof buttons - b, "%sPlace anyway (both there)", sep); break;
        default: b += (unsigned)snprintf(buttons + b, sizeof buttons - b, "%sCancel", sep); break;
        }
    }
    colors[0] = 'C';
    snprintf(out, n, "\1%s is taken\t%s\t%s", colors, text, buttons);
}

void mod_menu_dialog_text(const ModMenu *m, char *out, unsigned n) {
    char name[96];
    if (m->dialog == 2) { recovery_text(m, out, n); return; }
    if (m->dialog == 3) {
        static const char *const OPT[] = {"Fix", "Disable", "Leave as is", "Fix all", "Fix all", "Review one by one", "Leave all as is"};
        unsigned o = (unsigned)snprintf(out, n, "%s\t", m->norm_text);
        for (int k = 0; k < m->nnorm_opts && o < n; k++) {
            if (m->norm_opts[k] == NORM_OPT_FIX_ALL) o += (unsigned)snprintf(out + o, n - o, "%sFix all %d left", k ? "|" : "", norm_left(m) + 1);
            else o += (unsigned)snprintf(out + o, n - o, "%s%s", k ? "|" : "", OPT[m->norm_opts[k]]);
        }
        return;
    }
    if (m->dialog == 4) { place_text(m, out, n); return; }
    const ModProfile *p = shown_prof(m);
    if (p) mod_ascii(p->name, name, sizeof name);
    if (m->dialog == 5) { snprintf(out, n, "Rename profile\tName: %s_\tCancel|Rename", m->prof_text); return; }
    if (m->dialog == 7) {
        char typed[MOD_SLOT_NAME_MAX * 2 + 1], own[96];
        mod_ascii(m->name_text, typed, sizeof typed);
        mod_ascii(m->name_own, own, sizeof own);
        const ModInfo *x = m->sel >= 0 && m->sel < m->l->n ? &m->l->mods[m->sel] : NULL;
        char who[160] = "";
        if (x) mod_ascii(x->name, who, sizeof who);
        if (own[0]) snprintf(out, n, "Name of color %d\tName: %s_\n\nEmpty: \"%s\", the name %s gives it.\tCancel|Save", m->name_c + 1, typed, own, who);
        else snprintf(out, n, "Name of color %d\tName: %s_\n\nEmpty: the game's name.\tCancel|Save", m->name_c + 1, typed);
        return;
    }
    if (m->dialog == 6 && p) {
        static const char *const ACT[] = {"New", "Duplicate", "Rename", "Delete", "Cancel"};
        const char *what = p->kind == PROF_OWN ? "New or Duplicate make a profile, a copy of My mods, to change without touching it."
                         : p->kind == PROF_CUSTOM ? "Your profile: its mods are changed here, My mods stay as they are."
                         : "The mods kept from this host's room, as the host plays them: read only. Duplicate it to change it.";
        unsigned o = (unsigned)snprintf(out, n, "%s\t%s\t", name, what);
        for (int k = 0; k < m->nprof_acts && o < n; k++) o += (unsigned)snprintf(out + o, n - o, "%s%s", k ? "|" : "", ACT[m->prof_acts[k]]);
        return;
    }
    if (!on_page(m) && m->on_bar && p) {
        char spec[160];
        mod_profile_spec(p, spec, sizeof spec);
        const char *hosted = !strcmp(spec, m->host_profile) ? " The rooms you host use it: they use My mods after." : "";
        if (p->kind == PROF_HOST)
            snprintf(out, n, "Delete %s's profile\tDelete the mods kept from %s's room? They are downloaded again if you join it and agree.%s\tCancel|Delete",
                     name, name, hosted);
        else snprintf(out, n, "Delete profile\tDelete the profile \"%s\" and its files? My mods and your other profiles stay as they are.%s\tCancel|Delete",
                      name, hosted);
        return;
    }
    mod_ascii(m->sel >= 0 && m->sel < m->l->n ? m->l->mods[m->sel].name : "", name, sizeof name);
    snprintf(out, n, "Delete mod\tDelete \"%s\" and all its files? This cannot be undone.\tCancel|Delete", name);
}
