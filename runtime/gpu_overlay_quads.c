/* The overlay's drawing as quads, for every renderer (gpu_overlay_quads.h): the frame rate and a
 * graph of recent frame times, the start-up's screens, F7's notice and a window's mode bar.
 *
 * Text comes from a glyph atlas GDI draws once (a monospaced font, printable ASCII, plus a
 * solid cell for rectangles); everything is quads into one vertex array. */
#define _CRT_SECURE_NO_WARNINGS
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "gpu_overlay_quads.h"
#include "mod_room.h"
#include "gpu_menu.h"   /* (MENU_JOIN_BUTTON, MENU_ICON_BUTTON: where clicks on the Network page's list land) */

#define CELL_W 12
#define CELL_H 24
#define COLS 16
#define ATLAS_W OVERLAY_ATLAS_W
#define ATLAS_H OVERLAY_ATLAS_H     /* ' '..'~', then the solid cell (127) */
#define MAX_QUADS 16384   /* (the Mods page's grid of 87 tiles: some 56 000 vertices with every mark and badge) */
#define HISTORY 240

static OverlayVertex verts[MAX_QUADS * 6];
static unsigned nverts;

const OverlayVertex *overlay_quads(unsigned *count) {
    *count = nverts;
    return verts;
}

/* ---- pictures: the batches, and the textures registered ---- */
#define MAX_BATCHES 512
static OverlayBatch batches[MAX_BATCHES];   /* (first, texture, mode: count filled in by overlay_batches) */
static unsigned nbatches;
static void reset(void) { nverts = 0; nbatches = 0; }

/* What the next vertices sample: a batch begun when it changes */
static void batch(int texture, int mode) {
    if (nbatches && batches[nbatches - 1].texture == texture && batches[nbatches - 1].mode == mode) return;
    if (!nbatches && !texture && nverts == 0) return;   /* (the glyphs from the start: the batch overlay_batches makes) */
    if (!nbatches) batches[nbatches++] = (OverlayBatch){0, 0, 0, OVERLAY_GLYPHS};   /* (the glyphs before it) */
    if (batches[nbatches - 1].first == nverts) { batches[nbatches - 1].texture = texture, batches[nbatches - 1].mode = mode; return; }
    if (nbatches < MAX_BATCHES) batches[nbatches++] = (OverlayBatch){nverts, 0, texture, mode};
}

const OverlayBatch *overlay_batches(unsigned *count) {
    if (!nbatches) { batches[0] = (OverlayBatch){0, nverts, 0, OVERLAY_GLYPHS}; *count = nverts ? 1 : 0; return batches; }
    for (unsigned i = 0; i < nbatches; i++) batches[i].count = (i + 1 < nbatches ? batches[i + 1].first : nverts) - batches[i].first;
    *count = nbatches;
    return batches;
}

#define MAX_TEXTURES 256
static struct Tex { int id, format; unsigned w, h; void *data; size_t size; } textures[MAX_TEXTURES];
static int next_id = 1, dead[MAX_TEXTURES];
static unsigned dead_head, dead_tail;
static SRWLOCK tex_lock = SRWLOCK_INIT;

int overlay_texture_add(int format, unsigned w, unsigned h, const void *data, size_t size) {
    void *copy = malloc(size ? size : 1);
    if (!copy) return 0;
    memcpy(copy, data, size);
    int id = 0;
    AcquireSRWLockExclusive(&tex_lock);
    for (int i = 0; i < MAX_TEXTURES && !id; i++)
        if (!textures[i].id) {
            id = next_id++;
            if (next_id <= 0) next_id = 1;
            textures[i] = (struct Tex){id, format, w, h, copy, size};
        }
    ReleaseSRWLockExclusive(&tex_lock);
    if (!id) free(copy);
    return id;
}

static struct Tex *tex_of(int id) {   /* (the lock held) */
    for (int i = 0; i < MAX_TEXTURES; i++) if (textures[i].id == id && id) return &textures[i];
    return NULL;
}

void overlay_texture_free(int id) {
    AcquireSRWLockExclusive(&tex_lock);
    struct Tex *t = tex_of(id);
    if (t) {
        free(t->data);
        memset(t, 0, sizeof *t);
        if (dead_head - dead_tail < MAX_TEXTURES) dead[dead_head++ % MAX_TEXTURES] = id;
    }
    ReleaseSRWLockExclusive(&tex_lock);
}

int overlay_texture_take(int id, int *format, unsigned *w, unsigned *h, void **data, size_t *size) {
    AcquireSRWLockExclusive(&tex_lock);
    struct Tex *t = tex_of(id);
    if (t) {
        *format = t->format, *w = t->w, *h = t->h, *data = t->data, *size = t->size;
        t->data = NULL, t->size = 0;
    }
    ReleaseSRWLockExclusive(&tex_lock);
    return t != NULL;
}

int overlay_texture_dead(void) {
    AcquireSRWLockExclusive(&tex_lock);
    int id = dead_tail != dead_head ? dead[dead_tail++ % MAX_TEXTURES] : 0;
    ReleaseSRWLockExclusive(&tex_lock);
    return id;
}

/* The glyphs: drawn white on black by GDI, kept as coverage in a one-channel texture. (Linux:
 * the same drawing in DejaVu Sans Mono Bold, a free font, kept in runtime/linux/overlay_font.h -
 * tools/linux/make_overlay_font.py writes it again.) */
#ifndef _WIN32
#include "overlay_font.h"
#endif
int overlay_atlas(unsigned char coverage[ATLAS_W * ATLAS_H]) {
#ifdef _WIN32
    HDC dc = CreateCompatibleDC(NULL);
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader = (BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER), ATLAS_W, -ATLAS_H, 1, 32, BI_RGB};
    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp) { DeleteDC(dc); return 0; }
    HGDIOBJ old_bmp = SelectObject(dc, bmp);
    HFONT font = CreateFontW(-20, 0, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                             FIXED_PITCH | FF_MODERN, L"Consolas");
    HGDIOBJ old_font = SelectObject(dc, font);
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkColor(dc, RGB(0, 0, 0));
    SetBkMode(dc, OPAQUE);
    for (int c = 32; c < 127; c++) {
        char ch = (char)c;
        TextOutA(dc, (c - 32) % COLS * CELL_W, (c - 32) / COLS * CELL_H + 1, &ch, 1);
    }
    GdiFlush();
    const unsigned *px = bits;
    for (int i = 0; i < ATLAS_W * ATLAS_H; i++) coverage[i] = (unsigned char)(px[i] >> 16);   /* red */
#else
    memcpy(coverage, overlay_font, ATLAS_W * ATLAS_H);
#endif
    /* each cell's first row empty: the glyphs are drawn from its second, and '_' reaches past its cell into
     * the next row's ('o' had a bar over it); the empty row also keeps scaled text from the cell above */
    for (int c = 0; c < 127 - 32; c++) memset(coverage + (c / COLS * CELL_H) * ATLAS_W + c % COLS * CELL_W, 0, CELL_W);
    int solid = 127 - 32;
    for (int y = 0; y < CELL_H; y++) memset(coverage + (solid / COLS * CELL_H + y) * ATLAS_W + solid % COLS * CELL_W, 255, CELL_W);
#ifdef _WIN32
    SelectObject(dc, old_font);
    SelectObject(dc, old_bmp);
    DeleteObject(font);
    DeleteObject(bmp);
    DeleteDC(dc);
#endif
    return 1;
}

/* ---- drawing ------------------------------------------------------------------------- */
static void quad(float x, float y, float w, float h, int cell, unsigned color) {
    if (nverts + 6 > MAX_QUADS * 6) return;
    float u0 = (float)(cell % COLS * CELL_W) / ATLAS_W, v0 = (float)(cell / COLS * CELL_H) / ATLAS_H;
    float u1 = u0 + (float)CELL_W / ATLAS_W, v1 = v0 + (float)CELL_H / ATLAS_H;
    if (cell == 127 - 32) { u0 = u1 = u0 + 0.5f * CELL_W / ATLAS_W; v0 = v1 = v0 + 0.5f * CELL_H / ATLAS_H; }   /* solid: its middle */
    OverlayVertex a = {x, y, u0, v0, color}, b = {x + w, y, u1, v0, color}, c = {x, y + h, u0, v1, color}, d = {x + w, y + h, u1, v1, color};
    OverlayVertex *o = &verts[nverts];
    o[0] = a; o[1] = b; o[2] = c; o[3] = c; o[4] = b; o[5] = d;
    nverts += 6;
}
static void rect(float x, float y, float w, float h, unsigned color) { quad(x, y, w, h, 127 - 32, color); }

#define RGBA(r, g, b, a) ((unsigned)(r) | (unsigned)(g) << 8 | (unsigned)(b) << 16 | (unsigned)(a) << 24)

/* Text at (x, y), one line per '\n'; returns the y below it. */
static float text(float x, float y, unsigned color, const char *s) {
    float cx = x;
    for (; *s; s++) {
        if (*s == '\n') { cx = x; y += CELL_H; continue; }
        int c = (unsigned char)*s;
        if (c > 32 && c < 127) {
            quad(cx + 1, y + 1, CELL_W, CELL_H, c - 32, RGBA(0, 0, 0, 200));   /* shadow */
            quad(cx, y, CELL_W, CELL_H, c - 32, color);
        }
        cx += CELL_W;
    }
    return y + CELL_H;
}

static int lines_of(const char *s, int *widest) {
    int n = 1, w = 0, cur = 0;
    for (; *s; s++) { if (*s == '\n') { n++; cur = 0; } else if (++cur > w) w = cur; }
    *widest = w;
    return n;
}

/* ---- the frame ---------------------------------------------------------------------- */
static double history[HISTORY];   /* milliseconds per frame, newest at [head - 1] */
static unsigned head, filled;

int overlay_build_present(int show, const char *detail) {
    static LARGE_INTEGER freq, last;
    LARGE_INTEGER now;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    if (last.QuadPart) {
        history[head] = (double)(now.QuadPart - last.QuadPart) * 1000.0 / (double)freq.QuadPart;
        head = (head + 1) % HISTORY;
        if (filled < HISTORY) filled++;
    }
    last = now;
    if (!show) return 0;

    /* the last second: frames, slowest and fastest */
    double total = 0, worst = 0, best = 1e9;
    unsigned frames = 0;
    for (unsigned i = 0; i < filled && total < 1000.0; i++) {
        double ms = history[(head + HISTORY - 1 - i) % HISTORY];
        total += ms; frames++;
        if (ms > worst) worst = ms;
        if (ms < best) best = ms;
    }
    double fps = total > 0 ? frames * 1000.0 / total : 0, last_ms = filled ? history[(head + HISTORY - 1) % HISTORY] : 0;
    reset();
    char line[256];
    float x = 16, y = 16, gw = 2.0f * HISTORY, gh = 100;   /* graph: 2 px a frame; 100 px = 50 ms */
    int detail_w = 0, detail_lines = detail ? lines_of(detail, &detail_w) : 0;
    float panel_w = gw + 16, panel_h = 2 * CELL_H + 8 + gh + 12 + detail_lines * CELL_H;
    if (detail_w * CELL_W + 16 > panel_w) panel_w = (float)(detail_w * CELL_W + 16);
    rect(x - 8, y - 6, panel_w, panel_h, RGBA(0, 0, 0, 150));
    unsigned fps_color = fps >= 57 ? RGBA(120, 255, 120, 255) : fps >= 45 ? RGBA(255, 230, 90, 255) : RGBA(255, 100, 90, 255);
    snprintf(line, sizeof line, "%5.1f FPS  %5.1f ms", fps, last_ms);
    y = text(x, y, fps_color, line);
    snprintf(line, sizeof line, "last second: %.1f-%.1f ms", frames ? best : 0, worst);
    y = text(x, y, RGBA(230, 230, 230, 255), line);
    y += 6;
    /* the graph: a bar per frame, its height its time; lines at 60 and 30 frames a second */
    float scale = gh / 50.0f;
    rect(x, y, gw, gh, RGBA(20, 20, 20, 160));
    for (unsigned i = 0; i < filled; i++) {
        double ms = history[(head + HISTORY - filled + i) % HISTORY];
        float bh = (float)(ms > 50 ? 50 : ms) * scale;
        unsigned c = ms <= 17.5 ? RGBA(90, 220, 90, 230) : ms <= 34 ? RGBA(240, 210, 60, 230) : RGBA(240, 70, 60, 240);
        rect(x + gw - 2.0f * (filled - i), y + gh - bh, 2, bh, c);
    }
    rect(x, y + gh - 16.67f * scale, gw, 1, RGBA(255, 255, 255, 140));
    rect(x, y + gh - 33.33f * scale, gw, 1, RGBA(255, 255, 255, 70));
    y += gh + 6;
    if (detail) text(x, y, RGBA(210, 225, 255, 255), detail);
    return 1;
}

/* The start-up's shader screen (gpu_precompile.c): a title, a bar of done out of total (none
 * while total is 0), a line under it and the way out, centred in the w x h back buffer. */
void overlay_build_progress(unsigned w, unsigned h, const char *title, unsigned done, unsigned total, const char *status) {
    reset();
    float bw = w * 0.6f < 360 ? 360 : w * 0.6f, bh = 18, x = (w - bw) / 2, y = h / 2.0f - 2 * CELL_H;
    if (bw > w - 32.0f) { bw = w - 32.0f; x = 16; }
    text((w - (float)strlen(title) * CELL_W) / 2, y, RGBA(240, 240, 240, 255), title);
    y += CELL_H + 12;
    rect(x, y, bw, bh, RGBA(60, 60, 64, 255));
    if (total) {
        float f = done >= total ? 1.0f : (float)done / total;
        rect(x, y, bw * f, bh, RGBA(90, 200, 110, 255));
    }
    y += bh + 12;
    if (status) text((w - (float)strlen(status) * CELL_W) / 2, y, RGBA(210, 210, 210, 255), status);
    y += CELL_H + 6;
    static const char hint[] = "Esc: play now";
    text((w - (float)(sizeof hint - 1) * CELL_W) / 2, y, RGBA(150, 150, 150, 255), hint);
}

/* ---- the start-up menu's drawing ------------------------------------------------------------
 * Shapes from the solid cell, each vertex its own colour: gradients, rounded boxes (a scanline a
 * row of their corners, its ends' pixels partly covered), soft shadows and glows (fans fading out),
 * and small icons from triangles. */
#define SOLID (127 - 32)
#define PI_F 3.14159265f

static void vtx(float x, float y, unsigned color) {
    float u = (SOLID % COLS * CELL_W + 0.5f * CELL_W) / ATLAS_W, v = (SOLID / COLS * CELL_H + 0.5f * CELL_H) / ATLAS_H;
    verts[nverts++] = (OverlayVertex){x, y, u, v, color};
}
static void tri(float x0, float y0, unsigned c0, float x1, float y1, unsigned c1, float x2, float y2, unsigned c2) {
    if (nverts + 3 > MAX_QUADS * 6) return;
    vtx(x0, y0, c0); vtx(x1, y1, c1); vtx(x2, y2, c2);
}
/* Pictures: a triangle of a texture's (u, v), or a w x h rectangle of all of it, times color, as it is
 * or in greys (mode); the glyphs again after it */
static void image_tri(float x0, float y0, float u0, float v0, float x1, float y1, float u1, float v1, float x2, float y2, float u2, float v2,
                      int tex, int mode, unsigned color) {
    if (!tex || nverts + 3 > MAX_QUADS * 6) return;
    batch(tex, mode);
    verts[nverts++] = (OverlayVertex){x0, y0, u0, v0, color};
    verts[nverts++] = (OverlayVertex){x1, y1, u1, v1, color};
    verts[nverts++] = (OverlayVertex){x2, y2, u2, v2, color};
    batch(0, OVERLAY_GLYPHS);
}
static void image(float x, float y, float w, float h, int tex, int mode, unsigned color) {
    image_tri(x, y, 0, 0, x + w, y, 1, 0, x, y + h, 0, 1, tex, mode, color);
    image_tri(x, y + h, 0, 1, x + w, y, 1, 0, x + w, y + h, 1, 1, tex, mode, color);
}
/* The part of a tw x th picture that covers a w x h box as uv's: centred across, and up and down
 * cut around the height at (0 the top, 0.5 the middle: where a portrait's face is) */
static void cover_uv(float w, float h, unsigned tw, unsigned th, float at, float uv[4]) {
    float box = w / h, pic = th ? (float)tw / th : 1;
    uv[0] = 0, uv[1] = 0, uv[2] = 1, uv[3] = 1;
    if (pic > box) { float k = box / pic; uv[0] = (1 - k) / 2, uv[2] = uv[0] + k; }
    else if (pic < box) {
        float k = pic / box;
        uv[1] = at - k / 2;
        if (uv[1] < 0) uv[1] = 0;
        if (uv[1] > 1 - k) uv[1] = 1 - k;
        uv[3] = uv[1] + k;
    }
}

static int (*pic_fn)(const char *key, unsigned *w, unsigned *h, int *failed);
void overlay_menu_pictures(int (*pic)(const char *key, unsigned *w, unsigned *h, int *failed)) { pic_fn = pic; }
/* A picture's texture by its key (0: none, or not yet) */
static int picture_or(const char *key, unsigned *w, unsigned *h, int *failed) {   /* (*failed: it cannot be had) */
    *w = *h = 0, *failed = 1;
    return pic_fn && key && *key ? pic_fn(key, w, h, failed) : 0;
}
static int picture(const char *key, unsigned *w, unsigned *h) { int failed; return picture_or(key, w, h, &failed); }
/* All of a tw x th picture inside a w x h box, centred */
static void image_fit(float x, float y, float w, float h, int tex, unsigned tw, unsigned th, int mode, unsigned color) {
    float k = th && tw ? fminf(w / tw, h / th) : 1, iw = tw * k, ih = th * k;
    image(x + (w - iw) / 2, y + (h - ih) / 2, iw, ih, tex, mode, color);
}

/* A solid quad, a colour a corner: top left, top right, bottom left, bottom right */
static void quad4(float x, float y, float w, float h, unsigned tl, unsigned tr, unsigned bl, unsigned br) {
    if (w <= 0 || h <= 0) return;
    tri(x, y, tl, x + w, y, tr, x, y + h, bl);
    tri(x, y + h, bl, x + w, y, tr, x + w, y + h, br);
}
static unsigned chan(unsigned c, int s) { return c >> s & 255; }
static unsigned mix(unsigned a, unsigned b, float t) {
    if (t <= 0) return a;
    if (t >= 1) return b;
    unsigned out = 0;
    for (int s = 0; s < 32; s += 8) out |= (unsigned)(chan(a, s) + (chan(b, s) - (float)chan(a, s)) * t + 0.5f) << s;
    return out;
}
static unsigned fade(unsigned c, float f) {   /* its alpha times f */
    float a = chan(c, 24) * (f < 0 ? 0 : f > 1 ? 1 : f);
    return (c & 0xFFFFFFu) | (unsigned)(a + 0.5f) << 24;
}
static void vgrad(float x, float y, float w, float h, unsigned top, unsigned bottom) { quad4(x, y, w, h, top, top, bottom, bottom); }
static void hgrad(float x, float y, float w, float h, unsigned left, unsigned right) { quad4(x, y, w, h, left, right, left, right); }

/* A rounded box, r its corners' radius, its colour top to bottom */
static void rbox(float x, float y, float w, float h, float r, unsigned top, unsigned bottom) {
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int rows = (int)ceilf(r);
    for (int i = 0; i < rows; i++) {
        float dy = r - (i + 0.5f), d = r - sqrtf(r * r - dy * dy > 0 ? r * r - dy * dy : 0);   /* (the inset of this scanline) */
        for (int bottom_half = 0; bottom_half < 2; bottom_half++) {
            float sy = bottom_half ? y + h - i - 1 : y + i;
            unsigned c = mix(top, bottom, (sy + 0.5f - y) / h);
            float l = x + d, rr = x + w - d, li = ceilf(l), ri = floorf(rr);
            if (ri > li) quad4(li, sy, ri - li, 1, c, c, c, c);
            if (li - l > 0.01f) quad4(li - 1, sy, 1, 1, fade(c, li - l), fade(c, li - l), fade(c, li - l), fade(c, li - l));   /* (the end's pixel, partly) */
            if (rr - ri > 0.01f) quad4(ri, sy, 1, 1, fade(c, rr - ri), fade(c, rr - ri), fade(c, rr - ri), fade(c, rr - ri));
        }
    }
    vgrad(x, y + rows, w, h - 2 * rows, mix(top, bottom, rows / h), mix(top, bottom, 1 - rows / h));
}
/* A rounded box with a border of 1 px: border, then fill */
static void rbox_border(float x, float y, float w, float h, float r, unsigned border, unsigned top, unsigned bottom) {
    rbox(x, y, w, h, r, border, border);
    rbox(x + 1, y + 1, w - 2, h - 2, r - 1, top, bottom);
}

