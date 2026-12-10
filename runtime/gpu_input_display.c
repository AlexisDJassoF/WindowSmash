/* The input display's parts without a window: display.ini's keys, a stick past its dead zone, the trail's
 * ring (see gpu_input_display.h). */
#define _CRT_SECURE_NO_WARNINGS
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif

#include "gpu_input_display.h"

void input_display_defaults(InputDisplaySettings *s) {
    *s = (InputDisplaySettings){.on = 0, .corner = IDC_BOTTOM_LEFT, .size = IDS_MEDIUM, .opacity = 80,
                                .deadzone = 1, .raw = 1, .game = 1, .percent = 1, .trail = 0, .buttons = 1};
}

static const char *const KEYS[INPUT_DISPLAY_KEYS] = {"input_display", "input_display_corner", "input_display_size", "input_display_opacity",
                                                     "input_display_deadzone", "input_display_raw", "input_display_game",
                                                     "input_display_percent", "input_display_trail", "input_display_buttons"};
static const char *const CORNER_KEY[IDC_COUNT] = {"bottom-left", "bottom-right", "top-left", "top-right"};
static const char *const SIZE_KEY[IDS_COUNT] = {"small", "medium", "large"};

static int *field(InputDisplaySettings *s, int k) {
    switch (k) {
    case 0: return &s->on;
    case 1: return &s->corner;
    case 2: return &s->size;
    case 3: return &s->opacity;
    case 4: return &s->deadzone;
    case 5: return &s->raw;
    case 6: return &s->game;
    case 7: return &s->percent;
    case 8: return &s->trail;
    default: return &s->buttons;
    }
}

static int parse_bool(const char *v) {   /* 1 on, 0 off, -1 neither */
    if (!strcasecmp(v, "on") || !strcasecmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "yes")) return 1;
    if (!strcasecmp(v, "off") || !strcasecmp(v, "0") || !strcasecmp(v, "false") || !strcasecmp(v, "no")) return 0;
    return -1;
}

int input_display_parse(InputDisplaySettings *s, const char *key, const char *value) {
    int k = 0;
    while (k < INPUT_DISPLAY_KEYS && strcasecmp(key, KEYS[k])) k++;
    if (k == INPUT_DISPLAY_KEYS) return 0;
    int *f = field(s, k);
    if (k == 1) {
        for (int c = 0; c < IDC_COUNT; c++) if (!strcasecmp(value, CORNER_KEY[c])) { *f = c; return 1; }
        fprintf(stderr, "[display] input_display_corner is bottom-left, bottom-right, top-left or top-right, not '%s'\n", value);
    } else if (k == 2) {
        for (int z = 0; z < IDS_COUNT; z++) if (!strcasecmp(value, SIZE_KEY[z])) { *f = z; return 1; }
        fprintf(stderr, "[display] input_display_size is small, medium or large, not '%s'\n", value);
    } else if (k == 3) {
        char *end;
        long n = strtol(value, &end, 10);
        if (end == value || *end) fprintf(stderr, "[display] input_display_opacity is a percentage, 25 to 100, not '%s'\n", value);
        else *f = n < 25 ? 25 : n > 100 ? 100 : (int)n;
    } else {
        int b = parse_bool(value);
        if (b < 0) fprintf(stderr, "[display] %s is on or off, not '%s'\n", KEYS[k], value);
        else *f = b;
    }
    return 1;
}

int input_display_changed(const InputDisplaySettings *s, const InputDisplaySettings *was, const char *keys[INPUT_DISPLAY_KEYS],
                          char values[INPUT_DISPLAY_KEYS][16]) {
    InputDisplaySettings a = *s, b;
    if (was) b = *was;
    int n = 0;
    for (int k = 0; k < INPUT_DISPLAY_KEYS; k++) {
        int v = *field(&a, k);
        if (was && v == *field(&b, k)) continue;
        keys[n] = KEYS[k];
        if (k == 1) snprintf(values[n], 16, "%s", CORNER_KEY[v >= 0 && v < IDC_COUNT ? v : IDC_BOTTOM_LEFT]);
        else if (k == 2) snprintf(values[n], 16, "%s", SIZE_KEY[v >= 0 && v < IDS_COUNT ? v : IDS_MEDIUM]);
        else if (k == 3) snprintf(values[n], 16, "%d", v);
        else snprintf(values[n], 16, "%s", v ? "on" : "off");
        n++;
    }
    return n;
}

const char *input_display_corner_name(int c) {
    static const char *const NAME[IDC_COUNT] = {"Bottom left", "Bottom right", "Top left", "Top right"};
    return NAME[c >= 0 && c < IDC_COUNT ? c : 0];
}

const char *input_display_size_name(int z) {
    static const char *const NAME[IDS_COUNT] = {"Small", "Medium", "Large"};
    return NAME[z >= 0 && z < IDS_COUNT ? z : 1];
}

/* (hle_pad.c's stick(), but y kept as it comes) */
void input_display_stick(int deadzone, int x, int y, int *ox, int *oy) {
    double fx = x, fy = y, r = sqrt(fx * fx + fy * fy), max = 32767.0, dz = deadzone / 100.0 * max;
    if (r <= dz || r == 0) { *ox = *oy = 0; return; }
    double scale = dz > 0 ? (r - dz) / (max - dz) * max / r : 1.0;
    if (r * scale > max) scale = max / r;
    *ox = (int)lround(fx * scale);
    *oy = (int)lround(fy * scale);
}

/* ---- the trail ---- */
void pad_trail_clear(PadTrailRing *r) { r->head = r->filled = 0; }

static short clamp16(int v) { return (short)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

void pad_trail_push(PadTrailRing *r, const int raw[4], const int game[4]) {
    unsigned i = r->head % PAD_TRAIL_N;
    for (int a = 0; a < 4; a++) r->raw[i][a] = clamp16(raw[a]), r->game[i][a] = clamp16(game[a]);
    r->head = (i + 1) % PAD_TRAIL_N;
    if (r->filled < PAD_TRAIL_N) r->filled++;
}

void pad_trail_copy(const PadTrailRing *r, PadTrail *out) {
    unsigned n = r->filled > PAD_TRAIL_N ? PAD_TRAIL_N : r->filled, first = (r->head + PAD_TRAIL_N - n) % PAD_TRAIL_N;
    for (unsigned k = 0; k < n; k++) {
        unsigned i = (first + k) % PAD_TRAIL_N;
        memcpy(out->raw[k], r->raw[i], sizeof out->raw[k]);
        memcpy(out->game[k], r->game[i], sizeof out->game[k]);
    }
    out->count = (int)n;
}
