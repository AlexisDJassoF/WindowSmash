/* runtime/gpu_menu_pics.c without the game or a renderer, for tests/test_menu_pics.py:
 *   menu_pics_test <key>...
 * asks for each picture until it is there or cannot be had (5 s at most) and prints, a line each,
 * "<key> tex=<0 or 1> <w>x<h> failed=<0|1>", then the pixels' first RGBA of an RGBA8 one ("rgba=r,g,b,a").
 * data.arc is not there ("arc:" keys fail); "file:" keys read the file.
 * A key "bar:<value>" instead lays out a Mods page with that profile bar ('\26' put before it) and prints
 * "bar places=<n>": the places overlay_menu_bar kept (its arrows and buttons) - 0 when it was not drawn.
 * A key "colors:<n>" lays out a fighter's page - its colors ('\24') and n mods' cards, the last selected - and prints
 * "colors places=<n> top=<its y> sel=<the selected card's y> first=<the first card's y, 0 if not shown>". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <windows.h>

#include "gpu_menu_pics.h"
#include "gpu_overlay_quads.h"

void *mod_arc_game_file(const char *path, uint64_t *size) { (void)path; *size = 0; return NULL; }
void mod_arc_game_done(void) {}
BOOL QueryPerformanceFrequency(LARGE_INTEGER *f) { f->QuadPart = 1; return 1; }
BOOL QueryPerformanceCounter(LARGE_INTEGER *c) { c->QuadPart = 0; return 1; }

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "bar:", 4)) {
            char bar[600];
            snprintf(bar, sizeof bar, "\26%s", argv[i] + 4);
            const char *labels[2] = {"", ""}, *values[2] = {bar, "Open Mods Folder"};
            int shown[2] = {1, 1};
            float rects[8], vx[2], r[32];
            overlay_build_menu(1920, 1080, "Display\t*Mods", 2, labels, values, shown, 0, 1, "", rects, vx);
            printf("bar places=%d\n", overlay_menu_bar(r));
            continue;
        }
        if (!strncmp(argv[i], "colors:", 7)) {
            enum { MAXN = 64 };
            int cards = atoi(argv[i] + 7), n = cards + 2;
            if (cards < 1 || n > MAXN) return 1;
            static char vals[MAXN][64];
            const char *labels[MAXN], *values[MAXN];
            int shown[MAXN];
            float rects[4 * MAXN], vx[MAXN], r[32];
            snprintf(vals[0], sizeof vals[0], "\24Ness|Mo.s..o.|0|ness");
            for (int k = 1; k <= cards; k++) snprintf(vals[k], sizeof vals[k], "\17 1   \tMod %d\tc0%d\t", k, k % 8);
            snprintf(vals[n - 1], sizeof vals[n - 1], "Open Mods Folder");
            for (int k = 0; k < n; k++) labels[k] = "", values[k] = vals[k], shown[k] = 1;
            overlay_build_menu(1920, 1080, "Display\t*Mods", n, labels, values, shown, cards, n - 1, "", rects, vx);
            printf("colors places=%d top=%.0f sel=%.0f first=%.0f\n", overlay_menu_colors(r), rects[1], rects[4 * cards + 1], rects[4 + 1]);
            continue;
        }
        unsigned w = 0, h = 0;
        int failed = 0, tex = 0;
        for (int k = 0; k < 500 && !tex && !failed; k++) {
            tex = menu_pic(argv[i], &w, &h, &failed);
            if (!tex && !failed) usleep(10000);
        }
        printf("%s tex=%d %ux%u failed=%d", argv[i], tex != 0, w, h, failed);
        int format;
        void *data;
        size_t size;
        if (tex && overlay_texture_take(tex, &format, &w, &h, &data, &size) && data) {
            const unsigned char *p = data;
            printf(" format=%d", format);
            if (format == OVERLAY_TEX_RGBA8) printf(" rgba=%u,%u,%u,%u", p[0], p[1], p[2], p[3]);
            free(data);
        }
        printf("\n");
    }
    menu_pics_stop();
    return 0;
}