/* A soft shadow or glow around the box (x, y, w, h): color inside, fading out over s px */
static void soft(float x, float y, float w, float h, float s, unsigned color) {
    unsigned out = fade(color, 0);
    quad4(x, y, w, h, color, color, color, color);
    vgrad(x, y - s, w, s, out, color);
    vgrad(x, y + h, w, s, color, out);
    hgrad(x - s, y, s, h, out, color);
    hgrad(x + w, y, s, h, color, out);
    const float cx[4] = {x, x + w, x, x + w}, cy[4] = {y, y, y + h, y + h}, a0[4] = {PI_F, 1.5f * PI_F, 0.5f * PI_F, 0};
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < 8; i++) {
            float a = a0[k] + i * (PI_F / 2) / 8, b = a + (PI_F / 2) / 8;
            tri(cx[k], cy[k], color, cx[k] + cosf(a) * s, cy[k] + sinf(a) * s, out, cx[k] + cosf(b) * s, cy[k] + sinf(b) * s, out);
        }
}
static void disc(float cx, float cy, float r, unsigned color) {   /* (its rim smoothed by a fading ring) */
    unsigned out = fade(color, 0);
    for (int i = 0; i < 24; i++) {
        float a = i * 2 * PI_F / 24, b = a + 2 * PI_F / 24;
        tri(cx, cy, color, cx + cosf(a) * r, cy + sinf(a) * r, color, cx + cosf(b) * r, cy + sinf(b) * r, color);
        tri(cx + cosf(a) * r, cy + sinf(a) * r, color, cx + cosf(a) * (r + 1), cy + sinf(a) * (r + 1), out, cx + cosf(b) * r, cy + sinf(b) * r, color);
        tri(cx + cosf(b) * r, cy + sinf(b) * r, color, cx + cosf(a) * (r + 1), cy + sinf(a) * (r + 1), out, cx + cosf(b) * (r + 1), cy + sinf(b) * (r + 1), out);
    }
}
static void line(float x0, float y0, float x1, float y1, float t, unsigned c) {   /* t px thick */
    float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy);
    if (l <= 0) return;
    float nx = -dy / l * t / 2, ny = dx / l * t / 2;
    tri(x0 + nx, y0 + ny, c, x1 + nx, y1 + ny, c, x0 - nx, y0 - ny, c);
    tri(x0 - nx, y0 - ny, c, x1 + nx, y1 + ny, c, x1 - nx, y1 - ny, c);
}

/* Text: at whole pixels, size times the font's, coloured top to bottom, with a shadow (shadow's alpha; 0: none) */
static float text_ex(float x, float y, float size, float spacing, unsigned top, unsigned bottom, int shadow, const char *s) {
    x = floorf(x + 0.5f);
    y = floorf(y + 0.5f);
    float cw = CELL_W * size, ch = CELL_H * size;
    for (; *s; s++) {
        int c = (unsigned char)*s;
        if (c > 32 && c < 127 && nverts + 12 <= MAX_QUADS * 6) {
            float u0 = (float)((c - 32) % COLS * CELL_W) / ATLAS_W, v0 = (float)((c - 32) / COLS * CELL_H) / ATLAS_H;
            float u1 = u0 + (float)CELL_W / ATLAS_W, v1 = v0 + (float)CELL_H / ATLAS_H;
            for (int pass = shadow ? 0 : 1; pass < 2; pass++) {
                float o = pass ? 0 : (size > 1.4f ? 2 : 1);
                unsigned t = pass ? top : RGBA(0, 0, 0, shadow), b = pass ? bottom : RGBA(0, 0, 0, shadow);
                OverlayVertex a = {x + o, y + o, u0, v0, t}, bb = {x + o + cw, y + o, u1, v0, t}, cc = {x + o, y + o + ch, u0, v1, b},
                              d = {x + o + cw, y + o + ch, u1, v1, b};
                OverlayVertex *v = &verts[nverts];
                v[0] = a; v[1] = bb; v[2] = cc; v[3] = cc; v[4] = bb; v[5] = d;
                nverts += 6;
            }
        }
        x += cw + spacing;
    }
    return x;
}
static float text_w(const char *s, float size, float spacing) { size_t n = strlen(s); return n ? n * (CELL_W * size + spacing) - spacing : 0; }
static void text_c(float cx, float y, float size, float spacing, unsigned color, const char *s) {   /* centred on cx */
    text_ex(cx - text_w(s, size, spacing) / 2, y, size, spacing, color, color, 170, s);
}
/* s cut to fit max px (its end "..."), into out */
static const char *fit(const char *s, float max, char *out, size_t n) {
    size_t can = max > 0 ? (size_t)(max / CELL_W) : 0, l = strlen(s);
    if (l <= can) return s;
    if (can < 4) can = 4;
    snprintf(out, n, "%.*s...", (int)(can - 3), s);
    return out;
}

static void icon_warning(float cx, float cy, float s, unsigned c) {
    tri(cx, cy - s * 0.62f, c, cx + s * 0.62f, cy + s * 0.5f, c, cx - s * 0.62f, cy + s * 0.5f, c);
    rbox(cx - 1.5f, cy - s * 0.22f, 3, s * 0.42f, 1.5f, RGBA(30, 20, 0, 255), RGBA(30, 20, 0, 255));
    disc(cx, cy + s * 0.33f, 1.6f, RGBA(30, 20, 0, 255));
}
static void icon_ok(float cx, float cy, float s, unsigned c) {
    disc(cx, cy, s * 0.5f, c);
    unsigned k = RGBA(8, 40, 20, 255);
    line(cx - s * 0.24f, cy + s * 0.02f, cx - s * 0.06f, cy + s * 0.2f, 2.4f, k);
    line(cx - s * 0.07f, cy + s * 0.2f, cx + s * 0.26f, cy - s * 0.18f, 2.4f, k);
}
static void icon_info(float cx, float cy, float s, unsigned c) {
    disc(cx, cy, s * 0.5f, c);
    unsigned k = RGBA(14, 18, 34, 255);
    disc(cx, cy - s * 0.22f, 1.6f, k);
    rbox(cx - 1.4f, cy - s * 0.06f, 2.8f, s * 0.32f, 1.4f, k, k);
}
static void icon_lock(float x, float y, float s, unsigned c) {
    float w = s * 0.75f;
    line(x + w * 0.22f, y + s * 0.48f, x + w * 0.22f, y + s * 0.22f, 2, c);
    line(x + w * 0.78f, y + s * 0.48f, x + w * 0.78f, y + s * 0.22f, 2, c);
    line(x + w * 0.21f, y + s * 0.24f, x + w * 0.5f, y + s * 0.02f, 2, c);
    line(x + w * 0.5f, y + s * 0.02f, x + w * 0.79f, y + s * 0.24f, 2, c);
    rbox(x, y + s * 0.45f, w, s * 0.55f, 2, c, c);
}

/* The menu's colours: near black, dark greys, one green */
#define M_BG_TOP RGBA(13, 13, 16, 255)
#define M_BG_BOTTOM RGBA(7, 7, 9, 255)
#define M_PANEL RGBA(24, 25, 29, 252)
#define M_PANEL_EDGE RGBA(58, 61, 68, 255)
#define M_INNER RGBA(15, 16, 19, 255)
#define M_INNER_EDGE RGBA(34, 36, 41, 255)
#define M_ROW RGBA(27, 28, 32, 255)
#define M_ROW_EDGE RGBA(36, 38, 43, 255)
#define M_TEXT RGBA(226, 229, 234, 255)
#define M_DIM RGBA(150, 154, 162, 255)
#define M_GREEN RGBA(98, 226, 74, 255)
#define M_GREEN_DARK RGBA(18, 38, 18, 255)

/* A key: its cap, outlined */
static float keycap(float x, float y, const char *key) {
    float w = text_w(key, 1, 0) + 18, h = CELL_H + 8;
    rbox_border(x, y - 4, w, h, 7, RGBA(92, 96, 106, 255), RGBA(42, 44, 50, 255), RGBA(30, 32, 37, 255));
    text_ex(x + 9, y, 1, 0, M_TEXT, M_TEXT, 0, key);
    return w;
}

#define PAD_BUTTON (CELL_H + 8.0f)   /* a pad's face button in the hints: its width and height */
static void pad_button(float x, float mid, char kind, char where);

/* The footer's hints: '\t' between them; "key=what" a key and what it does (a key "^" kind where: a
 * pad's face button drawn, see pad_button), '!' first a warning,
 * '#' first a countdown's fraction left (a bar); else plain text. Its width (draw 0: only measured). */
static float *hint_rects;   /* (while set: each "key=what" hint drawn gives its place, x y w h, up to hint_max) */
static int hint_count, hint_max;
static float hints(float x, float y, const char *footer, int draw, float *countdown) {
    char buf[256];
    snprintf(buf, sizeof buf, "%s", footer);
    float cx = x;
    int first = 1;
    for (char *tok = buf, *next; tok; tok = next) {
        next = strchr(tok, '\t');
        if (next) *next++ = 0;
        if (!*tok) continue;
        if (*tok == '#') { if (countdown) *countdown = (float)atof(tok + 1); continue; }
        if (!first) cx += 48;
        first = 0;
        char *eq = strchr(tok, '=');
        if (*tok == '!') {
            if (draw) icon_warning(cx + 9, y + CELL_H / 2.0f, 16, RGBA(255, 196, 70, 255));
            cx += 24;
            if (draw) text_ex(cx, y, 1, 0, RGBA(255, 214, 120, 255), RGBA(255, 214, 120, 255), 0, tok + 1);
            cx += text_w(tok + 1, 1, 0);
        } else if (eq && eq != tok) {
            *eq = 0;
            float x0 = cx;
            if (tok[0] == '^' && tok[1] && tok[2]) {   /* (a pad's button) */
                if (draw) pad_button(cx, y + CELL_H / 2.0f, tok[1], tok[2]);
                cx += PAD_BUTTON;
            } else if (draw) cx += keycap(cx, y, tok);
            else cx += text_w(tok, 1, 0) + 18;
            cx += 6;
            if (draw) text_ex(cx, y, 1, 0, M_DIM, M_DIM, 0, ":");
            cx += CELL_W + 12;
            if (draw) text_ex(cx, y, 1, 0, RGBA(196, 200, 208, 255), RGBA(196, 200, 208, 255), 0, eq + 1);
            cx += text_w(eq + 1, 1, 0);
            if (draw && hint_rects && hint_count < hint_max) {
                float *r = hint_rects + 4 * hint_count++;
                r[0] = x0 - 6, r[1] = y - 8, r[2] = cx - x0 + 12, r[3] = CELL_H + 16;
            }
        } else {
            if (draw) text_ex(cx, y, 1, 0, RGBA(196, 200, 208, 255), RGBA(196, 200, 208, 255), 0, tok);
            cx += text_w(tok, 1, 0);
        }
    }
    return cx - x;
}

static int over_game;   /* overlay_menu_over: the menu drawn over the game's picture */
void overlay_menu_over(int on) { over_game = on; }

/* The screen behind the menu: plain, near black, its edges a little darker - or over the game, the
 * game's picture dimmed */
static void backdrop(float w, float h) {
    if (over_game) { quad4(0, 0, w, h, RGBA(0, 0, 0, 175), RGBA(0, 0, 0, 175), RGBA(0, 0, 0, 205), RGBA(0, 0, 0, 205)); return; }
    vgrad(0, 0, w, h, M_BG_TOP, M_BG_BOTTOM);
    unsigned dark = RGBA(0, 0, 0, 90), none = RGBA(0, 0, 0, 0);
    hgrad(0, 0, w * 0.15f, h, dark, none);
    hgrad(w * 0.85f, 0, w * 0.15f, h, none, dark);
}

/* A box with a border t px thick: border, then fill */
static void rbox_edge(float x, float y, float w, float h, float r, float t, unsigned border, unsigned fill) {
    rbox(x, y, w, h, r, border, border);
    rbox(x + t, y + t, w - 2 * t, h - 2 * t, r - t > 0 ? r - t : 0, fill, fill);
}

/* A skin over another (mod-slot-overlap-and-split): two squares, the one behind an outline, the one in
 * front filled - its own color (OVERLAP_C), not the warning's amber nor the problem's red */
#define OVERLAP_C RGBA(150, 140, 255, 255)
static void icon_overlap(float cx, float cy, float s, unsigned c) {
    float b = s * 0.62f, o = s * 0.19f, x0 = cx - o - b / 2, y0 = cy - o - b / 2, t = s > 16 ? 2 : 1.6f;
    line(x0, y0, x0 + b, y0, t, c);
    line(x0, y0, x0, y0 + b, t, c);
    line(x0 + b, y0, x0 + b, y0 + o * 2, t, c);   /* (behind the front one: only what shows) */
    line(x0, y0 + b, x0 + o * 2, y0 + b, t, c);
    rbox(cx + o - b / 2, cy + o - b / 2, b, b, s * 0.12f, c, c);
}

/* ---- the Network page's list of rooms ---- */
static void ring(float cx, float cy, float rx, float ry, float t, unsigned c) {   /* an ellipse's outline, t px thick */
    for (int i = 0; i < 32; i++) {
        float a = i * 2 * PI_F / 32, b = a + 2 * PI_F / 32;
        line(cx + cosf(a) * rx, cy + sinf(a) * ry, cx + cosf(b) * rx, cy + sinf(b) * ry, t, c);
    }
}
/* A pad's face button, PAD_BUTTON across, its left end at x and its middle at mid: kind X (Xbox and
 * most pads: A B X Y on coloured buttons), P (PlayStation: cross, circle, square, triangle) or N
 * (Nintendo: B A Y X, by position); where S, E, W or N, the button's place in the diamond - or M (the
 * pad's Start: Xbox Menu, PlayStation OPTIONS, Nintendo +) or V (its Select: View, Create, -), drawn by
 * pad_middle */
static void pad_middle(float cx, float mid, float r, char kind, char where, int shadow);
static void pad_face(float cx, float mid, float r, char kind, char where, int shadow) {
    if (where == 'M' || where == 'V') { pad_middle(cx, mid, r, kind, where, shadow); return; }
    int at = where == 'S' ? 0 : where == 'E' ? 1 : where == 'W' ? 2 : 3;
    float ts = r / (PAD_BUTTON / 2);   /* (the letters' size) */
    if (shadow) soft(cx - r * 0.5f, mid - r * 0.4f, r, r, 6, RGBA(0, 0, 0, 70));
    if (kind == 'P') {
        static const unsigned SYMBOL[4] = {RGBA(128, 176, 240, 255), RGBA(240, 112, 112, 255), RGBA(228, 136, 208, 255), RGBA(96, 212, 176, 255)};
        unsigned c = SYMBOL[at];
        float lw = 3 * ts < 2 ? 2 : 3 * ts;
        disc(cx, mid, r, RGBA(118, 122, 132, 255));
        disc(cx, mid, r - 2, RGBA(36, 38, 44, 255));
        float s = r * 0.42f;
        if (at == 0) { line(cx - s, mid - s, cx + s, mid + s, lw, c); line(cx - s, mid + s, cx + s, mid - s, lw, c); }
        else if (at == 1) { disc(cx, mid, s * 1.1f + lw * 0.45f, c); disc(cx, mid, s * 1.1f - lw * 0.45f, RGBA(36, 38, 44, 255)); }
        else if (at == 2) {
            line(cx - s, mid - s, cx + s, mid - s, lw, c); line(cx + s, mid - s, cx + s, mid + s, lw, c);
            line(cx + s, mid + s, cx - s, mid + s, lw, c); line(cx - s, mid + s, cx - s, mid - s, lw, c);
        } else {
            float t = s * 1.15f;
            line(cx, mid - t, cx + t, mid + t * 0.75f, lw, c); line(cx + t, mid + t * 0.75f, cx - t, mid + t * 0.75f, lw, c);
            line(cx - t, mid + t * 0.75f, cx, mid - t, lw, c);
        }
        return;
    }
    static const char XBOX[4] = {'A', 'B', 'X', 'Y'}, NINTENDO[4] = {'B', 'A', 'Y', 'X'};
    char letter[2] = {kind == 'N' ? NINTENDO[at] : XBOX[at], 0};
    float lx = cx - CELL_W * ts / 2, ly = mid - CELL_H * ts / 2;
    if (kind == 'N') {   /* (dark buttons, white letters) */
        disc(cx, mid, r, RGBA(150, 154, 164, 255));
        disc(cx, mid, r - 2, RGBA(44, 46, 52, 255));
        text_ex(lx, ly, ts, 0, RGBA(246, 247, 250, 255), RGBA(246, 247, 250, 255), 0, letter);
        return;
    }
    static const unsigned FILL[4] = {RGBA(84, 178, 64, 255), RGBA(222, 64, 56, 255), RGBA(48, 120, 226, 255), RGBA(236, 182, 28, 255)};
    disc(cx, mid, r, FILL[at]);
    disc(cx, mid - 1, r - 3 * ts, mix(FILL[at], RGBA(255, 255, 255, 255), 0.12f));
    text_ex(lx, ly, ts, 0, RGBA(255, 255, 255, 255), RGBA(240, 240, 240, 255), 110, letter);
}

/* A pad's middle buttons, in a coloured ring so they stand out (Start: the one that plays): Xbox's
 * Menu (three lines) and View (two boxes), PlayStation's OPTIONS and Create (a pill, lines or a dot
 * in it), Nintendo's + and - */
static void pad_middle(float cx, float mid, float r, char kind, char where, int shadow) {
    int start = where == 'M';
    unsigned ring_c = kind == 'P' ? RGBA(70, 140, 236, 255) : kind == 'N' ? RGBA(232, 52, 52, 255) : RGBA(84, 178, 64, 255);
    if (!start) ring_c = mix(ring_c, RGBA(120, 124, 134, 255), 0.6f);
    unsigned body = RGBA(36, 38, 44, 255), mark = RGBA(246, 247, 250, 255);
    float lw = r * 0.16f < 2 ? 2 : r * 0.16f;
    if (shadow) soft(cx - r * 0.5f, mid - r * 0.4f, r, r, 6, RGBA(0, 0, 0, 70));
    if (kind == 'P') {   /* (a pill) */
        float w = r * 1.9f, h = r * 1.25f;
        rbox(cx - w / 2, mid - h / 2, w, h, h / 2, ring_c, ring_c);
        rbox(cx - w / 2 + 2.5f, mid - h / 2 + 2.5f, w - 5, h - 5, h / 2 - 2.5f, body, body);
        if (start) for (int i = -1; i <= 1; i++) line(cx - r * 0.42f, mid + i * r * 0.24f, cx + r * 0.42f, mid + i * r * 0.24f, lw * 0.8f, mark);
        else disc(cx, mid, r * 0.16f, mark);
        return;
    }
    disc(cx, mid, r, ring_c);
    disc(cx, mid, r - 3, body);
    float s = r * 0.42f;
    if (kind == 'N') {   /* (+ or -) */
        line(cx - s, mid, cx + s, mid, lw * 1.2f, mark);
        if (start) line(cx, mid - s, cx, mid + s, lw * 1.2f, mark);
        return;
    }
    if (start) for (int i = -1; i <= 1; i++) line(cx - s, mid + i * s * 0.6f, cx + s, mid + i * s * 0.6f, lw, mark);
    else {   /* (View: two boxes, one over the other) */
        float b = s * 0.95f;
        line(cx - s, mid - s * 0.6f, cx - s + b, mid - s * 0.6f, lw * 0.7f, mark);
        line(cx - s, mid - s * 0.6f, cx - s, mid - s * 0.6f + b, lw * 0.7f, mark);
        rbox(cx - s * 0.35f, mid - s * 0.2f, b, b, 1, mark, mark);
    }
}

static void pad_button(float x, float mid, char kind, char where) { pad_face(x + PAD_BUTTON / 2, mid, PAD_BUTTON / 2, kind, where, 1); }

static void icon_globe(float cx, float cy, float r, unsigned c) {
    ring(cx, cy, r, r, 2.2f, c);
    ring(cx, cy, r * 0.42f, r, 2, c);
    line(cx, cy - r, cx, cy + r, 2, c);
    line(cx - r, cy, cx + r, cy, 2, c);
    float y = r * 0.5f, x = sqrtf(r * r - y * y);
    line(cx - x, cy - y, cx + x, cy - y, 1.6f, c);
    line(cx - x, cy + y, cx + x, cy + y, 1.6f, c);
}
/* Two arcs chasing each other, an arrowhead on each */
static void icon_refresh(float cx, float cy, float r, unsigned c) {
    for (int half = 0; half < 2; half++) {
        float a0 = half ? 0.15f * PI_F : 1.15f * PI_F, a1 = a0 + 0.72f * PI_F;
        for (int i = 0; i < 10; i++) {
            float a = a0 + (a1 - a0) * i / 10, b = a0 + (a1 - a0) * (i + 1) / 10;
            line(cx + cosf(a) * r, cy + sinf(a) * r, cx + cosf(b) * r, cy + sinf(b) * r, 2.4f, c);
        }
        float ex = cx + cosf(a1) * r, ey = cy + sinf(a1) * r, tx = -sinf(a1), ty = cosf(a1), nx = cosf(a1), ny = sinf(a1), s = r * 0.5f;
        tri(ex + tx * s, ey + ty * s, c, ex + nx * s * 0.75f, ey + ny * s * 0.75f, c, ex - nx * s * 0.75f, ey - ny * s * 0.75f, c);
    }
}
static void person(float cx, float top, float s, unsigned c) {   /* a head and shoulders, s px tall */
    disc(cx, top + s * 0.24f, s * 0.22f, c);
    float by = top + s, r = s * 0.42f;
    for (int i = 0; i < 12; i++) {
        float a = PI_F + i * PI_F / 12, b = a + PI_F / 12;
        tri(cx, by, c, cx + cosf(a) * r, by + sinf(a) * r * 1.05f, c, cx + cosf(b) * r, by + sinf(b) * r * 1.05f, c);
    }
}
static void icon_people(float x, float y, float s, unsigned c) {
    person(x + s * 0.72f, y, s * 0.85f, fade(c, 0.7f));
    person(x + s * 0.38f, y + s * 0.12f, s * 0.88f, c);
}
static void signal_bars(float x, float bottom, float h, int bars, unsigned on, unsigned off) {
    for (int i = 0; i < 4; i++) {
        float bh = h * (0.4f + 0.2f * i);
        rbox(x + i * 8, bottom - bh, 5, bh, 1.5f, i < bars ? on : off, i < bars ? on : off);
    }
}
static unsigned signal_color(char s) { return s == 'g' ? M_GREEN : s == 'y' ? RGBA(244, 186, 44, 255) : RGBA(112, 116, 124, 255); }

