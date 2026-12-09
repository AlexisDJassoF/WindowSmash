/* Mods profiles: see mod_profile.h. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define _CRT_SECURE_NO_WARNINGS
#include "mod_profile.h"
#include "mod_cache.h"
#include "mod_fetch.h"
#include "mod_normalize.h"
#include "mod_scan.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#ifndef _WIN32
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>

const char *mod_profiles_dir(const char *mods_root, char *out, size_t n) {
    char data[1024];
    snprintf(out, n, "%s/" PROFILES_DIR, mod_data_root(mods_root, data, sizeof data));
    return out;
}

static int is_dir(const char *p) {
    struct stat st;
    return !stat(p, &st) && S_ISDIR(st.st_mode);
}

static int by_name(const void *a, const void *b) { return strcasecmp(((const ModProfile *)a)->name, ((const ModProfile *)b)->name); }

int mod_profiles(const char *mods_root, ModProfile *out, int most) {
    int n = 0;
    if (most <= 0) return 0;
    memset(&out[n], 0, sizeof out[n]);
    out[n].kind = PROF_OWN;
    snprintf(out[n].name, sizeof out[n].name, PROFILE_OWN_NAME);
    snprintf(out[n].root, sizeof out[n].root, "%s", mods_root);
    n++;
    char dir[1100];
    mod_profiles_dir(mods_root, dir, sizeof dir);
    DIR *d = opendir(dir);
    int first = n;
    for (struct dirent *e; d && n < most && (e = readdir(d));) {
        if (e->d_name[0] == '.') continue;   /* (., .., a copy under way) */
        char p[1400];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (!is_dir(p) || strlen(e->d_name) >= sizeof out[n].name) continue;
        memset(&out[n], 0, sizeof out[n]);
        out[n].kind = PROF_CUSTOM;
        snprintf(out[n].name, sizeof out[n].name, "%s", e->d_name);
        snprintf(out[n].root, sizeof out[n].root, "%s", p);
        n++;
    }
    if (d) closedir(d);
    qsort(out + first, (size_t)(n - first), sizeof *out, by_name);
    char cache[1100];
    mod_cache_dir(mods_root, cache, sizeof cache);
    static HostSummary hosts[PROFILES_MAX];
    int nh = mod_cache_hosts(cache, hosts, PROFILES_MAX);   /* (the last joined first) */
    for (int i = 0; i < nh && n < most; i++) {
        char view[1400];
        if (!mod_cache_view_dir(cache, hosts[i].host_id, view, sizeof view)) continue;
        memset(&out[n], 0, sizeof out[n]);
        out[n].kind = PROF_HOST;
        out[n].host_id = hosts[i].host_id;
        out[n].last = hosts[i].last;
        const char *base = strrchr(view, '/');
        snprintf(out[n].name, sizeof out[n].name, "%s", base ? base + 1 : view);
        snprintf(out[n].root, sizeof out[n].root, "%s", view);
        n++;
    }
    return n;
}

/* bytes of the files under dir: all, and those no other name links to */
static void sizes(const char *dir, uint64_t *total, uint64_t *single, int depth) {
    if (depth > 32) return;
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char p[4096];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st;
        if (lstat(p, &st)) continue;
        if (S_ISDIR(st.st_mode)) sizes(p, total, single, depth + 1);
        else if (S_ISREG(st.st_mode)) {
            *total += (uint64_t)st.st_size;
            if (st.st_nlink <= 1) *single += (uint64_t)st.st_size;
        }
    }
    if (d) closedir(d);
}

void mod_profile_sum(const char *mods_root, ModProfile *p) {
    p->summed = 1;
    p->mods = p->gameplay = 0;
    p->total = p->own = 0;
    if (p->kind == PROF_NONE || !is_dir(p->root)) return;
    ModList *l = calloc(1, sizeof *l);
    if (l) {
        mod_scan(l, p->root);
        for (int i = 0; i < l->n; i++)
            if (l->mods[i].enabled) p->mods++, p->gameplay += l->mods[i].gameplay != 0;
        mod_list_free(l);
        free(l);
    }
    uint64_t single = 0;
    sizes(p->root, &p->total, &single, 0);
    if (p->kind == PROF_CUSTOM) p->own = single;
    else if (p->kind == PROF_HOST) {
        char cache[1100];
        mod_cache_dir(mods_root, cache, sizeof cache);
        p->own = mod_cache_host_frees(cache, p->host_id);
    } else p->own = p->total;
}

