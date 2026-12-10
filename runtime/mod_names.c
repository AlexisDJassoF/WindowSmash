/* Fighters' names per color from the mods: see mod_names.h (openspec change mod-per-slot-names). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "mod_names.h"
#include "mod_arc.h"
#include "mod_normalize.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t le32(const unsigned char *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static unsigned le16(const unsigned char *p) { return (unsigned)p[0] | (unsigned)p[1] << 8; }
static void wr32(unsigned char *p, uint32_t v) { p[0] = (unsigned char)v, p[1] = (unsigned char)(v >> 8), p[2] = (unsigned char)(v >> 16), p[3] = (unsigned char)(v >> 24); }

uint64_t mod_names_hash40(const char *s) {   /* crc32 of the lower case name | its length << 32 */
    uint32_t crc = 0xFFFFFFFFu;
    size_t len = 0;
    for (; *s; s++, len++) {
        crc ^= (unsigned char)tolower((unsigned char)*s);
        for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return (uint64_t)(crc ^ 0xFFFFFFFFu) | (uint64_t)len << 32;
}

/* ---- UTF-16 <-> UTF-8 ------------------------------------------------------------------------- */
unsigned char *mod_names_utf16(const char *s, size_t *len) {
    size_t n = strlen(s);
    unsigned char *out = malloc(4 * n + 2), *o = out;
    if (!out) return NULL;
    const unsigned char *p = (const unsigned char *)s, *end = p + n;
    while (p < end) {
        uint32_t c = *p++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) c &= 0x3Fu >> more;
        for (; more && p < end && (*p & 0xC0) == 0x80; more--) c = c << 6 | (*p++ & 0x3F);
        if (c >= 0x10000) {
            c -= 0x10000;
            uint32_t hi = 0xD800 + (c >> 10), lo = 0xDC00 + (c & 0x3FF);
            *o++ = (unsigned char)hi, *o++ = (unsigned char)(hi >> 8), *o++ = (unsigned char)lo, *o++ = (unsigned char)(lo >> 8);
        } else *o++ = (unsigned char)c, *o++ = (unsigned char)(c >> 8);
    }
    *o++ = 0, *o++ = 0;
    *len = (size_t)(o - out);
    return out;
}

static size_t put_utf8(char *o, uint32_t c) {
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6), o[1] = (char)(0x80 | (c & 0x3F)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12), o[1] = (char)(0x80 | (c >> 6 & 0x3F)), o[2] = (char)(0x80 | (c & 0x3F)); return 3; }
    o[0] = (char)(0xF0 | c >> 18), o[1] = (char)(0x80 | (c >> 12 & 0x3F)), o[2] = (char)(0x80 | (c >> 6 & 0x3F)), o[3] = (char)(0x80 | (c & 0x3F));
    return 4;
}

/* UTF-16 (le or be) code units [b, b + n) as UTF-8, a 0 at the end: malloc'd */
static char *utf16_to_utf8(const unsigned char *b, size_t n, int be, size_t *out_len) {
    char *out = malloc(n / 2 * 4 + 1), *o = out;
    if (!out) return NULL;
    for (size_t i = 0; i + 1 < n; i += 2) {
        uint32_t c = be ? (uint32_t)b[i] << 8 | b[i + 1] : (uint32_t)b[i] | (uint32_t)b[i + 1] << 8;
        if (!c) break;
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
            uint32_t lo = be ? (uint32_t)b[i + 2] << 8 | b[i + 3] : (uint32_t)b[i + 2] | (uint32_t)b[i + 3] << 8;
            if (lo >= 0xDC00 && lo < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00), i += 2;
        }
        o += put_utf8(o, c);
    }
    *o = 0;
    if (out_len) *out_len = (size_t)(o - out);
    return out;
}

void mod_names_utf8(const unsigned char *t, size_t len, char *out, size_t n) {
    if (!n) return;
    out[0] = 0;
    char *s = t ? utf16_to_utf8(t, len, 0, NULL) : NULL;
    if (!s) return;
    size_t k = 0;
    for (const char *p = s; *p && k + 1 < n; p++) {
        if ((unsigned char)*p == 0x0E) break;   /* (a control tag: the name before it) */
        out[k++] = *p == '\r' || *p == '\n' ? ' ' : *p;
    }
    out[k] = 0;
    free(s);
}

/* A text file (XML) as UTF-8: its BOM says (UTF-16 le/be, UTF-8), or "<\0" UTF-16 le with none */
static char *text_utf8(const unsigned char *b, size_t n) {
    if (n >= 2 && b[0] == 0xFF && b[1] == 0xFE) return utf16_to_utf8(b + 2, n - 2, 0, NULL);
    if (n >= 2 && b[0] == 0xFE && b[1] == 0xFF) return utf16_to_utf8(b + 2, n - 2, 1, NULL);
    if (n >= 2 && b[0] == '<' && b[1] == 0) return utf16_to_utf8(b, n, 0, NULL);
    if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) b += 3, n -= 3;
    char *s = malloc(n + 1);
    if (s) memcpy(s, b, n), s[n] = 0;
    return s;
}