/* A square button with an icon (the heading's Refresh) */
static void icon_button(float x, float y, float s) {
    rbox_edge(x, y, s, s, 7, 1, RGBA(84, 88, 98, 255), RGBA(32, 34, 39, 255));
    icon_refresh(x + s / 2, y + s / 2, s * 0.26f, M_TEXT);
}

/* The heading: a globe, what the list is (label) and what it holds (sub), the Refresh button */
static void list_heading(float x, float y, float w, float h, const char *label, const char *sub) {
    char cut[200];
    rbox_edge(x, y, w, h, 5, 1, M_ROW_EDGE, RGBA(22, 23, 27, 255));
    rbox(x + 1, y + 1, h - 2, h - 2, 4, RGBA(30, 32, 37, 255), RGBA(30, 32, 37, 255));
    icon_globe(x + h / 2, y + h / 2, h * 0.28f, M_TEXT);
    float tx = x + h + 18, small = h < 60 ? 0.75f : 0.8f;
    char title[64];
    snprintf(title, sizeof title, "%s", label);
    int up = 1;
    for (char *p = title; *p; p++) { if (up && *p >= 'a' && *p <= 'z') *p -= 32; up = *p == ' '; }   /* (Title Case) */
    text_ex(tx, y + h / 2 - CELL_H - 1, 1, 0.5f, RGBA(240, 242, 246, 255), RGBA(240, 242, 246, 255), 0, title);
    float room = w - (tx - x) - MENU_ICON_BUTTON - 8;
    text_ex(tx, y + h / 2 + 3, small, 0, M_DIM, M_DIM, 0, fit(sub, room / small, cut, sizeof cut));
    float s = h - 16 < 48 ? h - 16 : 48;
    icon_button(x + w - 8 - s, y + (h - s) / 2, s);
}

/* A room (net_menu_value's '\7'): its signal, its name and the line under it, its players and Join */
static void list_room(float x, float y, float w, float h, int sel, const char *v) {
    char buf[200], cut[200];
    snprintf(buf, sizeof buf, "%s", v);
    char signal = buf[0], bars = buf[1], chosen = buf[2];
    char *field[5] = {0};
    char *p = strchr(buf, '\t');
    for (int i = 0; i < 5 && p; i++) {
        *p++ = 0;
        field[i] = p;
        p = strchr(p, '\t');
    }
    if (!field[4]) return;
    const char *name = field[0], *state = field[1], *players = field[3], *action = field[4];
    char *rest = field[2];
    int can = signal != 'o' && strcmp(action, "Full");
    unsigned sc = signal_color(signal);
    float mid = y + h / 2;

    if (sel) rbox_edge(x - 1, y - 1, w + 2, h + 2, 6, 3, M_GREEN, M_GREEN_DARK);
    else rbox_edge(x, y, w, h, 5, 1, M_ROW_EDGE, M_ROW);
    signal_bars(x + 22, mid + 13, 26, bars - '0', sc, signal == 'o' ? RGBA(64, 67, 74, 255) : fade(sc, 0.25f));

    /* the button, then the players, from the right */
    float bw = 140, bh = h - 18 < 44 ? h - 18 : 44, bx = x + w - 16 - bw, by = mid - bh / 2;
    if (can && sel) {
        rbox(bx, by, bw, bh, 6, RGBA(120, 236, 96, 255), RGBA(120, 236, 96, 255));
        rbox(bx + 2, by + 2, bw - 4, bh - 4, 5, RGBA(64, 176, 48, 255), RGBA(40, 140, 34, 255));
    } else if (can) rbox_edge(bx, by, bw, bh, 6, 2, RGBA(96, 100, 110, 255), RGBA(26, 27, 31, 255));
    else rbox_edge(bx, by, bw, bh, 6, 2, RGBA(50, 53, 60, 255), RGBA(22, 23, 27, 255));
    unsigned bc = can ? RGBA(244, 246, 250, 255) : RGBA(96, 100, 108, 255);
    text_ex(bx + (bw - text_w(action, 1, 1)) / 2, mid - CELL_H / 2.0f, 1, 1, bc, bc, can && sel ? 120 : 0, action);
    float px = bx - 24;
    if (*players) {
        px -= text_w(players, 1, 0);
        text_ex(px, mid - CELL_H / 2.0f, 1, 0, M_TEXT, M_TEXT, 0, players);
        px -= 8;
    }
    px -= 30;
    icon_people(px, mid - 12, 24, RGBA(196, 200, 208, 255));

    /* the name (a check when it is the address chosen), and under it: the state, then the rest */
    float tx = x + 72, room = px - 16 - tx, small = h < 60 ? 0.75f : 0.8f;
    unsigned nc = signal == 'o' ? RGBA(176, 180, 188, 255) : sel ? RGBA(255, 255, 255, 255) : RGBA(236, 238, 242, 255);
    float end = text_ex(tx, mid - CELL_H - 1, 1, 0.5f, nc, nc, 0, fit(name, room - 30, cut, sizeof cut));
    if (chosen == '*') icon_ok(end + 16, mid - CELL_H / 2.0f - 1, 18, M_GREEN);
    float sy = mid + 3, cx = tx;
    disc(cx + 5, sy + CELL_H * small / 2, 4.5f, sc);
    cx = text_ex(cx + 16, sy, small, 0, signal == 'o' ? M_DIM : sc, signal == 'o' ? M_DIM : sc, 0, state);
    for (char *part = rest, *next; part && *part; part = next) {
        next = strchr(part, '|');
        if (next) *next++ = 0;
        float pw = text_w(part, small, 0);
        if (cx + 20 + pw > tx + room) break;
        disc(cx + 9, sy + CELL_H * small / 2, 2, M_DIM);
        cx = text_ex(cx + 18, sy, small, 0, M_DIM, M_DIM, 0, part);
    }
}

/* The pages ('\b': this one, '\t', how many): Refresh on the left, < page / pages > in the values' column */
static void list_pages(float x, float y, float w, float h, float vx, float vw, int sel, const char *v) {
    (void)w;
    int page = atoi(v), pages = strchr(v, '\t') ? atoi(strchr(v, '\t') + 1) : 1;
    float bw = vx - x - 24, mid = y + h / 2;
    if (sel) rbox_edge(x - 1, y - 1, bw + 2, h + 2, 7, 3, M_GREEN, M_GREEN_DARK);
    else rbox_edge(x, y, bw, h, 6, 2, RGBA(84, 88, 98, 255), RGBA(28, 30, 34, 255));
    float lw = text_w("Refresh", 1, 0.5f), ix = x + (bw - lw - 34) / 2;
    icon_refresh(ix + 11, mid, 10, M_TEXT);
    text_ex(ix + 34, mid - CELL_H / 2.0f, 1, 0.5f, M_TEXT, M_TEXT, 0, "Refresh");
    char label[24];
    snprintf(label, sizeof label, "%d / %d", page, pages);
    float cx = vx + vw / 2, s = h - 6 < 40 ? h - 6 : 40, tw = text_w(label, 1, 1);
    unsigned ac = pages > 1 ? (sel ? RGBA(255, 255, 255, 255) : M_TEXT) : RGBA(84, 88, 96, 255);
    for (int side = 0; side < 2; side++) {
        float bx = side ? cx + tw / 2 + 24 : cx - tw / 2 - 24 - s;
        rbox_edge(bx, mid - s / 2, s, s, 6, 1, pages > 1 ? RGBA(84, 88, 98, 255) : RGBA(50, 53, 60, 255), RGBA(28, 30, 34, 255));
        text_ex(bx + (s - CELL_W) / 2, mid - CELL_H / 2.0f, 1, 0, ac, ac, 0, side ? ">" : "<");
    }
    text_ex(cx - tw / 2, mid - CELL_H / 2.0f, 1, 1, M_TEXT, M_TEXT, 0, label);
}

/* ---- the Controls page's picture of the pad ---- */
enum { P_SOUTH, P_EAST, P_WEST, P_NORTH, P_BACK, P_GUIDE, P_START, P_LSTICK, P_RSTICK, P_LSHOULDER, P_RSHOULDER,
       P_DPUP, P_DPDOWN, P_DPLEFT, P_DPRIGHT, P_LTRIGGER = 26, P_RTRIGGER, P_CONTROLS };   /* (pad_menu.h's PC_*) */
#define P_GREEN_GLOW RGBA(98, 226, 74, 70)

/* The console button a control presses, by its tag, in a small label at (x, y): its middle there, or
 * (side -1) its right end or (side 1) its left end */
static void pad_tag(float x, float y, int side, const char *tag, int lit) {
    if (!*tag) return;
    float s = 0.75f, w = text_w(tag, s, 0) + 14, h = CELL_H * s + 6;
    float left = side < 0 ? x - w : side > 0 ? x : x - w / 2;
    rbox_edge(left, y - h / 2, w, h, h / 2, 1, lit ? M_GREEN : RGBA(84, 88, 98, 255), lit ? RGBA(26, 60, 24, 255) : RGBA(30, 32, 37, 255));
    unsigned c = lit ? RGBA(214, 255, 200, 255) : RGBA(214, 218, 226, 255);
    text_ex(left + 7, y - CELL_H * s / 2, s, 0, c, c, 0, tag);
}

/* The sticks' test, in (x, y, w x h): each stick's whole travel as a circle, its dead zone the ring
 * inside, where the stick is (white) and what the game gets of it (green, past the dead zone and
 * stretched over the rest - hle_pad.c's stick()), in figures under it */
static void stick_test(float x, float y, float w, float h, const int dzs[2], const int axes[4], const int game[4], const int fix[2],
                       const int flash[2]) {
    float r = (w - 80) / 4, top = y + 56;
    if (r > (h - 76 - 3 * (CELL_H + 4) - 16) / 2) r = (h - 76 - 3 * (CELL_H + 4) - 16) / 2;   /* (its three lines of figures under it) */
    if (r < 40) r = 40;
    for (int side = 0; side < 2; side++) {
        float cx = x + w * (side ? 0.75f : 0.25f), cy = top + 20 + r;
        int dz = dzs[side];
        text_c(cx, top - 30, 1, 0, M_TEXT, side ? "Right stick" : "Left stick");
        disc(cx, cy, r + 2, RGBA(84, 88, 98, 255));
        disc(cx, cy, r, RGBA(26, 27, 31, 255));
        line(cx - r, cy, cx + r, cy, 1, RGBA(255, 255, 255, 26));
        line(cx, cy - r, cx, cy + r, 1, RGBA(255, 255, 255, 26));
        for (int q = 1; q < 4; q++) ring(cx, cy, r * q / 4, r * q / 4, 1, RGBA(255, 255, 255, 14));
        float rz = r * dz / 100.0f;
        if (dz > 0) { disc(cx, cy, rz, RGBA(240, 186, 60, 46)); ring(cx, cy, rz, rz, 2, RGBA(240, 186, 60, 230)); }
        float ax = axes[side * 2] / 32767.0f, ay = axes[side * 2 + 1] / 32767.0f, mag = sqrtf(ax * ax + ay * ay);
        if (mag > 1) { ax /= mag; ay /= mag; mag = 1; }
        /* what the game gets: the snapback fix's sticks (as the raw ones when it is off), past the dead zone */
        float bx = game[side * 2] / 32767.0f, by = game[side * 2 + 1] / 32767.0f, gm = sqrtf(bx * bx + by * by);
        if (gm > 1) { bx /= gm; by /= gm; gm = 1; }
        float out = gm * 100 <= dz || gm == 0 ? 0 : (gm - dz / 100.0f) / (1 - dz / 100.0f);
        float gx = gm > 0 ? bx / gm * out : 0, gy = gm > 0 ? by / gm * out : 0;
        if (out > 0) line(cx, cy, cx + gx * r, cy + gy * r, 3, RGBA(98, 226, 74, 200));
        disc(cx + ax * r, cy + ay * r, 7, RGBA(236, 238, 244, 255));
        if (out > 0) disc(cx + gx * r, cy + gy * r, 6, M_GREEN);
        char figures[64];
        snprintf(figures, sizeof figures, "Stick %3d%%", (int)(mag * 100 + 0.5f));
        text_c(cx, cy + r + 18, 1, 0, RGBA(220, 224, 232, 255), figures);
        unsigned fc = out > 0 ? M_GREEN : RGBA(240, 186, 60, 255);
        if (flash[side]) { snprintf(figures, sizeof figures, "Bounce ignored"); fc = RGBA(110, 190, 255, 255); }
        else if (out > 0) snprintf(figures, sizeof figures, "Game  %3d%%", (int)(out * 100 + 0.5f));
        else snprintf(figures, sizeof figures, mag > 0.005f ? "Game: ignored" : "Game    0%%");
        text_c(cx, cy + r + 18 + CELL_H + 4, 1, 0, fc, figures);
        if (flash[side]) ring(cx, cy, r + 5, r + 5, 2.5f, RGBA(110, 190, 255, 220));
        snprintf(figures, sizeof figures, "Dead zone %d%%%s", dz, fix[side] ? ", snapback fix" : "");
        text_c(cx, cy + r + 18 + 2 * (CELL_H + 4), 0.8f, 0, M_DIM, figures);
    }
}

/* fields: the kind (0 Xbox, 1 PlayStation, 2 Nintendo), the control lit (or -1), listening, the left and
 * right sticks' dead zones, the sticks "lx,ly,rx,ry", each control's tag ("," between), the line under
 * the picture, 1 for the sticks' test instead */
static const PadView *preview_view;
static const InputDisplaySettings *preview_settings;
static void input_preview(float x, float y, float w, float h);
static void pad_picture(float x, float y, float w, float h, const char *fields) {
    char buf[512];
    snprintf(buf, sizeof buf, "%s", fields);
    char *f[12] = {0};
    char *p = buf;
    for (int i = 0; i < 12 && p; i++) {
        f[i] = p;
        p = strchr(p, '\t');
        if (p && i < 11) *p++ = 0;
    }
    if (!f[11]) return;
    int game[4] = {0}, fix[2] = {0}, flash[2] = {0};
    sscanf(f[9], "%d,%d,%d,%d", &game[0], &game[1], &game[2], &game[3]);
    sscanf(f[10], "%d,%d", &fix[0], &fix[1]);
    sscanf(f[11], "%d,%d", &flash[0], &flash[1]);
    int kind = atoi(f[0]), lit = atoi(f[1]), listening = atoi(f[2]), dzs[2] = {atoi(f[3]), atoi(f[4])}, test = atoi(f[8]);
    int axes[4] = {0};
    sscanf(f[5], "%d,%d,%d,%d", &axes[0], &axes[1], &axes[2], &axes[3]);
    const char *tag[P_CONTROLS];
    for (int c = 0; c < P_CONTROLS; c++) tag[c] = "";
    char *t = f[6];
    for (int c = 0; c < P_CONTROLS && t; c++) {
        char *comma = strchr(t, ',');
        if (comma) *comma++ = 0;
        tag[c] = t;
        t = comma;
    }
    rbox_edge(x, y, w, h, 6, 1, M_ROW_EDGE, RGBA(20, 21, 25, 255));
    if (preview_view && preview_settings) {   /* the input display's page: its preview instead of the pad */
        input_preview(x, y, w, h - 50);
        char cut[160];
        text_c(x + w / 2, y + h - 34, 1, 0, RGBA(206, 210, 220, 255), fit(f[7], w - 24, cut, sizeof cut));
        return;
    }
    if (test) {   /* the sticks' test instead of the pad */
        stick_test(x, y, w, h - 50, dzs, axes, game, fix, flash);
        char cut[160];
        text_c(x + w / 2, y + h - 34, 1, 0, RGBA(206, 210, 220, 255), fit(f[7], w - 24, cut, sizeof cut));
        return;
    }

    /* as large as the column lets it be, in the middle of it (above the line under it) */
    float bw = w - 110 < 520 ? w - 110 : 520, bh = bw * 0.6f;
    if (bh * 0.92f + 110 > h - 50) { bh = (h - 160) / 0.92f; bw = bh / 0.6f; }
    float cx = x + w / 2, cy = y + (h - 50) / 2 - 0.06f * bh + 25;
    unsigned edge = RGBA(96, 100, 110, 255), top = RGBA(52, 55, 62, 255), bottom = RGBA(38, 40, 46, 255);
    char face_kind = kind == 1 ? 'P' : kind == 2 ? 'N' : 'X';
    const char *sh_l = kind == 1 ? "L1" : kind == 2 ? "L" : "LB", *sh_r = kind == 1 ? "R1" : kind == 2 ? "R" : "RB";
    const char *tr_l = kind == 1 ? "L2" : kind == 2 ? "ZL" : "LT", *tr_r = kind == 1 ? "R2" : kind == 2 ? "ZR" : "RT";

    /* the triggers and shoulder buttons, behind the body's top */
    for (int side = -1; side <= 1; side += 2) {
        float sx = cx + side * bw * 0.30f, sw = bw * 0.22f, tw2 = bw * 0.17f, by = cy - bh * 0.40f;
        int trig = side < 0 ? P_LTRIGGER : P_RTRIGGER, shoulder = side < 0 ? P_LSHOULDER : P_RSHOULDER;
        if (lit == trig) rbox(sx - tw2 / 2 - 5, by - 46, tw2 + 10, 30, 9, P_GREEN_GLOW, P_GREEN_GLOW);
        rbox_edge(sx - tw2 / 2, by - 41, tw2, 22, 7, 2, lit == trig ? M_GREEN : edge, RGBA(44, 46, 52, 255));
        text_c(sx, by - 41 + (22 - CELL_H * 0.7f) / 2 - 1, 0.7f, 0, RGBA(190, 194, 204, 255), side < 0 ? tr_l : tr_r);
        if (lit == shoulder) rbox(sx - sw / 2 - 5, by - 21, sw + 10, 24, 8, P_GREEN_GLOW, P_GREEN_GLOW);
        rbox_edge(sx - sw / 2, by - 16, sw, 16, 6, 2, lit == shoulder ? M_GREEN : edge, RGBA(48, 50, 57, 255));
        text_c(sx, by - 16 + (16 - CELL_H * 0.6f) / 2, 0.6f, 0, RGBA(190, 194, 204, 255), side < 0 ? sh_l : sh_r);
        pad_tag(sx + side * (tw2 / 2 + 8), by - 30, side, tag[trig], lit == trig);
        pad_tag(sx + side * (sw / 2 + 8), by - 8, side, tag[shoulder], lit == shoulder);
    }
    /* the body: two grips and the middle, an outline first */
    for (int pass = 0; pass < 2; pass++) {
        float o = pass ? 0 : 2;
        unsigned a = pass ? top : edge, b = pass ? bottom : edge;
        for (int side = -1; side <= 1; side += 2) {
            disc(cx + side * bw * 0.33f, cy + bh * 0.22f, bh * 0.30f + o, b);
            disc(cx + side * bw * 0.36f, cy + bh * 0.02f, bh * 0.26f + o, mix(a, b, 0.4f));
        }
        rbox(cx - bw * 0.44f - o, cy - bh * 0.40f - o, bw * 0.88f + 2 * o, bh * 0.56f + 2 * o, bh * 0.22f, a, mix(a, b, 0.7f));
    }

    /* where the sticks, the D-pad and the face buttons are */
    float ux = bw * 0.27f, uy = -bh * 0.13f, lx2 = bw * 0.13f, ly2 = bh * 0.16f;
    float lstick_x = cx - (kind == 1 ? lx2 : ux), lstick_y = cy + (kind == 1 ? ly2 : uy);
    float dpad_x = cx - (kind == 1 ? ux : lx2), dpad_y = cy + (kind == 1 ? uy : ly2);
    float rstick_x = cx + lx2, rstick_y = cy + ly2, face_x = cx + ux, face_y = cy + uy;

    /* the sticks: the dead zone a ring inside, where the stick is now a dot */
    for (int side = 0; side < 2; side++) {
        float sx = side ? rstick_x : lstick_x, sy = side ? rstick_y : lstick_y, r = bh * 0.13f;
        int control = side ? P_RSTICK : P_LSTICK;
        if (lit == control) disc(sx, sy, r + 8, P_GREEN_GLOW);
        disc(sx, sy, r + 2, lit == control ? M_GREEN : edge);
        disc(sx, sy, r, RGBA(26, 27, 31, 255));
        disc(sx, sy, r * 0.72f, RGBA(40, 42, 48, 255));
        int dz = dzs[side];
        if (dz > 0) ring(sx, sy, r * dz / 100.0f, r * dz / 100.0f, 1.6f, RGBA(240, 186, 60, 220));
        float ax = axes[side * 2] / 32767.0f, ay = axes[side * 2 + 1] / 32767.0f, mag = sqrtf(ax * ax + ay * ay);
        int moved = mag * 100 > dz && mag > 0.02f;
        disc(sx + ax * r, sy + ay * r, 4, moved ? M_GREEN : RGBA(150, 154, 164, 255));
        pad_tag(sx, sy + r + 16, 0, tag[control], lit == control);
    }
    /* the D-pad */
    {
        float a = bh * 0.10f, t2 = bh * 0.07f;
        rbox(dpad_x - t2 / 2 - 2, dpad_y - a - 2, t2 + 4, 2 * a + 4, 3, edge, edge);
        rbox(dpad_x - a - 2, dpad_y - t2 / 2 - 2, 2 * a + 4, t2 + 4, 3, edge, edge);
        rbox(dpad_x - t2 / 2, dpad_y - a, t2, 2 * a, 2, RGBA(30, 31, 36, 255), RGBA(30, 31, 36, 255));
        rbox(dpad_x - a, dpad_y - t2 / 2, 2 * a, t2, 2, RGBA(30, 31, 36, 255), RGBA(30, 31, 36, 255));
        static const int DIR[4] = {P_DPUP, P_DPDOWN, P_DPLEFT, P_DPRIGHT};
        static const float DX[4] = {0, 0, -1, 1}, DY[4] = {-1, 1, 0, 0};
        for (int d = 0; d < 4; d++) {
            const char *tg = tag[DIR[d]];
            int plain = !strcmp(tg, "^") || !strcmp(tg, "v") || !strcmp(tg, "<") || !strcmp(tg, ">");
            if (lit == DIR[d]) disc(dpad_x + DX[d] * a * 0.6f, dpad_y + DY[d] * a * 0.6f, t2 * 0.6f, M_GREEN);
            if (!plain || lit == DIR[d]) pad_tag(dpad_x + DX[d] * (a + 22), dpad_y + DY[d] * (a + 14), (int)DX[d], tg, lit == DIR[d]);
        }
    }
    /* the face buttons, in their diamond */
    {
        float r = bh * 0.075f, d = r * 2.15f;
        static const char WHERE[4] = {'S', 'E', 'W', 'N'};
        static const float DX[4] = {0, 1, -1, 0}, DY[4] = {1, 0, 0, -1};
        for (int i = 0; i < 4; i++) {
            float bx = face_x + DX[i] * d, by = face_y + DY[i] * d;
            if (lit == i) disc(bx, by, r + 7, P_GREEN_GLOW);
            pad_face(bx, by, r, face_kind, WHERE[i], 0);
            if (lit == i) ring(bx, by, r + 3, r + 3, 2, M_GREEN);
        }
        /* their tags, beside each one (outward: clear of the shoulders above) */
        pad_tag(face_x + r + 6, face_y + d, 1, tag[P_SOUTH], lit == P_SOUTH);
        pad_tag(face_x + d + r + 6, face_y, 1, tag[P_EAST], lit == P_EAST);
        pad_tag(face_x - d - r - 6, face_y, -1, tag[P_WEST], lit == P_WEST);
        pad_tag(face_x + r + 6, face_y - d, 1, tag[P_NORTH], lit == P_NORTH);
    }
    /* back and start, between */
    for (int side = -1; side <= 1; side += 2) {
        int control = side < 0 ? P_BACK : P_START;
        float bx = cx + side * bw * 0.09f, by = cy - bh * 0.22f;
        if (lit == control) disc(bx, by, 13, P_GREEN_GLOW);
        rbox(bx - 8, by - 5, 16, 10, 5, lit == control ? M_GREEN : RGBA(150, 154, 164, 255), lit == control ? M_GREEN : RGBA(150, 154, 164, 255));
        pad_tag(bx, by - 22, 0, tag[control], lit == control);
    }

    /* the line under it */
    float ly3 = y + h - 34;
    unsigned lc = listening ? RGBA(255, 214, 120, 255) : RGBA(206, 210, 220, 255);
    char cut[160];
    const char *line_text = fit(f[7], w - 24, cut, sizeof cut);
    if (listening) { rbox_edge(x + 10, ly3 - 6, w - 20, CELL_H + 12, 6, 1, RGBA(255, 196, 70, 180), RGBA(60, 46, 16, 255)); }
    text_c(cx, ly3, 1, 0, lc, line_text);
}