void mod_profile_spec(const ModProfile *p, char *out, size_t n) {
    switch (p->kind) {
    case PROF_CUSTOM: snprintf(out, n, "profile:%s", p->name); break;
    case PROF_HOST: snprintf(out, n, "host:%016llx", (unsigned long long)p->host_id); break;
    case PROF_NONE: snprintf(out, n, "none"); break;
    default: snprintf(out, n, "own"); break;
    }
}

static int host_of_spec(const char *spec, uint64_t *id) {
    if (strncmp(spec, "host:", 5)) return 0;
    char *end = NULL;
    unsigned long long v = strtoull(spec + 5, &end, 16);
    if (!v || !end || *end || strlen(spec + 5) > 16) return 0;
    *id = v;
    return 1;
}

int mod_profile_spec_ok(const char *spec) {
    uint64_t id;
    return !strcmp(spec, "own") || !strcmp(spec, "none") || (!strncmp(spec, "profile:", 8) && spec[8]) || host_of_spec(spec, &id);
}

int mod_profile_find(const ModProfile *v, int n, const char *spec) {
    uint64_t id;
    for (int i = 0; i < n; i++) {
        if (!strcmp(spec, "none") && v[i].kind == PROF_NONE) return i;
        if (!strncmp(spec, "profile:", 8) && v[i].kind == PROF_CUSTOM && !strcmp(v[i].name, spec + 8)) return i;
        if (host_of_spec(spec, &id) && v[i].kind == PROF_HOST && v[i].host_id == id) return i;
    }
    if (!strcmp(spec, "own") || !mod_profile_spec_ok(spec))
        for (int i = 0; i < n; i++) if (v[i].kind == PROF_OWN) return i;
    return -1;
}

int mod_profile_resolve(const char *mods_root, const char *spec, ModProfile *out) {
    memset(out, 0, sizeof *out);
    if (spec && !strcmp(spec, "none")) {
        out->kind = PROF_NONE;
        snprintf(out->name, sizeof out->name, "No mods");
        return 1;
    }
    out->kind = PROF_OWN;
    snprintf(out->name, sizeof out->name, PROFILE_OWN_NAME);
    snprintf(out->root, sizeof out->root, "%s", mods_root);
    if (!spec || !strcmp(spec, "own") || !mod_profile_spec_ok(spec)) return !spec || !strcmp(spec, "own");
    static ModProfile v[PROFILES_MAX];
    int n = mod_profiles(mods_root, v, PROFILES_MAX), i = mod_profile_find(v, n, spec);
    if (i < 0) return 0;
    *out = v[i];
    return 1;
}

int mod_profile_read_only(const ModProfile *p) { return p->kind == PROF_HOST || p->kind == PROF_NONE; }

/* ---- names ---- */
int mod_profile_name_check(const char *mods_root, const char *name, const char *except, char *err, size_t n) {
    size_t l = strlen(name);
    if (!l) { snprintf(err, n, "Type a name"); return 0; }
    if (l > PROFILE_NAME_MAX) { snprintf(err, n, "Too long: %d characters at most", PROFILE_NAME_MAX); return 0; }
    if (name[0] == '.') { snprintf(err, n, "A name cannot start with a dot"); return 0; }
    for (const unsigned char *c = (const unsigned char *)name; *c; c++) {
        if (*c == '/' || *c == '\\') { snprintf(err, n, "A name cannot have / or \\"); return 0; }
        if (*c < 32 || *c == 127) { snprintf(err, n, "A name cannot have control characters"); return 0; }
    }
    if (!strcasecmp(name, PROFILE_OWN_NAME)) { snprintf(err, n, "\"%s\" is your mods folder's name", PROFILE_OWN_NAME); return 0; }
    char dir[1100];
    mod_profiles_dir(mods_root, dir, sizeof dir);
    DIR *d = opendir(dir);   /* (the custom ones; a file there by that name too) */
    int taken = 0;
    for (struct dirent *e; d && !taken && (e = readdir(d));) {
        if (e->d_name[0] == '.' || strcasecmp(e->d_name, name) || (except && !strcasecmp(e->d_name, except))) continue;
        snprintf(err, n, "A profile called \"%s\" already exists", e->d_name);
        taken = 1;
    }
    if (d) closedir(d);
    return !taken;
}

static int name_free(const char *mods_root, const char *name) {
    char err[160];
    return mod_profile_name_check(mods_root, name, NULL, err, sizeof err);
}

