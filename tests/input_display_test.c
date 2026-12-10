/* runtime/gpu_input_display.c without a window: tests/test_input_display.py builds this with it.
 *   input_display_test parse <key=value>...   the settings after those lines, then the keys that differ
 *                                             from the defaults ("changed=" key=value ',' between)
 *   input_display_test trail <n>              n samples pushed (sample k: raw lx = k, game lx = -k), then
 *                                             the copy's count and its raw lx's, oldest first
 *   input_display_test stick <dz> <x> <y>     a stick past a dead zone */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu_input_display.h"

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    if (!strcmp(argv[1], "parse")) {
        InputDisplaySettings s, d;
        input_display_defaults(&s);
        input_display_defaults(&d);
        int known = 0;
        for (int i = 2; i < argc; i++) {
            char line[128];
            snprintf(line, sizeof line, "%s", argv[i]);
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = 0;
            known += input_display_parse(&s, line, eq + 1);
        }
        printf("known=%d|on=%d|corner=%d|size=%d|opacity=%d|deadzone=%d|raw=%d|game=%d|percent=%d|trail=%d|buttons=%d|changed=", known, s.on,
               s.corner, s.size, s.opacity, s.deadzone, s.raw, s.game, s.percent, s.trail, s.buttons);
        const char *keys[INPUT_DISPLAY_KEYS];
        char values[INPUT_DISPLAY_KEYS][16];
        int n = input_display_changed(&s, &d, keys, values);
        for (int k = 0; k < n; k++) printf("%s%s=%s", k ? "," : "", keys[k], values[k]);
        printf("|all=%d\n", input_display_changed(&s, NULL, keys, values));
        return 0;
    }
    if (!strcmp(argv[1], "trail") && argc > 2) {
        static PadTrailRing r;
        static PadTrail t;
        pad_trail_clear(&r);
        for (int k = 0; k < atoi(argv[2]); k++) {
            int raw[4] = {k, 0, 0, 0}, game[4] = {-k, 0, 0, 0};
            pad_trail_push(&r, raw, game);
        }
        pad_trail_copy(&r, &t);
        printf("count=%d|raw=", t.count);
        for (int k = 0; k < t.count; k++) {
            if (t.game[k][0] != -t.raw[k][0]) { printf("mismatch at %d\n", k); return 1; }
            printf("%s%d", k ? "," : "", t.raw[k][0]);
        }
        printf("\n");
        return 0;
    }
    if (!strcmp(argv[1], "stick") && argc > 4) {
        int x, y;
        input_display_stick(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), &x, &y);
        printf("%d,%d\n", x, y);
        return 0;
    }
    return 2;
}