/* ---- the Mods page (mod_menu.c) ---- */
#define M_RED RGBA(232, 84, 72, 255)

/* s cut into lines of at most max px: each line's start and length, how many (at most cap) */
static int wrap(const char *s, float max, float size, const char *start[], int len[], int cap) {
    int per = (int)(max / (CELL_W * size)), n = 0;
    if (per < 8) per = 8;
    while (*s && n < cap) {
        while (*s == ' ') s++;
        int l = (int)strlen(s);
        if (l <= per) { start[n] = s; len[n++] = l; break; }
        int cut = per;
        while (cut > per / 2 && s[cut] != ' ') cut--;
        if (s[cut] != ' ') cut = per;
        start[n] = s;
        len[n++] = cut;
        s += cut;
    }
    return n;
}

/* An accordion's sign at (cx, cy), s px: a triangle right (closed) or down (open) */
static void icon_fold(float cx, float cy, float s, int open, unsigned c) {
    float h = s * 0.5f;
    if (open) tri(cx - h, cy - h * 0.6f, c, cx + h, cy - h * 0.6f, c, cx, cy + h * 0.7f, c);
    else tri(cx - h * 0.6f, cy - h, c, cx + h * 0.7f, cy, c, cx - h * 0.6f, cy + h, c);
}

/* A mod's card ('\17'): its initial, name and the line under it, Enabled or Disabled; a pack's, its
 * accordion's sign and how many colors */
static void mod_card(float x, float y, float w, float h, int sel, const char *v) {
    char buf[1400], cut[200];   /* (its icon's path in it) */
    snprintf(buf, sizeof buf, "%s", v);
    char on = buf[0], warn = buf[1], over = buf[2], moving = buf[3], fold = buf[4];
    char *f[3] = {0};
    char *p = strchr(buf, '\t');
    char *initial = buf + 5, *icon = NULL, *count = NULL;
    for (int i = 0; i < 3 && p; i++) {   /* the name, the line under it, the tag (then its icon's key, its colors) */
        *p++ = 0;
        f[i] = p;
        p = strchr(p, '\t');
    }
    if (p) { *p++ = 0; icon = p; p = strchr(p, '\t'); }
    if (p) { *p++ = 0; count = p; }
    if (!f[2]) return;
    const char *name = f[0], *sub = f[1], *tag = f[2];
    int enabled = on == 'E';
    float mid = y + h / 2;
    if (sel) rbox_edge(x - 1, y - 1, w + 2, h + 2, 6, 3, moving == '>' ? RGBA(110, 190, 255, 255) : M_GREEN, M_GREEN_DARK);
    else rbox_edge(x, y, w, h, 5, 1, M_ROW_EDGE, M_ROW);
    /* the badge: the fighter's initial */
    float bs = h - 18, bx = x + 12, by = mid - bs / 2;
    unsigned bfill = enabled ? RGBA(36, 70, 34, 255) : RGBA(38, 40, 46, 255), bedge = enabled ? RGBA(84, 160, 70, 255) : RGBA(70, 74, 82, 255);
    rbox_edge(bx, by, bs, bs, 6, 1, bedge, bfill);
    unsigned pw, ph;
    int tex = picture(icon, &pw, &ph);
    if (tex) image_fit(bx + 2, by + 2, bs - 4, bs - 4, tex, pw, ph, OVERLAY_IMAGE, enabled ? RGBA(255, 255, 255, 255) : RGBA(150, 150, 156, 255));
    else {
        float is = bs / (CELL_H * 1.2f);
        unsigned ic = enabled ? RGBA(200, 250, 190, 255) : RGBA(150, 154, 162, 255);
        text_ex(bx + (bs - text_w(initial, is, 0)) / 2, mid - CELL_H * is / 2, is, 0, ic, ic, 0, initial);
    }
    /* the tag, from the right */
    float tw = text_w("Disabled", 0.8f, 0) + 24, th = CELL_H * 0.8f + 10, tx = x + w - 14 - tw;
    if (enabled) rbox_edge(tx, mid - th / 2, tw, th, th / 2, 1, RGBA(84, 180, 70, 255), RGBA(30, 72, 28, 255));
    else rbox_edge(tx, mid - th / 2, tw, th, th / 2, 1, RGBA(84, 88, 98, 255), RGBA(34, 36, 41, 255));
    unsigned tc = enabled ? RGBA(200, 250, 190, 255) : RGBA(170, 174, 182, 255);
    text_ex(tx + (tw - text_w(tag, 0.8f, 0)) / 2, mid - CELL_H * 0.4f, 0.8f, 0, tc, tc, 0, tag);
    float right = tx - 12;
    if ((fold == '+' || fold == '-') && count) {   /* (a pack: its accordion, closed or open, and its colors) */
        float cw = text_w(count, 0.8f, 0);
        unsigned fc = fold == '-' ? RGBA(230, 232, 238, 255) : M_DIM;
        text_ex(right - cw, mid - CELL_H * 0.4f, 0.8f, 0, fc, fc, 0, count);
        icon_fold(right - cw - 12, mid, 12, fold == '-', fc);
        right -= cw + 30;
    }
    if (warn == '!') { icon_warning(right - 10, mid, 18, RGBA(255, 196, 70, 255)); right -= 28; }
    if (over == 'o') { icon_overlap(right - 10, mid, 18, OVERLAP_C); right -= 28; }
    /* the name, and the line under it */
    float nx = bx + bs + 16, room = right - nx;
    unsigned nc = enabled ? (sel ? RGBA(255, 255, 255, 255) : RGBA(236, 238, 242, 255)) : RGBA(170, 174, 182, 255);
    text_ex(nx, mid - CELL_H - 1, 1, 0, nc, nc, 0, fit(name, room, cut, sizeof cut));
    if (moving == '>') {
        float ax = nx;
        text_ex(ax, mid + 3, 0.8f, 0, RGBA(110, 190, 255, 255), RGBA(110, 190, 255, 255), 0, "< moving >");
        nx += text_w("< moving >", 0.8f, 0) + 12;
    }
    text_ex(nx, mid + 3, 0.8f, 0, M_DIM, M_DIM, 0, fit(sub, (right - nx) / 0.8f, cut, sizeof cut));
}

/* A row of a pack's accordion ('\25', mod_menu.c's color_row): under its card, indented - its icon in
 * that color, "Color N", the line beside it, the overlap's sign, On or Off */
static void mod_color_row(float x, float y, float w, float h, int sel, const char *v) {
    char buf[1400], cut[200];
    snprintf(buf, sizeof buf, "%s", v);
    char on = buf[0], over = buf[1], moving = buf[2];
    char *f[4] = {0};
    char *p = strchr(buf, '\t');
    for (int i = 0; i < 4 && p; i++) {   /* "Color N", the line beside it, the tag, its icon's key */
        *p++ = 0;
        f[i] = p;
        p = strchr(p, '\t');
    }
    if (!f[2]) return;
    int lit = on == 'E';
    float in = 40;
    x += in, w -= in;
    float mid = y + h / 2;
    line(x - in / 2, y - 4, x - in / 2, mid, 2, M_ROW_EDGE);   /* (the branch from its card) */
    line(x - in / 2, mid, x - 4, mid, 2, M_ROW_EDGE);
    if (sel) rbox_edge(x - 1, y - 1, w + 2, h + 2, 6, 3, moving == '>' ? RGBA(110, 190, 255, 255) : M_GREEN, M_GREEN_DARK);
    else rbox_edge(x, y, w, h, 5, 1, M_ROW_EDGE, M_ROW);
    float bs = h - 12, bx = x + 10, by = mid - bs / 2;
    rbox_edge(bx, by, bs, bs, 5, 1, lit ? RGBA(84, 160, 70, 255) : RGBA(70, 74, 82, 255), lit ? RGBA(36, 70, 34, 255) : RGBA(38, 40, 46, 255));
    unsigned pw, ph;
    int tex = f[3] ? picture(f[3], &pw, &ph) : 0;
    if (tex) image_fit(bx + 2, by + 2, bs - 4, bs - 4, tex, pw, ph, OVERLAY_IMAGE, lit ? RGBA(255, 255, 255, 255) : RGBA(120, 120, 126, 255));
    const char *tag = f[2];
    float tw = text_w("Off", 0.8f, 0) + 24, th = CELL_H * 0.8f + 8, tx = x + w - 14 - tw;
    if (lit) rbox_edge(tx, mid - th / 2, tw, th, th / 2, 1, RGBA(84, 180, 70, 255), RGBA(30, 72, 28, 255));
    else rbox_edge(tx, mid - th / 2, tw, th, th / 2, 1, RGBA(84, 88, 98, 255), RGBA(34, 36, 41, 255));
    unsigned tc = lit ? RGBA(200, 250, 190, 255) : RGBA(170, 174, 182, 255);
    text_ex(tx + (tw - text_w(tag, 0.8f, 0)) / 2, mid - CELL_H * 0.4f, 0.8f, 0, tc, tc, 0, tag);
    float right = tx - 12;
    if (over == 'o') { icon_overlap(right - 10, mid, 16, OVERLAP_C); right -= 26; }
    float nx = bx + bs + 14;
    unsigned nc = lit ? (sel ? RGBA(255, 255, 255, 255) : RGBA(236, 238, 242, 255)) : RGBA(170, 174, 182, 255);
    text_ex(nx, mid - CELL_H / 2.0f, 1, 0, nc, nc, 0, fit(f[0], right - nx, cut, sizeof cut));
    nx += text_w(f[0], 1, 0) + 14;
    if (moving == '>') {
        text_ex(nx, mid - CELL_H * 0.4f, 0.8f, 0, RGBA(110, 190, 255, 255), RGBA(110, 190, 255, 255), 0, "< moving >");
        nx += text_w("< moving >", 0.8f, 0) + 12;
    }
    if (*f[1] && nx < right) text_ex(nx, mid - CELL_H * 0.4f, 0.8f, 0, M_DIM, M_DIM, 0, fit(f[1], (right - nx) / 0.8f, cut, sizeof cut));
}

/* The preview (mod_menu.c's preview_field: "<game's key>|<mod's key>|<note>|<caption>") in a w x h box
 * at (x, y): split along the diagonal from the bottom left to the top right - above it the game's
 * portrait, below it the mod's (the game's again with the note when the mod has none) - and the
 * caption under it. The y below it. */
static float mod_preview(float x, float y, float w, float h, const char *field) {
    char buf[1400];
    snprintf(buf, sizeof buf, "%s", field);
    char *part[4] = {buf, NULL, NULL, NULL};
    for (int i = 1; i < 4; i++) {
        part[i] = part[i - 1] ? strchr(part[i - 1], '|') : NULL;
        if (part[i]) *part[i]++ = 0;
    }
    if (!part[3]) return y;
    rbox_edge(x, y, w, h, 6, 1, M_ROW_EDGE, RGBA(12, 12, 15, 255));
    unsigned ow, oh, mw, mh;
    int failed = 0, orig = picture(part[0], &ow, &oh), mine = *part[1] ? picture_or(part[1], &mw, &mh, &failed) : 0;
    if (!*part[1] || failed) mine = orig, mw = ow, mh = oh;   /* (none of its own, or one that cannot be read: the game's) */
    if (*part[1] && failed && !*part[2]) part[2] = "No portrait";
    float x0 = x + 1, y0 = y + 1, x1 = x + w - 1, y1 = y + h - 1, uv[4];
    if (orig) {   /* (above the diagonal: the game's) */
        cover_uv(x1 - x0, y1 - y0, ow, oh, 0.3f, uv);
        image_tri(x0, y0, uv[0], uv[1], x1, y0, uv[2], uv[1], x0, y1, uv[0], uv[3], orig, OVERLAY_IMAGE, RGBA(255, 255, 255, 255));
    }
    if (mine) {   /* (below it: the mod's) */
        cover_uv(x1 - x0, y1 - y0, mw, mh, 0.3f, uv);
        image_tri(x0, y1, uv[0], uv[3], x1, y0, uv[2], uv[1], x1, y1, uv[2], uv[3], mine, OVERLAY_IMAGE, RGBA(255, 255, 255, 255));
    }
    line(x0, y1, x1, y0, 2, RGBA(255, 255, 255, 230));
    text_ex(x + 10, y + 8, 0.7f, 0, RGBA(230, 232, 238, 255), RGBA(230, 232, 238, 255), 160, "Game");
    const char *right = *part[2] ? part[2] : "Mod";
    text_ex(x1 - 10 - text_w(right, 0.7f, 0), y1 - CELL_H * 0.7f - 8, 0.7f, 0, RGBA(230, 232, 238, 255), RGBA(230, 232, 238, 255), 160, right);
    float cy = y + h + 8;
    text_c(x + w / 2, cy, 0.8f, 0, M_TEXT, part[3]);
    return cy + CELL_H * 0.8f + 12;
}

/* The detail's actions and the colors' boxes as drawn last, for clicks */
static float action_rects[32], color_rects[32], bar_rects[32];
static int naction, ncolor, nbar;
int overlay_menu_actions(float r[32]) { memcpy(r, action_rects, sizeof action_rects); return naction; }
int overlay_menu_colors(float r[32]) { memcpy(r, color_rects, sizeof color_rects); return ncolor; }
int overlay_menu_bar(float r[32]) { memcpy(r, bar_rects, sizeof bar_rects); return nbar; }

/* The Mods page's profile bar ('\26', mod_menu.c's bar_row): its arrows at both ends, the profile's name, what it
 * is and the line under it (its warning after it), "k/n", its buttons - their places kept for clicks
 * (overlay_menu_bar: the left arrow, the right one, then the buttons) */
static void mod_bar(float x, float y, float w, float h, int sel, const char *v) {
    char buf[1200], cut[200];
    snprintf(buf, sizeof buf, "%s", v);
    char kind = buf[0], lock = buf[1], hosted = buf[2];
    char *f[6] = {0};
    char *p = strchr(buf, '\t');
    for (int i = 0; i < 6 && p; i++) { *p++ = 0; f[i] = p; p = strchr(p, '\t'); }
    if (!f[5]) return;   /* (its six fields: name, what, k/n, sub, warn, buttons) */
    const char *name = f[0], *what = f[1], *pos = f[2], *sub = f[3], *warn = f[4];
    int k = 0, n = 0;
    sscanf(pos, "%d/%d", &k, &n);
    float mid = y + h / 2;
    if (sel) rbox_edge(x - 1, y - 1, w + 2, h + 2, 6, 3, M_GREEN, M_GREEN_DARK);
    else rbox_edge(x, y, w, h, 5, 1, M_ROW_EDGE, M_ROW);
    nbar = 0;
    /* the arrows: a box at each end, dimmed with nothing that way */
    float as = h - 16, ax0 = x + 8, ax1 = x + w - 8 - as;
    for (int side = 0; side < 2; side++) {
        float ax = side ? ax1 : ax0, cx = ax + as / 2, s = as * 0.22f;
        int can = side ? k < n : k > 1;
        unsigned c = can ? (sel ? RGBA(255, 255, 255, 255) : M_TEXT) : RGBA(70, 74, 82, 255);
        rbox_edge(ax, mid - as / 2, as, as, 6, 1, can ? RGBA(70, 74, 82, 255) : M_ROW_EDGE, RGBA(22, 23, 27, 255));
        if (side) tri(cx - s * 0.7f, mid - s, c, cx + s * 0.9f, mid, c, cx - s * 0.7f, mid + s, c);
        else tri(cx + s * 0.7f, mid - s, c, cx - s * 0.9f, mid, c, cx + s * 0.7f, mid + s, c);
        float *r = bar_rects + 4 * nbar++;
        r[0] = ax, r[1] = mid - as / 2, r[2] = as, r[3] = as;
    }
    /* the buttons, from the right arrow leftwards (kept in their own order) */
    char btn[120];
    snprintf(btn, sizeof btn, "%s", f[5] ? f[5] : "");
    char *b[4];
    int nb = 0;
    for (char *t = btn, *next; t && *t && nb < 4; t = next) {
        next = strchr(t, '|');
        if (next) *next++ = 0;
        b[nb++] = t;
    }
    float bh = CELL_H * 0.8f + 12, right = ax1 - 12, bx[4];
    for (int i = nb - 1; i >= 0; i--) {
        float bw = text_w(b[i], 0.8f, 0) + 26;
        bx[i] = right - bw;
        right = bx[i] - 8;
    }
    for (int i = 0; i < nb; i++) {
        float bw = text_w(b[i], 0.8f, 0) + 26;
        int del = !strcmp(b[i], "Delete");
        rbox_edge(bx[i], mid - bh / 2, bw, bh, bh / 2, 1, del ? RGBA(120, 60, 56, 255) : RGBA(84, 88, 98, 255), RGBA(34, 36, 41, 255));
        unsigned tc = del ? RGBA(255, 190, 180, 255) : RGBA(220, 224, 230, 255);
        text_ex(bx[i] + 13, mid - CELL_H * 0.4f, 0.8f, 0, tc, tc, 0, b[i]);
        float *r = bar_rects + 4 * nbar++;
        r[0] = bx[i], r[1] = mid - bh / 2, r[2] = bw, r[3] = bh;
    }
    /* "k/n", then the name and what it is, the line under it */
    float pw = text_w(pos, 0.8f, 0);
    text_ex(right - pw - 4, mid - CELL_H * 0.4f, 0.8f, 0, M_DIM, M_DIM, 0, pos);
    right -= pw + 20;
    float nx = ax0 + as + 16;
    if (lock == 'L') { icon_lock(nx, mid - CELL_H + 2, 16, RGBA(255, 196, 70, 255)); nx += 24; }
    unsigned nc = sel ? RGBA(255, 255, 255, 255) : RGBA(236, 238, 242, 255);
    float end = text_ex(nx, mid - CELL_H - 1, 1, 0, nc, nc, 0, fit(name, right - nx, cut, sizeof cut));
    char kind_text[96];
    snprintf(kind_text, sizeof kind_text, "%s%s", what, hosted == 'H' ? " - you host rooms with it" : "");
    unsigned kc = kind == 'H' ? RGBA(255, 210, 140, 255) : kind == 'C' ? RGBA(150, 200, 255, 255) : M_DIM;
    if (end + 16 < right) text_ex(end + 16, mid - CELL_H * 0.8f - 1, 0.8f, 0, kc, kc, 0, fit(kind_text, (right - end - 16) / 0.8f, cut, sizeof cut));
    float sx = text_ex(nx, mid + 3, 0.8f, 0, M_DIM, M_DIM, 0, fit(sub, (right - nx) / 0.8f, cut, sizeof cut));
    if (warn && *warn && sx + 40 < right) {
        icon_warning(sx + 20, mid + 3 + CELL_H * 0.4f, 14, RGBA(255, 196, 70, 255));
        unsigned wc = RGBA(255, 226, 170, 255);
        text_ex(sx + 32, mid + 3, 0.8f, 0, wc, wc, 0, fit(warn, (right - sx - 32) / 0.8f, cut, sizeof cut));
    }
}

