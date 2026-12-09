/* Mods profiles (openspec change host-mod-profiles): a profile is a folder in the format of mods/ - a
 * folder a mod, '.' first when it is off, its own windowsmash.toml - that the game can load and a room
 * can announce:
 *
 *   My mods        mods/, as always; never renamed or deleted
 *   a custom one   mods_profiles/<name>/, beside mods/: made by the player (a copy of another profile,
 *                  hard links where the file system lets, copies where not) and edited on the Mods page;
 *                  frozen - what it was copied from changing later does not change it
 *   a host's       mods_join/<host>/, the folder mod_cache_views makes of a host's room (one a host
 *                  kept): read only, made again when that host's mods are accepted
 *
 * The choice of the profile a room is hosted with is netplay.ini's host_profile (own, none,
 * profile:<name>, host:<host_id in hex>); gpu_menu.c turns it into SSBU_HOST_PROFILE=<folder>|none at
 * Play, read by hle_fs.c (what loads) and net_relay.c (what is announced).
 *
 * No window here (tests/test_mod_profile.py drives it). Linux; on Windows nothing is read. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define PROFILES_DIR "mods_profiles"
#define PROFILES_MAX 64
#define PROFILE_NAME_MAX 40       /* a custom profile's name: 1 to 40 characters */
#define PROFILE_OWN_NAME "My mods"

enum { PROF_OWN, PROF_CUSTOM, PROF_HOST, PROF_NONE };

typedef struct ModProfile {
    int kind;                     /* PROF_* */
    char name[96];                /* "My mods", the folder's name (a custom one's, a host's view's), "No mods" */
    char root[1024];              /* the folder mod_scan reads ("" for PROF_NONE) */
    uint64_t host_id;             /* PROF_HOST */
    long long last;               /* PROF_HOST: when the host was last joined (seconds since 1970) */
    int summed;                   /* mod_profile_sum filled what follows */
    int mods, gameplay;           /* its mods enabled; of them, those that can change how the game plays */
    uint64_t total;               /* its files' bytes, all of them */
    uint64_t own;                 /* what deleting it frees: a custom one's files no other folder links to; a host's
                                   * blobs no other host uses; My mods' all */
} ModProfile;

/* <the folder mods/ is in>/mods_profiles (not made) */
const char *mod_profiles_dir(const char *mods_root, char *out, size_t n);
/* The profiles, in the order they are offered: My mods, the custom ones by name (case ignored), the hosts'
 * from the last joined to the oldest (a host without its folder left out); a copy under way (.part) never.
 * How many (most at most) */
int mod_profiles(const char *mods_root, ModProfile *out, int most);
/* Its mods counted and its size (a scan of its folder): summed set */
void mod_profile_sum(const char *mods_root, ModProfile *p);
/* netplay.ini's host_profile for p ("own", "none", "profile:<name>", "host:<16 hex>"), and back: the index
 * in v of the profile spec names, -1 none (spec "own", missing or not understood: My mods' index) */
void mod_profile_spec(const ModProfile *p, char *out, size_t n);
int mod_profile_spec_ok(const char *spec);   /* one of the four forms */
int mod_profile_find(const ModProfile *v, int n, const char *spec);
/* spec as a folder: 1 found (*out filled; "none": PROF_NONE), 0 not there any more (*out My mods) */
int mod_profile_resolve(const char *mods_root, const char *spec, ModProfile *out);
int mod_profile_read_only(const ModProfile *p);   /* a host's (or no mods): nothing of it changes on the Mods page */

/* A custom profile's name as typed: 1 it may be (1 to 40 characters, no '/' or '\', not a '.' first, no
 * control characters, no other custom profile's but except's, case ignored), else 0 and why into err */
int mod_profile_name_check(const char *mods_root, const char *name, const char *except, char *err, size_t n);
void mod_profile_name_new(const char *mods_root, char *out, size_t n);                    /* "Profile N", the first N free */
void mod_profile_name_copy(const char *mods_root, const char *src, char *out, size_t n);  /* "<src> (copy)", "<src> (copy N)" */

/* A custom profile called name made of src_root's folder whole (each mod's folder, on or off, its
 * windowsmash.toml, its plan; a view's .host_id not): written to mods_profiles/.<name>.part/, then
 * renamed. Hard links (copies where a link cannot be: SSBU_PROFILE_COPY=1 asks for copies). 1 made, else
 * 0 - the half made gone - and why into err */
int mod_profile_copy(const char *mods_root, const char *src_root, const char *name, char *err, size_t n);
int mod_profile_rename(const char *mods_root, const char *name, const char *to, char *err, size_t n);
/* A custom profile's folder (only inside mods_profiles/), or a host's (its index and folder: its blobs go
 * at the next start); My mods never. 1 done, else 0 and why */
int mod_profile_delete(const char *mods_root, const ModProfile *p, char *err, size_t n);

/* The room's hashes cache of a profile hosted with (D6), in cache/mods/: "hashes.txt" My mods' (root NULL),
 * "hashes-<mod_root_tag>.txt" another's */
void mod_profile_hashes_name(const char *root, char *out, size_t n);
/* At start: mods_profiles/'s copies cut short (.<name>.part) gone, its README written; cache/mods/'s
 * hashes-<tag>.txt of folders no profile is any more gone */
void mod_profiles_tidy(const char *mods_root);
/* The normalizer's and the colors' caches (shared by every profile: mod_data_root) tidied against every
 * profile's mods - not only the ones loaded. The folders gone. */
int mod_profiles_tidy_caches(const char *mods_root);