/* ---- MSBT -------------------------------------------------------------------------------------- */
static unsigned label_hash(const char *s) {   /* (the index's, not the file's) */
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

static int msbt_reindex(Msbt *m) {
    unsigned want = 64;
    while (want < (unsigned)m->n * 2 + 16) want *= 2;
    int *slot = malloc(sizeof *slot * want);
    if (!slot) return 0;
    for (unsigned i = 0; i < want; i++) slot[i] = -1;
    for (int i = 0; i < m->n; i++) {
        unsigned h = label_hash(m->v[i].label) & (want - 1);
        while (slot[h] >= 0) h = (h + 1) & (want - 1);
        slot[h] = i;
    }
    free(m->slot);
    m->slot = slot, m->nslot = want;
    return 1;
}

int msbt_find(const Msbt *m, const char *label) {
    if (!m->slot) return -1;
    for (unsigned h = label_hash(label) & (m->nslot - 1);; h = (h + 1) & (m->nslot - 1)) {
        int i = m->slot[h];
        if (i < 0) return -1;
        if (!strcmp(m->v[i].label, label)) return i;
    }
}

static int msbt_push(Msbt *m, char *label, unsigned char *text, size_t len, unsigned char *atr, int index, int order) {
    if (m->n == m->cap) {
        int cap = m->cap ? m->cap * 2 : 256;
        MsbtMsg *v = realloc(m->v, sizeof *v * (size_t)cap);
        if (!v) return 0;
        m->v = v, m->cap = cap;
    }
    m->v[m->n++] = (MsbtMsg){label, text, atr, len, index, order};
    return 1;
}

void msbt_empty(Msbt *m) {
    memset(m, 0, sizeof *m);
    msbt_reindex(m);
}

int msbt_set(Msbt *m, const char *label, const unsigned char *text, size_t len) {
    unsigned char *t = malloc(len ? len : 1);
    if (!t) return 0;
    memcpy(t, text, len);
    int i = msbt_find(m, label);
    if (i >= 0) {
        free(m->v[i].text);
        m->v[i].text = t, m->v[i].len = len;
        return 1;
    }
    char *l = strdup(label);
    if (!l || !msbt_push(m, l, t, len, NULL, 1 << 30, (1 << 29) + m->n)) { free(l); free(t); return 0; }
    if ((unsigned)m->n * 2 > m->nslot) return msbt_reindex(m);
    unsigned h = label_hash(label) & (m->nslot - 1);
    while (m->slot[h] >= 0) h = (h + 1) & (m->nslot - 1);
    m->slot[h] = m->n - 1;
    return 1;
}

void msbt_free(Msbt *m) {
    for (int i = 0; i < m->n; i++) free(m->v[i].label), free(m->v[i].text), free(m->v[i].atr);
    free(m->v);
    free(m->slot);
    memset(m, 0, sizeof *m);
}

int msbt_read(Msbt *m, const unsigned char *b, size_t n) {
    memset(m, 0, sizeof *m);
    if (n < 0x20 || memcmp(b, "MsgStdBn", 8) || b[8] != 0xFF || b[9] != 0xFE || b[0xC] != 1) return 0;   /* (little endian, UTF-16) */
    memcpy(m->head, b, 0x20);
    const unsigned char *lbl = NULL, *atr = NULL, *txt = NULL;
    size_t lsize = 0, asize = 0, tsize = 0, o = 0x20;
    for (unsigned s = 0, ns = le16(b + 0xE); s < ns; s++) {
        if (o + 16 > n) return 0;
        size_t size = le32(b + o + 4);
        if (size > n - o - 16) return 0;
        const unsigned char *d = b + o + 16;
        if (!memcmp(b + o, "LBL1", 4)) lbl = d, lsize = size;
        else if (!memcmp(b + o, "ATR1", 4)) atr = d, asize = size;
        else if (!memcmp(b + o, "TXT2", 4)) txt = d, tsize = size;
        else return 0;   /* (another section: not one this writes back) */
        o = (o + 16 + size + 15) & ~(size_t)15;
    }
    if (!lbl || !txt || lsize < 4 || tsize < 4) return 0;
    uint32_t count = le32(txt);
    if (count > (tsize - 4) / 4) return 0;
    if (atr) {
        if (asize < 8 || le32(atr) != count || (le32(atr + 4) && (uint64_t)le32(atr + 4) * count > asize - 8)) return 0;
        m->has_atr = 1, m->atr_size = le32(atr + 4);
    }
    m->buckets = le32(lbl);
    if (!m->buckets || (uint64_t)m->buckets * 8 + 4 > lsize) return 0;
    int order = 0;
    for (unsigned k = 0; k < m->buckets; k++) {
        uint32_t cnt = le32(lbl + 4 + 8 * k);
        size_t q = le32(lbl + 8 + 8 * k);
        for (uint32_t j = 0; j < cnt; j++) {
            if (q >= lsize) goto bad;
            size_t ln = lbl[q];
            if (q + 1 + ln + 4 > lsize) goto bad;
            uint32_t idx = le32(lbl + q + 1 + ln);
            if (idx >= count) goto bad;
            size_t start = le32(txt + 4 + 4 * idx), end = idx + 1 < count ? le32(txt + 8 + 4 * idx) : tsize;
            if (start < 4 + 4ull * count || end < start || end > tsize) goto bad;
            char *label = malloc(ln + 1);
            unsigned char *t = malloc(end - start ? end - start : 1), *a = NULL;
            if (m->has_atr && m->atr_size && (a = malloc(m->atr_size))) memcpy(a, atr + 8 + (size_t)m->atr_size * idx, m->atr_size);
            if (!label || !t || (m->has_atr && m->atr_size && !a)) { free(label); free(t); free(a); goto bad; }
            memcpy(label, lbl + q + 1, ln), label[ln] = 0;
            memcpy(t, txt + start, end - start);
            if (!msbt_push(m, label, t, end - start, a, (int)idx, order++)) { free(label); free(t); free(a); goto bad; }
            q += 1 + ln + 4;
        }
    }
    if (!msbt_reindex(m)) goto bad;
    return 1;
bad:
    msbt_free(m);
    return 0;
}

typedef struct Key { long long a; int b, i; } Key;
static int by_key(const void *x, const void *y) {
    const Key *p = x, *q = y;
    return p->a != q->a ? (p->a < q->a ? -1 : 1) : p->b != q->b ? (p->b < q->b ? -1 : 1) : 0;
}
static unsigned msbt_bucket(const char *s, unsigned buckets) {   /* (the file's: LBL1's hash) */
    uint32_t h = 0;
    for (; *s; s++) h = h * 0x492 + (unsigned char)*s;
    return h % buckets;
}

unsigned char *msbt_write(const Msbt *m, size_t *size) {
    int n = m->n;
    unsigned buckets = m->buckets ? m->buckets : 101;
    Key *msg = malloc(sizeof *msg * (size_t)(n ? n : 1)), *lab = malloc(sizeof *lab * (size_t)(n ? n : 1));
    int *no = malloc(sizeof *no * (size_t)(n ? n : 1));
    if (!msg || !lab || !no) { free(msg); free(lab); free(no); return NULL; }
    size_t lsize = 4 + 8ull * buckets, tsize = 4 + 4ull * n, asize = 8 + (size_t)m->atr_size * n;
    for (int i = 0; i < n; i++) {
        msg[i] = (Key){m->v[i].index, m->v[i].order, i};
        lab[i] = (Key){msbt_bucket(m->v[i].label, buckets), m->v[i].order, i};
        lsize += 1 + strlen(m->v[i].label) + 4;
        tsize += m->v[i].len;
    }
    qsort(msg, (size_t)n, sizeof *msg, by_key);   /* (the messages in the order read, the new ones after) */
    qsort(lab, (size_t)n, sizeof *lab, by_key);   /* (the labels by bucket, each in the order read) */
    for (int k = 0; k < n; k++) no[msg[k].i] = k;
    int nsec = 2 + m->has_atr;
#define SEC(s) ((16 + (s) + 15) & ~(size_t)15)
    size_t total = 0x20 + SEC(lsize) + (m->has_atr ? SEC(asize) : 0) + SEC(tsize);
    unsigned char *b = malloc(total);
    if (!b) { free(msg); free(lab); free(no); return NULL; }
    memset(b, 0xAB, total);
    memcpy(b, m->head, 0x20);
    if (memcmp(b, "MsgStdBn", 8)) memcpy(b, "MsgStdBn\xFF\xFE\0\0\x01\x03", 14), memset(b + 0xE, 0, 0x12);
    b[0xE] = (unsigned char)nsec, b[0xF] = 0;
    wr32(b + 0x12, (uint32_t)total);
    size_t o = 0x20;
    unsigned char *s = b + o;   /* LBL1 */
    memcpy(s, "LBL1", 4), wr32(s + 4, (uint32_t)lsize), memset(s + 8, 0, 8);
    s += 16;
    wr32(s, buckets);
    size_t q = 4 + 8ull * buckets;
    for (unsigned k = 0, j = 0; k < buckets; k++) {
        unsigned start = j;
        wr32(s + 8 + 8 * k, (uint32_t)q);
        for (; j < (unsigned)n && lab[j].a == (long long)k; j++) {
            const MsbtMsg *x = &m->v[lab[j].i];
            size_t ln = strlen(x->label);
            s[q] = (unsigned char)ln;
            memcpy(s + q + 1, x->label, ln);
            wr32(s + q + 1 + ln, (uint32_t)no[lab[j].i]);
            q += 1 + ln + 4;
        }
        wr32(s + 4 + 8 * k, j - start);
    }
    o += SEC(lsize);
    if (m->has_atr) {
        s = b + o;
        memcpy(s, "ATR1", 4), wr32(s + 4, (uint32_t)asize), memset(s + 8, 0, 8);
        s += 16;
        wr32(s, (uint32_t)n), wr32(s + 4, m->atr_size);
        for (int k = 0; k < n && m->atr_size; k++) {
            const MsbtMsg *x = &m->v[msg[k].i];
            if (x->atr) memcpy(s + 8 + (size_t)m->atr_size * k, x->atr, m->atr_size);
            else memset(s + 8 + (size_t)m->atr_size * k, 0, m->atr_size);
        }
        o += SEC(asize);
    }
    s = b + o;
    memcpy(s, "TXT2", 4), wr32(s + 4, (uint32_t)tsize), memset(s + 8, 0, 8);
    s += 16;
    wr32(s, (uint32_t)n);
    q = 4 + 4ull * n;
    for (int k = 0; k < n; k++) {
        const MsbtMsg *x = &m->v[msg[k].i];
        wr32(s + 4 + 4 * k, (uint32_t)q);
        memcpy(s + q, x->text, x->len);
        q += x->len;
    }
#undef SEC
    free(msg); free(lab); free(no);
    *size = total;
    return b;
}

/* ---- XML: .xmsbt and .prcxml --------------------------------------------------------------------- */
/* the value of attribute name in the tag [p, end), into out (UTF-8, not decoded): 1 found */
static int attr(const char *p, const char *end, const char *name, char *out, size_t n) {
    size_t nl = strlen(name);
    for (const char *s = p; s + nl + 2 < end; s++) {
        if (strncmp(s, name, nl) || (s > p && !isspace((unsigned char)s[-1]))) continue;
        const char *e = s + nl;
        while (e < end && isspace((unsigned char)*e)) e++;
        if (e >= end || *e != '=') continue;
        e++;
        while (e < end && isspace((unsigned char)*e)) e++;
        if (e >= end || (*e != '"' && *e != '\'')) continue;
        char q = *e++;
        const char *v = e;
        while (e < end && *e != q) e++;
        size_t k = (size_t)(e - v) < n ? (size_t)(e - v) : n - 1;
        memcpy(out, v, k), out[k] = 0;
        return 1;
    }
    return 0;
}

/* XML's text [p, end) with its entities as characters: malloc'd UTF-8 */
static char *unescape(const char *p, const char *end) {
    char *out = malloc((size_t)(end - p) + 1), *o = out;
    if (!out) return NULL;
    while (p < end) {
        if (*p != '&') { *o++ = *p++; continue; }
        const char *semi = memchr(p, ';', (size_t)(end - p));
        if (!semi || semi - p > 12) { *o++ = *p++; continue; }
        size_t k = (size_t)(semi - p - 1);
        const char *e = p + 1;
        if (k == 3 && !strncmp(e, "amp", 3)) *o++ = '&';
        else if (k == 2 && !strncmp(e, "lt", 2)) *o++ = '<';
        else if (k == 2 && !strncmp(e, "gt", 2)) *o++ = '>';
        else if (k == 4 && !strncmp(e, "quot", 4)) *o++ = '"';
        else if (k == 4 && !strncmp(e, "apos", 4)) *o++ = '\'';
        else if (k > 1 && *e == '#') o += put_utf8(o, (uint32_t)strtoul(e + 1 + (e[1] == 'x' || e[1] == 'X'), NULL, e[1] == 'x' || e[1] == 'X' ? 16 : 10));
        else { *o++ = *p++; continue; }
        p = semi + 1;
    }
    *o = 0;
    return out;
}

int xmsbt_read(Msbt *m, const unsigned char *b, size_t n) {
    char *s = text_utf8(b, n);
    if (!s) return 0;
    int got = 0;
    for (char *p = strstr(s, "<entry"); p; p = strstr(p + 1, "<entry")) {
        char *gt = strchr(p, '>');
        if (!gt) break;
        char label[256];
        if (!attr(p + 6, gt, "label", label, sizeof label) || !*label) continue;
        char *close = strstr(gt, "</entry>"), *t = strstr(gt, "<text");
        if (!t || (close && t > close)) continue;
        char *tgt = strchr(t, '>');
        if (!tgt) break;
        if (tgt[-1] == '/') continue;   /* (<text/>: none) */
        char *te = strstr(tgt + 1, "</text>");
        if (!te) break;
        char *v = unescape(tgt + 1, te);
        size_t len;
        unsigned char *u = v ? mod_names_utf16(v, &len) : NULL;
        if (u && msbt_set(m, label, u, len)) got++;
        free(u);
        free(v);
        p = te;
    }
    free(s);
    return got;
}

int prcxml_chara(const unsigned char *b, size_t n, uint64_t id, int pos, int nidx[8], int group[8]) {
    for (int c = 0; c < 8; c++) nidx[c] = group[c] = -1;
    char *s = text_utf8(b, n);
    if (!s) return 0;
    char *list = strstr(s, "\"db_root\"");
    if (!list) list = strstr(s, "'db_root'");
    char *p = list ? strchr(list, '>') : NULL;
    int found = 0, depth = 0, at = -1, in = 0, f_n[8], f_g[8];
    uint64_t f_id = 0;
    while (p && *p && !found) {
        char *lt = strchr(p, '<');
        if (!lt) break;
        if (lt[1] == '?' || lt[1] == '!') { p = strchr(lt, '>'); continue; }
        char *gt = strchr(lt, '>');
        if (!gt) break;
        if (lt[1] == '/') {   /* a closing tag */
            if (depth == 0) break;   /* (the list's end) */
            if (--depth == 0 && in) {
                in = 0;
                if ((id && f_id == id) || (!f_id && at == pos)) {
                    memcpy(nidx, f_n, sizeof f_n), memcpy(group, f_g, sizeof f_g);
                    found = 1;
                }
            }
            p = gt + 1;
            continue;
        }
        int self = gt[-1] == '/';
        char name[16] = "", hash[64] = "", ix[16];
        size_t k = 0;
        for (const char *c = lt + 1; c < gt && k + 1 < sizeof name && !isspace((unsigned char)*c) && *c != '/'; c++) name[k++] = *c;
        name[k] = 0;
        if (depth == 0) {   /* a child of db_root: its position */
            at = attr(lt, gt, "index", ix, sizeof ix) ? atoi(ix) : at + 1;
            if (!strcmp(name, "struct") && !self) {
                in = 1, f_id = 0;
                for (int c = 0; c < 8; c++) f_n[c] = f_g[c] = -1;
            }
        } else if (in && depth == 1 && attr(lt, gt, "hash", hash, sizeof hash)) {
            char *te = strchr(gt + 1, '<');
            char val[96] = "";
            if (te && !self) {
                size_t vl = (size_t)(te - gt - 1) < sizeof val ? (size_t)(te - gt - 1) : sizeof val - 1;
                memcpy(val, gt + 1, vl), val[vl] = 0;
            }
            char *v = val;
            while (isspace((unsigned char)*v)) v++;
            for (char *e = v + strlen(v); e > v && isspace((unsigned char)e[-1]);) *--e = 0;
            int c;
            if (strlen(hash) == 9 && hash[0] == 'n' && !strcmp(hash + 3, "_index") && (c = atoi(hash + 1)) >= 0 && c < 8 && isdigit((unsigned char)hash[1]))
                f_n[c] = atoi(v);
            else if (strlen(hash) == 9 && hash[0] == 'c' && !strcmp(hash + 3, "_group") && (c = atoi(hash + 1)) >= 0 && c < 8 && isdigit((unsigned char)hash[1]))
                f_g[c] = atoi(v);
            else if (!strcmp(hash, "ui_chara_id")) f_id = mod_names_hash40(v);
        }
        if (!self) depth++;
        p = gt + 1;
    }
    free(s);
    return found;
}

/* ---- paracobn (.prc, .prcx) -------------------------------------------------------------------------- */
/* "paracobn", u32 hash table size, u32 ref table size, the hashes (u64), the ref table, the values: a type
 * byte each (1-3: 1 byte, 4-5: 2, 6-10: 4 - 9 a hash's index; 11 list: count, offsets from it; 12 struct:
 * count, ref table offset of (hash index, offset from it) pairs) */
typedef struct Pv { const unsigned char *b; size_t n, refs, root; uint32_t nh; } Pv;
static int pv_open(Pv *p, const unsigned char *b, size_t n) {
    if (n < 16 || memcmp(b, "paracobn", 8)) return 0;
    p->b = b, p->n = n, p->nh = le32(b + 8) / 8;
    p->refs = 16 + (size_t)le32(b + 8);
    p->root = p->refs + (size_t)le32(b + 12);
    return p->refs <= n && p->root < n && b[p->root] == 12;
}
static uint64_t pv_hash(const Pv *p, uint32_t i) { return i < p->nh ? ((uint64_t)le32(p->b + 16 + 8ull * i) | (uint64_t)le32(p->b + 20 + 8ull * i) << 32) & 0xFFFFFFFFFFull : 0; }
static uint32_t pv_count(const Pv *p, size_t o) { return o + 5 <= p->n ? le32(p->b + o + 1) : 0; }
/* a struct's child i: its offset (0 bad), its name */
static size_t pv_field(const Pv *p, size_t o, uint32_t i, uint64_t *hash) {
    if (o + 9 > p->n) return 0;
    size_t r = p->refs + le32(p->b + o + 5) + 8ull * i;
    if (r + 8 > p->root) return 0;
    *hash = pv_hash(p, le32(p->b + r));
    size_t c = o + le32(p->b + r + 4);
    return c < p->n ? c : 0;
}
static size_t pv_item(const Pv *p, size_t o, uint32_t i) {   /* a list's child i */
    if (o + 9 + 4ull * i > p->n) return 0;
    size_t c = o + le32(p->b + o + 5 + 4ull * i);
    return c < p->n ? c : 0;
}
static int pv_int(const Pv *p, size_t o, int *v) {   /* a value of an integer type */
    unsigned t = p->b[o];
    if ((t == 1 || t == 2 || t == 3) && o + 2 <= p->n) *v = t == 2 ? (signed char)p->b[o + 1] : p->b[o + 1];
    else if ((t == 4 || t == 5) && o + 3 <= p->n) *v = t == 4 ? (short)le16(p->b + o + 1) : (int)le16(p->b + o + 1);
    else if ((t == 6 || t == 7) && o + 5 <= p->n) *v = (int)le32(p->b + o + 1);
    else return 0;
    return 1;
}

int prc_chara(const unsigned char *b, size_t n, uint64_t id, int pos, int nidx[8], int group[8], size_t at[8], int *where) {
    for (int c = 0; c < 8; c++) nidx[c] = group[c] = -1, at[c] = 0;
    Pv p;
    if (!pv_open(&p, b, n)) return 0;
    uint64_t root_h = mod_names_hash40("db_root"), id_h = mod_names_hash40("ui_chara_id");
    uint64_t nh[8], gh[8];
    for (int c = 0; c < 8; c++) {
        char k[32];
        snprintf(k, sizeof k, "n%02d_index", c), nh[c] = mod_names_hash40(k);
        snprintf(k, sizeof k, "c%02d_group", c), gh[c] = mod_names_hash40(k);
    }
    size_t list = 0;
    for (uint32_t i = 0, cnt = pv_count(&p, p.root); i < cnt && !list; i++) {
        uint64_t h;
        size_t o = pv_field(&p, p.root, i, &h);
        if (o && h == root_h && b[o] == 11) list = o;
    }
    if (!list) return 0;
    uint32_t cnt = pv_count(&p, list);
    if (cnt > n) return 0;
    for (int pass = 0; pass < 2; pass++)   /* (by its ui_chara_id; then, none having it, by position) */
        for (uint32_t i = 0; i < cnt; i++) {
            if (pass && (int)i != pos) continue;
            size_t e = pv_item(&p, list, i);
            if (!e || b[e] != 12) continue;
            uint32_t fc = pv_count(&p, e);
            if (fc > n) continue;
            uint64_t eid = 0;
            for (uint32_t f = 0; f < fc; f++) {
                uint64_t h;
                size_t o = pv_field(&p, e, f, &h);
                if (o && h == id_h && b[o] == 9 && o + 5 <= n) eid = pv_hash(&p, le32(b + o + 1));
            }
            if (pass ? eid != 0 : (!id || eid != id)) continue;
            for (uint32_t f = 0; f < fc; f++) {
                uint64_t h;
                int v;
                size_t o = pv_field(&p, e, f, &h);
                if (!o || !pv_int(&p, o, &v)) continue;
                for (int c = 0; c < 8; c++) {
                    if (h == nh[c]) { nidx[c] = v; if (b[o] == 2 || b[o] == 3) at[c] = o + 1; }
                    if (h == gh[c]) group[c] = v;
                }
            }
            if (where) *where = (int)i;
            return 1;
        }
    return 0;
}

#ifndef _WIN32
#include <errno.h>
#include <sys/stat.h>

int mod_names_on(void) {
    const char *v = getenv("SSBU_MODS_NAMES");
    return !v || strcmp(v, "0");
}

/* "msg_name" then "" or "+<region>", then ext */
static int name_file(const char *p, const char *dir, const char *stem, const char *ext) {
    size_t dl = strlen(dir), sl = strlen(stem), el = strlen(ext), pl = strlen(p);
    if (pl < dl + sl + el || strncmp(p, dir, dl) || strncmp(p + dl, stem, sl) || strcmp(p + pl - el, ext)) return 0;
    const char *mid = p + dl + sl, *end = p + pl - el;
    return mid == end || (*mid == '+' && !memchr(mid, '/', (size_t)(end - mid)));
}

int mod_names_path(const char *p) {
    return name_file(p, "ui/message/", "msg_name", ".msbt") || name_file(p, "ui/message/", "msg_name", ".xmsbt") ||
           !strcmp(p, "ui/param/database/ui_chara_db.prcx") || !strcmp(p, "ui/param/database/ui_chara_db.prcxml");
}

/* the game's files, read once (mod_game_file_hook): msg_name's us_en (the language the game runs in) */
static struct { int ok; unsigned char *msg, *db; uint64_t msgn, dbn; Msbt m; } game;
static int game_load(int log) {
    if (game.ok) return 1;
    unsigned char *msg = mod_game_file_hook ? mod_game_file_hook("ui/message/msg_name+us_en.msbt", &game.msgn) : NULL;
    unsigned char *db = mod_game_file_hook ? mod_game_file_hook(MOD_NAMES_DB, &game.dbn) : NULL;
    int i8[8], g8[8];
    size_t a8[8];
    if (!msg || !db || !msbt_read(&game.m, msg, game.msgn) || !prc_chara(db, game.dbn, mod_names_hash40("ui_chara_mario"), -1, i8, g8, a8, NULL)) {
        if (log) fprintf(stderr, "[mods] names: the game's msg_name or ui_chara_db cannot be read; the mods' names are left out\n");
        free(msg);
        free(db);
        return 0;
    }
    game.msg = msg, game.db = db, game.ok = 1;
    return 1;
}

static unsigned char *read_file(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    unsigned char *b = size > 0 && size < (32l << 20) ? malloc((size_t)size) : NULL;
    if (b && fread(b, 1, (size_t)size, f) != (size_t)size) { free(b); b = NULL; }
    fclose(f);
    *n = b ? (size_t)size : 0;
    return b;
}

/* A label "<prefix>_DD_<fighter>": the prefix's length, DD and where the fighter starts; 0 not one */
static size_t indexed(const char *label, int *idx, const char **fighter) {
    if (strncmp(label, "nam_", 4)) return 0;
    for (const char *p = label + 4; *p; p++)
        if (p[0] == '_' && isdigit((unsigned char)p[1]) && isdigit((unsigned char)p[2]) && p[3] == '_' && p[4]) {
            *idx = (p[1] - '0') * 10 + (p[2] - '0'), *fighter = p + 4;
            return (size_t)(p - label);
        }
    return 0;
}
/* the families of a color's name (by its index) */
static const char *const FAM[] = {"nam_chr1", "nam_chr2", "nam_chr3", "nam_stage_name"};
enum { NFAM = 4 };
static int fam_of(const char *label, size_t plen) {
    for (int k = 0; k < NFAM; k++) if (strlen(FAM[k]) == plen && !strncmp(label, FAM[k], plen)) return k;
    return -1;
}
static int of_fighter(const char *label, const char *f) {   /* label ends in "_<f>" */
    size_t l = strlen(label), fl = strlen(f);
    return fl && l > fl + 1 && label[l - fl - 1] == '_' && !strcmp(label + l - fl, f);
}

typedef struct Slot { char fighter[24]; int dest, own; char mod[128]; unsigned char *t[NFAM]; size_t tl[NFAM]; } Slot;   /* own: the name you gave it */
typedef struct Glob { char *label; unsigned char *text; size_t len; char mod[128]; } Glob;
struct ModNames { Slot *slot; int nslot; Glob *glob; int nglob; int broken; };

static void slots_free(Slot *v, int n) {
    for (int i = 0; i < n; i++) for (int k = 0; k < NFAM; k++) free(v[i].t[k]);
    free(v);
}
static void globs_free(Glob *v, int n) {
    for (int i = 0; i < n; i++) free(v[i].label), free(v[i].text);
    free(v);
}

/* game's text of a label, NULL none */
static const MsbtMsg *game_msg(const char *label) {
    int i = msbt_find(&game.m, label);
    return i >= 0 ? &game.m.v[i] : NULL;
}

/* What mod m names (game_load done): a slot per color it names (by where it loads), and its labels
 * of no index when it has all 8 colors; appended. log: say what was left out. */
static void mod_plan(const ModList *l, const ModInfo *m, Slot **sv, int *sn, Glob **gv, int *gn, int log) {
    Msbt mt;
    msbt_empty(&mt);
    int files = 0, prc_file = 0, nover[8], grp[8];
    for (int c = 0; c < 8; c++) nover[c] = grp[c] = -1;
    const char *f = m->fighter;
    int gidx[8], ggrp[8], gpos = -1;
    size_t gat[8];
    char cid[48];
    snprintf(cid, sizeof cid, "ui_chara_%s", f);
    int known = f[0] && prc_chara(game.db, game.dbn, mod_names_hash40(cid), -1, gidx, ggrp, gat, &gpos);
    /* its texts: a whole msbt's that are not the game's (us_en's first), then its xmsbt's over them */
    for (int pass = 0; pass < 4; pass++)
        for (int k = 0; k < m->npaths; k++) {
            const char *p = m->paths[k];
            int want = pass == 0 ? !strcmp(p, "ui/message/msg_name+us_en.msbt") : pass == 1 ? !strcmp(p, MOD_NAMES_MSBT)
                     : pass == 2 ? !strcmp(p, "ui/message/msg_name.xmsbt") : !strcmp(p, "ui/message/msg_name+us_en.xmsbt");
            int prc = pass == 0 && (!strcmp(p, "ui/param/database/ui_chara_db.prcx") || !strcmp(p, "ui/param/database/ui_chara_db.prcxml"));
            if (!want && !prc) continue;
            char path[4096];
            snprintf(path, sizeof path, "%s/%s/%s", l->root, m->dir, m->real[k]);
            size_t n;
            unsigned char *b = read_file(path, &n);
            if (!b) continue;
            if (prc) {   /* its name indices for its fighter */
                int ni[8], gi[8], ok;
                size_t at[8];
                prc_file = 1;
                ok = known && (p[strlen(p) - 1] == 'x' ? prc_chara(b, n, mod_names_hash40(cid), gpos, ni, gi, at, NULL)
                                                       : prcxml_chara(b, n, mod_names_hash40(cid), gpos, ni, gi));
                if (ok) memcpy(nover, ni, sizeof ni), memcpy(grp, gi, sizeof gi);
            } else if (pass <= 1) {
                Msbt w;
                if (!files && msbt_read(&w, b, n)) {   /* (one whole file: us_en's if there) */
                    for (int i = 0; i < w.n; i++) {
                        const MsbtMsg *g = game_msg(w.v[i].label);
                        if (!g || g->len != w.v[i].len || memcmp(g->text, w.v[i].text, g->len)) msbt_set(&mt, w.v[i].label, w.v[i].text, w.v[i].len);
                    }
                    msbt_free(&w);
                    files++;
                } else if (!files && log) fprintf(stderr, "[mods] %s: %s is not a message file that can be read; its names are left out\n", m->key, p);
            } else files += xmsbt_read(&mt, b, n) > 0;
            free(b);
        }
    unsigned occ = m->colors & (m->all_colors ? m->all_colors : 0xFFu), mine = 0;
    for (int c = 0; c < 8; c++) if (m->slot_name[c][0] && (occ & 1u << c)) mine |= 1u << c;   /* (the names you gave its colors) */
    if (!mt.n && !mine) { msbt_free(&mt); return; }
    int others = 0, named = 0;
    for (int i = 0; i < mt.n; i++) {
        int ix;
        const char *who;
        size_t pl = indexed(mt.v[i].label, &ix, &who);
        if (pl ? strcmp(who, f) : !of_fighter(mt.v[i].label, f)) others++;
    }
    if (!known) {
        if (log) fprintf(stderr, "[mods] %s: msg_name: no fighter of its own the game names (%s); its %d names are left out\n", m->key, f[0] ? f : "none", mt.n + __builtin_popcount(mine));
        msbt_free(&mt);
        return;
    }
    for (int c = 0; c < 8; c++) {
        if (!(occ & 1u << c)) continue;
        int idx = nover[c] >= 0 ? nover[c] : gidx[c];
        const MsbtMsg *t[NFAM] = {0};
        int any = 0;
        for (int tries = 0; tries < 3 && !any; tries++) {
            if (tries == 1) {   /* (none there: its group's index - Peterroar's c02_group = 10 and nam_chr1_10_gaogaen) */
                if (grp[c] < 0 || grp[c] == idx) continue;
                idx = grp[c];
            } else if (tries == 2) {   /* (one color only: the one index of its names that no color of the game has) */
                if (__builtin_popcount(occ) != 1) break;
                int orphan = -1, several = 0;
                for (int i = 0; i < mt.n; i++) {
                    int ix;
                    const char *who;
                    size_t pl = indexed(mt.v[i].label, &ix, &who);
                    if (!pl || strcmp(who, f) || fam_of(mt.v[i].label, pl) < 0) continue;
                    int game_has = 0;
                    for (int k = 0; k < 8; k++) game_has |= gidx[k] == ix;
                    if (game_has) continue;
                    if (orphan >= 0 && orphan != ix) several = 1;
                    orphan = ix;
                }
                if (orphan < 0 || several) break;
                idx = orphan;
            }
            for (int k = 0; k < NFAM; k++) {
                char lb[96];
                snprintf(lb, sizeof lb, "%s_%02d_%s", FAM[k], idx, f);
                int i = msbt_find(&mt, lb);
                t[k] = i >= 0 ? &mt.v[i] : NULL;
                any |= !!t[k];
            }
        }
        const unsigned char *tx[NFAM] = {0};
        size_t tn[NFAM] = {0};
        for (int k = 0; k < NFAM; k++) if (t[k]) tx[k] = t[k]->text, tn[k] = t[k]->len;
        unsigned char *given = NULL, *upper = NULL;   /* (the name you gave it: as typed, and in capitals for nam_chr2/3) */
        if (mine & 1u << c) {
            char up[MOD_SLOT_NAME_MAX + 1];
            snprintf(up, sizeof up, "%s", m->slot_name[c]);
            for (char *p = up; *p; p++) *p = (char)toupper((unsigned char)*p);
            size_t gl = 0, ul = 0;
            given = mod_names_utf16(m->slot_name[c], &gl), upper = mod_names_utf16(up, &ul);
            if (given && upper) tx[0] = given, tn[0] = gl, tx[1] = tx[2] = upper, tn[1] = tn[2] = ul, any = 1;
        }
        int d = mod_color_to(m, c), same = 1;
        if (!any || d < 0 || d >= 8) { free(given); free(upper); continue; }
        for (int k = 0; k < NFAM && same; k++) {   /* (what that color shows already: nothing to do) */
            if (!tx[k]) continue;
            char lb[96];
            snprintf(lb, sizeof lb, "%s_%02d_%s", FAM[k], gidx[d], f);
            const MsbtMsg *g = game_msg(lb);
            same = g && g->len == tn[k] && !memcmp(g->text, tx[k], g->len);
        }
        if (same) { free(given); free(upper); continue; }
        Slot *q = realloc(*sv, sizeof *q * (size_t)(*sn + 1));
        if (!q) { free(given); free(upper); break; }
        *sv = q;
        Slot *s = &q[(*sn)++];
        memset(s, 0, sizeof *s);
        snprintf(s->fighter, sizeof s->fighter, "%s", f);
        snprintf(s->mod, sizeof s->mod, "%s", m->key);
        s->dest = d;
        s->own = !!(mine & 1u << c);
        for (int k = 0; k < NFAM; k++)
            if (tx[k] && (s->t[k] = malloc(tn[k]))) memcpy(s->t[k], tx[k], tn[k]), s->tl[k] = tn[k];
        free(given);
        free(upper);
        named++;
    }
    int unindexed = 0;
    for (int i = 0; i < mt.n; i++) {   /* its labels of no color's index: only with all 8 colors */
        int ix;
        const char *who;
        size_t pl = indexed(mt.v[i].label, &ix, &who);
        if (pl ? strcmp(who, f) : !of_fighter(mt.v[i].label, f)) continue;   /* (another fighter's) */
        if (pl && fam_of(mt.v[i].label, pl) >= 0) continue;                    /* (a color's name: above) */
        if (occ != 0xFFu) { unindexed++; continue; }
        Glob *q = realloc(*gv, sizeof *q * (size_t)(*gn + 1));
        if (!q) break;
        *gv = q;
        Glob *g = &q[(*gn)++];
        g->label = strdup(mt.v[i].label), g->text = malloc(mt.v[i].len), g->len = mt.v[i].len;
        snprintf(g->mod, sizeof g->mod, "%s", m->key);
        if (g->text) memcpy(g->text, mt.v[i].text, g->len);
        if (!g->label || !g->text) { free(g->label); free(g->text); (*gn)--; }
    }
    if (log) {
        if (others) fprintf(stderr, "[mods] %s: msg_name: %d name%s of other fighters left out (only %s's colors it has are named)\n", m->key, others, others == 1 ? "" : "s", f);
        if (unindexed) fprintf(stderr, "[mods] %s: msg_name: %d name%s for all of %s's colors left out (it has not all 8)\n", m->key, unindexed, unindexed == 1 ? "" : "s", f);
        if (prc_file) fprintf(stderr, "[mods] %s: ui_chara_db: only its name indices are read\n", m->key);
        if (!named && !*gn && files) fprintf(stderr, "[mods] %s: msg_name: no name of its colors changes\n", m->key);
    }
    msbt_free(&mt);
}

ModNames *mod_names_new(void) {
    return calloc(1, sizeof(ModNames));   /* (the game's files read with the first mod that has names) */
}

/* Whether mod m has names to read: a name file, or a name you gave one of its colors */
static int has_names(const ModInfo *m) {
    for (int c = 0; c < MOD_COLORS; c++) if (m->slot_name[c][0]) return 1;
    for (int k = 0; k < m->npaths; k++) if (mod_names_path(m->paths[k])) return 1;
    return 0;
}

void mod_names_add(ModNames *s, const ModList *l, const ModInfo *m) {
    if (!s || !m->enabled) return;
    int has = has_names(m);
    if (!has || s->broken) return;
    if (!game_load(1)) { s->broken = 1; return; }
    mod_plan(l, m, &s->slot, &s->nslot, &s->glob, &s->nglob, 1);
}

int mod_names_of(const ModList *l, const ModInfo *m, char out[MOD_COLORS][96]) {
    for (int c = 0; c < MOD_COLORS; c++) out[c][0] = 0;
    if (!has_names(m) || !mod_names_on() || !game_load(0)) return 0;
    Slot *sv = NULL;
    Glob *gv = NULL;
    int sn = 0, gn = 0, k = 0;
    mod_plan(l, m, &sv, &sn, &gv, &gn, 0);
    for (int i = 0; i < sn; i++) {
        int f = sv[i].t[0] ? 0 : sv[i].t[1] ? 1 : sv[i].t[2] ? 2 : 3;
        if (sv[i].dest >= 0 && sv[i].dest < MOD_COLORS && !out[sv[i].dest][0]) mod_names_utf8(sv[i].t[f], sv[i].tl[f], out[sv[i].dest], 96), k++;
    }
    slots_free(sv, sn);
    globs_free(gv, gn);
    return k;
}

/* bytes written to file (its folders made; the same bytes there already: left, its date too) - 1 done */
static int write_same(const char *file, const unsigned char *b, size_t n) {
    size_t had_n;
    unsigned char *had = read_file(file, &had_n);
    int same = had && had_n == n && !memcmp(had, b, n);
    free(had);
    if (same) return 1;
    char path[4200], tmp[4300];
    snprintf(path, sizeof path, "%s", file);
    for (char *s = strchr(path + 1, '/'); s; s = strchr(s + 1, '/')) {
        *s = 0;
        int ok = !mkdir(path, 0755) || errno == EEXIST;
        *s = '/';
        if (!ok) return 0;
    }
    snprintf(tmp, sizeof tmp, "%s.new", file);
    FILE *w = fopen(tmp, "wb");
    int ok = w && fwrite(b, 1, n, w) == n;
    if (w) ok &= fclose(w) == 0;
    if (ok && !rename(tmp, file)) return 1;
    remove(tmp);
    return 0;
}

/* the file as one of the list's: at *at (-1: appended) */
static int put_file(ModArcFile **v, int *n, int *cap, int at, const char *dest, const char *src, const char *mod) {
    struct stat st;
    if (stat(src, &st)) return 0;
    if (at < 0) {
        if (*n == *cap) {
            int c = *cap ? *cap * 2 : 16;
            ModArcFile *q = realloc(*v, sizeof *q * (size_t)c);
            if (!q) return 0;
            *v = q, *cap = c;
        }
        at = (*n)++;
        memset(&(*v)[at], 0, sizeof **v);
        (*v)[at].dest = strdup(dest), (*v)[at].mod = strdup(mod);
    }
    ModArcFile *f = &(*v)[at];
    free(f->src);
    f->src = strdup(src);
    f->size = (uint64_t)st.st_size;
    f->mtime = (uint64_t)st.st_mtim.tv_sec * 1000000000ull + (uint64_t)st.st_mtim.tv_nsec;
    return f->dest && f->src && f->mod;
}

/* How many of the hash keys of the game's .prc g (paracobn: its key table at 16, size at 8) a .prc b has
 * not; -1 one not read */
static int prc_keys_missing(const unsigned char *b, size_t n, const unsigned char *g, size_t gn) {
    if (n < 16 || gn < 16 || memcmp(b, "paracobn", 8) || memcmp(g, "paracobn", 8)) return -1;
    uint32_t bs, gs;
    memcpy(&bs, b + 8, 4), memcpy(&gs, g + 8, 4);
    if (16 + (uint64_t)bs > n || 16 + (uint64_t)gs > gn) return -1;
    int missing = 0;
    for (uint32_t i = 0; i + 8 <= gs; i += 8) {
        int in = 0;
        for (uint32_t j = 0; j + 8 <= bs && !in; j += 8) in = !memcmp(g + 16 + i, b + 16 + j, 8);
        missing += !in;
    }
    return missing;
}

int mod_names_finish(ModNames *s, const ModList *l, ModArcFile **v, int *n, int *cap) {
    if (!s) return 0;
    int added = 0;
    if ((!s->nslot && !s->nglob) || !game_load(0)) goto done;
    /* the base: a mod's whole ui_chara_db.prc (the first one: the one loaded), else the game's */
    int base_at = -1;
    for (int i = 0; i < *n && base_at < 0; i++) if (!strcmp((*v)[i].dest, MOD_NAMES_DB)) base_at = i;
    size_t dbn = game.dbn;
    unsigned char *db = NULL;
    int outdated = 0;   /* (the mod's base, of another version of the game: the game's instead, in its place) */
    if (base_at >= 0) {
        int i8[8], g8[8];
        size_t a8[8];
        db = read_file((*v)[base_at].src, &dbn);
        if (db && !prc_chara(db, dbn, mod_names_hash40("ui_chara_mario"), -1, i8, g8, a8, NULL)) free(db), db = NULL;
        if (!db) {
            fprintf(stderr, "[mods] %s: %s cannot be read; the mods' names are left out\n", (*v)[base_at].mod, MOD_NAMES_DB);
            goto done;
        }
        /* (one missing names of the game's would not be loaded - mod_arc's prc_missing_keys - and the
         * names given here with it: "Afro Falcon SSBU"'s, of an older game, 26 missing) */
        int missing = prc_keys_missing(db, dbn, game.db, game.dbn);
        if (missing) {
            fprintf(stderr, "[mods] %s: %s was made for another version of the game (%d of its names missing); the names go on the game's\n",
                    (*v)[base_at].mod, MOD_NAMES_DB, missing);
            free(db);
            db = NULL, outdated = 1;
        }
    }
    if (!db && (db = malloc(game.dbn))) memcpy(db, game.db, game.dbn), dbn = game.dbn;
    Msbt out;
    if (!db || !msbt_read(&out, game.msg, game.msgn)) { free(db); goto done; }
    char first[128] = "";
    for (int i = 0; i < s->nglob; i++) {   /* (every color's: the first mod's) */
        int before = 0;
        for (int j = 0; j < i; j++) before |= !strcmp(s->glob[j].label, s->glob[i].label);
        if (before) continue;
        msbt_set(&out, s->glob[i].label, s->glob[i].text, s->glob[i].len);
        if (!*first) snprintf(first, sizeof first, "%s", s->glob[i].mod);
    }
    int named = 0;
    for (int i = 0; i < s->nslot; i++) {
        Slot *e = &s->slot[i];
        int dup = -1;
        for (int j = 0; j < i && dup < 0; j++) if (!strcmp(s->slot[j].fighter, e->fighter) && s->slot[j].dest == e->dest) dup = j;
        if (dup >= 0) {
            fprintf(stderr, "[mods] %s: %s's color %d is named by %s (that mod comes first)\n", e->mod, mod_fighter_name(e->fighter), e->dest + 1, s->slot[dup].mod);
            continue;
        }
        char cid[48];
        snprintf(cid, sizeof cid, "ui_chara_%s", e->fighter);
        int bn[8], bg[8];
        size_t bat[8];
        if (!prc_chara(db, dbn, mod_names_hash40(cid), -1, bn, bg, bat, NULL) || !bat[e->dest] || bn[e->dest] < 0 || bn[e->dest] > 99) {
            fprintf(stderr, "[mods] %s: %s has no name index for color %d in ui_chara_db; its name is left out\n", e->mod, mod_fighter_name(e->fighter), e->dest + 1);
            continue;
        }
        unsigned char used[100] = {0};   /* (the fighter's indices: the game's, and the ones given already) */
        for (int k = 0; k < out.n; k++) {
            int ix;
            const char *who;
            if (indexed(out.v[k].label, &ix, &who) && !strcmp(who, e->fighter)) used[ix] = 1;
        }
        int K = 64;
        while (K < 100 && used[K]) K++;
        if (K >= 100) {
            fprintf(stderr, "[mods] %s: %s has no free name index left; the name of color %d is left out\n", e->mod, mod_fighter_name(e->fighter), e->dest + 1);
            continue;
        }
        int src = bn[e->dest], have[NFAM] = {0};
        int gn0 = game.m.n;
        for (int k = 0; k < gn0; k++) {   /* every label of the color's index, at K: the mod's text in the name's families */
            const MsbtMsg *g = &game.m.v[k];
            int ix;
            const char *who;
            size_t pl = indexed(g->label, &ix, &who);
            if (!pl || ix != src || strcmp(who, e->fighter)) continue;
            int fam = fam_of(g->label, pl);
            char lb[128];
            snprintf(lb, sizeof lb, "%.*s_%02d_%s", (int)pl, g->label, K, e->fighter);
            if (fam >= 0 && e->t[fam]) msbt_set(&out, lb, e->t[fam], e->tl[fam]), have[fam] = 1;
            else msbt_set(&out, lb, g->text, g->len);
        }
        for (int k = 0; k < NFAM; k++) {
            if (!e->t[k] || have[k]) continue;
            char lb[128];
            snprintf(lb, sizeof lb, "%s_%02d_%s", FAM[k], K, e->fighter);
            msbt_set(&out, lb, e->t[k], e->tl[k]);
        }
        db[bat[e->dest]] = (unsigned char)K;
        char shown[96];
        int fam = e->t[0] ? 0 : e->t[1] ? 1 : e->t[2] ? 2 : 3;
        mod_names_utf8(e->t[fam], e->tl[fam], shown, sizeof shown);
        fprintf(stderr, "[mods] %s: %s's color %d named \"%s\"%s\n", e->mod, mod_fighter_name(e->fighter), e->dest + 1, shown, e->own ? " (the name you gave it)" : "");
        if (!*first) snprintf(first, sizeof first, "%s", e->mod);
        named++;
    }
    if (!named && !s->nglob) { msbt_free(&out); free(db); goto done; }
    size_t mn;
    unsigned char *mb = msbt_write(&out, &mn);
    Msbt check;
    int ok = mb && msbt_read(&check, mb, mn);
    if (ok) ok = check.n == out.n, msbt_free(&check);
    int i8[8], g8[8];
    size_t a8[8];
    ok = ok && prc_chara(db, dbn, mod_names_hash40("ui_chara_mario"), -1, i8, g8, a8, NULL);
    char cache[2048], own[1024], dir[2300], fm[2400], fd[2400];
    mod_normalize_cache(l->root, cache, sizeof cache);
    mod_root(own, sizeof own);
    const char *base = strrchr(l->root, '/');
    if (!strcmp(l->root, own) || (base && !strcmp(base, "/mods"))) snprintf(dir, sizeof dir, "%s/names", cache);
    else {
        char tag[17];
        mod_root_tag(l->root, tag);
        snprintf(dir, sizeof dir, "%s/names/%s", cache, tag);
    }
    snprintf(fm, sizeof fm, "%s/msg_name.msbt", dir);
    snprintf(fd, sizeof fd, "%s/ui_chara_db.prc", dir);
    if (!ok || !write_same(fm, mb, mn) || !write_same(fd, db, dbn)) {
        fprintf(stderr, "[mods] names: %s; the game's names are kept\n", ok ? "cannot write cache/mods/names" : "the files made do not read back");
    } else {
        added += put_file(v, n, cap, -1, MOD_NAMES_MSBT, fm, first);
        added += put_file(v, n, cap, base_at, MOD_NAMES_DB, fd, base_at >= 0 ? (*v)[base_at].mod : first) && base_at < 0;
        if (outdated) {   /* (the game's with the names: the mod's no longer) */
            char *m = strdup(first);
            if (m) free((*v)[base_at].mod), (*v)[base_at].mod = m;
        }
    }
    free(mb);
    msbt_free(&out);
    free(db);
done:
    slots_free(s->slot, s->nslot);
    globs_free(s->glob, s->nglob);
    free(s);
    return added;
}
#else
int mod_names_on(void) { return 0; }
int mod_names_path(const char *p) { (void)p; return 0; }
ModNames *mod_names_new(void) { return NULL; }
void mod_names_add(ModNames *s, const ModList *l, const ModInfo *m) { (void)s; (void)l; (void)m; }
int mod_names_finish(ModNames *s, const ModList *l, struct ModArcFile **v, int *n, int *cap) { (void)s; (void)l; (void)v; (void)n; (void)cap; return 0; }
int mod_names_of(const ModList *l, const ModInfo *m, char out[MOD_COLORS][96]) { (void)l; (void)m; for (int c = 0; c < MOD_COLORS; c++) out[c][0] = 0; return 0; }
#endif