/* The selected mod's detail ('\22', see mod_menu.c's detail), in the column beside the cards */
static void mod_detail(float x, float y, float w, float h, const char *fields) {
    char buf[4096], cut[200];
    snprintf(buf, sizeof buf, "%s", fields);
    char *f[9] = {0};
    char *p = buf;
    for (int i = 0; i < 9 && p; i++) {   /* (the last field, the actions' hints, keeps its own '\t's) */
        f[i] = p;
        if (i == 8) break;
        p = strchr(p, '\t');
        if (p) *p++ = 0;
    }
    rbox_edge(x, y, w, h, 6, 1, M_ROW_EDGE, RGBA(20, 21, 25, 255));
    if (!f[1]) return;
    float ix = x + 20, iw = w - 40, cy = y + 18;
    int enabled = f[1][0] == 'E';
    /* the name and its state */
    float tagw = text_w("Disabled", 0.8f, 0) + 24;
    text_ex(ix, cy, 1.25f, 0.5f, RGBA(244, 246, 250, 255), RGBA(244, 246, 250, 255), 120, fit(f[0], (iw - tagw - 12) / 1.25f, cut, sizeof cut));
    if (f[4] && *f[4]) {   /* (a mod's: the page without mods has none) */
        float th = CELL_H * 0.8f + 10, tx = x + w - 20 - tagw;
        if (enabled) rbox_edge(tx, cy + 2, tagw, th, th / 2, 1, RGBA(84, 180, 70, 255), RGBA(30, 72, 28, 255));
        else rbox_edge(tx, cy + 2, tagw, th, th / 2, 1, RGBA(84, 88, 98, 255), RGBA(34, 36, 41, 255));
        const char *t = enabled ? "Enabled" : "Disabled";
        unsigned tc = enabled ? RGBA(200, 250, 190, 255) : RGBA(170, 174, 182, 255);
        text_ex(tx + (tagw - text_w(t, 0.8f, 0)) / 2, cy + 7, 0.8f, 0, tc, tc, 0, t);
    }
    cy += CELL_H * 1.25f + 14;
    line(ix, cy, ix + iw, cy, 1, RGBA(255, 255, 255, 20));
    cy += 12;
    /* the actions' hints at the bottom: on two lines when they do not fit on one (split at the middle hint) */
    char acts[2][400] = {"", ""};
    int lines = 0;
    if (f[8] && *f[8]) {
        snprintf(acts[0], sizeof acts[0], "%s", f[8]);
        lines = 1;
        if (hints(0, 0, acts[0], 0, NULL) > w - 24) {
            int tabs = 0;
            for (const char *q = acts[0]; *q; q++) tabs += *q == '\t';
            char *cut = acts[0];
            for (int k = 0; k < (tabs + 1) / 2 && cut; k++) cut = strchr(cut + (k > 0), '\t');
            if (cut && *cut == '\t') { *cut = 0; snprintf(acts[1], sizeof acts[1], "%s", cut + 1); lines = 2; }
        }
    }
    float bottom = y + h - 16 - lines * (CELL_H + 8);
    if (f[7] && *f[7] && bottom - cy > 300) cy = mod_preview(ix, cy, iw, fminf(230, (bottom - cy) * 0.42f), f[7]);
    /* the description, a few lines */
    if (f[2] && *f[2]) {
        const char *ls[5];
        int ll[5];
        int nl = wrap(f[2], iw, 0.8f, ls, ll, 5);
        for (int i = 0; i < nl; i++) {
            char one[256];
            snprintf(one, sizeof one, "%.*s%s", ll[i], ls[i], i == 4 && ls[i][ll[i]] ? "..." : "");
            text_ex(ix, cy, 0.8f, 0, RGBA(206, 210, 220, 255), RGBA(206, 210, 220, 255), 0, one);
            cy += CELL_H * 0.8f + 4;
        }
        cy += 8;
    }
    if (f[3] && *f[3]) { text_ex(ix, cy, 0.8f, 0, M_DIM, M_DIM, 0, fit(f[3], iw / 0.8f, cut, sizeof cut)); cy += CELL_H * 0.8f + 10; }
    if (f[4] && *f[4]) { text_ex(ix, cy, 0.9f, 0, M_TEXT, M_TEXT, 0, fit(f[4], iw / 0.9f, cut, sizeof cut)); cy += CELL_H * 0.9f + 10; }
    if (f[5] && *f[5]) {   /* visual or not */
        int bad = f[5][0] == '!';
        const char *t = f[5] + bad;
        if (bad) icon_warning(ix + 9, cy + CELL_H * 0.4f, 16, RGBA(255, 196, 70, 255));
        else icon_ok(ix + 9, cy + CELL_H * 0.4f, 16, M_GREEN);
        unsigned c = bad ? RGBA(255, 214, 120, 255) : RGBA(200, 250, 190, 255);
        text_ex(ix + 26, cy, 0.8f, 0, c, c, 0, fit(t, (iw - 26) / 0.8f, cut, sizeof cut));
        cy += CELL_H * 0.8f + 10;
    }
    /* the notes */
    for (char *note = f[6], *next; note && *note && cy + CELL_H * 0.8f < bottom; note = next) {
        next = strchr(note, '|');
        if (next) *next++ = 0;
        int warn = note[0] == '!', over = note[0] == 'o';   /* ('!' a warning, 'o' a skin over another, '-' a note) */
        const char *t = note + (warn || over || note[0] == '-');
        const char *ls[3];
        int ll[3];
        int nl = wrap(t, iw - 26, 0.8f, ls, ll, 3);
        if (warn) icon_warning(ix + 9, cy + CELL_H * 0.4f, 16, RGBA(255, 196, 70, 255));
        else if (over) icon_overlap(ix + 9, cy + CELL_H * 0.4f, 16, OVERLAP_C);
        else icon_info(ix + 9, cy + CELL_H * 0.4f, 16, RGBA(120, 160, 255, 255));
        unsigned c = warn ? RGBA(255, 226, 170, 255) : over ? RGBA(214, 210, 255, 255) : RGBA(206, 216, 255, 255);
        for (int i = 0; i < nl && cy + CELL_H * 0.8f < bottom; i++) {
            char one[200];
            snprintf(one, sizeof one, "%.*s", ll[i], ls[i]);
            text_ex(ix + 26, cy, 0.8f, 0, c, c, 0, one);
            cy += CELL_H * 0.8f + 3;
        }
        cy += 6;
    }
    /* the actions */
    if (lines) {
        line(ix, bottom - 10, ix + iw, bottom - 10, 1, RGBA(255, 255, 255, 20));
        hint_rects = action_rects, hint_count = 0, hint_max = 8;   /* (their places, for clicks) */
        for (int k = 0; k < lines; k++) {
            float hw = hints(0, 0, acts[k], 0, NULL);
            hints(x + (w - hw) / 2, bottom + 6 + k * (CELL_H + 8), acts[k], 1, NULL);
        }
        naction = hint_count;
        hint_rects = NULL;
    }
}

/* The question over the menu (overlay_menu_dialog): its title and text, Cancel and Delete */
/* ---- the Mods page's grid of fighters ('\23', mod_menu.c's grid_row) ---- */
#define GRID_MAX 128
static float grid_rects[GRID_MAX * 4];
static int grid_n, grid_cols;
int overlay_menu_grid(float *rects, int n, int *cols) {
    int k = grid_n < n ? grid_n : n;
    memcpy(rects, grid_rects, sizeof(float) * 4 * (size_t)k);
    *cols = grid_cols;
    return k;
}

static void icon_stop(float cx, float cy, float s, unsigned c) {   /* a problem: a red disc, a white bar */
    disc(cx, cy, s / 2, c);
    rbox(cx - s * 0.28f, cy - s * 0.08f, s * 0.56f, s * 0.16f, 1, RGBA(255, 255, 255, 255), RGBA(255, 255, 255, 255));
}

/* Columns for n tiles of 3:2 in w x h, gap between them: the fewest that fit (the biggest tiles), the
 * tiles at most 176 px wide */
static int grid_fit(int n, float w, float h, float gap, float *tw, float *th) {
    int cols = 4;
    for (; cols < 24; cols++) {
        float cw = (w - gap * (cols - 1)) / cols;
        if (cw > 176) cw = 176;
        int rows = (n + cols - 1) / cols;
        if (rows * (cw / 1.5f) + (rows - 1) * gap <= h) break;
    }
    *tw = (w - gap * (cols - 1)) / cols;
    if (*tw > 176) *tw = 176;
    *th = *tw / 1.5f;
    return cols;
}

static void mod_grid(float x, float y, float w, float h, const char *v) {
    static char buf[4096];
    snprintf(buf, sizeof buf, "%s", v);
    char *f[8 + GRID_MAX];
    int nf = 0;
    for (char *p = buf; p && nf < 8 + GRID_MAX; nf++) {
        f[nf] = p;
        p = strchr(p, '\t');
        if (p) *p++ = 0;
    }
    grid_n = 0;
    if (nf < 9) return;
    int sel = atoi(f[0]), on_button = atoi(f[1]), shown = atoi(f[4]), n = nf - 8;
    float cur_x = (float)atof(f[2]), cur_y = (float)atof(f[3]);
    char cut[200];
    /* the label: the tile's name, its mods, the reason of its mark */
    float ly = y + 4;
    float end = text_ex(x + 6, ly, 1.25f, 0.5f, RGBA(244, 246, 250, 255), RGBA(244, 246, 250, 255), 120, f[5]);
    end = text_ex(end + 16, ly + 5, 0.9f, 0, M_DIM, M_DIM, 0, f[6]);
    if (f[7][0]) {
        int bad = f[7][0] == 'x';
        float ix = end + 26, mid = ly + CELL_H * 0.6f;
        int over = f[7][0] == 'o';
        if (bad) icon_stop(ix, mid, 18, M_RED);
        else if (over) icon_overlap(ix, mid, 18, OVERLAP_C);
        else icon_warning(ix, mid, 18, RGBA(255, 196, 70, 255));
        unsigned c = bad ? RGBA(255, 190, 180, 255) : over ? RGBA(214, 210, 255, 255) : RGBA(255, 226, 170, 255);
        text_ex(ix + 16, ly + 5, 0.9f, 0, c, c, 0, fit(f[7] + 1, (x + w - ix - 22) / 0.9f, cut, sizeof cut));
    }
    float gy = y + CELL_H * 1.25f + 20, gh = h - (gy - y), gap = 6, tw, th;
    int cols = grid_fit(n, w, gh, gap, &tw, &th);
    float x0 = floorf(x + (w - (cols * tw + (cols - 1) * gap)) / 2);
    grid_cols = cols;
    for (int t = 0; t < n && t < GRID_MAX; t++) {
        const char *k = f[8 + t];
        char state = k[0], mark = k[1], portrait[40] = "";
        int on = atoi(k + 2);
        const char *comma = strchr(k, ','), *name = "";
        if (comma) {   /* ",<portrait>,<name>" */
            const char *second = strchr(comma + 1, ',');
            if (second) { snprintf(portrait, sizeof portrait, "%.*s", (int)(second - comma - 1), comma + 1); name = second + 1; }
            else name = comma + 1;
        }
        float tx = x0 + (t % cols) * (tw + gap), ty = gy + (t / cols) * (th + gap);
        float *r = grid_rects + 4 * t;
        r[0] = tx, r[1] = ty, r[2] = tw, r[3] = th;
        grid_n = t + 1;
        int lit = t == sel && !on_button;
        unsigned edge, fill, tc, ic;
        if (state == 'A') edge = M_GREEN, fill = RGBA(34, 62, 32, 255), tc = RGBA(236, 250, 232, 255), ic = RGBA(120, 200, 104, 120);
        else if (state == 'D') edge = RGBA(78, 82, 92, 255), fill = RGBA(36, 38, 44, 255), tc = RGBA(176, 180, 188, 255), ic = RGBA(150, 154, 162, 70);
        else edge = RGBA(40, 42, 47, 255), fill = RGBA(22, 23, 26, 255), tc = RGBA(96, 100, 108, 255), ic = RGBA(110, 114, 122, 40);
        if (lit) rbox_edge(tx - 3, ty - 3, tw + 6, th + 6, 7, 3, RGBA(255, 255, 255, 255), fill);
        rbox_edge(tx, ty, tw, th, 5, state == 'A' ? 2 : 1, edge, fill);
        /* its select screen picture (chara_7) - in colour with mods, dimmed with disabled ones alone, grey
         * without; until it is there (or without one), the name's initial, big and faint */
        char key[120];
        unsigned pw, ph;
        snprintf(key, sizeof key, "arc:ui/replace/chara/chara_7/chara_7_%s_00.bntx", portrait);
        int tex = portrait[0] ? picture(key, &pw, &ph) : 0;
        if (tex) {
            float uv[4], in = state == 'A' ? 2 : 1;
            cover_uv(tw - 2 * in, th - 2 * in, pw, ph, 0, uv);
            float x0p = tx + in, y0p = ty + in, x1p = tx + tw - in, y1p = ty + th - in;
            unsigned c = state == 'A' ? RGBA(255, 255, 255, 255) : state == 'D' ? RGBA(150, 150, 156, 255) : RGBA(96, 96, 100, 255);
            int mode = state == 'N' ? OVERLAY_GREY : OVERLAY_IMAGE;
            image_tri(x0p, y0p, uv[0], uv[1], x1p, y0p, uv[2], uv[1], x0p, y1p, uv[0], uv[3], tex, mode, c);
            image_tri(x0p, y1p, uv[0], uv[3], x1p, y0p, uv[2], uv[1], x1p, y1p, uv[2], uv[3], tex, mode, c);
            vgrad(x0p, ty + th * 0.55f, x1p - x0p, y1p - ty - th * 0.55f, RGBA(0, 0, 0, 0), RGBA(0, 0, 0, 210));   /* (the name readable over it) */
        } else {
            char initial[2] = {name[0], 0};
            float is = th / CELL_H * 0.55f;
            text_ex(tx + (tw - text_w(initial, is, 0)) / 2, ty + th * 0.36f - CELL_H * is / 2, is, 0, ic, ic, 0, initial);
        }
        float ns = tw < 110 ? 0.6f : 0.7f;
        const char *nm = fit(name, (tw - 10) / ns, cut, sizeof cut);
        text_ex(tx + (tw - text_w(nm, ns, 0)) / 2, ty + th - CELL_H * ns - 6, ns, 0, tc, tc, 0, nm);
        if (state == 'A' && on > 0) {   /* how many enabled: a badge at the top right */
            char cnt[8];
            snprintf(cnt, sizeof cnt, "%d", on);
            float bw = text_w(cnt, 0.7f, 0) + 12, bh = CELL_H * 0.7f + 4;
            rbox(tx + tw - bw - 4, ty + 4, bw, bh, bh / 2, M_GREEN, RGBA(64, 176, 48, 255));
            text_ex(tx + tw - bw + 2, ty + 6, 0.7f, 0, RGBA(10, 30, 10, 255), RGBA(10, 30, 10, 255), 0, cnt);
        }
        if (mark == 'x') icon_stop(tx + 13, ty + 13, 16, M_RED);
        else if (mark == 'o') icon_overlap(tx + 13, ty + 13, 16, OVERLAP_C);
        else if (mark == '!') icon_warning(tx + 13, ty + 13, 16, RGBA(255, 196, 70, 255));
    }
    if (shown && !on_button) {   /* the cursor: a token over the grid */
        float cx = x0 + cur_x * (tw + gap) - gap / 2, cy = gy + cur_y * (th + gap) - gap / 2;
        float tr = th * 0.2f < 15 ? th * 0.2f : 15, ts = tr / 15 * 0.7f;   /* (smaller on small tiles: the name still read) */
        disc(cx + 2, cy + 3, tr, RGBA(0, 0, 0, 120));
        disc(cx, cy, tr, RGBA(255, 255, 255, 255));
        disc(cx, cy, tr * 0.8f, RGBA(232, 84, 72, 255));
        text_ex(cx - CELL_W * ts / 2, cy - CELL_H * ts / 2, ts, 0, RGBA(255, 255, 255, 255), RGBA(255, 255, 255, 255), 0, "P");
    }
}

/* One box of the page's colors at bx, by (bw x bh): its kind k (below), color c's number and icon */
static void color_box(float bx, float by, float bw, float bh, char k, int c, int moving, const char *icon, const char *base) {
    char num[4];
    unsigned edge = RGBA(70, 74, 82, 255), fill = RGBA(26, 27, 31, 255), tc = M_DIM;
    if (k == 'M') { edge = moving ? RGBA(110, 190, 255, 255) : M_GREEN; fill = moving ? RGBA(24, 50, 80, 255) : RGBA(36, 80, 32, 255); tc = RGBA(255, 255, 255, 255); }
    else if (k == 'o') { edge = RGBA(120, 124, 134, 255); fill = RGBA(52, 55, 62, 255); tc = M_TEXT; }
    else if (k == 's' || k == 'W') { edge = OVERLAP_C; fill = k == 'W' ? RGBA(46, 40, 86, 255) : RGBA(36, 32, 64, 255); tc = RGBA(214, 210, 255, 255); }   /* (a skin over another) */
    else if (k == 'x') { edge = RGBA(200, 92, 80, 255); fill = RGBA(40, 26, 26, 255); tc = RGBA(255, 190, 180, 255); }   /* (the mod's, left out) */
    rbox_edge(bx, by, bw, bh, 6, k == '.' ? 1 : 2, edge, fill);
    snprintf(num, sizeof num, "%d", c + 1);
    /* the color's stock icon: a mod's there, else the game's (chara_2) */
    char key[600];
    unsigned pw, ph;
    if (icon && *icon) snprintf(key, sizeof key, "%s", icon);
    else snprintf(key, sizeof key, "arc:ui/replace/chara/chara_2/chara_2_%s_%02d.bntx", base ? base : "", c);
    int tex = base && *base ? picture(key, &pw, &ph) : 0;
    if (tex) {
        float is = fminf(bw, bh) - 8;
        image_fit(bx + (bw - is) / 2, by + (bh - is) / 2, is, is, tex, pw, ph, OVERLAY_IMAGE, k == '.' || k == 'x' ? RGBA(170, 170, 176, 255) : RGBA(255, 255, 255, 255));
        text_ex(bx + 5, by + bh - CELL_H * 0.6f - 3, 0.6f, 0, tc, tc, 0, num);
    } else text_ex(bx + (bw - text_w(num, 1, 0)) / 2, by + (bh - CELL_H) / 2, 1, 0, tc, tc, 0, num);
    if (k == 'o') disc(bx + bw - 9, by + 9, 3.5f, RGBA(170, 174, 182, 255));
    if (k == 'x') text_ex(bx + bw - 14, by + 2, 0.7f, 0, RGBA(255, 120, 100, 255), RGBA(255, 120, 100, 255), 0, "x");
    if (k == 's' || k == 'W') icon_overlap(bx + bw - 11, by + 11, 13, OVERLAP_C);
}