void mod_profile_name_new(const char *mods_root, char *out, size_t n) {
    for (int k = 1; k < 1000; k++) {
        snprintf(out, n, "Profile %d", k);
        if (name_free(mods_root, out)) return;
    }
}

void mod_profile_name_copy(const char *mods_root, const char *src, char *out, size_t n) {
    char base[PROFILE_NAME_MAX + 1];
    snprintf(base, sizeof base, "%s", src);
    for (int k = 1; k < 1000; k++) {
        char tail[24];
        if (k == 1) snprintf(tail, sizeof tail, " (copy)");
        else snprintf(tail, sizeof tail, " (copy %d)", k);
        size_t room = PROFILE_NAME_MAX - strlen(tail);   /* (the source's name cut to leave room) */
        snprintf(out, n, "%.*s%s", (int)(strlen(base) < room ? strlen(base) : room), base, tail);
        if (out[0] == '.') out[0] = '_';
        if (name_free(mods_root, out)) return;
    }
}

/* ---- copying ---- */
static int remove_tree(const char *path, int depth) {
    if (depth > 32) return 0;
    DIR *d = opendir(path);
    if (!d) return remove(path) == 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char sub[4096];
        snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
        struct stat st;
        if (!lstat(sub, &st) && S_ISDIR(st.st_mode)) remove_tree(sub, depth + 1);
        else remove(sub);
    }
    closedir(d);
    return rmdir(path) == 0;
}

static void readme(const char *dir) {
    char p[1300];
    snprintf(p, sizeof p, "%s/README.txt", dir);
    struct stat st;
    if (!stat(p, &st)) return;
    FILE *f = fopen(p, "wb");
    if (!f) return;
    fprintf(f, "Your mods profiles (NETPLAY.md, \"Mods profiles\"): each folder here is one, made on the Mods page (New,\n"
               "Duplicate) and in the format of mods/ - a folder for each mod, a dot first when it is off, its own\n"
               "windowsmash.toml with the colors. The Network page hosts a room with any of them (Room mods).\n"
               "\n"
               "Their files are hard links to the files they were copied from (mods/, mods_join/.blobs/): on disk once.\n"
               "Renaming, adding or deleting files here (or there) does not change the other copy. A program that\n"
               "writes INSIDE a file without replacing it (some hex editors) changes every copy of it: copy the file\n"
               "first, or edit it in one place only.\n");
    fclose(f);
}

typedef struct Copy { int links; char *err; size_t en; } Copy;

