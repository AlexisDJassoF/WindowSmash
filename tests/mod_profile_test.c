/* runtime/mod_profile.c without a window: tests/test_mod_profile.py builds this with it.
 *   mod_profile_test list <mods> [sum]          "prof <kind>|<name>|<root>|<host id>|<last>" a line each (sum: then
 *                                                "|<mods>|<gameplay>|<total>|<own>")
 *   mod_profile_test copy <mods> <src> <name>    "ok" or "err=<why>"
 *   mod_profile_test rename <mods> <name> <to>   "ok" or "err=<why>"
 *   mod_profile_test delete <mods> <spec>        the profile spec names deleted: "ok" or "err=<why>"
 *   mod_profile_test check <mods> <name> [except]   "ok" or "err=<why>"
 *   mod_profile_test new <mods>                  "name=<Profile N>"
 *   mod_profile_test copyname <mods> <src>       "name=<src (copy...)>"
 *   mod_profile_test resolve <mods> <spec>       "found=<0|1> kind=<k> root=<folder>"
 *   mod_profile_test tidy <mods>                 the start's: .part copies gone, the README */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mod_profile.h"

const char *rt_data_dir = ".";

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    const char *cmd = argv[1], *mods = argv[2];
    char err[400];
    static ModProfile v[PROFILES_MAX];
    if (!strcmp(cmd, "list")) {
        int n = mod_profiles(mods, v, PROFILES_MAX);
        for (int i = 0; i < n; i++) {
            printf("prof %d|%s|%s|%016llx|%lld", v[i].kind, v[i].name, v[i].root, (unsigned long long)v[i].host_id, v[i].last);
            if (argc > 3) {
                mod_profile_sum(mods, &v[i]);
                printf("|%d|%d|%llu|%llu", v[i].mods, v[i].gameplay, (unsigned long long)v[i].total, (unsigned long long)v[i].own);
            }
            printf("\n");
        }
    } else if (!strcmp(cmd, "copy") && argc > 4) {
        if (mod_profile_copy(mods, argv[3], argv[4], err, sizeof err)) puts("ok");
        else printf("err=%s\n", err);
    } else if (!strcmp(cmd, "rename") && argc > 4) {
        if (mod_profile_rename(mods, argv[3], argv[4], err, sizeof err)) puts("ok");
        else printf("err=%s\n", err);
    } else if (!strcmp(cmd, "delete") && argc > 3) {
        int n = mod_profiles(mods, v, PROFILES_MAX), i = mod_profile_find(v, n, argv[3]);
        if (i < 0) puts("err=no such profile");
        else if (mod_profile_delete(mods, &v[i], err, sizeof err)) puts("ok");
        else printf("err=%s\n", err);
    } else if (!strcmp(cmd, "check") && argc > 3) {
        if (mod_profile_name_check(mods, argv[3], argc > 4 ? argv[4] : NULL, err, sizeof err)) puts("ok");
        else printf("err=%s\n", err);
    } else if (!strcmp(cmd, "new")) {
        mod_profile_name_new(mods, err, sizeof err);
        printf("name=%s\n", err);
    } else if (!strcmp(cmd, "copyname") && argc > 3) {
        mod_profile_name_copy(mods, argv[3], err, sizeof err);
        printf("name=%s\n", err);
    } else if (!strcmp(cmd, "resolve") && argc > 3) {
        ModProfile p;
        int found = mod_profile_resolve(mods, argv[3], &p);
        printf("found=%d kind=%d root=%s\n", found, p.kind, p.root);
    } else if (!strcmp(cmd, "tidy")) mod_profiles_tidy(mods);
    else if (!strcmp(cmd, "hashes")) {   /* (the hashes cache's name of each folder named, "-" My mods) */
        for (int i = 3; i < argc; i++) {
            char name[64];
            mod_profile_hashes_name(strcmp(argv[i], "-") ? argv[i] : NULL, name, sizeof name);
            printf("%s\n", name);
        }
    }
    else return 2;
    return 0;
}