/* The page's colors ('\24', mod_menu.c's colors_row): "Name|8 letters|moving|internal|8 icons[|^who][|~transitions]" -
 * a box per color with its number: M the selected mod's (green; blue while moving), o another's (occupied),
 * s two or more others' and W the selected one's with another's (a skin over another: the overlap's icon),
 * . free. The transitions (mod-slot-overlap-and-split D9): the selected mod's boxes drawn where they are on
 * their way (their places shown as without them), lifted (bigger, a shadow), dimmed or flashing; and an
 * outline where it loads now while it is moved (the ghost). Who: under each box the mods there - the first
 * (the one the game shows), then the selected one, the second, or how many more (mod_menu.c's colors_row) */
static int names_shown(const char *v) { return strstr(v, "|^") != NULL; }   /* (a value with who is in each color) */
static void mod_colors(float x, float y, float w, float h, const char *v) {
    char buf[2048];   /* (eight icons' paths in it) */
    snprintf(buf, sizeof buf, "%s", v);
    char *row = strchr(buf, '|');
    if (!row) return;
    *row++ = 0;
    char *mv = strchr(row, '|'), *base = NULL, *icons[8] = {0}, *anim = NULL, *who = NULL;
    int moving = 0, cursor = -1;
    if (mv) {   /* "<moving>[:<the color chosen>]" */
        *mv++ = 0;
        moving = atoi(mv);
        const char *colon = strchr(mv, ':');
        base = strchr(mv, '|');
        if (colon && (!base || colon < base)) cursor = atoi(colon + 1);
    }
    if (base) {   /* "|<base>|<icon 0>|...|<icon 7>[|~...]" */
        *base++ = 0;
        char *p = strchr(base, '|');
        for (int c = 0; c < 8 && p; c++) {
            *p++ = 0;
            icons[c] = p;
            p = strchr(p, '|');
        }
        if (p && p[1] == '^') {   /* (who is in each color) */
            *p = 0;
            who = p + 2;
            char *t = strstr(who, "|~");
            p = t;
        }
        if (p && p[1] == '~') { *p = 0; anim = p + 2; }
    }
    char *names[8][2] = {{0}};
    int count[8] = {0};
    for (int c = 0; who && c < 8; c++) {   /* "<a>\37<b>...\36<next color>" */
        char *end = strchr(who, '\36');
        if (end) *end = 0;
        for (char *t = who, *next; *t; t = next) {
            next = strchr(t, '\37');
            if (next) *next++ = 0;
            else next = t + strlen(t);
            if (count[c] < 2) names[c][count[c]] = t;
            else if (t[0] == '\35') names[c][1] = t;   /* (the selected one's: shown, past the first) */
            count[c]++;
        }
        who = end ? end + 1 : NULL;
    }
    /* the transitions: "<ghost mask> <target>,<x>,<lift>,<dim>,<flash> ..." */
    unsigned ghost = 0;
    int nb = 0, bt[8], floating[8] = {0};
    float bxp[8], blift[8], bdim[8], bflash[8];
    if (anim) {
        char *q = anim;
        ghost = (unsigned)strtoul(q, &q, 16);
        while (nb < 8 && q && *q == ' ') {
            int t;
            float a, b, c2, d;
            if (sscanf(q + 1, "%d,%f,%f,%f,%f", &t, &a, &b, &c2, &d) != 5 || t < 0 || t > 7) break;
            bt[nb] = t, bxp[nb] = a, blift[nb] = b, bdim[nb] = c2, bflash[nb] = d;
            floating[t] = 1, nb++;
            q = strchr(q + 1, ' ');
        }
    }
    rbox_edge(x, y, w, h, 5, 1, M_ROW_EDGE, M_ROW);
    char head[128];
    snprintf(head, sizeof head, "%s's colors", buf);
    float mid = y + h / 2;
    text_ex(x + 18, mid - CELL_H * 0.9f / 2, 0.9f, 0, M_TEXT, M_TEXT, 0, head);
    float left = x + 18 + text_w(head, 0.9f, 0) + 40, room = x + w - 40 - left;
    float line_h = CELL_H * 0.6f + 2, cap = names_shown(v) ? 2 * line_h + 4 : 0;   /* (who: two lines under the boxes) */
    float gap = 10, bh = h - 18 - cap, bw = (room - gap * 7) / 8;
    if (bw > bh * 1.3f) bw = bh * 1.3f;
    float total = bw * 8 + gap * 7, x0 = left + (room - total) / 2, by = y + 9;
    for (int c = 0; cap && c < 8 && row[c]; c++) {   /* who is there: the one shown, then the next one or how many more */
        float bx = x0 + c * (bw + gap), ty = by + bh + 5;
        for (int l = 0; l < 2 && l < count[c]; l++) {
            char more[24], cut[80];
            const char *t = names[c][l];
            int sel = t[0] == '\35';
            if (l == 1 && count[c] > 2 && !sel) snprintf(more, sizeof more, "+%d more", count[c] - 1), t = more;
            else t += sel;
            t = fit(t, (bw + gap - 2) / 0.6f, cut, sizeof cut);
            unsigned tc = sel ? (l ? RGBA(150, 220, 140, 255) : M_GREEN) : l ? M_DIM : M_TEXT;
            text_ex(bx + (bw - text_w(t, 0.6f, 0)) / 2, ty + l * line_h, 0.6f, 0, tc, tc, 0, t);
        }
    }
    ncolor = 0;
    for (int c = 0; c < 8 && row[c]; c++) {
        float bx = x0 + c * (bw + gap);
        float *cr = color_rects + 4 * c;
        cr[0] = bx, cr[1] = by, cr[2] = bw, cr[3] = bh;
        ncolor = c + 1;
        char k = row[c];
        if (floating[c]) k = k == 'W' ? 'o' : k == 'M' ? '.' : k;   /* (its box drawn on its way, below: the place as without it) */
        if (c == cursor && !floating[c]) rbox_edge(bx - 4, by - 4, bw + 8, bh + 8, 8, 2, RGBA(255, 255, 255, 255), RGBA(0, 0, 0, 0));
        color_box(bx, by, bw, bh, k, c, moving, icons[c], base);
        if (ghost & 1u << c) {   /* (where it loads now: an outline) */
            unsigned gc = RGBA(110, 190, 255, 150);
            float i = 5;
            line(bx + i, by + i, bx + bw - i, by + i, 1.6f, gc);
            line(bx + i, by + bh - i, bx + bw - i, by + bh - i, 1.6f, gc);
            line(bx + i, by + i, bx + i, by + bh - i, 1.6f, gc);
            line(bx + bw - i, by + i, bx + bw - i, by + bh - i, 1.6f, gc);
        }
    }
    for (int pass = 0; pass < 2; pass++)   /* (the selected mod's boxes on their way: the lifted one last, on top) */
        for (int b = 0; b < nb; b++) {
            if ((blift[b] > 0) != pass) continue;
            float s = 1 + 0.1f * blift[b], ww = bw * s, hh = bh * s;
            float bx = x0 + bxp[b] * (bw + gap) - (ww - bw) / 2, yy = by - (hh - bh) / 2 - 6 * blift[b];
            if (blift[b] > 0) soft(bx + 4, yy + 8, ww - 8, hh - 4, 14, RGBA(0, 0, 0, (unsigned)(150 * blift[b])));
            int t = bt[b];
            if (t == cursor) rbox_edge(bx - 4, yy - 4, ww + 8, hh + 8, 8, 2, RGBA(255, 255, 255, 255), RGBA(0, 0, 0, 0));
            color_box(bx, yy, ww, hh, row[t] == 'W' ? 'W' : 'M', t, moving, icons[t], base);
            if (bdim[b] > 0) rbox(bx, yy, ww, hh, 6, RGBA(10, 12, 16, (unsigned)(150 * bdim[b])), RGBA(10, 12, 16, (unsigned)(150 * bdim[b])));
            if (bflash[b] > 0) rbox(bx, yy, ww, hh, 6, RGBA(255, 255, 255, (unsigned)(170 * bflash[b])), RGBA(255, 255, 255, (unsigned)(170 * bflash[b])));
        }
    if (moving) {
        unsigned b = RGBA(110, 190, 255, 255);
        text_ex(x0 - 24, by + bh / 2 - CELL_H / 2.0f, 1, 0, b, b, 0, "<");
        text_ex(x0 + total + 12, by + bh / 2 - CELL_H / 2.0f, 1, 0, b, b, 0, ">");
    }
}

static char dialog_text[1400];
static int dialog_on, dialog_sel;
static float dialog_rects[16];
void overlay_menu_dialog(const char *text, int selected) {
    dialog_on = text != NULL;
    if (text) snprintf(dialog_text, sizeof dialog_text, "%s", text);
    dialog_sel = selected;   /* (its buttons' places stay until it is drawn again: the clicks of the frame after) */
}
void overlay_menu_dialog_rects(float r[16]) { memcpy(r, dialog_rects, sizeof dialog_rects); }
static char kb_rows[400];
static int kb_on, kb_sel, kb_n;
static float kb_rects[4 * 48];
void overlay_menu_keyboard(const char *rows, int sel) {
    kb_on = rows != NULL;
    if (rows) snprintf(kb_rows, sizeof kb_rows, "%s", rows);
    kb_sel = sel;
}
int overlay_menu_keyboard_rects(float r[4 * 48]) { memcpy(r, kb_rects, sizeof kb_rects); return kb_n; }

/* The keyboard's keys from (x, y), w wide: each row's keys as wide as they fit (4 * 48 at most); its height */
enum { KB_KEY_H = 40, KB_GAP = 6 };
static float keyboard(float x, float y, float w, int draw) {
    char buf[400];
    snprintf(buf, sizeof buf, "%s", kb_rows);
    int k = 0, rows = 0;
    if (draw) kb_n = 0;
    for (char *row = buf, *nrow; row && *row; row = nrow, rows++) {
        nrow = strchr(row, '\n');
        if (nrow) *nrow++ = 0;
        int nk = 1;
        for (const char *p = row; *p; p++) nk += *p == '|';
        float kw = (w - (nk - 1) * KB_GAP) / nk, ky = y + rows * (KB_KEY_H + KB_GAP);
        int i = 0;
        for (char *key = row, *next; key; key = next, i++, k++) {
            next = strchr(key, '|');
            if (next) *next++ = 0;
            if (!draw || k >= 48) continue;
            float kx = x + i * (kw + KB_GAP);
            int sel = k == kb_sel;
            if (sel) rbox_edge(kx - 2, ky - 2, kw + 4, KB_KEY_H + 4, 6, 3, M_GREEN, RGBA(44, 46, 52, 255));
            else rbox_edge(kx, ky, kw, KB_KEY_H, 5, 1, RGBA(90, 94, 104, 255), RGBA(32, 34, 39, 255));
            text_ex(kx + (kw - text_w(key, 1, 1)) / 2, ky + (KB_KEY_H - CELL_H) / 2, 1, 1, M_TEXT, M_TEXT, sel ? 120 : 0, key);
            kb_rects[k * 4] = kx, kb_rects[k * 4 + 1] = ky, kb_rects[k * 4 + 2] = kw, kb_rects[k * 4 + 3] = KB_KEY_H;
            kb_n = k + 1;
        }
    }
    return rows ? rows * (KB_KEY_H + KB_GAP) - KB_GAP : 0;
}

static void dialog(float W, float H) {
    char buf[1400];
    snprintf(buf, sizeof buf, "%s", dialog_text);
    char *q = strchr(buf, '\t'), *btns = NULL;
    if (q) *q++ = 0;
    if (q && (btns = strchr(q, '\t'))) *btns++ = 0;
    char *label[4] = {"Cancel", "Delete", NULL, NULL};   /* (none given: the delete question's) */
    int nb = 2;
    if (btns && *btns) {
        nb = 0;
        for (char *t = btns, *next; t && nb < 4; t = next) {
            next = strchr(t, '|');
            if (next) *next++ = 0;
            label[nb++] = t;
        }
    }
    int stack = nb > 2;   /* (the recovery's: one under the other, across) */
    quad4(0, 0, W, H, RGBA(0, 0, 0, 160), RGBA(0, 0, 0, 160), RGBA(0, 0, 0, 190), RGBA(0, 0, 0, 190));
    float dw = (stack ? 760 : 680) < W - 40 ? (stack ? 760 : 680) : W - 40;
    const char *ls[6];
    int ll[6];
    int nl = q ? wrap(q, dw - 64, 1, ls, ll, 6) : 0;
    float bh = stack ? 44 : 48, gap = stack ? 10 : 24;
    float buttons_h = stack ? nb * bh + (nb - 1) * gap : bh;
    float kb_h = kb_on ? keyboard(0, 0, dw - 64, 0) + 20 : 0;   /* (the on-screen keyboard, under the text) */
    float dh = 64 + nl * (CELL_H + 6) + kb_h + 30 + buttons_h + 24, dx = floorf((W - dw) / 2), dy = floorf((H - dh) / 2);
    soft(dx + 8, dy + 10, dw - 16, dh - 8, 24, RGBA(0, 0, 0, 140));
    rbox_edge(dx, dy, dw, dh, 8, 2, M_PANEL_EDGE, M_PANEL);
    int over = buf[0] == '\1';   /* (the placement's question: the overlap's icon) */
    if (over) icon_overlap(dx + 36, dy + 34, 22, OVERLAP_C);
    else icon_warning(dx + 36, dy + 34, 22, RGBA(255, 196, 70, 255));
    text_ex(dx + 60, dy + 22, 1.1f, 0.5f, RGBA(244, 246, 250, 255), RGBA(244, 246, 250, 255), 0, buf + over);
    float cy = dy + 64;
    for (int i = 0; i < nl; i++) {
        char one[200];
        snprintf(one, sizeof one, "%.*s", ll[i], ls[i]);
        text_ex(dx + 32, cy, 1, 0, M_TEXT, M_TEXT, 0, one);
        cy += CELL_H + 6;
    }
    if (kb_on) keyboard(dx + 32, cy + 12, dw - 64, 1);
    else kb_n = 0;
    memset(dialog_rects, 0, sizeof dialog_rects);
    float bw = stack ? dw - 64 : 180, by0 = dy + dh - 24 - buttons_h, bx0 = stack ? dx + 32 : dx + dw - 32 - 2 * bw - gap;
    for (int b = 0; b < nb; b++) {
        float bx = stack ? bx0 : bx0 + b * (bw + gap), by = stack ? by0 + b * (bh + gap) : by0;
        int sel = dialog_sel == b, red = !stack && b == 1;   /* (Delete) */
        unsigned edge = red ? M_RED : RGBA(120, 124, 134, 255);
        if (sel) rbox_edge(bx - 3, by - 3, bw + 6, bh + 6, 8, 3, M_GREEN, red ? RGBA(120, 34, 28, 255) : RGBA(44, 46, 52, 255));
        else rbox_edge(bx, by, bw, bh, 6, 2, edge, red ? RGBA(70, 24, 20, 255) : RGBA(32, 34, 39, 255));
        unsigned c = red ? RGBA(255, 220, 214, 255) : M_TEXT;
        char cut[200];
        const char *t = fit(label[b], (bw - 24), cut, sizeof cut);
        text_ex(bx + (bw - text_w(t, 1, 1)) / 2, by + (bh - CELL_H) / 2, 1, 1, c, c, sel ? 120 : 0, t);
        dialog_rects[b * 4] = bx, dialog_rects[b * 4 + 1] = by, dialog_rects[b * 4 + 2] = bw, dialog_rects[b * 4 + 3] = bh;
    }
}

/* ---- a room's mods (overlay_menu_room): its mods, the mode, its buttons, the download's bar ---- */
static RoomView room_view;
static int room_on;
static float room_rects[16];
void overlay_menu_room(const RoomView *v) {
    room_on = v && v->show == 1;
    if (room_on) room_view = *v;
    else memset(room_rects, 0, sizeof room_rects);
}
void overlay_menu_room_rects(float r[16]) { memcpy(r, room_rects, sizeof room_rects); }

static void room_glyph(float x, float cy, char kind) {
    static const struct { char kind; const char *text; unsigned color; } G[] = {
        {'+', "+", RGBA(120, 230, 110, 255)}, {'~', "~", RGBA(255, 214, 120, 255)}, {'>', ">", RGBA(140, 180, 255, 255)},
        {'=', "=", RGBA(150, 154, 162, 255)}, {'-', "-", RGBA(150, 154, 162, 255)}, {'x', "x", RGBA(255, 120, 100, 255)}};
    if (kind == '!') { icon_warning(x + 9, cy, 16, RGBA(255, 196, 70, 255)); return; }
    if (kind == 'i') { icon_info(x + 9, cy, 16, RGBA(120, 160, 255, 255)); return; }
    for (size_t i = 0; i < sizeof G / sizeof G[0]; i++)
        if (G[i].kind == kind) { text_ex(x + 9 - CELL_W / 2.0f, cy - CELL_H / 2.0f, 1, 0, G[i].color, G[i].color, 0, G[i].text); return; }
}

static void room(float W, float H) {
    const RoomView *v = &room_view;
    quad4(0, 0, W, H, RGBA(0, 0, 0, 170), RGBA(0, 0, 0, 170), RGBA(0, 0, 0, 200), RGBA(0, 0, 0, 200));
    float dw = 1000 < W - 40 ? 1000 : W - 40, iw = dw - 64 - 26;
    /* the lines' height first: each wraps to two lines at most */
    const char *ls[2];
    int ll[2], nl[ROOM_LINES];
    float lines_h = 0;
    for (int i = 0; i < v->nlines; i++) { nl[i] = wrap(v->lines[i] + 1, iw, 0.9f, ls, ll, 2); lines_h += nl[i] * (CELL_H * 0.9f + 3) + 6; }
    float max_lines = H - 40 - (64 + 70 + 90 + 80);   /* (what the rest leaves) */
    float dh = 64 + lines_h + (v->mode_row ? 70 : 0) + (v->progress >= 0 ? 76 : 0) + (v->nbuttons ? 52 + 24 : 16) + 16;
    if (lines_h > max_lines) dh -= lines_h - max_lines;
    float dx = floorf((W - dw) / 2), dy = floorf((H - dh) / 2);
    if (dy < 20) dy = 20;
    soft(dx + 8, dy + 10, dw - 16, dh - 8, 24, RGBA(0, 0, 0, 140));
    rbox_edge(dx, dy, dw, dh, 8, 2, M_PANEL_EDGE, M_PANEL);
    icon_people(dx + 26, dy + 24, 22, RGBA(120, 200, 255, 255));
    char cut[256];
    text_ex(dx + 60, dy + 22, 1.1f, 0.5f, RGBA(244, 246, 250, 255), RGBA(244, 246, 250, 255), 0, fit(v->title, (dw - 90) / 1.1f, cut, sizeof cut));
    float cy = dy + 64, bottom = dy + dh - (v->nbuttons ? 52 + 24 : 16) - (v->progress >= 0 ? 76 : 0) - (v->mode_row ? 70 : 0);
    for (int i = 0; i < v->nlines && cy + CELL_H * 0.9f <= bottom; i++) {
        char kind = v->lines[i][0];
        int n = wrap(v->lines[i] + 1, iw, 0.9f, ls, ll, 2);
        unsigned c = kind == '!' ? RGBA(255, 226, 170, 255) : kind == 'x' ? RGBA(255, 190, 180, 255) : kind == 'i' ? RGBA(206, 216, 255, 255)
                   : kind == '=' || kind == '-' ? M_DIM : M_TEXT;
        room_glyph(dx + 32, cy + CELL_H * 0.45f, kind);
        for (int k = 0; k < n; k++) {
            char one[220];
            snprintf(one, sizeof one, "%.*s%s", ll[k], ls[k], k == 1 && ls[k][ll[k]] ? "..." : "");
            text_ex(dx + 32 + 26, cy, 0.9f, 0, c, c, 0, one);
            cy += CELL_H * 0.9f + 3;
        }
        cy += 6;
    }
    cy = bottom;
    if (v->mode_row) {   /* Mode: < Mirror >  what it means */
        line(dx + 32, cy + 4, dx + dw - 32, cy + 4, 1, RGBA(255, 255, 255, 20));
        float ry = cy + 16, rh = CELL_H + 18, rx = dx + 24, rw = dw - 48;
        int sel = v->sel < 0;
        if (sel) rbox_edge(rx, ry, rw, rh, 6, 2, M_GREEN, RGBA(30, 34, 30, 255));
        text_ex(rx + 14, ry + 9, 1, 0, M_DIM, M_DIM, 0, "Mode");
        char mode[48];
        snprintf(mode, sizeof mode, "< %s >", v->mode);
        float mx = rx + 14 + 7 * CELL_W;
        text_ex(mx, ry + 9, 1, 0.5f, sel ? RGBA(244, 255, 240, 255) : M_TEXT, sel ? RGBA(244, 255, 240, 255) : M_TEXT, sel ? 120 : 0, mode);
        float tx = mx + text_w(mode, 1, 0.5f) + 24;
        text_ex(tx, ry + 9 + CELL_H * 0.05f, 0.9f, 0, RGBA(206, 210, 220, 255), RGBA(206, 210, 220, 255), 0,
                fit(v->mode_text, (rx + rw - 14 - tx) / 0.9f, cut, sizeof cut));
        room_rects[12] = rx, room_rects[13] = ry, room_rects[14] = rw, room_rects[15] = rh;
        cy += 70;
    } else memset(room_rects + 12, 0, 4 * sizeof room_rects[0]);
    if (v->progress >= 0) {   /* the download's bar */
        float bx = dx + 32, bw = dw - 64, f = v->progress / 1000.0f;
        rbox(bx, cy + 14, bw, 12, 6, RGBA(255, 255, 255, 26), RGBA(255, 255, 255, 26));
        if (f > 0) rbox(bx, cy + 14, bw * (f > 1 ? 1 : f), 12, 6, M_GREEN, M_GREEN);
        text_ex(bx, cy + 36, 0.9f, 0, RGBA(206, 210, 220, 255), RGBA(206, 210, 220, 255), 0, fit(v->status, bw / 0.9f, cut, sizeof cut));
        cy += 76;
    }
    /* the buttons, at the right */
    float bh = 48, gap = 20, total = 0, bw[3];
    for (int b = 0; b < v->nbuttons; b++) { bw[b] = text_w(v->buttons[b], 1, 1) + 48; if (bw[b] < 160) bw[b] = 160; total += bw[b] + (b ? gap : 0); }
    float bx = dx + dw - 32 - total, by = dy + dh - 24 - bh;
    for (int b = 0; b < 3; b++) {
        float *r = room_rects + b * 4;
        if (b >= v->nbuttons) { r[0] = r[1] = r[2] = r[3] = 0; continue; }
        int sel = v->sel == b;
        unsigned edge = b == 0 ? RGBA(54, 120, 46, 255) : RGBA(120, 124, 134, 255), fill = b == 0 ? RGBA(22, 48, 22, 255) : RGBA(32, 34, 39, 255);
        if (sel) rbox_edge(bx - 3, by - 3, bw[b] + 6, bh + 6, 8, 3, M_GREEN, b == 0 ? RGBA(30, 70, 28, 255) : RGBA(44, 46, 52, 255));
        else rbox_edge(bx, by, bw[b], bh, 6, 2, edge, fill);
        unsigned c = b == 0 ? RGBA(200, 250, 190, 255) : M_TEXT;
        text_ex(bx + (bw[b] - text_w(v->buttons[b], 1, 1)) / 2, by + (bh - CELL_H) / 2, 1, 1, c, c, sel ? 120 : 0, v->buttons[b]);
        r[0] = bx, r[1] = by, r[2] = bw[b], r[3] = bh;
        bx += bw[b] + gap;
    }
}