static int copy_tree(Copy *c, const char *src, const char *dst, int depth) {
    if (depth > 32) { snprintf(c->err, c->en, "Too many folders inside %s", src); return 0; }
    if (mkdir(dst, 0755) && errno != EEXIST) { snprintf(c->err, c->en, "Cannot make %s: %s", dst, strerror(errno)); return 0; }
    DIR *d = opendir(src);
    if (!d) { snprintf(c->err, c->en, "Cannot read %s: %s", src, strerror(errno)); return 0; }
    int ok = 1;
    for (struct dirent *e; ok && (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (!depth && !strcmp(e->d_name, ".host_id")) continue;   /* (a host's view's: not a host's any more) */
        char a[4096], b[4096];
        snprintf(a, sizeof a, "%s/%s", src, e->d_name);
        snprintf(b, sizeof b, "%s/%s", dst, e->d_name);
        struct stat st;
        if (stat(a, &st)) continue;
        if (S_ISDIR(st.st_mode)) { ok = copy_tree(c, a, b, depth + 1); continue; }
        if (!S_ISREG(st.st_mode)) continue;
        if (c->links && depth && !link(a, b)) continue;   /* (the profile's own files - windowsmash.toml - copied: each its own) */
        if (!mod_copy_file(a, b)) { snprintf(c->err, c->en, "Cannot copy %s: %s", a, errno ? strerror(errno) : "write failed"); ok = 0; break; }
        struct timespec t[2] = {st.st_atim, st.st_mtim};   /* (its date kept: the mod's identity is its files' paths, sizes and dates) */
        utimensat(AT_FDCWD, b, t, 0);
    }
    closedir(d);
    return ok;
}

int mod_profile_copy(const char *mods_root, const char *src_root, const char *name, char *err, size_t n) {
    if (!mod_profile_name_check(mods_root, name, NULL, err, n)) return 0;
    if (!is_dir(src_root)) { snprintf(err, n, "%s is not there", src_root); return 0; }
    char dir[1100], part[1300], final[1300];
    mod_profiles_dir(mods_root, dir, sizeof dir);
    if (mkdir(dir, 0755) && errno != EEXIST) { snprintf(err, n, "Cannot make %s: %s", dir, strerror(errno)); return 0; }
    readme(dir);
    snprintf(part, sizeof part, "%s/.%s.part", dir, name);
    snprintf(final, sizeof final, "%s/%s", dir, name);
    remove_tree(part, 0);
    const char *copy = getenv("SSBU_PROFILE_COPY");
    Copy c = {!(copy && !strcmp(copy, "1")), err, n};
    int ok = copy_tree(&c, src_root, part, 0);
    const char *cut = getenv("SSBU_PROFILE_FAIL");   /* (tests: a copy cut short, as by a full disk) */
    if (ok && cut && !strcmp(cut, "1")) { snprintf(err, n, "Cannot copy: the disk is full (test)"); ok = 0; }
    if (ok && rename(part, final)) { snprintf(err, n, "Cannot name it %s: %s", name, strerror(errno)); ok = 0; }
    if (!ok) { remove_tree(part, 0); return 0; }
    fprintf(stderr, "[mods] profile \"%s\" made from %s (%s)\n", name, src_root, c.links ? "hard links" : "copies");
    return 1;
}

int mod_profile_rename(const char *mods_root, const char *name, const char *to, char *err, size_t n) {
    if (!strcmp(name, to)) return 1;
    if (!mod_profile_name_check(mods_root, to, name, err, n)) return 0;
    char dir[1100], a[1300], b[1300];
    mod_profiles_dir(mods_root, dir, sizeof dir);
    snprintf(a, sizeof a, "%s/%s", dir, name);
    snprintf(b, sizeof b, "%s/%s", dir, to);
    if (!is_dir(a)) { snprintf(err, n, "\"%s\" is not there any more", name); return 0; }
    if (rename(a, b)) { snprintf(err, n, "Cannot rename it: %s", strerror(errno)); return 0; }
    fprintf(stderr, "[mods] profile \"%s\" renamed \"%s\"\n", name, to);
    return 1;
}

int mod_profile_delete(const char *mods_root, const ModProfile *p, char *err, size_t n) {
    if (p->kind == PROF_HOST) {
        char cache[1100];
        mod_cache_dir(mods_root, cache, sizeof cache);
        if (!mod_cache_delete_host(cache, p->host_id)) { snprintf(err, n, "Cannot delete %s's room mods", p->name); return 0; }
        return 1;
    }
    if (p->kind != PROF_CUSTOM) { snprintf(err, n, "%s cannot be deleted", p->kind == PROF_OWN ? PROFILE_OWN_NAME : p->name); return 0; }
    char dir[1100], real_dir[PATH_MAX], real[PATH_MAX], parent[PATH_MAX];
    mod_profiles_dir(mods_root, dir, sizeof dir);
    if (!realpath(dir, real_dir) || !realpath(p->root, real)) { snprintf(err, n, "\"%s\" is not there any more", p->name); return 0; }
    snprintf(parent, sizeof parent, "%s", real);
    char *slash = strrchr(parent, '/');
    if (!slash || (*slash = 0, strcmp(parent, real_dir))) { snprintf(err, n, "Cannot delete %s: not inside %s", p->name, PROFILES_DIR); return 0; }
    if (!remove_tree(real, 0)) { snprintf(err, n, "Cannot delete all of %s", p->name); return 0; }
    fprintf(stderr, "[mods] profile \"%s\" deleted\n", p->name);
    return 1;
}

void mod_profile_hashes_name(const char *root, char *out, size_t n) {
    char tag[17];
    if (!root) { snprintf(out, n, "hashes.txt"); return; }
    mod_root_tag(root, tag);
    snprintf(out, n, "hashes-%s.txt", tag);
}

static void hashes_tidy(const char *mods_root) {   /* (the hashes of a profile gone, or renamed: its tag another) */
    static ModProfile v[PROFILES_MAX];
    int n = mod_profiles(mods_root, v, PROFILES_MAX);
    char cache[1100];
    mod_normalize_cache(mods_root, cache, sizeof cache);
    DIR *d = opendir(cache);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        if (strncmp(e->d_name, "hashes-", 7) || strlen(e->d_name) != 7 + 16 + 4) continue;
        int used = 0;
        for (int i = 1; i < n && !used; i++) {   /* (v[0]: My mods, hashes.txt) */
            char name[64];
            mod_profile_hashes_name(v[i].root, name, sizeof name);
            used = !strcmp(name, e->d_name);
        }
        if (used) continue;
        char p[1400];
        snprintf(p, sizeof p, "%s/%s", cache, e->d_name);
        if (!remove(p)) fprintf(stderr, "[mods] %s deleted: no profile has its folder any more\n", e->d_name);
    }
    closedir(d);
}