void overlay_build_room(unsigned w, unsigned h, const RoomView *v) {
    reset();
    if (v->show == 2) {   /* a line at the top, its progress under it */
        char s[320];
        snprintf(s, sizeof s, "%s - %s", v->title, v->status);
        float tw = text_w(s, 0.9f, 0), bw = tw + 40, bx = floorf((w - bw) / 2), by = h * 0.04f, bh = CELL_H * 0.9f + 26;
        rbox_edge(bx, by, bw, bh, 6, 1, RGBA(58, 61, 68, 230), RGBA(20, 20, 24, 215));
        text_ex(bx + 20, by + 9, 0.9f, 0, RGBA(236, 238, 242, 255), RGBA(236, 238, 242, 255), 0, s);
        float f = v->progress > 0 ? v->progress / 1000.0f : 0;
        if (f > 0) rect(bx + 6, by + bh - 5, (bw - 12) * (f > 1 ? 1 : f), 3, M_GREEN);
        return;
    }
    room_view = *v;
    room((float)w, (float)h);
}

static float tab_x0, tab_w;   /* the last menu's tabs (overlay_menu_tabs) */
static int tab_count;
void overlay_menu_tabs(float *x0, float *w, int *count) { *x0 = tab_x0; *w = tab_w; *count = tab_count; }

/* A pad's shoulder button by the tabs, as a cap: its left end at x, its middle at mid */
static void shoulder_cap(float x, float mid, const char *label) {
    float w = text_w(label, 1, 0.5f) + 26, h = CELL_H + 8;
    rbox_edge(x, mid - h / 2, w, h, 8, 2, RGBA(150, 154, 164, 255), RGBA(34, 36, 41, 255));
    text_ex(x + 13, mid - CELL_H / 2.0f, 1, 0.5f, RGBA(244, 246, 250, 255), RGBA(244, 246, 250, 255), 0, label);
}

/* The start-up menu (gpu_menu.c), centred in the w x h back buffer: the pages' tabs (title: their
 * names, '\t' between them, '*' before the one shown, then optionally '\t' and the key that changes
 * pages, "Tab" when none, or a pad's two shoulder buttons "L|R" - else a plain title), a row per shown item -
 * its label, and its value: between arrows, or as it is when it starts with a control character
 * ('\1' information, '\2' a text field, '\3' a warning, '\4' good news, '\5' a note) - the selected
 * one outlined, the button row (Play) as a button, and the footer's hints (see hints). Each row's
 * place goes to rects (x, y, w, h; 0 for a row not shown), and where the values start to *value_x,
 * for clicks; the tabs are just above the first row (Display left of the middle, Network right). */
/* How much taller than a plain row a row of kind k is: the Network page's heading and rooms, a mod's
 * card; a page's colors (twice as tall); the grid ('\23') none here - it takes the room left */
static float row_extra(unsigned char k, float row_h, float more) {
    return k == 6 || k == 7 || k == 15 || k == 22 ? more : k == 20 ? row_h + 14 + 2 * (CELL_H * 0.6f + 2) + 4 : 0;
}

void overlay_build_menu(unsigned w, unsigned h, const char *title, int n, const char *const labels[], const char *const values[],
                        const int shown[], int selected, int button, const char *footer, float *rects, float *value_x) {
    static unsigned frame;
    frame++;
    reset();
    float W = (float)w, H = (float)h;
    backdrop(W, H);

    /* rows: the plain ones, the taller ones of the Network page's list (its heading, rooms), and a
     * picture ('\16': the Controls page's pad) drawn in a column of its own beside the others */
    int list = 0, pic = -1, grid = -1;
    for (int i = 0; i < n; i++) {
        if (!shown[i] || i == button) continue;
        unsigned char k = (unsigned char)values[i][0];
        list |= (k >= 6 && k <= 8) || k == 15 || k == 19 || k == 20 || k == 21 || k == 22;
        if (k == 19 && grid < 0) grid = i;
        if ((k == 14 || k == 18) && pic < 0) pic = i;
    }
    /* widths: the label's column, values (the arrows' room too), callouts across the row */
    float label_w = 18.0f * CELL_W, value_w = 24.0f * CELL_W + 100, callout_w = 0;
    float side_w = pic < 0 ? 0 : (unsigned char)values[pic][0] == 18 ? 620 : 520;   /* (the pad's picture, or a mod's detail) */
    for (int i = 0; i < n; i++) {
        if (!shown[i] || i == button) continue;
        unsigned char k = (unsigned char)values[i][0];
        if ((k >= 6 && k <= 8) || k == 15 || k == 19 || k == 20 || k == 21 || k == 22) continue;
        if (k == 14 || k == 18) continue;
        float l = text_w(values[i] + (k < 32), 1, 0);
        if (k >= 3 && k <= 5) { if (l + 72 > callout_w) callout_w = l + 72; }
        else if (k == 1 || k == 2) { if (l + 32 > value_w) value_w = l + 32; }
        else if (l + 100 > value_w) value_w = l + 100;
    }
    float countdown = -1, footer_w = footer ? hints(0, 0, footer, 0, &countdown) : 0;
    float pw = 16 + 16 + label_w + value_w + 16;
    if (callout_w + 48 > pw) pw = callout_w + 48;
    if (pw < (list ? 880 : 720)) pw = list ? 880 : 720;
    pw += side_w;
    if (footer_w + 64 > pw) pw = footer_w + 64;
    if (pw > W - 32) pw = W - 32;
    /* The start-up menu: the whole window but a margin, the same on every page (its rows in a column
     * of one width, the button at the bottom) - over the game (F9's window): as big as it needs */
    int full = !over_game;
    float margin = floorf((W < H ? W : H) * 0.035f);
    if (margin < 16) margin = 16;
    if (margin > 48) margin = 48;
    if (full) pw = W - 2 * margin;
    float avail_h = full ? H - 2 * margin + 16 : H;   /* (what the fitting below measures against: its 16 the margin) */

    /* heights: shrunk to fit a small window; rows that still do not fit scroll, the selected one shown */
    int tabs = title && strchr(title, '\t');
    float row_h = 46, gap = 4, tabs_h = 46, play_h = 52, footer_h = 58, more = 18;   /* (more: a tall row's) */
    float pic_h = pic >= 0 ? 400 : 0;   /* (the picture's least height) */
    int first = 0, last = n - 1;        /* the rows drawn */
    float rows_h = 0, fixed = 0;
    int has_button = button >= 0 && button < n && shown[button];
    for (int pass = full && H < 800; pass < 2; pass++) {   /* (the start-up menu: sizes by the window alone, the same on every page) */
        if (pass) { row_h = 36; play_h = 44; footer_h = 48; more = 14; pic_h = pic >= 0 ? 340 : 0; }
        rows_h = 0;
        for (int i = 0; i < n; i++)
            if (shown[i] && i != button && i != pic && (unsigned char)values[i][0] != 19)
                rows_h += row_h + gap + row_extra((unsigned char)values[i][0], row_h, more);
        fixed = 8 + tabs_h + 10 + (has_button ? 14 + play_h : 0) + 16 + footer_h;   /* (a page without the button: no room for it) */
        if (full || fixed + (rows_h > pic_h ? rows_h : pic_h) + 16 <= avail_h) break;
    }
    float room_h = avail_h - 16 - fixed;
    float grid_h = 0;   /* (the Mods page's grid: the room the other rows leave) */
    if (grid >= 0) {
        grid_h = room_h - rows_h - gap;
        if (grid_h < 160) grid_h = 160;
        rows_h += grid_h + gap;
    }
    grid_n = 0, grid_cols = 0, naction = 0, ncolor = 0, nbar = 0;
    int pin = -1;
    float pin_h = 0;   /* (a page's colors ('\24'): kept at the top while its mods scroll - where they are stays in sight) */
    if (rows_h > room_h && room_h > 0) {   /* scrolling: the window of rows around the selected one */
        float tall_of[256];
        int count = n < 256 ? n : 256;
        for (int i = 0; i < count; i++)
            tall_of[i] = !shown[i] || i == button || i == pic ? 0
                         : i == grid ? grid_h + gap : row_h + gap + row_extra((unsigned char)values[i][0], row_h, more);
        for (int i = 0; i < count && pin < 0; i++)
            if (tall_of[i] > 0 && (unsigned char)values[i][0] == 20 && tall_of[i] < room_h / 2) pin = i;
        int anchor = selected >= 0 && selected < count && (tall_of[selected] > 0 || selected == pin) ? selected : count - 1;
        if (pin >= 0) pin_h = tall_of[pin], tall_of[pin] = 0;
        float window_h = room_h - pin_h;
        static int keep_first;   /* (the window moves only as far as the selection makes it) */
        first = keep_first < count ? keep_first : 0;
        if (anchor < first) first = anchor;
        for (;;) {   /* the selected row inside: first moved down until it fits */
            float used = 0;
            for (int i = first; i <= anchor; i++) used += tall_of[i];
            if (used <= window_h || first >= anchor) break;
            first++;
        }
        float used = 0;
        last = first - 1;
        while (last + 1 < count && used + tall_of[last + 1] <= window_h) used += tall_of[++last];
        keep_first = first;
        rows_h = used + pin_h;
    }
    float ph = fixed + (rows_h > pic_h ? rows_h : pic_h);
    if (full && pic >= 0 && room_h > pic_h) pic_h = room_h;   /* (the picture: as tall as the room) */
    if (full) ph = H - 2 * margin;
    float px = floorf((W - pw) / 2), py = floorf((H - ph) / 2);
    if (py < 8) py = 8;

    /* the panel, and the darker box the rows and the button are in */
    soft(px + 8, py + 10, pw - 16, ph - 8, 24, RGBA(0, 0, 0, 110));
    rbox_edge(px, py, pw, ph, 8, 2, M_PANEL_EDGE, M_PANEL);
    float ix = px + 8, iw = pw - 16, iy = py + 8 + tabs_h, ih = ph - footer_h - 8 - tabs_h - 4;
    rbox_edge(ix, iy, iw, ih, 6, 1, M_INNER_EDGE, M_INNER);

    /* the tabs: side by side in the middle, just above the box. Their names, '\t' between them, '*'
     * before the one shown; then optionally a field "@" and the key that changes pages - "Tab" after the
     * name of the page it goes to, or a pad's shoulder buttons ("@LB|RB"), each in a cap beside the tabs */
    float y = py + 8;
    tab_count = 0;
    if (tabs) {
        char buf[160];
        snprintf(buf, sizeof buf, "%s", title);
        char *name[6], *key = "Tab", *right = NULL;
        int nt = 0, on_at = 0;
        for (char *t = buf, *next; t; t = next) {   /* (every field: the key's comes after the names) */
            next = strchr(t, '\t');
            if (next) *next++ = 0;
            if (*t == '@') { if (t[1]) key = t + 1; continue; }
            if (nt == 6) continue;
            if (*t == '*') on_at = nt;
            name[nt++] = t;
        }
        if ((right = strchr(key, '|'))) *right++ = 0;
        char shown_name[6][48];
        float tw = 0;
        for (int t = 0; t < nt; t++) {
            int on = name[t][0] == '*';
            if (on) snprintf(shown_name[t], sizeof shown_name[t], "[ %s ]", name[t] + 1);
            else if (!right && t == (on_at + 1) % nt) snprintf(shown_name[t], sizeof shown_name[t], "%s (%s)", name[t], key);
            else snprintf(shown_name[t], sizeof shown_name[t], "%s", name[t]);
            float l = text_w(shown_name[t], 1, 1) + 48;
            if (l > tw) tw = l;
            char longest[64];   /* (every tab as wide as the widest it can be: the tabs stay put from page to page) */
            snprintf(longest, sizeof longest, "%s (%s)", name[t] + (name[t][0] == '*'), key);
            if (!right && (l = text_w(longest, 1, 1) + 48) > tw) tw = l;
        }
        float tx0 = floorf(W / 2 - tw * nt / 2), th = tabs_h - 6;
        tab_x0 = tx0, tab_w = tw, tab_count = nt;
        rbox(tx0 - 4, y, nt * tw + 8, th + 4, 8, M_INNER, M_INNER);
        for (int t = 0; t < nt; t++) {
            int on = name[t][0] == '*';
            float tx = tx0 + t * tw;
            if (on) {
                rbox(tx, y + 2, tw, th, 6, RGBA(30, 32, 37, 255), RGBA(26, 28, 32, 255));
                rbox(tx + 14, y + th - 1, tw - 28, 3, 1.5f, M_GREEN, M_GREEN);
            }
            unsigned c = on ? M_GREEN : M_DIM;
            text_ex(tx + (tw - text_w(shown_name[t], 1, 1)) / 2, y + 2 + (th - CELL_H) / 2 - 1, 1, 1, c, c, 0, shown_name[t]);
        }
        if (right) {   /* the shoulder buttons' caps: the left one before the tabs, the right one after */
            float mid = y + (th + 4) / 2;
            shoulder_cap(tx0 - 4 - 16 - (text_w(key, 1, 0.5f) + 26), mid, key);
            shoulder_cap(tx0 + nt * tw + 4 + 16, mid, right);
        }
    } else text_c(W / 2, y + (tabs_h - CELL_H) / 2, 1, 0, M_TEXT, title ? title : "");
    y = iy + 10;
    /* the rows' column: across the box - in the start-up menu, one width in its middle */
    float cw = iw - 20, cx = ix + 10;
    if (full && cw > 1400) { cx += floorf((cw - 1400) / 2); cw = 1400; }
    if (first > 0 || last < n - 1) {   /* (scrolling: a bar at the right edge of the rows) */
        int all = 0, before = 0, seen = 0;
        float top = iy + 10, len = rows_h - gap;
        top += pin_h, len -= pin_h;   /* (the bar beside the rows that scroll: under the colors kept at the top) */
        for (int i = 0; i < n; i++)
            if (shown[i] && i != button && i != pic && i != pin) { all++; before += i < first; seen += i >= first && i <= last; }
        float bx = cx + cw - side_w + 3;
        rbox(bx, top, 3, len, 1.5f, RGBA(255, 255, 255, 18), RGBA(255, 255, 255, 18));
        if (all) rbox(bx, top + len * before / all, 3, len * seen / all, 1.5f, M_DIM, M_DIM);
    }
    /* the rows */
    float rx = cx, rw = cw - (side_w ? side_w + 4 : 0) - (first > 0 || last < n - 1 ? 8 : 0);
    float vx = rx + 16 + label_w, vw = rx + rw - 12 - vx;
    if (vw < 160) { vx = rx + rw - 172; vw = 160; }
    if (pic >= 0) {   /* the picture: the column right of the rows, as tall as they are */
        float *r = rects + 4 * pic, sx = cx + cw - side_w + 6, sh = (rows_h > pic_h ? rows_h : pic_h) - gap;
        if ((unsigned char)values[pic][0] == 18) mod_detail(sx, iy + 10, side_w - 6, sh, values[pic] + 1);
        else pad_picture(sx, iy + 10, side_w - 6, sh, values[pic] + 1);
        r[0] = sx, r[1] = iy + 10, r[2] = side_w - 6, r[3] = sh;
    }
    for (int i = 0; i < n; i++) {
        float *r = rects + 4 * i;
        if (i == pic) continue;
        r[0] = r[1] = r[2] = r[3] = 0;
        if (!shown[i] || i == button || ((i < first || i > last) && i != pin)) continue;
        int sel = i == selected;
        unsigned char kind = (unsigned char)values[i][0];
        const char *v = values[i] + (kind < 32);
        char cut[200], val[200];
        snprintf(val, sizeof val, "%s", v);
        size_t vl = strlen(val);
        int caret = sel && vl && val[vl - 1] == '_';   /* (the model's cursor: drawn as a caret) */
        if (caret) val[--vl] = 0;
        float ry = y, rh = i == grid ? grid_h : row_h + row_extra(kind, row_h, more), mid = ry + rh / 2, ty = mid - CELL_H / 2.0f;
        r[0] = rx, r[1] = ry, r[2] = rw, r[3] = rh;
        if (kind == 19 || kind == 20) {   /* the Mods page's grid, a page's colors (the whole value: longer than val holds) */
            if (kind == 19) mod_grid(rx, ry, rw, rh, values[i] + 1);
            else mod_colors(rx, ry, rw, rh, values[i] + 1);
            y += rh + gap;
            continue;
        }
        if (kind == 22) {   /* the Mods page's profile bar */
            mod_bar(rx, ry, rw, rh, sel, values[i] + 1);
            y += rh + gap;
            continue;
        }
        if (kind == 15 || kind == 21) {   /* a mod's card, a pack's color (the whole value: longer than val holds) */
            if (kind == 15) mod_card(rx, ry, rw, rh, sel, values[i] + 1);
            else mod_color_row(rx, ry, rw, rh, sel, values[i] + 1);
            y += rh + gap;
            continue;
        }
        if (kind >= 6 && kind <= 8) {   /* the Network page's list */
            if (kind == 6) list_heading(rx, ry, rw, rh, labels[i], val);
            else if (kind == 7) list_room(rx, ry, rw, rh, sel, val);
            else list_pages(rx, ry, rw, rh, vx, vw, sel, val);
            y += rh + gap;
            continue;
        }

        if (kind >= 3 && kind <= 5) {   /* a callout across the row */
            unsigned edge = kind == 3 ? RGBA(255, 180, 60, 255) : kind == 4 ? M_GREEN : RGBA(120, 160, 255, 255);
            rbox_edge(rx, ry, rw, rh, 4, 1, fade(edge, 0.35f), mix(M_ROW, edge, 0.08f));
            rbox(rx + 4, ry + 5, 3, rh - 10, 1.5f, edge, edge);
            if (kind == 3) icon_warning(rx + 28, mid, 20, edge);
            else if (kind == 4) icon_ok(rx + 28, mid, 20, edge);
            else icon_info(rx + 28, mid, 20, edge);
            unsigned tc = kind == 3 ? RGBA(255, 226, 170, 255) : kind == 4 ? RGBA(200, 250, 190, 255) : RGBA(206, 216, 255, 255);
            text_ex(rx + 50, ty, 1, 0, tc, tc, 0, fit(val, rw - 66, cut, sizeof cut));
            y += rh + gap;
            continue;
        }
        if (sel) rbox_edge(rx - 1, ry - 1, rw + 2, rh + 2, 5, 3, M_GREEN, M_GREEN_DARK);
        else rbox_edge(rx, ry, rw, rh, 4, 1, M_ROW_EDGE, M_ROW);
        unsigned lc = kind == 1 ? M_DIM : sel ? RGBA(255, 255, 255, 255) : M_TEXT;
        text_ex(rx + 18, ty, 1, 0, lc, lc, 0, labels[i]);
        if (kind == 1) {   /* information: as it is */
            text_ex(vx + 8, ty, 1, 0, RGBA(176, 182, 192, 255), RGBA(176, 182, 192, 255), 0, fit(val, vw - 16, cut, sizeof cut));
        } else if (kind == 2) {   /* a text field */
            float fh = rh - 10;
            rbox_edge(vx, mid - fh / 2, vw, fh, 4, 1, sel ? M_GREEN : RGBA(64, 68, 76, 255), RGBA(10, 11, 13, 255));
            const char *t = fit(val, vw - 30, cut, sizeof cut);
            float end = text_ex(vx + 12, ty, 1, 0, M_TEXT, M_TEXT, 0, t);
            if (caret && (frame / 30) % 2 == 0) rbox(end + 1, mid - CELL_H / 2.0f + 2, 2, CELL_H - 4, 1, M_GREEN, M_GREEN);
        } else {   /* a choice: between arrows */
            int locked = strstr(val, "(set by ") != NULL;
            const char *t = fit(val, vw - 96, cut, sizeof cut);
            unsigned tc = locked ? M_DIM : sel ? RGBA(255, 255, 255, 255) : M_TEXT;
            if (locked) icon_lock(vx + 4, mid - 8, 16, M_DIM);
            else {   /* ('\21': a row that opens something - its arrow only) */
                unsigned ac = sel ? RGBA(255, 255, 255, 255) : M_TEXT;
                if (kind != 17) text_ex(vx + 4, ty, 1, 0, ac, ac, 0, "<");
                text_ex(vx + vw - 4 - CELL_W, ty, 1, 0, kind == 17 && sel ? M_GREEN : ac, kind == 17 && sel ? M_GREEN : ac, 0, ">");
            }
            float end = text_ex(vx + 64, ty, 1, 0, tc, tc, 0, t);
            if (caret && (frame / 30) % 2 == 0) rbox(end + 1, mid - CELL_H / 2.0f + 2, 2, CELL_H - 4, 1, M_GREEN, M_GREEN);
        }
        y += row_h + gap;
    }

    /* the button */
    if (button >= 0 && button < n && shown[button]) {
        int sel = selected == button;
        y += 10;
        if (full) y = iy + ih - 12 - play_h;   /* (always in the same place: the box's bottom) */
        /* "key\tlabel": the key that presses it first (a pad's "^" button or a key's cap), then the label */
        const char *label = labels[button], *tab = strchr(label, '\t');
        char key[16] = "";
        if (tab) { snprintf(key, sizeof key, "%.*s", (int)(tab - label < 15 ? tab - label : 15), label); label = tab + 1; }
        int pad = key[0] == '^' && key[1] && key[2];
        float ls = 1.25f, lw = text_w(label, ls, 1);
        float kw = !key[0] ? 0 : (pad ? PAD_BUTTON : text_w(key, 1, 0) + 18) + 14;   /* (the key and its gap) */
        float bw = lw + kw + 64, bh = play_h;
        if (bw < 250) bw = 250;
        float bx = floorf(side_w ? rx + (rw - bw) / 2 : (W - bw) / 2);   /* (under the rows, beside a picture) */
        if (sel) {
            soft(bx + 10, y + 8, bw - 20, bh - 12, 16, RGBA(70, 220, 60, 50));
            rbox(bx, y, bw, bh, 6, RGBA(120, 236, 96, 255), RGBA(120, 236, 96, 255));
            rbox(bx + 2, y + 2, bw - 4, bh - 4, 5, RGBA(64, 176, 48, 255), RGBA(40, 140, 34, 255));
            rbox(bx + 2, y + bh - 5, bw - 4, 3, 1.5f, RGBA(24, 90, 22, 255), RGBA(24, 90, 22, 255));
        } else rbox_edge(bx, y, bw, bh, 6, 2, RGBA(54, 120, 46, 255), RGBA(22, 48, 22, 255));
        unsigned c = sel ? RGBA(244, 255, 240, 255) : RGBA(150, 220, 140, 255);
        float lx = bx + (bw - lw - kw) / 2;
        if (pad) pad_button(lx, y + bh / 2.0f, key[1], key[2]);
        else if (key[0]) keycap(lx, y + (bh - CELL_H) / 2.0f, key);
        text_ex(lx + kw, y + (bh - CELL_H * ls) / 2 - 1, ls, 1, c, c, sel ? 140 : 0, label);
        float *r = rects + 4 * button;
        r[0] = bx, r[1] = y, r[2] = bw, r[3] = bh;
        y += bh;
    } else if (button >= 0 && button < n) {
        float *r = rects + 4 * button;
        r[0] = r[1] = r[2] = r[3] = 0;
    }

    /* the footer: the countdown's bar, the hints */
    float fy = py + ph - footer_h;
    if (countdown >= 0) {
        float f = countdown > 1 ? 1 : countdown, tw = pw - 96;
        rbox(px + 48, fy + 4, tw, 3, 1.5f, RGBA(255, 255, 255, 22), RGBA(255, 255, 255, 22));
        if (f > 0) rbox(px + 48, fy + 4, tw * f, 3, 1.5f, M_GREEN, M_GREEN);
    }
    if (footer) hints(floorf((W - footer_w) / 2), fy + (footer_h - CELL_H) / 2 + 2, footer, 1, NULL);
    if (dialog_on) dialog(W, H);
    if (room_on) room(W, H);
    *value_x = vx;
}

/* ---- the input display (gpu_input_display.h): player 1's sticks, buttons and triggers over the game ----
 * A panel H px tall: a line naming the pad; the two sticks, each a circle of its travel with the dead zone a
 * ring, the pad's own position (white) and the game's (green), their trails, their percentages; then the
 * console's buttons (lit: the game gets them) and the triggers as bars with the threshold marked. Its
 * opacity scales every vertex's alpha once it is built. */
enum { IB_A, IB_B, IB_X, IB_Y, IB_LS, IB_RS, IB_L, IB_R, IB_ZL, IB_ZR, IB_PLUS, IB_MINUS, IB_LEFT, IB_UP, IB_RIGHT, IB_DOWN };
#define ID_AMBER RGBA(240, 186, 60, 255)

typedef struct WidgetGeo { float pad, ts, line, pct, r, gap, bw; } WidgetGeo;

static WidgetGeo widget_geo(float H, const InputDisplaySettings *s) {
    WidgetGeo g;
    g.pad = H * 0.06f;
    g.ts = H / 300 < 0.45f ? 0.45f : H / 300 > 1 ? 1 : H / 300;
    g.line = CELL_H * g.ts;
    g.pct = s->percent && (s->raw || s->game) ? g.line : 0;
    g.gap = g.pad * 0.5f;
    g.r = (H - 2 * g.pad - g.line - g.gap - g.pct) / 2;
    if (g.r < 4) g.r = 4;
    g.bw = s->buttons ? H * 0.95f : 0;
    return g;
}

static float widget_width(float H, const PadView *v, const InputDisplaySettings *s) {
    WidgetGeo g = widget_geo(H, s);
    if (!v->connected) return text_w("P1: no controller", g.ts, 0) + 2 * g.pad;
    return g.pad + 4 * g.r + g.pad * 1.2f + (g.bw > 0 ? g.pad * 1.2f + g.bw : 0) + g.pad;
}

static void widget_trail(float cx, float cy, float r, const PadTrail *t, int side, int game, float thick, unsigned color) {
    float px = 0, py = 0;
    for (int k = 0; k < t->count; k++) {
        const short *a = game ? t->game[k] : t->raw[k];
        float x = a[side * 2] / 32767.0f, y = a[side * 2 + 1] / 32767.0f, m = sqrtf(x * x + y * y);
        if (m > 1) { x /= m; y /= m; }
        x = cx + x * r, y = cy + y * r;
        if (k) line(px, py, x, y, thick, fade(color, (float)k / t->count));
        px = x, py = y;
    }
}

static void widget_stick(float cx, float cy, float r, int side, const PadView *v, const PadTrail *t, const InputDisplaySettings *s,
                         float ts, float pct_y) {
    unsigned edge = RGBA(84, 88, 98, 255);
    disc(cx, cy, r + 1.5f, edge);
    disc(cx, cy, r, RGBA(22, 23, 27, 255));
    line(cx - r, cy, cx + r, cy, 1, RGBA(255, 255, 255, 26));
    line(cx, cy - r, cx, cy + r, 1, RGBA(255, 255, 255, 26));
    int dz = v->deadzone[side];
    if (s->deadzone && dz > 0) {
        float rz = r * dz / 100.0f;
        disc(cx, cy, rz, RGBA(240, 186, 60, 46));
        ring(cx, cy, rz, rz, 1.5f, RGBA(240, 186, 60, 220));
    }
    float ax = v->raw[side * 2] / 32767.0f, ay = v->raw[side * 2 + 1] / 32767.0f, mag = sqrtf(ax * ax + ay * ay);
    if (mag > 1) { ax /= mag; ay /= mag; mag = 1; }
    float gx = v->game[side * 2] / 32767.0f, gy = v->game[side * 2 + 1] / 32767.0f, gm = sqrtf(gx * gx + gy * gy);
    if (gm > 1) { gx /= gm; gy /= gm; gm = 1; }
    float thick = r * 0.035f < 1.2f ? 1.2f : r * 0.035f, dot = r * 0.09f < 2.5f ? 2.5f : r * 0.09f;
    if (t && s->trail && s->raw) widget_trail(cx, cy, r, t, side, 0, thick, RGBA(236, 238, 244, 150));
    if (t && s->trail && s->game) widget_trail(cx, cy, r, t, side, 1, thick, RGBA(98, 226, 74, 190));
    if (s->game && gm > 0) line(cx, cy, cx + gx * r, cy + gy * r, thick * 1.6f, RGBA(98, 226, 74, 170));
    if (s->raw) disc(cx + ax * r, cy + ay * r, dot, RGBA(236, 238, 244, 255));
    if (s->game && gm > 0) disc(cx + gx * r, cy + gy * r, dot * 0.85f, M_GREEN);
    if (pct_y > 0) {
        char f[32];
        int rp = (int)(mag * 100 + 0.5f), gp = (int)(gm * 100 + 0.5f);
        if (s->raw && s->game) snprintf(f, sizeof f, "%d%% -> %d%%", rp, gp);
        else snprintf(f, sizeof f, "%d%%", s->raw ? rp : gp);
        unsigned c = gp > 0 ? M_GREEN : rp > 0 ? ID_AMBER : M_DIM;   /* (amber: moved, but inside the dead zone) */
        text_c(cx, pct_y, ts, 0, c, f);
    }
}

static void widget_button(float x, float y, float w, float h, const char *label, int lit, float ts) {
    rbox_edge(x, y, w, h, h * 0.45f, 1, lit ? M_GREEN : RGBA(70, 74, 84, 255), lit ? M_GREEN : RGBA(34, 36, 42, 255));
    float s = h * 0.8f / CELL_H < ts ? h * 0.8f / CELL_H : ts;
    text_c(x + w / 2, y + (h - CELL_H * s) / 2, s, 0, lit ? RGBA(10, 30, 10, 255) : M_TEXT, label);
}

static void widget_trigger(float x, float y, float w, float h, const char *label, int value, int threshold, int lit, float ts) {
    rbox_edge(x, y, w, h, 3, 1, lit ? M_GREEN : RGBA(70, 74, 84, 255), RGBA(22, 23, 27, 255));
    float f = value <= 0 ? 0 : value >= 32767 ? 1 : value / 32767.0f;
    if (f > 0) rbox(x + 1, y + 1, (w - 2) * f, h - 2, 2, lit ? M_GREEN : RGBA(150, 154, 164, 255), lit ? M_GREEN : RGBA(150, 154, 164, 255));
    float tx = x + 1 + (w - 2) * threshold / 100.0f;
    line(tx, y - 2, tx, y + h + 2, 1.5f, ID_AMBER);
    float s = h * 0.85f / CELL_H < ts ? h * 0.85f / CELL_H : ts;
    text_ex(x + 4, y + (h - CELL_H * s) / 2, s, 0, lit ? RGBA(10, 30, 10, 255) : M_TEXT, lit ? RGBA(10, 30, 10, 255) : M_TEXT, 120, label);
}

static void widget_buttons(float x, float y, float w, float h, const PadView *v, float ts) {
    unsigned b = v->buttons;
    float row_t = h * 0.17f, row_s = h * 0.15f, foot = h * 0.15f, mid_h = h - row_t - row_s - foot - h * 0.06f;
    float half = w * 0.47f;
    widget_trigger(x, y, half, row_t, "ZL", v->trigger[0], v->threshold, (b >> IB_ZL) & 1, ts);
    widget_trigger(x + w - half, y, half, row_t, "ZR", v->trigger[1], v->threshold, (b >> IB_ZR) & 1, ts);
    float sy = y + row_t + h * 0.03f, pw = w * 0.2f;
    widget_button(x, sy, pw, row_s, "L", (b >> IB_L) & 1, ts);
    widget_button(x + w * 0.5f - pw - 2, sy, pw, row_s, "-", (b >> IB_MINUS) & 1, ts);
    widget_button(x + w * 0.5f + 2, sy, pw, row_s, "+", (b >> IB_PLUS) & 1, ts);
    widget_button(x + w - pw, sy, pw, row_s, "R", (b >> IB_R) & 1, ts);
    /* the D-pad and the face buttons, where a Switch pad has them (X top, A right, B bottom, Y left) */
    float my = sy + row_s + h * 0.03f, cy = my + mid_h / 2, fr = mid_h * 0.19f < w * 0.09f ? mid_h * 0.19f : w * 0.09f, d = fr * 2.1f;
    float dx0 = x + w * 0.25f, fx0 = x + w * 0.75f;
    static const int DIR[4] = {IB_UP, IB_RIGHT, IB_DOWN, IB_LEFT}, FACE[4] = {IB_X, IB_A, IB_B, IB_Y};
    static const float DX[4] = {0, 1, 0, -1}, DY[4] = {-1, 0, 1, 0};
    static const char *const FACE_LABEL[4] = {"X", "A", "B", "Y"};
    rbox(dx0 - fr * 0.9f, cy - fr * 0.9f, fr * 1.8f, fr * 1.8f, 2, RGBA(34, 36, 42, 255), RGBA(34, 36, 42, 255));
    for (int i = 0; i < 4; i++) {
        int lit = (b >> DIR[i]) & 1;
        float bx = dx0 + DX[i] * d * 0.86f, by = cy + DY[i] * d * 0.86f;
        rbox_edge(bx - fr * 0.9f, by - fr * 0.9f, fr * 1.8f, fr * 1.8f, 3, 1, lit ? M_GREEN : RGBA(70, 74, 84, 255),
                  lit ? M_GREEN : RGBA(34, 36, 42, 255));
        int fl = (b >> FACE[i]) & 1;
        float fx = fx0 + DX[i] * d, fy = cy + DY[i] * d;
        disc(fx, fy, fr + 1, fl ? M_GREEN : RGBA(70, 74, 84, 255));
        disc(fx, fy, fr, fl ? M_GREEN : RGBA(34, 36, 42, 255));
        float s = fr * 1.5f / CELL_H < ts ? fr * 1.5f / CELL_H : ts;
        text_c(fx, fy - CELL_H * s / 2, s, 0, fl ? RGBA(10, 30, 10, 255) : M_TEXT, FACE_LABEL[i]);
    }
    float fy = y + h - foot, lw = w * 0.3f;
    widget_button(dx0 - lw / 2, fy, lw, foot, "LS", (b >> IB_LS) & 1, ts);
    widget_button(fx0 - lw / 2, fy, lw, foot, "RS", (b >> IB_RS) & 1, ts);
}

/* The panel with its top left at (x, y), H px tall (its width: widget_width) */
static void input_widget(float x, float y, float H, const PadView *v, const PadTrail *t, const InputDisplaySettings *s) {
    unsigned start = nverts;
    WidgetGeo g = widget_geo(H, s);
    float W = widget_width(H, v, s);
    if (!v->connected) {
        float h = g.line + 2 * g.pad;
        rbox_edge(x, y + H - h, W, h, 6, 1, RGBA(58, 61, 68, 220), RGBA(14, 15, 18, 200));
        text_ex(x + g.pad, y + H - h + g.pad, g.ts, 0, M_DIM, M_DIM, 120, "P1: no controller");
    } else {
        rbox_edge(x, y, W, H, 8, 1, RGBA(58, 61, 68, 230), RGBA(14, 15, 18, 215));
        char title[96], cut[96];
        snprintf(title, sizeof title, "P1  %s", v->name);
        float max = W - 2 * g.pad;
        size_t can = (size_t)(max / (CELL_W * g.ts));
        if (strlen(title) > can && can > 4) { snprintf(cut, sizeof cut, "%.*s...", (int)(can - 3), title); snprintf(title, sizeof title, "%s", cut); }
        text_ex(x + g.pad, y + g.pad * 0.7f, g.ts, 0, M_TEXT, M_TEXT, 120, title);
        float top = y + g.pad + g.line + g.gap, cy = top + g.r, pct_y = g.pct > 0 ? top + 2 * g.r + g.gap * 0.6f : 0;
        float lx = x + g.pad + g.r, rx = lx + 2 * g.r + g.pad * 1.2f;
        widget_stick(lx, cy, g.r, 0, v, t, s, g.ts, pct_y);
        widget_stick(rx, cy, g.r, 1, v, t, s, g.ts, pct_y);
        if (g.bw > 0) widget_buttons(rx + g.r + g.pad * 1.2f, top, g.bw, 2 * g.r + g.pct, v, g.ts);
    }
    float a = (s->opacity < 25 ? 25 : s->opacity > 100 ? 100 : s->opacity) / 100.0f;
    if (a < 1)
        for (unsigned i = start; i < nverts; i++) verts[i].color = fade(verts[i].color, a);
}

void overlay_build_input(unsigned w, unsigned h, const PadView *v, const PadTrail *t, const InputDisplaySettings *s) {
    reset();
    static const float SIZE[IDS_COUNT] = {0.14f, 0.20f, 0.28f};
    float H = h * SIZE[s->size >= 0 && s->size < IDS_COUNT ? s->size : IDS_MEDIUM], m = h * 0.02f;
    float W = widget_width(H, v, s);
    if (W > w - 2 * m) { H *= (w - 2 * m) / W; W = w - 2 * m; }
    int right = s->corner == IDC_BOTTOM_RIGHT || s->corner == IDC_TOP_RIGHT, bottom = s->corner == IDC_BOTTOM_LEFT || s->corner == IDC_BOTTOM_RIGHT;
    input_widget(right ? w - m - W : m, bottom ? h - m - H : m, H, v, t, s);
}

/* The Controls page's preview (gpu_menu.c sets it around its frame on the input display's page): drawn in the
 * picture's column instead of the pad (preview_view, preview_settings: declared before pad_picture) */
static const PadTrail *preview_trail;
void overlay_menu_input_preview(const PadView *v, const PadTrail *t, const InputDisplaySettings *s) {
    preview_view = v, preview_trail = t, preview_settings = s;
}

static void input_preview(float x, float y, float w, float h) {
    float H = h * 0.5f, W = widget_width(H, preview_view, preview_settings);
    if (W > w - 40) { H *= (w - 40) / W; W = w - 40; }
    input_widget(x + (w - W) / 2, y + (h - H) / 2, H, preview_view, preview_trail, preview_settings);
    if (!preview_settings->on) text_c(x + w / 2, y + (h - H) / 2 - CELL_H - 10, 0.8f, 0, M_DIM, "(off in the game - F10 there turns it on)");
}

/* A short notice (F7's mode) at the top of a w x h picture, in a box. */
void overlay_build_notice(unsigned w, unsigned h, const char *note) {
    reset();
    float tw = (float)strlen(note) * CELL_W, bw = tw + 40, bh = CELL_H + 20, bx = (w - bw) / 2, by = h * 0.06f;
    rect(bx, by, bw, bh, RGBA(20, 20, 24, 210));
    rect(bx, by + bh - 3, bw, 3, RGBA(90, 200, 110, 255));
    text(bx + 20, by + 10, RGBA(245, 245, 245, 255), note);
}

/* The mode bar across the top of a window (bar px tall): the mode as a button, and the keys. The
 * button's place goes to button (x, y, w, h). */
void overlay_build_bar(unsigned w, unsigned h, unsigned bar, const char *mode, int button[4]) {
    (void)h;
    reset();
    float ty = (bar - CELL_H) / 2.0f;
    rect(0, 0, (float)w, (float)bar, RGBA(32, 32, 38, 255));
    rect(0, (float)bar - 1, (float)w, 1, RGBA(70, 70, 80, 255));
    text(10, ty, RGBA(170, 170, 180, 255), "Mode:");
    float bx = 10 + 6.0f * CELL_W, bw = (float)strlen(mode) * CELL_W + 24, bh = bar - 8.0f;
    rect(bx, 4, bw, bh, RGBA(70, 90, 140, 255));
    text(bx + 12, ty, RGBA(245, 245, 245, 255), mode);
    static const char keys[] = "F7: docked/handheld   F11: full screen";
    float kx = w - (float)(sizeof keys - 1) * CELL_W - 12;
    if (kx > bx + bw + 24) text(kx, ty, RGBA(140, 140, 150, 255), keys);
    button[0] = (int)bx, button[1] = 4, button[2] = (int)bw, button[3] = (int)bh;
}