void mod_profiles_tidy(const char *mods_root) {
    char dir[1100];
    hashes_tidy(mods_root);
    mod_profiles_dir(mods_root, dir, sizeof dir);
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        size_t l = strlen(e->d_name);
        if (e->d_name[0] != '.' || l < 6 || strcmp(e->d_name + l - 5, ".part")) continue;
        char p[1400];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (remove_tree(p, 0)) fprintf(stderr, "[mods] a profile's copy cut short deleted (%s)\n", e->d_name);
    }
    closedir(d);
    readme(dir);
}

int mod_profiles_tidy_caches(const char *mods_root) {
    static ModProfile v[PROFILES_MAX];
    int n = mod_profiles(mods_root, v, PROFILES_MAX), nh = 0, cap = 0;
    uint64_t *h = NULL;
    ModList *l = calloc(1, sizeof *l);
    if (!l) return 0;
    for (int i = 0; i < n; i++) {
        if (!is_dir(v[i].root)) continue;
        mod_scan(l, v[i].root);
        if (l->off) { free(h); mod_list_free(l); free(l); return 0; }   /* (SSBU_MODS=0: nothing read, nothing to tell) */
        for (int k = 0; k < l->n; k++) {
            if (nh == cap) {
                void *x = realloc(h, sizeof *h * (size_t)(cap = cap ? cap * 2 : 256));
                if (!x) break;
                h = x;
            }
            h[nh++] = mod_content_hash(&l->mods[k], l->root);
        }
    }
    mod_list_free(l);
    free(l);
    int gone = mod_normalize_tidy_known(mods_root, h, nh) + mod_colors_tidy_known(mods_root, h, nh);
    free(h);
    return gone;
}
#else
const char *mod_profiles_dir(const char *mods_root, char *out, size_t n) { (void)mods_root; snprintf(out, n, PROFILES_DIR); return out; }
int mod_profiles(const char *mods_root, ModProfile *out, int most) {
    if (most <= 0) return 0;
    memset(out, 0, sizeof *out);
    snprintf(out->name, sizeof out->name, PROFILE_OWN_NAME);
    snprintf(out->root, sizeof out->root, "%s", mods_root);
    return 1;
}
void mod_profile_sum(const char *mods_root, ModProfile *p) { (void)mods_root; p->summed = 1; }
void mod_profile_spec(const ModProfile *p, char *out, size_t n) { (void)p; snprintf(out, n, "own"); }
int mod_profile_spec_ok(const char *spec) { return spec && !strcmp(spec, "own"); }
int mod_profile_find(const ModProfile *v, int n, const char *spec) { (void)v; (void)spec; return n ? 0 : -1; }
int mod_profile_resolve(const char *mods_root, const char *spec, ModProfile *out) { (void)spec; mod_profiles(mods_root, out, 1); return 1; }
int mod_profile_read_only(const ModProfile *p) { return p->kind == PROF_HOST || p->kind == PROF_NONE; }
int mod_profile_name_check(const char *m, const char *name, const char *e, char *err, size_t n) { (void)m; (void)name; (void)e; snprintf(err, n, "Not on Windows"); return 0; }
void mod_profile_name_new(const char *m, char *out, size_t n) { (void)m; snprintf(out, n, "Profile 1"); }
void mod_profile_name_copy(const char *m, const char *src, char *out, size_t n) { (void)m; snprintf(out, n, "%s (copy)", src); }
int mod_profile_copy(const char *m, const char *s, const char *name, char *err, size_t n) { (void)m; (void)s; (void)name; snprintf(err, n, "Not on Windows"); return 0; }
int mod_profile_rename(const char *m, const char *a, const char *b, char *err, size_t n) { (void)m; (void)a; (void)b; snprintf(err, n, "Not on Windows"); return 0; }
int mod_profile_delete(const char *m, const ModProfile *p, char *err, size_t n) { (void)m; (void)p; snprintf(err, n, "Not on Windows"); return 0; }
void mod_profile_hashes_name(const char *root, char *out, size_t n) { (void)root; snprintf(out, n, "hashes.txt"); }
void mod_profiles_tidy(const char *mods_root) { (void)mods_root; }
int mod_profiles_tidy_caches(const char *mods_root) { (void)mods_root; return 0; }
#endif
