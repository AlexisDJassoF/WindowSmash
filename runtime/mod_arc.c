/* The mods' data.arc: see mod_arc.h. The table is built the way tools/mod_arc_proto.py does it
 * (openspec mod-support, decision 13; its comments say why each step is there):
 *
 * - A directory (DirInfo) loads its children: child k is FileInfo file_info_start_index + k, read
 *   from FileData file_start_index + k of its folder (folder_offsets[DirInfo.path.index]), the
 *   folder read in one pass. A mod's file goes into the child's own FileData, inside its folder,
 *   which is rebuilt past data.arc's end with its files in the same order and the mod's in place.
 * - A child that shares another's bytes (its info-to-data's load type 3: a shared group; 0: another
 *   color's own FileData) is unshared first: it reads its own FileData (an empty placeholder, or
 *   stale bytes nothing reads) through a FileInfoIndex of its own. If it was the shared file's
 *   source, the shared FileInfo keeps a copy of its path no lookup finds.
 * - Colors that read a replaced FileData directly (load type 0) get the original bytes in their own
 *   placeholder (ARCropolis' "reshare").
 * - Every file is a zstd frame with the header of the game's own (no content size, a 2 MiB window),
 *   of raw blocks: the game takes no uncompressed FileData. */
#define _CRT_SECURE_NO_WARNINGS
#include "mod_arc.h"
#include "mod_normalize.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../third_party/zstd/zstd.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

#define RAW_BLOCK (128u * 1024)
#define LOW40 ((1ull << 40) - 1)
#define CACHE_MAGIC "SSBUMODS"
#define CACHE_VERSION 32  /* (raise it when the table this builds changes; 2: every region of a regional file; 3: sound pairs; 4: models needing new files; 6: new FileData; 7: on, not for sounds; 9: voices on, cheers out; 10: params of another version; 11: last file stays last; 12: new files; 13: their flags; 14: their folder's FileData moved; 15: laid out in index order; 16: in the order the game reads them; 17: a slot something reads is not taken; 18: own files where they are; 19: their voices not regional; 20: bank IDs the game's; 21: their BINF the game's; 22: each color whole; 23: a body by its bones; 24: regional files kept whole on replace and reshare; 25: native one-slot effects and trails patched and indexed in search table; 26: cross-body slot cloning for Inkling; 27: auto .numshexb repair/synthesis, 0-mesh hiding, unlisted .nutexb registration, missing tex/mat fallbacks; 28: fix numshexb AllData name offset 0x60, MeshObject bsphere offset +0x5c, and hdr_tot validation; 29: .numshexb checked by count and names only, its spheres around its meshes, SSBU_MODS_REPAIR switches; 30: the fighters' names per color, msg_name and ui_chara_db made in cache/mods/names; 31: no dummy path for a FileInfo only its own path names; 32: a path several directories name names its own directory's) */

int mod_arc_from_cache;

static u16 rd16(const u8 *p) { u16 v; memcpy(&v, p, 2); return v; }
static u32 rd32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static u64 rd64(const u8 *p) { u64 v; memcpy(&v, p, 8); return v; }
static void wr16(u8 *p, u16 v) { memcpy(p, &v, 2); }
static void wr32(u8 *p, u32 v) { memcpy(p, &v, 4); }
static void wr64(u8 *p, u64 v) { memcpy(p, &v, 8); }
static u64 align(u64 v, u64 a) { return (v + a - 1) & ~(a - 1); }

static u64 hash40(const char *s) {   /* crc32 of the lower-case path | its length << 32 */
    static u32 table[256];
    if (!table[1])
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    u32 crc = 0xFFFFFFFFu;
    u64 n = 0;
    for (; s[n]; n++) {
        u8 ch = (u8)s[n];
        if (ch >= 'A' && ch <= 'Z') ch = (u8)(ch + 32);
        crc = table[(crc ^ ch) & 0xFF] ^ (crc >> 8);
    }
    return (u64)(crc ^ 0xFFFFFFFFu) | n << 32;
}

/* ---- zstd frames of raw blocks ---------------------------------------------------------------- */
/* A file's: magic, frame header 0x00 (no content size, not single segment), window 0x58 (2 MiB);
 * the table's: single segment with an 8-byte content size. Then 128 KiB blocks, 3-byte headers. */
static u64 raw_blocks(u64 n) { return n ? (n + RAW_BLOCK - 1) / RAW_BLOCK : 1; }
static u64 file_frame_size(u64 n) { return 6 + 3 * raw_blocks(n) + n; }
static u64 table_frame_size(u64 n) { return 13 + 3 * raw_blocks(n) + n; }

static void put_blocks(u8 *out, const u8 *data, u64 n) {
    u64 nb = raw_blocks(n);
    for (u64 b = 0; b < nb; b++) {
        u64 len = n - b * RAW_BLOCK < RAW_BLOCK ? n - b * RAW_BLOCK : RAW_BLOCK;
        u32 head = (u32)(len << 3) | (b + 1 == nb);
        out[0] = (u8)head, out[1] = (u8)(head >> 8), out[2] = (u8)(head >> 16);
        memcpy(out + 3, data + b * RAW_BLOCK, len);
        out += 3 + len;
    }
}

/* The size of mod file f as served (its own, or that of the bytes served in its place) */
static u64 fsize(const ModArc *a, int f) { return a->over && a->over[f] ? a->over_size[f] : a->files[f].size; }

/* Bytes [at, at + size) of the file frame of file `f` (size n), its block headers made here */
static int read_file_frame(const ModArcIO *io, int f, u64 n, u64 at, u8 *p, u64 size, const u8 *over) {
    static const u8 head[6] = {0x28, 0xB5, 0x2F, 0xFD, 0x00, 0x58};
    u64 nb = raw_blocks(n);
    while (size) {
        u64 got;
        if (at < 6) {
            got = 6 - at < size ? 6 - at : size;
            memcpy(p, head + at, got);
        } else {
            u64 r = at - 6, b = r / (3 + RAW_BLOCK), in = r % (3 + RAW_BLOCK);
            u64 len = n - b * RAW_BLOCK < RAW_BLOCK ? n - b * RAW_BLOCK : RAW_BLOCK;
            if (b >= nb) return 0;
            if (in < 3) {
                u32 h = (u32)(len << 3) | (b + 1 == nb);
                got = 3 - in < size ? 3 - in : size;
                for (u64 i = 0; i < got; i++) p[i] = (u8)(h >> 8 * (in + i));
            } else {
                u64 o = in - 3;
                if (o >= len) return 0;
                got = len - o < size ? len - o : size;
                u64 fo = b * RAW_BLOCK + o;
                if (over) memcpy(p, over + fo, got);
                else if (!io->mod(io->ctx, f, fo, p, got)) return 0;
            }
        }
        p += got, at += got, size -= got;
    }
    return 1;
}

/* ---- the file system table ------------------------------------------------------------------- */
typedef struct { u64 o; u32 size, count; } Tab;
typedef struct Table {
    u8 *t;
    u64 len;
    u32 buckets, regions;
    u64 bucket_table;
    Tab hash_to_path, paths, info_indices, dir_hash, dirs, folder_offsets, infos, i2d, datas;
} Table;
#define E(T, tab, i) ((T)->t + (T)->tab.o + (u64)(i) * (T)->tab.size)

static int parse(Table *T) {   /* tools/arc.py's layout (smash-arc's names) */
    const u8 *t = T->t;
    if (T->len < 0x58) return 0;
    u32 h[11];
    for (int i = 0; i < 11; i++) h[i] = rd32(t + 4 * i);
    u32 regions = t[56], extra_folders = rd32(t + 64), extra = rd32(t + 68), extra_2 = rd32(t + 80);
    u64 o = 0x58 + (u64)regions * 12;
    if (o + 16 > T->len) return 0;
    u32 quick_dirs = rd32(t + o), stream_hashes = rd32(t + o + 4), stream_indices = rd32(t + o + 8), stream_datas = rd32(t + o + 12);
    o += 16 + (u64)quick_dirs * 12;
    o += (u64)stream_hashes * 8 + (u64)stream_hashes * 12 + (u64)stream_indices * 4 + (u64)stream_datas * 16;
    if (o + 8 > T->len) return 0;
    u32 groups = rd32(t + o);
    T->buckets = rd32(t + o + 4);
    T->regions = regions;
    T->bucket_table = o + 8;
    o = T->bucket_table + (u64)T->buckets * 8;
#define TAB(name, n, sz) (T->name.o = o, T->name.size = (sz), T->name.count = (n), o += (u64)(n) * (sz))
    TAB(hash_to_path, groups, 8);
    TAB(paths, h[1], 32);
    TAB(info_indices, h[2], 8);
    TAB(dir_hash, h[3], 8);   /* dir_hash_to_info: hash40 | directory << 40 */
    TAB(dirs, h[3], 0x34);
    TAB(folder_offsets, h[4] + h[9] + extra_folders, 0x1C);
    o += (u64)h[5] * 8;   /* child_hashes */
    TAB(infos, h[6] + h[10] + extra, 16);
    TAB(i2d, h[7] + h[10] + extra_2, 12);
    TAB(datas, h[8] + h[10] + extra, 16);
#undef TAB
    return T->buckets && o <= T->len;
}

static long long path_index_hash(const Table *T, u64 h) {
    const u8 *b = T->t + T->bucket_table + h % T->buckets * 8;
    u32 start = rd32(b), count = rd32(b + 4);
    for (u64 k = start; k < (u64)start + count && k < T->hash_to_path.count; k++) {
        u64 v = rd64(E(T, hash_to_path, k));
        if ((v & LOW40) == h) return (long long)(v >> 40);
    }
    return -1;
}

static long long path_index(const Table *T, const char *path) { return path_index_hash(T, hash40(path)); }

/* CRC32 GF(2) linearity: compute hash40(new_pref + suffix) from hash40(old_pref + suffix) where
 * len(old_pref) == len(new_pref) and len(suffix) == fn_len, without needing the suffix string. */
static u64 hash40_remap_prefix(u64 old_h, const char *old_pref, const char *new_pref, u32 fn_len) {
    u32 crc = (u32)(hash40(old_pref) ^ hash40(new_pref));
    for (u32 i = 0; i < fn_len; i++)
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320u : 0);
    return (u64)((old_h & 0xFFFFFFFFull) ^ crc) | ((u64)(strlen(new_pref) + fn_len) << 32);
}

static long long dir_index(const Table *T, const char *path) {   /* the directory, -1 none */
    u64 h = hash40(path);
    for (u32 i = 0; i < T->dir_hash.count; i++) {
        u64 v = rd64(E(T, dir_hash, i));
        if ((v & LOW40) == h) return (v >> 40) < T->dirs.count ? (long long)(v >> 40) : -1;
    }
    return -1;
}

typedef struct { u64 off, stored, size; u32 flags; } Where;
static int data_where(const Table *T, u64 file_section, u32 i2d, Where *w) {   /* arc.py's _data */
    if (i2d >= T->i2d.count) return 0;
    u32 folder = rd32(E(T, i2d, i2d)), data = rd32(E(T, i2d, i2d) + 4);
    if (folder >= T->folder_offsets.count || data >= T->datas.count) return 0;
    const u8 *d = E(T, datas, data);
    w->off = file_section + rd64(E(T, folder_offsets, folder)) + (u64)rd32(d) * 4;
    w->stored = rd32(d + 4), w->size = rd32(d + 8), w->flags = rd32(d + 12);
    return 1;
}

/* A file's bytes as the game gets them (decompressed): malloc'd, NULL if not readable */
static u8 *read_original(const ModArcIO *io, const Where *w) {
    u8 *raw = malloc(w->stored ? w->stored : 1), *out;
    if (!raw || !io->arc(io->ctx, w->off, raw, w->stored)) { free(raw); return NULL; }
    if (!(w->flags & 3)) return raw;
    out = malloc(w->size ? w->size : 1);
    size_t r = out ? ZSTD_decompress(out, w->size, raw, w->stored) : 0;
    free(raw);
    if (!out || ZSTD_isError(r) || r != w->size) { free(out); return NULL; }
    return out;
}

/* ---- building -------------------------------------------------------------------------------- */
typedef struct Job {
    u32 folder, own, kind, comp;   /* comp: the FileData's compression bits (3: a zstd frame) */
    u64 src, body, real;           /* where the bytes are (SEG_*), their length, decompressed */
    int modded;                    /* a mod's file (not an original given back) */
    u32 seq;
    u32 order;                     /* where it goes among the folder's files: its index, or for a new FileData the slot it stands for */
} Job;

typedef struct { u32 d, k; } Child;

typedef struct Build {
    Table T;
    const ModArcIO *io;
    const ModArcFile *files;
    u64 file_section;
    u32 *cstart; Child *child;     /* FileInfo -> its (directory, child number) pairs */
    u8 *referenced;                /* FileData some info-to-data reads (before any change) */
    Job *jobs; u32 njobs, capjobs;
    u8 *new_paths; u32 nnew_paths;
    u8 *new_ii; u32 nnew_ii;
    u32 *ii_paths;                 /* per FileInfoIndex: how many paths name it (keep_source_path; made when first needed) */
    u64 home;                      /* the directory the file being placed is of (fighter/<f>/cNN's hash40; 0 none): unshare_to */
    u8 *at_home;                   /* per path: it names its home directory's child (made when first needed) */
    u8 *mem; u64 nmem;             /* originals given back, as frames */
    u32 unshared, reshared, identical, skipped;
    /* (mod-support 1.4h; SSBU_MODS_FRESH=0 turns it off) A child whose slot (start + k) is another
     * folder's file gets a new FileData (datas.count + j) as its own file (load type 1), its bytes laid
     * out in its directory's rebuilt folder where the slot would be - as the 9 own files of data.arc
     * whose FileData is not start + k. (A new folder and FileInfo read as another color's file was
     * tried first: the game never asked for it - a FileInfoIndex names a child of a directory.) */
    int fresh_on;
    int sounds_on;                      /* sounds too, made own files that are not regional (1.4i; SSBU_MODS_VOICES=0 turns it off) */
    u8 *fresh_datas; u32 nfresh;        /* the new FileData, 16 bytes each */
    /* (mod-support 1.4c; SSBU_MODS_NEW=0 turns it off) New files (config.json's new-dir-files): each a new
     * path, FileInfoIndex, FileInfo, info-to-data and FileData, its own file (load type 1) in its
     * directory's folder. A directory's children are a range of FileInfo, so a directory given new files
     * has its range copied past the table's FileInfo, the new ones after it (as ARCropolis does); its
     * children's FileInfoIndex follow the copies. */
    int new_on;
    /* (mod-model-repairs; SSBU_MODS_REPAIR=0 turns them all off, as before 27) The automatic model
     * repairs: unlisted .nutexb a material names, .numshexb checked and made from its .numshb, missing
     * textures; hiding 0-mesh parts (SSBU_MODS_REPAIR_HIDE=0 turns only it off) and invalid materials
     * of a .numdlb (SSBU_MODS_REPAIR_MAT=0). Off is for comparing: the unlisted .nutexb is what keeps a
     * model that names one from hanging the load. */
    int repair_on, hide_on, matfix_on;
    struct Add {
        int f; u32 d, data; long long pi;
        /* When f < 0: a vanilla data.arc file cloned into another slot's directory (cross-body move) */
        u64 path_h40, ext_h40, parent_h40, file_h40;
        u32 flags;
        Where w;
    } *adds; u32 nadds;
    struct Reloc { u32 d, start, count, to, added; } *relocs; u32 nrelocs;
    u8 *add_infos; u32 nadd_infos;      /* the new files' FileInfo, in the order of adds sorted by directory */
    u8 *new_i2d; u32 nnew_i2d;          /* 12 bytes each */
    u32 nmoved;                         /* the FileInfo past the table's: copies and new ones */
    u32 ncopied;                        /* the FileData copied with their folder (among the new FileData) */
    u8 *moved_folder;                   /* per folder: its FileData moved (laid out in index order) */
    ModArc *A;                          /* (the archive being made: its files' sizes as served) */
} Build;
/* FileData i, the new ones past the table's */
#define DATA(B, i) ((u32)(i) < (B)->T.datas.count ? E(&(B)->T, datas, (i)) : (B)->fresh_datas + 16ull * ((u32)(i) - (B)->T.datas.count))

static int grow(void **p, u64 need, u64 *cap, u64 size) {
    if (need <= *cap) return 1;
    u64 c = *cap ? *cap * 2 : 64;
    while (c < need) c *= 2;
    void *q = realloc(*p, c * size);
    if (!q) return 0;
    *p = q, *cap = c;
    return 1;
}

static int job_put_at(Build *B, u32 folder, u32 own, u32 kind, u64 src, u64 body, u64 real, u32 comp, int modded, u32 order) {
    for (u32 i = 0; i < B->njobs; i++)   /* (a FileData filled twice: the last one) */
        if (B->jobs[i].folder == folder && B->jobs[i].own == own) {
            B->jobs[i] = (Job){folder, own, kind, comp, src, body, real, modded, B->jobs[i].seq, order};
            return 1;
        }
    u64 cap = B->capjobs;
    if (!grow((void **)&B->jobs, B->njobs + 1, &cap, sizeof *B->jobs)) return 0;
    B->capjobs = (u32)cap;
    B->jobs[B->njobs] = (Job){folder, own, kind, comp, src, body, real, modded, B->njobs, order};
    B->njobs++;
    return 1;
}
static int job_put(Build *B, u32 folder, u32 own, u32 kind, u64 src, u64 body, u64 real, u32 comp, int modded) {
    return job_put_at(B, folder, own, kind, src, body, real, comp, modded, own);
}

/* (folder, own FileData, info-to-data entry) of child k of directory d whose FileInfo is `info` */
static int place(Build *B, u32 info, u32 d, u32 k, u32 *folder, u32 *own, u8 **i2d) {
    Table *T = &B->T;
    if (d >= T->dirs.count || info >= T->infos.count) return 0;
    *folder = (u32)(rd64(E(T, dirs, d)) >> 40);
    if (*folder >= T->folder_offsets.count) return 0;
    *own = rd32(E(T, folder_offsets, *folder) + 16) + k;
    u32 i = rd32(E(T, infos, info) + 8);
    if (*own >= T->datas.count || i >= T->i2d.count) return 0;
    *i2d = E(T, i2d, i);
    return 1;
}

/* The FileData if nothing reads it (empty, or with bytes: then emptied), claimed for the caller. One an
 * info-to-data reads, even empty, is another file's place: filled, its offset would count in two folders
 * (Wii Fit c02 and c06 both filled one, and Pyra's empty file took Wii Fit c04's) */
static int take_slot(Build *B, u32 own) {
    u8 *e = E(&B->T, datas, own);
    if (B->referenced[own]) return 0;
    if (rd32(e + 4)) memset(e, 0, 16);
    B->referenced[own] = 1;
    return 1;
}

/* A regional file (FileInfo flags 0x8000: voices, some UI) reads info-to-data i2d + r for region r.
 * A mod's file is for every region (as in ARCropolis): each region's entry becomes region 0's, which
 * now points at the mod's file. (Left as they were, the other regions kept reading the shared
 * placeholder - an empty file - and the game waited for it forever: "Rabbit Hole" Palutena.) */
static void spread_regions(Build *B, u32 info) {
    Table *T = &B->T;
    if (info >= T->infos.count || !(rd32(E(T, infos, info) + 12) & 0x8000) || T->regions < 2) return;
    u32 i = rd32(E(T, infos, info) + 8);
    if ((u64)i + T->regions > T->i2d.count) return;
    for (u32 r = 1; r < T->regions; r++) memcpy(E(T, i2d, i + r), E(T, i2d, i), 12);
}

/* The shared file's source (the FileInfo the path's FileInfoIndex names) is path pi itself: that
 * FileInfo gets a path of its own, a copy of pi's with length 0xFF that no lookup finds, keeping the
 * shared FileInfoIndex for the colors that still share it */
static int keep_source_path(Build *B, u32 ii, u32 pi) {
    Table *T = &B->T;
    u32 shared_info = rd32(E(T, info_indices, ii) + 4);
    if (shared_info >= T->infos.count || rd32(E(T, infos, shared_info)) != pi) return 1;
    if (!B->ii_paths) {
        B->ii_paths = calloc(T->info_indices.count ? T->info_indices.count : 1, sizeof *B->ii_paths);
        if (!B->ii_paths) return 0;
        for (u32 i = 0; i < T->paths.count; i++) {
            u32 j = (u32)(rd64(E(T, paths, i)) >> 40);
            if (j < T->info_indices.count) B->ii_paths[j]++;
        }
    }
    /* No other path names it: the FileInfo is pi's own, which no other color shares (Samus c00's
     * met_samus_001_col.nutexb and model.numdlb). A path kept for it would leave the directory's child
     * naming the dummy instead of pi, and a battle with a skin moved onto Samus c00 never loaded. */
    if (B->ii_paths[ii] <= 1) return 1;
    u8 *p = realloc(B->new_paths, (u64)(B->nnew_paths + 1) * 32);
    if (!p) return 0;
    B->new_paths = p;
    u8 *dummy = p + (u64)B->nnew_paths * 32;
    memcpy(dummy, E(T, paths, pi), 32);
    u64 full = rd64(dummy);
    wr64(dummy, (full & 0xFFFFFFFFull) | 0xFFull << 32 | (u64)ii << 40);
    wr32(E(T, infos, shared_info), T->paths.count + B->nnew_paths);
    B->nnew_paths++;
    B->ii_paths[ii]++;   /* (the dummy names it: unshare_to takes pi off it) */
    return 1;
}

static int unshare_to(Build *B, u32 info, u32 d, u32 k, u32 pi, u32 data);
static int unshare(Build *B, u32 info, u32 d, u32 k, u32 pi) { return unshare_to(B, info, d, k, pi, ~0u); }
/* A new FileData (fresh_on) for child k of directory d, its own file there: its index */
static u32 fresh_data(Build *B) {
    u8 *p = realloc(B->fresh_datas, 16ull * (B->nfresh + 1));
    if (!p) return ~0u;
    B->fresh_datas = p;
    memset(p + 16ull * B->nfresh, 0, 16);
    return B->T.datas.count + B->nfresh++;
}

/* Child k of directory d reads its own FileData (`data`, ~0: its slot start + k) through a FileInfoIndex of its own */
static int unshare_to(Build *B, u32 info, u32 d, u32 k, u32 pi, u32 data) {
    Table *T = &B->T;
    u32 folder, own;
    u8 *i2d;
    if (!place(B, info, d, k, &folder, &own, &i2d)) return 0;
    if (data != ~0u) own = data;
    u32 fl = rd32(i2d + 8);
    wr32(i2d, folder), wr32(i2d + 4, own), wr32(i2d + 8, (1u << 24) | (fl >> 24 == 3 ? fl & 0xFFFFFF : 0));
    u32 ii = rd32(E(T, infos, info) + 4);
    if (ii >= T->info_indices.count || pi >= T->paths.count) return 0;
    if (!keep_source_path(B, ii, pi)) return 0;
    u32 my_ii = T->info_indices.count + B->nnew_ii;
    u8 *q = realloc(B->new_ii, (u64)(B->nnew_ii + 1) * 8);
    if (!q) return 0;
    B->new_ii = q;
    wr32(q + (u64)B->nnew_ii * 8, d), wr32(q + (u64)B->nnew_ii * 8 + 4, info);
    B->nnew_ii++;
    wr32(E(T, infos, info) + 4, my_ii);
    if (fl >> 24 == 0) {   /* it was marked shared (0x100000, 0x200000); now it is its own file */
        u8 *f = E(T, infos, info) + 12;
        wr32(f, rd32(f) & ~0x300000u);
    }
    if (B->sounds_on) {   /* an own file of a color is never regional (a Koopaling's voice: flags 0x10, one entry); the
                           * shared voices are, by language folder. (mod-support 1.4i: with it, Wii Fit's and Palutena's
                           * voices from mods play) */
        u8 *f = E(T, infos, info) + 12;
        wr32(f, rd32(f) & ~0x8000u);
    }
    /* A path several directories name (Samus c00's body: fighter/samus/c00 and fighter/szerosuit/cmn) names
     * its own directory's child: the other one's, the game waits for a file of a directory the battle never
     * loads (a skin moved onto Samus c00 never loaded) */
    int home = B->home && d < T->dirs.count && (rd64(E(T, dirs, d)) & LOW40) == B->home;
    if (B->home && !B->at_home && !(B->at_home = calloc(T->paths.count ? T->paths.count : 1, 1))) return 0;
    if (B->home && B->at_home[pi] && !home) { B->unshared++; return 1; }
    if (home) B->at_home[pi] = 1;
    u8 *path = E(T, paths, pi);
    wr64(path, (rd64(path) & LOW40) | (u64)my_ii << 40);
    if (B->ii_paths && B->ii_paths[ii]) B->ii_paths[ii]--;   /* (pi names its own FileInfoIndex now) */
    B->unshared++;
    return 1;
}

static const ModArcFile *sort_files;
static int cmp_dest(const void *a, const void *b) { return strcmp(sort_files[*(const int *)a].dest, sort_files[*(const int *)b].dest); }
static int cmp_u64(const void *a, const void *b) { u64 x = *(const u64 *)a, y = *(const u64 *)b; return x < y ? -1 : x > y; }
static int cmp_job(const void *a, const void *b) {
    const Job *x = a, *y = b;
    if (x->folder != y->folder) return x->folder < y->folder ? -1 : 1;
    return x->own < y->own ? -1 : x->own > y->own;
}
static int cmp_seg(const void *a, const void *b) { u64 x = ((const ModArcSeg *)a)->at, y = ((const ModArcSeg *)b)->at; return x < y ? -1 : x > y; }

static int in_sorted(const u64 *v, u64 n, u64 key) {
    u64 lo = 0, hi = n;
    while (lo < hi) {
        u64 mid = (lo + hi) / 2;
        if (v[mid] < key) lo = mid + 1; else hi = mid;
    }
    return lo < n && v[lo] == key;
}

/* Whether the mod's param file (.prc, "paracobn": u32 hash table size, u32 ref table size, then the
 * u64 hash40 keys) has every key of the game's: one made for another version of the game lacks some
 * (Splatsune Inku's fighter/common/param/effect.prc, from an older one: the match never loaded). The
 * number missing, 0 none (or not a param file) */
static int prc_missing_keys(Build *B, int f, u32 pi) {
    Table *T = &B->T;
    u32 ii = (u32)(rd64(E(T, paths, pi)) >> 40);
    if (ii >= T->info_indices.count) return 0;
    u32 info = rd32(E(T, info_indices, ii) + 4);
    Where w;
    if (info >= T->infos.count || !data_where(T, B->file_section, rd32(E(T, infos, info) + 8), &w) || w.size < 16) return 0;
    u8 *orig = read_original(B->io, &w), *mine = malloc(B->files[f].size ? B->files[f].size : 1);
    int missing = 0;
    if (orig && mine && B->files[f].size >= 16 && B->io->mod(B->io->ctx, f, 0, mine, B->files[f].size) && !memcmp(orig, "paracobn", 8) &&
        !memcmp(mine, "paracobn", 8)) {
        u64 on = rd32(orig + 8) / 8, mn = rd32(mine + 8) / 8;
        if (16 + on * 8 <= w.size && 16 + mn * 8 <= B->files[f].size) {
            u64 *mk = malloc(sizeof *mk * (mn ? mn : 1));
            if (mk) {
                for (u64 i = 0; i < mn; i++) mk[i] = rd64(mine + 16 + i * 8);
                qsort(mk, mn, sizeof *mk, cmp_u64);
                for (u64 i = 0; i < on; i++)
                    if (!in_sorted(mk, mn, rd64(orig + 16 + i * 8))) missing++;
                free(mk);
            }
        }
    }
    free(orig);
    free(mine);
    return missing;
}

/* A .nus3bank's sections: "NUS3", u32 size, "BANKTOC ", u32 TOC size, u32 count, (magic, size) each,
 * then each section (magic, size, data). Their count, 0 not one; at most 16 */
typedef struct { const u8 *magic, *data; u32 size; } Sec;
static int bank_sections(const u8 *b, u64 n, Sec *out) {
    if (n < 24 || memcmp(b, "NUS3", 4) || memcmp(b + 8, "BANKTOC ", 8)) return 0;
    u32 tsize = rd32(b + 16), count = rd32(b + 20);
    if (count > 16 || 24 + 8ull * count > n) return 0;
    u64 p = 20 + (u64)tsize;
    for (u32 i = 0; i < count; i++) {
        const u8 *e = b + 24 + 8ull * i;
        u32 size = rd32(e + 4);
        if (p + 8 + size > n || memcmp(b + p, e, 4)) return 0;
        out[i] = (Sec){e, b + p + 8, size};
        p += 8 + (u64)size;
    }
    return (int)count;
}

/* The mod's .nus3bank f replacing the game's (path pi), served with the game's BINF (the bank's name and
 * ID: the game finds a fighter's voice by them) and JUNK (the padding after it), the rest the mod's, when
 * those differ. Miku Fitness Boxing's banks for Wii Fit's male colors are copies of the female's, named
 * "vc_wiifit", ID 4048, where the game looks for "vc_wiifit_c01", 4049: the voice was read, never played
 * (ARCropolis changes the ID). */
static void bank_patch(ModArc *a, Build *B, int f, u32 pi) {
    Table *T = &B->T;
    const ModArcFile *F = &B->files[f];
    if (F->bank_id && a->over && F->size <= (64u << 20)) {   /* a bank of the mod's own (mod-normalizer): its path's name, its own ID */
        u8 *mine = malloc(F->size ? F->size : 1);
        char name[256];
        const char *base = strrchr(F->dest, '/');
        base = base ? base + 1 : F->dest;
        snprintf(name, sizeof name, "%.*s", (int)(strlen(base) > 9 ? strlen(base) - 9 : 0), base);
        size_t total = 0;
        u8 *out = mine && B->io->mod(B->io->ctx, f, 0, mine, F->size) ? nus3bank_with_binf(mine, F->size, name, F->bank_id, &total) : NULL;
        free(mine);
        if (out) {
            a->over[f] = out, a->over_size[f] = total;
            fprintf(stderr, "[mods] %s: %s: served as \"%s\" with the mod's own ID %u\n", F->mod, F->dest, name, F->bank_id);
            return;
        }
        fprintf(stderr, "[mods] %s: %s: not a bank that can be read; the game's name and ID rule instead\n", F->mod, F->dest);
    }
    u32 ii = (u32)(rd64(E(T, paths, pi)) >> 40);
    if (ii >= T->info_indices.count || F->size > (64u << 20) || !a->over) return;
    u32 info = rd32(E(T, info_indices, ii) + 4);
    if (info >= T->infos.count) return;
    u32 x = rd32(E(T, infos, info) + 8), nr = rd32(E(T, infos, info) + 12) & 0x8000 ? T->regions : 1;
    Where w = {0};
    int have = 0;
    for (u32 r = 0; r < nr && !have; r++)   /* (a regional one: the first region with bytes; region 0 is often a placeholder) */
        have = data_where(T, B->file_section, x + r, &w) && w.stored;
    if (!have) return;
    u8 *orig = read_original(B->io, &w), *mine = malloc(F->size ? F->size : 1), *out = NULL;
    Sec gs[16], ms[16];
    int gn = orig ? bank_sections(orig, w.size, gs) : 0, mn = 0;
    if (mine && B->io->mod(B->io->ctx, f, 0, mine, F->size)) mn = bank_sections(mine, F->size, ms);
    const Sec *gbinf = NULL, *mbinf = NULL, *gjunk = NULL;
    for (int i = 0; i < gn; i++) {
        if (!memcmp(gs[i].magic, "BINF", 4)) gbinf = &gs[i];
        if (!memcmp(gs[i].magic, "JUNK", 4)) gjunk = &gs[i];
    }
    for (int i = 0; i < mn; i++) if (!memcmp(ms[i].magic, "BINF", 4)) mbinf = &ms[i];
    if (gbinf && mbinf && (gbinf->size != mbinf->size || memcmp(gbinf->data, mbinf->data, gbinf->size))) {
        u64 total = 24 + 8ull * mn;
        for (int i = 0; i < mn; i++) {
            const Sec *use = !memcmp(ms[i].magic, "BINF", 4) ? gbinf : !memcmp(ms[i].magic, "JUNK", 4) && gjunk ? gjunk : &ms[i];
            total += 8 + use->size;
        }
        if ((out = malloc(total))) {
            u64 o = 24 + 8ull * mn;
            memcpy(out, "NUS3", 4), wr32(out + 4, (u32)(total - 8));
            memcpy(out + 8, "BANKTOC ", 8), wr32(out + 16, 4 + 8 * (u32)mn), wr32(out + 20, (u32)mn);
            for (int i = 0; i < mn; i++) {
                const Sec *use = !memcmp(ms[i].magic, "BINF", 4) ? gbinf : !memcmp(ms[i].magic, "JUNK", 4) && gjunk ? gjunk : &ms[i];
                memcpy(out + 24 + 8 * i, ms[i].magic, 4), wr32(out + 28 + 8 * i, use->size);
                memcpy(out + o, ms[i].magic, 4), wr32(out + o + 4, use->size), memcpy(out + o + 8, use->data, use->size);
                o += 8 + use->size;
            }
            a->over[f] = out, a->over_size[f] = total;
            u32 mid = 0, gid = 0;
            if (mbinf->size >= 9) { u32 l = 9 + mbinf->data[8]; l += (4 - l % 4) % 4; if (l + 4 <= mbinf->size) mid = rd32(mbinf->data + l); }
            if (gbinf->size >= 9) { u32 l = 9 + gbinf->data[8]; l += (4 - l % 4) % 4; if (l + 4 <= gbinf->size) gid = rd32(gbinf->data + l); }
            fprintf(stderr, "[mods] %s: %s: served with the game's bank name and ID (\"%.*s\" %u, the mod's \"%.*s\" %u)\n", F->mod, F->dest,
                    gbinf->size > 9 ? (int)strnlen((const char *)gbinf->data + 9, gbinf->data[8]) : 0, gbinf->data + 9, gid,
                    mbinf->size > 9 ? (int)strnlen((const char *)mbinf->data + 9, mbinf->data[8]) : 0, mbinf->data + 9, mid);
        }
    }
    free(orig);
    free(mine);
}

/* ---- native one-slot effects and trails ------------------------------------------------------ */
/* Recognise effect/fighter/<f>/ef_<f>_cXX.eff (returns 1) or
 * effect/fighter/<f>/trail_cXX/<file>.nutexb (returns 2). */
static int parse_ose_path(const char *dest, char *fighter, size_t fn, int *color) {
    if (strncmp(dest, "effect/fighter/", 15)) return 0;
    const char *f = dest + 15, *slash = strchr(f, '/');
    if (!slash || slash == f) return 0;
    size_t fl = (size_t)(slash - f);
    if (fl >= fn) return 0;
    const char *rest = slash + 1;
    int kind = 0;
    const char *cp = NULL;
    if (!strncmp(rest, "ef_", 3) && !strncmp(rest + 3, f, fl) && rest[3 + fl] == '_' && rest[4 + fl] == 'c') {
        cp = rest + 5 + fl;
        kind = 1;
    } else if (!strncmp(rest, "trail_c", 7)) {
        cp = rest + 7;
        kind = 2;
    } else return 0;
    size_t nd = 0;
    int c = 0;
    while (cp[nd] >= '0' && cp[nd] <= '9') {
        if (c > 1000) return 0;
        c = c * 10 + (cp[nd++] - '0');
    }
    if (nd < 2 || c < 0 || c >= 256) return 0;
    if (kind == 1) {
        if (strcmp(cp + nd, ".eff")) return 0;
    } else {
        const char *file = cp + nd;
        size_t flen = strlen(file);
        if (file[0] != '/' || strchr(file + 1, '/') || flen < 8 || strcmp(file + flen - 7, ".nutexb")) return 0;
    }
    memcpy(fighter, f, fl);
    fighter[fl] = 0;
    *color = c;
    return kind;
}

static int ends_with_ci(const char *s, size_t len, const char *suf, size_t slen) {
    if (len < slen) return 0;
    for (size_t i = 0; i < slen; i++) {
        u8 a = (u8)s[len - slen + i], b = (u8)suf[i];
        if (a >= 'A' && a <= 'Z') a = (u8)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (u8)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

/* Rewrite an EFFN per-color .eff so its c_eff effect names carry "_C<NN>" (leaving model/bone
 * strings and VFXB untouched). EffectManager's global hash map can then hold multiple skins of
 * the same fighter simultaneously without colliding with vanilla or each other. */
static void eff_patch(ModArc *a, Build *B, int f, int color) {
    const ModArcFile *F = &B->files[f];
    if (!a->over || F->size < 0x10 || F->size > (64u << 20)) return;
    u8 *mine = malloc(F->size);
    if (!mine) return;
    if (!B->io->mod(B->io->ctx, f, 0, mine, F->size)) { free(mine); return; }
    if (memcmp(mine, "EFFN", 4)) { free(mine); return; }
    int16_t c_eff = (int16_t)rd16(mine + 8);
    int16_t c_a = (int16_t)rd16(mine + 10);
    int16_t c_c = (int16_t)rd16(mine + 12);
    int16_t pages = (int16_t)rd16(mine + 14);
    if (c_eff <= 0 || c_a < 0 || c_c < 0 || pages <= 0) { free(mine); return; }
    u64 vfxb_off = (u64)pages << 12;
    u64 str_off = 0x10 + (u64)c_eff * 16 + (u64)c_c * 4 + (u64)c_a;
    if (vfxb_off + 4 > F->size || str_off >= vfxb_off || memcmp(mine + vfxb_off, "VFXB", 4)) { free(mine); return; }

    char suf[16];
    int sl = color < 100 ? snprintf(suf, sizeof suf, "_C%02d", color) : snprintf(suf, sizeof suf, "_C%d", color);
    if (sl <= 0) { free(mine); return; }

    /* Measure the c_eff effect names and the c_a + c_c trailing model/bone names. */
    u64 pos = str_off, new_eff_bytes = 0;
    int renamed = 0;
    for (int i = 0; i < c_eff; i++) {
        const u8 *nul = memchr(mine + pos, 0, vfxb_off - pos);
        if (!nul) { free(mine); return; }
        size_t nl = (size_t)(nul - (mine + pos));
        int add = !ends_with_ci((const char *)(mine + pos), nl, suf, (size_t)sl);
        new_eff_bytes += nl + (add ? (size_t)sl : 0) + 1;
        renamed += add;
        pos = (u64)(nul - mine) + 1;
    }
    u64 eff_end = pos;
    for (int i = 0; i < (int)c_a + (int)c_c; i++) {
        const u8 *nul = memchr(mine + pos, 0, vfxb_off - pos);
        if (!nul) { free(mine); return; }
        pos = (u64)(nul - mine) + 1;
    }
    u64 tail_len = pos - eff_end;
    u64 new_end = str_off + new_eff_bytes + tail_len;
    u64 new_vfxb = align(new_end, 0x1000);
    if (new_vfxb < vfxb_off) new_vfxb = vfxb_off;
    if ((new_vfxb >> 12) > 0x7fff) { free(mine); return; }

    u64 vfxb_len = F->size - vfxb_off;
    u64 total = new_vfxb + vfxb_len;
    u8 *out = calloc(1, total);
    if (!out) { free(mine); return; }
    memcpy(out, mine, str_off);
    wr16(out + 14, (u16)(new_vfxb >> 12));
    u64 wp = str_off, rp = str_off;
    for (int i = 0; i < c_eff; i++) {
        const u8 *nul = memchr(mine + rp, 0, vfxb_off - rp);
        size_t nl = (size_t)(nul - (mine + rp));
        memcpy(out + wp, mine + rp, nl);
        wp += nl;
        if (!ends_with_ci((const char *)(mine + rp), nl, suf, (size_t)sl)) {
            memcpy(out + wp, suf, (size_t)sl);
            wp += (size_t)sl;
        }
        out[wp++] = 0;
        rp += nl + 1;
    }
    if (tail_len) memcpy(out + wp, mine + eff_end, tail_len);
    memcpy(out + new_vfxb, mine + vfxb_off, vfxb_len);
    free(mine);
    a->over[f] = out;
    a->over_size[f] = total;
    fprintf(stderr, "[mods] %s: %s: one-slot effect (%d effects suffixed with %s)\n", F->mod, F->dest, renamed, suf);
}

/* Rewrite a per-color trail .nutexb's XNT footer name to append "_C<NN>" in place (64-byte slot). */
static void trail_patch(ModArc *a, Build *B, int f, int color) {
    const ModArcFile *F = &B->files[f];
    if (!a->over || F->size < 0x70 || F->size > (64u << 20)) return;
    u8 *mine = malloc(F->size);
    if (!mine) return;
    if (!B->io->mod(B->io->ctx, f, 0, mine, F->size)) { free(mine); return; }
    if (memcmp(mine + F->size - 0x70, " XNT", 4) || memcmp(mine + F->size - 8, " XET", 4)) { free(mine); return; }
    char *nm = (char *)(mine + F->size - 0x6c);
    size_t nl = strnlen(nm, 63);
    char suf[16];
    int sl = color < 100 ? snprintf(suf, sizeof suf, "_C%02d", color) : snprintf(suf, sizeof suf, "_C%d", color);
    if (!nl || sl <= 0 || nl + (size_t)sl >= 64) { free(mine); return; }
    if (!ends_with_ci(nm, nl, suf, (size_t)sl)) {
        memcpy(nm + nl, suf, (size_t)sl);
        nm[nl + (size_t)sl] = 0;
    }
    a->over[f] = mine;
    a->over_size[f] = F->size;
    fprintf(stderr, "[mods] %s: %s: one-slot trail texture (\"%s\")\n", F->mod, F->dest, nm);
}

static int cmp_u64_low40(const void *a, const void *b) {
    u64 x = *(const u64 *)a & LOW40, y = *(const u64 *)b & LOW40;
    return x < y ? -1 : x > y;
}

static int lookup_has_low40(const u64 *arr, u32 n, u64 h) {
    u32 lo = 0, hi = n;
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2;
        u64 v = arr[mid] & LOW40;
        if (v < h) lo = mid + 1;
        else if (v > h) hi = mid;
        else return 1;
    }
    return 0;
}

/* Extend data.arc's file_system_search table with virtual directories
 * "effect/fighter/<f>_c<NN>" (and ".../trail") so EffectManager::register_eff can load each
 * patched per-color .eff and its trail_c<NN> .nutexb textures natively.
 * Returns 1 on success (leaving *out_frame NULL when no one-slot effects are active). */
static int patch_search_table(const ModArc *a, Build *B, const u8 head[0x38], u8 **out_frame, u64 *out_len) {
    *out_frame = NULL;
    *out_len = 0;
    typedef struct {
        char fighter[64];
        int color;
        int eff_f;
        int *trails;
        int ntrails, cap;
    } OseGroup;
    OseGroup *G = NULL;
    int ng = 0, gcap = 0;

    for (u32 x = 0; x < B->nadds; x++) {
        int f = B->adds[x].f;
        if (f < 0 || !a->over || !a->over[f]) continue;
        char fighter[64];
        int color = -1;
        int kind = parse_ose_path(B->files[f].dest, fighter, sizeof fighter, &color);
        if (!kind) continue;
        int gi = -1;
        for (int i = 0; i < ng; i++)
            if (G[i].color == color && !strcmp(G[i].fighter, fighter)) { gi = i; break; }
        if (gi < 0) {
            if (ng == gcap) {
                OseGroup *q = realloc(G, sizeof *G * (size_t)(gcap = gcap ? gcap * 2 : 16));
                if (!q) goto fail_g;
                G = q;
            }
            gi = ng++;
            memset(&G[gi], 0, sizeof G[gi]);
            snprintf(G[gi].fighter, sizeof G[gi].fighter, "%s", fighter);
            G[gi].color = color;
            G[gi].eff_f = -1;
        }
        if (kind == 1) G[gi].eff_f = f;
        else {
            if (G[gi].ntrails == G[gi].cap) {
                int *q = realloc(G[gi].trails, sizeof *q * (size_t)(G[gi].cap = G[gi].cap ? G[gi].cap * 2 : 4));
                if (!q) goto fail_g;
                G[gi].trails = q;
            }
            G[gi].trails[G[gi].ntrails++] = f;
        }
    }
    if (!ng) return 1;

    u64 search_off = rd64(head + 0x28);
    u8 sh[16];
    if (!search_off || !B->io->arc(B->io->ctx, search_off, sh, sizeof sh)) goto fail_g;
    u32 dstart = rd32(sh), decomp = rd32(sh + 4), comp = rd32(sh + 8);
    if (decomp < 0x14) goto fail_g;
    u8 *cs = malloc(comp ? comp : 1), *raw = malloc(decomp);
    if (!cs || !raw || !B->io->arc(B->io->ctx, search_off + dstart, cs, comp) ||
        ZSTD_decompress(raw, decomp, cs, comp) != decomp) {
        free(cs); free(raw); goto fail_g;
    }
    free(cs);

    u32 fcnt = rd32(raw + 8), picnt = rd32(raw + 12), pcnt = rd32(raw + 16);
    u64 expected = 0x14 + 8ull * fcnt + 32ull * fcnt + 8ull * pcnt + 4ull * picnt + 32ull * pcnt;
    if (expected != decomp) { free(raw); goto fail_g; }

    u64 off_fl = 0x14;
    u64 off_f = off_fl + 8ull * fcnt;
    u64 off_pl = off_f + 32ull * fcnt;
    u64 off_pi = off_pl + 8ull * pcnt;
    u64 off_p = off_pi + 4ull * picnt;

    u32 add_f = 0, add_p = 0;
    for (int i = 0; i < ng; i++) {
        add_f += 1 + (G[i].ntrails > 0 ? 1 : 0);
        add_p += 1 + (G[i].eff_f >= 0 ? 1 : 0) + (G[i].ntrails > 0 ? 1 + (u32)G[i].ntrails : 0);
    }

    u32 nfcnt = fcnt + add_f, npicnt = picnt + add_p, npcnt = pcnt + add_p;
    u64 *fl = malloc(8ull * nfcnt);
    u8 *folders = calloc(nfcnt, 32);
    u64 *pl = malloc(8ull * npcnt);
    u32 *pi = malloc(4ull * npicnt);
    u8 *paths = calloc(npcnt, 32);
    if (!fl || !folders || !pl || !pi || !paths) {
        free(fl); free(folders); free(pl); free(pi); free(paths); free(raw); goto fail_g;
    }
    memcpy(fl, raw + off_fl, 8ull * fcnt);
    memcpy(folders, raw + off_f, 32ull * fcnt);
    memcpy(pl, raw + off_pl, 8ull * pcnt);
    memcpy(pi, raw + off_pi, 4ull * picnt);
    memcpy(paths, raw + off_p, 32ull * pcnt);
    free(raw);

    u32 cf = fcnt, cpi = picnt, cp = pcnt;
    u64 h_parent_root = hash40("effect/fighter");
    u64 h_ext_eff = hash40("eff"), h_ext_nutexb = hash40("nutexb"), h_trail_name = hash40("trail");
    u32 added_groups = 0;

    for (int i = 0; i < ng; i++) {
        char vdir[160], vname[96], vtdir[180];
        if (G[i].color < 100) snprintf(vname, sizeof vname, "%s_c%02d", G[i].fighter, G[i].color);
        else snprintf(vname, sizeof vname, "%s_c%d", G[i].fighter, G[i].color);
        snprintf(vdir, sizeof vdir, "effect/fighter/%s", vname);
        u64 h_vdir = hash40(vdir);
        if (lookup_has_low40(fl, fcnt, h_vdir) || lookup_has_low40(pl, pcnt, h_vdir)) continue;

        /* Virtual folder path + folder entry: effect/fighter/<f>_c<NN> */
        u32 vdir_pi = cpi++, vdir_p = cp++, vdir_fi = cf++;
        pi[vdir_pi] = vdir_p;
        pl[vdir_p] = h_vdir | ((u64)vdir_pi << 40);
        u8 *pe = paths + 32ull * vdir_p;
        wr64(pe, h_vdir | (0xffffffull << 40));
        wr64(pe + 8, h_parent_root | (0x400000ull << 40));
        wr64(pe + 16, hash40(vname));
        wr64(pe + 24, 0);

        u32 first_child = 0xffffffu, child_count = 0;
        u32 eff_pi = 0xffffffu, vtdir_pi = 0xffffffu;

        /* Optional virtual trail directory: effect/fighter/<f>_c<NN>/trail */
        if (G[i].ntrails > 0) {
            snprintf(vtdir, sizeof vtdir, "%s/trail", vdir);
            u64 h_vtdir = hash40(vtdir);
            vtdir_pi = cpi++;
            u32 vtdir_p = cp++, vtdir_fi = cf++;
            pi[vtdir_pi] = vtdir_p;
            pl[vtdir_p] = h_vtdir | ((u64)vtdir_pi << 40);
            u8 *tde = paths + 32ull * vtdir_p;
            wr64(tde, h_vtdir | (0xffffffull << 40));
            wr64(tde + 8, h_vdir | (0x400000ull << 40));
            wr64(tde + 16, h_trail_name);
            wr64(tde + 24, 0);

            u32 t_first = 0xffffffu, t_prev_p = 0xffffffu;
            for (int t = 0; t < G[i].ntrails; t++) {
                const char *tdest = B->files[G[i].trails[t]].dest;
                const char *tslash = strrchr(tdest, '/');
                u32 t_pi = cpi++, t_p = cp++;
                pi[t_pi] = t_p;
                u64 h_t = hash40(tdest);
                pl[t_p] = h_t | ((u64)t_pi << 40);
                u8 *te = paths + 32ull * t_p;
                wr64(te, h_t | (0xffffffull << 40));
                wr64(te + 8, h_vtdir);
                wr64(te + 16, hash40(tslash ? tslash + 1 : tdest));
                wr64(te + 24, h_ext_nutexb);
                if (t_first == 0xffffffu) t_first = t_pi;
                if (t_prev_p != 0xffffffu) {
                    u8 *prev = paths + 32ull * t_prev_p;
                    wr64(prev, (rd64(prev) & LOW40) | ((u64)t_pi << 40));
                }
                t_prev_p = t_p;
            }
            fl[vtdir_fi] = h_vtdir | ((u64)vtdir_fi << 40);
            u8 *tf = folders + 32ull * vtdir_fi;
            wr64(tf, h_vtdir);
            wr64(tf + 8, h_vdir);
            wr64(tf + 16, h_trail_name);
            wr32(tf + 24, t_first);
            wr32(tf + 28, (u32)G[i].ntrails);
            first_child = vtdir_pi;
            child_count++;
        }

        /* Optional .eff child */
        if (G[i].eff_f >= 0) {
            const char *edest = B->files[G[i].eff_f].dest;
            const char *eslash = strrchr(edest, '/');
            eff_pi = cpi++;
            u32 eff_p = cp++;
            pi[eff_pi] = eff_p;
            u64 h_e = hash40(edest);
            pl[eff_p] = h_e | ((u64)eff_pi << 40);
            u8 *ee = paths + 32ull * eff_p;
            wr64(ee, h_e | (0xffffffull << 40));
            wr64(ee + 8, h_vdir);
            wr64(ee + 16, hash40(eslash ? eslash + 1 : edest));
            wr64(ee + 24, h_ext_eff);
            if (vtdir_pi != 0xffffffu) {
                u8 *tde = paths + 32ull * pi[vtdir_pi];
                wr64(tde, (rd64(tde) & LOW40) | ((u64)eff_pi << 40));
            } else first_child = eff_pi;
            child_count++;
        }

        fl[vdir_fi] = h_vdir | ((u64)vdir_fi << 40);
        u8 *vf = folders + 32ull * vdir_fi;
        wr64(vf, h_vdir);
        wr64(vf + 8, h_parent_root);
        wr64(vf + 16, hash40(vname));
        wr32(vf + 24, first_child);
        wr32(vf + 28, child_count);
        added_groups++;
    }

    for (int i = 0; i < ng; i++) free(G[i].trails);
    free(G);
    G = NULL;

    if (!added_groups) {
        free(fl); free(folders); free(pl); free(pi); free(paths);
        return 1;
    }

    qsort(fl, cf, sizeof *fl, cmp_u64_low40);
    qsort(pl, cp, sizeof *pl, cmp_u64_low40);

    u64 new_sec = 0x14 + 8ull * cf + 32ull * cf + 8ull * cp + 4ull * cpi + 32ull * cp;
    u8 *ns = malloc(new_sec);
    u64 sframe_sz = table_frame_size(new_sec), slen = 16 + sframe_sz;
    u8 *sblob = malloc(slen);
    if (!ns || !sblob) {
        free(ns); free(sblob); free(fl); free(folders); free(pl); free(pi); free(paths);
        return 0;
    }
    wr64(ns, new_sec);
    wr32(ns + 8, cf);
    wr32(ns + 12, cpi);
    wr32(ns + 16, cp);
    u64 wo = 0x14;
    memcpy(ns + wo, fl, 8ull * cf); wo += 8ull * cf;
    memcpy(ns + wo, folders, 32ull * cf); wo += 32ull * cf;
    memcpy(ns + wo, pl, 8ull * cp); wo += 8ull * cp;
    memcpy(ns + wo, pi, 4ull * cpi); wo += 4ull * cpi;
    memcpy(ns + wo, paths, 32ull * cp);
    free(fl); free(folders); free(pl); free(pi); free(paths);

    wr32(sblob, 16);
    wr32(sblob + 4, (u32)new_sec);
    wr32(sblob + 8, (u32)sframe_sz);
    wr32(sblob + 12, (u32)slen);
    u8 *sfh = sblob + 16;
    sfh[0] = 0x28, sfh[1] = 0xB5, sfh[2] = 0x2F, sfh[3] = 0xFD, sfh[4] = 0xE0;
    wr64(sfh + 5, new_sec);
    put_blocks(sfh + 13, ns, new_sec);
    free(ns);

    *out_frame = sblob;
    *out_len = slen;
    fprintf(stderr, "[mods] one-slot-effect: %u fighter color slots indexed in data.arc search table\n", added_groups);
    return 1;
fail_g:
    for (int i = 0; i < ng; i++) free(G[i].trails);
    free(G);
    return 0;
}

/* Whether file f is byte for byte the data.arc file it replaces (mods often carry unchanged files) */
static int identical(Build *B, int f, u32 pi) {
    Table *T = &B->T;
    u32 ii = (u32)(rd64(E(T, paths, pi)) >> 40);
    if (ii >= T->info_indices.count) return 0;
    u32 info = rd32(E(T, info_indices, ii) + 4);
    if (info >= T->infos.count) return 0;
    Where w;
    if (!data_where(T, B->file_section, rd32(E(T, infos, info) + 8), &w) || w.size != B->files[f].size) return 0;
    u8 *orig = read_original(B->io, &w), *mine = malloc(w.size ? w.size : 1);
    int same = orig && mine && B->io->mod(B->io->ctx, f, 0, mine, w.size) && !memcmp(orig, mine, w.size);
    free(orig);
    free(mine);
    return same;
}

/* Sounds (.nus3audio, .nus3bank, .tonelabel) never get a new FileData: with "Rabbit Hole" Palutena's
 * voice in one the match did not load (a model's file in one did: Steve c03's wing), so they keep the
 * slot rule and the pair rule */
static int is_sound(const char *dest) {
    const char *dot = strrchr(dest, '.');
    return dot && (!strcmp(dot, ".nus3audio") || !strcmp(dot, ".nus3bank") || !strcmp(dot, ".tonelabel"));
}

/* Whether every child that loads path pi would take the mod's file (the main loop's checks, changing
 * nothing): its own FileData, or a shared one (load type 0 or 3) with a free placeholder */
static int placeable(Build *B, const u32 *pstart, const u32 *pinfo, long long pi, int sound) {
    if (pi < 0 || pstart[pi + 1] == pstart[pi]) return 0;
    for (u32 x = pstart[pi]; x < pstart[pi + 1]; x++)
        for (u32 c = B->cstart[pinfo[x]]; c < B->cstart[pinfo[x] + 1]; c++) {
            u32 folder, own, fl;
            u8 *i2d;
            if (!place(B, pinfo[x], B->child[c].d, B->child[c].k, &folder, &own, &i2d)) return 0;
            fl = rd32(i2d + 8);
            if ((rd32(i2d) == folder && rd32(i2d + 4) == own) || fl >> 24 == 1) continue;
            if (fl >> 24 != 0 && fl >> 24 != 3) return 0;
            if (B->referenced[own] && (!B->fresh_on || (sound && !B->sounds_on))) return 0;
        }
    return 1;
}

static int cmp_add(const void *a, const void *b) {
    const struct Add *x = a, *y = b;
    if (x->d != y->d) return x->d < y->d ? -1 : 1;
    return x->f < y->f ? -1 : x->f > y->f;
}

static int push(void *pp, u32 *n, const void *e, u64 size) {   /* append e to a malloc'd array */
    u8 **p = pp, *q = realloc(*p, (u64)(*n + 1) * size);
    if (!q) return 0;
    memcpy(q + (u64)*n * size, e, size);
    *p = q, (*n)++;
    return 1;
}

/* The new files (B->adds): a FileData each, filled in their directory's folder, and their entries in the
 * table: path (a new one, or the data.arc path no directory loaded), FileInfoIndex (the directory, the
 * new FileInfo), info-to-data (the folder, the FileData, load type 1) and FileInfo (new_file_flags). The directory's children move to the end of the
 * FileInfo (relocate(), with the table), the new ones right after them. */
/* A new file's FileInfo flags: those of a file of the same kind among the directory's children (not shared,
 * not regional), else 0x1000 for a texture or an effect (every .nutexb of data.arc has it, and never 0x10;
 * ARCropolis' "unknown1": with 0x10 Splatsune Inku's new textures were read and the match never loaded),
 * 0x10 for the rest */
static u32 new_file_flags(Build *B, u32 d, const char *dest) {
    Table *T = &B->T;
    const char *slash = strrchr(dest, '/'), *dot = strrchr(dest, '.');
    const char *ext = dot && (!slash || dot > slash) ? dot + 1 : "";
    u64 eh = hash40(ext);
    u32 start = rd32(E(T, dirs, d) + 0x20), count = rd32(E(T, dirs, d) + 0x24);
    for (u32 k = 0; k < count && (u64)start + k < T->infos.count; k++) {
        const u8 *info = E(T, infos, start + k);
        u32 pi = rd32(info);
        if (pi < T->paths.count && (rd64(E(T, paths, pi) + 8) & LOW40) == eh) return rd32(info + 12) & ~0x308000u;
    }
    return !strcmp(ext, "nutexb") || !strcmp(ext, "eff") ? 0x1000 : 0x10;
}

static int plan_adds(Build *B) {
    Table *T = &B->T;
    const ModArcFile *files = B->files;
    qsort(B->adds, B->nadds, sizeof *B->adds, cmp_add);
    for (u32 a0 = 0, a1; a0 < B->nadds; a0 = a1) {
        u32 d = B->adds[a0].d;
        for (a1 = a0; a1 < B->nadds && B->adds[a1].d == d; a1++) {}
        u8 *dir = E(T, dirs, d);
        u32 folder = (u32)(rd64(dir) >> 40), start = rd32(dir + 0x20), count = rd32(dir + 0x24);
        if (folder >= T->folder_offsets.count || (u64)start + count > T->infos.count) {
            for (u32 x = a0; x < a1; x++) {
                if (B->adds[x].f >= 0) {
                    fprintf(stderr, "[mods] %s: %s: its directory %s cannot take files; not loaded\n", files[B->adds[x].f].mod,
                            files[B->adds[x].f].dest, files[B->adds[x].f].dir ? files[B->adds[x].f].dir : "(auto)");
                    B->skipped++;
                }
            }
            continue;
        }
        struct Reloc r = {d, start, count, T->infos.count + B->nmoved, 0};
        u8 *fo = E(T, folder_offsets, folder);
        u32 after = rd32(fo + 16) + rd32(fo + 20);   /* (laid out among the folder's files, after the last by index) */
        u32 fstart = rd32(fo + 16), fcount = rd32(fo + 20);
        int moved = 0;
        /* Every file data.arc keeps in a folder has its FileData in the folder's range [start, start + count)
         * (a color's own file mostly at start + k, child k). The new files' FileData past the table were
         * outside it, and with them Wii Fit's match crashed copying a file past its buffer, Inkling's and
         * Min Min's never loaded. So the folder's FileData move too, copied past the table's, the new
         * ones right after: in the range, each new child at start + k. The info-to-data and the filled
         * FileData of the folder follow the copies. */
        if (fcount == count && (u64)fstart + fcount <= T->datas.count) {
            u32 to = T->datas.count + B->nfresh;
            for (u32 k = 0; k < fcount; k++) {
                u32 nd = fresh_data(B);
                if (nd == ~0u) return 0;
                memcpy(DATA(B, nd), E(T, datas, fstart + k), 16);
            }
            B->ncopied += fcount;
            for (u32 i = 0; i < T->i2d.count; i++) {
                u8 *e = E(T, i2d, i);
                u32 dd = rd32(e + 4);
                if (rd32(e) == folder && dd >= fstart && dd < fstart + fcount) wr32(e + 4, dd - fstart + to);
            }
            for (u32 j = 0; j < B->njobs; j++) {
                Job *J = &B->jobs[j];
                if (J->folder != folder) continue;
                if (J->own >= fstart && J->own < fstart + fcount) J->own = J->own - fstart + to;
                if (J->order >= fstart && J->order < fstart + fcount) J->order = J->order - fstart + to;
            }
            /* (a child given a new FileData of its own before, 1.4h, now takes its slot start + k if
             * nothing in this folder reads it, else another unused slot in [to, to + fcount)) */
            u8 *slot_used = calloc(fcount ? fcount : 1, 1);
            if (!slot_used) return 0;
            for (u32 i = 0; i < T->i2d.count; i++) {
                u8 *e = E(T, i2d, i);
                u32 dd = rd32(e + 4);
                if (rd32(e) == folder && dd >= to && dd < to + fcount) slot_used[dd - to] = 1;
            }
            for (u32 j = 0; j < B->njobs; j++) {
                Job *J = &B->jobs[j];
                if (J->folder == folder && J->own >= to && J->own < to + fcount) slot_used[J->own - to] = 1;
            }
            for (u32 j = 0; j < B->njobs; j++) {
                Job *J = &B->jobs[j];
                if (J->folder != folder || J->own < T->datas.count || J->own >= to || J->order < to || J->order >= to + fcount) continue;
                u32 dst = J->order;
                if (slot_used[dst - to]) {
                    dst = ~0u;
                    for (u32 k = 0; k < fcount; k++)
                        if (!slot_used[k]) { dst = to + k; break; }
                    if (dst == ~0u) continue;
                }
                slot_used[dst - to] = 1;
                for (u32 i = 0; i < T->i2d.count; i++) {
                    u8 *e = E(T, i2d, i);
                    if (rd32(e) == folder && rd32(e + 4) == J->own) wr32(e + 4, dst);
                }
                memset(DATA(B, dst), 0, 16);
                memset(DATA(B, J->own), 0, 16);
                J->own = dst;
            }
            free(slot_used);
            wr32(fo + 16, to);
            after = to + fcount;
            moved = 1;
            if (!B->moved_folder && !(B->moved_folder = calloc((u64)T->folder_offsets.count + 1, 1))) return 0;
            B->moved_folder[folder] = 1;
        }
        for (u32 x = a0; x < a1; x++) {
            struct Add *A = &B->adds[x];
            const ModArcFile *F = A->f >= 0 ? &files[A->f] : NULL;
            u32 info = r.to + count + r.added, ii = T->info_indices.count + B->nnew_ii, i2d = T->i2d.count + B->nnew_i2d;
            if ((A->data = fresh_data(B)) == ~0u) return 0;   /* (start + its k, when the folder moved) */
            u8 e_ii[8], e_i2d[12], e_info[16];
            wr32(e_ii, d), wr32(e_ii + 4, info);
            wr32(e_i2d, folder), wr32(e_i2d + 4, A->data), wr32(e_i2d + 8, 1u << 24);
            u32 pi;
            if (A->pi >= 0) {   /* a data.arc path that no directory loaded: it now names the new file */
                pi = (u32)A->pi;
                if (F)
                    fprintf(stderr, "[mods] %s: %s: its path was in data.arc already (index %u, FileInfoIndex %llu), no directory loading it\n", F->mod, F->dest, pi,
                            (unsigned long long)(rd64(E(T, paths, pi)) >> 40));
                u8 *path = E(T, paths, pi);
                wr64(path, (rd64(path) & LOW40) | (u64)ii << 40);
            } else if (F) {     /* path | ii, extension | 0xFFFFFF, parent "dir/", name: as data.arc's */
                const char *slash = strrchr(F->dest, '/'), *dot = strrchr(F->dest, '.');
                char parent[1100];
                snprintf(parent, sizeof parent, "%.*s/", slash ? (int)(slash - F->dest) : 0, F->dest);
                u8 e_path[32];
                wr64(e_path, hash40(F->dest) | (u64)ii << 40);
                wr64(e_path + 8, hash40(dot && (!slash || dot > slash) ? dot + 1 : "") | 0xFFFFFFull << 40);
                wr64(e_path + 16, hash40(parent));
                wr64(e_path + 24, hash40(slash ? slash + 1 : F->dest));
                pi = T->paths.count + B->nnew_paths;
                if (!push(&B->new_paths, &B->nnew_paths, e_path, 32)) return 0;
            } else {            /* cloned vanilla file (cross-body slot swap): hashes computed via CRC32 shift */
                u8 e_path[32];
                wr64(e_path, (A->path_h40 & LOW40) | (u64)ii << 40);
                wr64(e_path + 8, (A->ext_h40 & LOW40) | 0xFFFFFFull << 40);
                wr64(e_path + 16, A->parent_h40 & LOW40);
                wr64(e_path + 24, A->file_h40 & LOW40);
                pi = T->paths.count + B->nnew_paths;
                if (!push(&B->new_paths, &B->nnew_paths, e_path, 32)) return 0;
            }
            u32 iflags = F ? new_file_flags(B, d, F->dest) : A->flags;
            wr32(e_info, pi), wr32(e_info + 4, ii), wr32(e_info + 8, i2d), wr32(e_info + 12, iflags);
            if (!push(&B->new_ii, &B->nnew_ii, e_ii, 8) || !push(&B->new_i2d, &B->nnew_i2d, e_i2d, 12) ||
                !push(&B->add_infos, &B->nadd_infos, e_info, 16))
                return 0;
            if (F) {
                if (!job_put_at(B, folder, A->data, SEG_MOD, (u64)A->f, file_frame_size(fsize(B->A, A->f)), fsize(B->A, A->f), 3, 1, after)) return 0;
            } else {
                if (!job_put_at(B, folder, A->data, SEG_ARC, A->w.off, A->w.stored, A->w.size, A->w.flags & 3, 1, after)) return 0;
            }
            r.added++;
        }
        B->nmoved += count + r.added;
        if (moved) wr32(fo + 20, fcount + r.added);   /* (the moved folder: its new ones too) */
        if (!push(&B->relocs, &B->nrelocs, &r, sizeof r)) return 0;
        const ModArcFile *F0 = NULL;
        for (u32 x = a0; x < a1 && !F0; x++) if (B->adds[x].f >= 0) F0 = &files[B->adds[x].f];
        fprintf(stderr, "[mods] %s: %u new files in %s (%u children before; folder %u, %u FileData at %u%s)\n",
                F0 ? F0->mod : "body-clone", r.added, F0 && F0->dir ? F0->dir : F0 ? "(auto)" : "(cloned slot)", count, folder, fcount, fstart,
                moved ? ", moved with them" : ": NOT moved - the new FileData are outside its range");
    }
    return 1;
}

/* With the table about to be written: each directory given new files reads its children from their
 * copies past the table's FileInfo (out: B->nmoved entries), and the FileInfoIndex that named a child of
 * it name the copy */
static void relocate_infos(Build *B, u8 *out) {   /* the copies and the new FileInfo, in place order */
    Table *T = &B->T;
    u32 w = 0, na = 0;
    for (u32 x = 0; x < B->nrelocs; x++) {
        const struct Reloc *r = &B->relocs[x];
        memcpy(out + 16ull * w, E(T, infos, r->start), 16ull * r->count), w += r->count;
        memcpy(out + 16ull * w, B->add_infos + 16ull * na, 16ull * r->added), w += r->added, na += r->added;
    }
}
static void relocate(Build *B) {
    Table *T = &B->T;
    for (u32 x = 0; x < B->nrelocs; x++) {
        const struct Reloc *r = &B->relocs[x];
        u8 *dir = E(T, dirs, r->d);
        wr32(dir + 0x20, r->to), wr32(dir + 0x24, r->count + r->added);
    }
    for (u64 i = 0; i < (u64)T->info_indices.count + B->nnew_ii; i++) {
        u8 *e = i < T->info_indices.count ? E(T, info_indices, i) : B->new_ii + 8 * (i - T->info_indices.count);
        u32 d = rd32(e), info = rd32(e + 4);
        for (u32 x = 0; x < B->nrelocs; x++)
            if (B->relocs[x].d == d && info >= B->relocs[x].start && info < B->relocs[x].start + B->relocs[x].count) {
                wr32(e + 4, info - B->relocs[x].start + B->relocs[x].to);
                break;
            }
    }
}

/* ---- cross-body slot cloning (e.g. Inkling girl c00/2/4/6 <-> boy c01/3/5/7) ---------------- */
typedef struct {
    u32 dst_pi;         /* existing target path index in T, or ~0u to add as a new file in dst_dir */
    u32 dst_dir;        /* destination directory index (for new files) */
    u64 path_h40, ext_h40, parent_h40, file_h40;
    u32 flags;
    Where w;
} CloneOp;

static int info_where(const Table *T, u64 file_section, u32 info, Where *w) {
    u32 i2d = rd32(E(T, infos, info) + 8);
    if (!data_where(T, file_section, i2d, w)) return 0;
    if (!w->stored && !w->size && (rd32(E(T, infos, info) + 12) & 0x8000)) {
        u32 fl = rd32(E(T, i2d, i2d) + 8);
        u32 sii = (fl >> 24 == 0) ? (fl & 0xFFFFFFu) : rd32(E(T, infos, info) + 4);
        u32 base_info = (sii < T->info_indices.count) ? rd32(E(T, info_indices, sii) + 4) : info;
        u32 bi2d = base_info < T->infos.count ? rd32(E(T, infos, base_info) + 8) : i2d;
        for (u32 r = 1; r < T->regions && (u64)bi2d + r < T->i2d.count; r++) {
            Where rw;
            if (data_where(T, file_section, bi2d + r, &rw) && (rw.stored || rw.size)) { *w = rw; return 1; }
        }
        return 0;
    }
    return 1;
}

static int parse_fighter_color(const char *dest, char *fighter, size_t fn, int *color) {
    if (strncmp(dest, "fighter/", 8)) return 0;
    const char *name = dest + 8, *slash = strchr(name, '/');
    if (!slash || slash == name || (size_t)(slash - name) >= fn) return 0;
    for (const char *c = slash; (c = strstr(c, "/c")) != NULL; c++) {
        if (c[2] >= '0' && c[2] <= '9' && c[3] >= '0' && c[3] <= '9' && c[4] == '/') {
            int col = (c[2] - '0') * 10 + (c[3] - '0');
            if (col >= 0 && col < 8) {
                memcpy(fighter, name, (size_t)(slash - name));
                fighter[slash - name] = 0;
                *color = col;
                return 1;
            }
        }
    }
    return 0;
}

static int push_clone(CloneOp **ops, u32 *nops, u32 *cap, const CloneOp *op) {
    if (*nops == *cap) {
        u32 nc = *cap ? *cap * 2 : 512;
        CloneOp *q = realloc(*ops, sizeof *q * nc);
        if (!q) return 0;
        *ops = q, *cap = nc;
    }
    (*ops)[(*nops)++] = *op;
    return 1;
}

static int clone_has_path(const CloneOp *ops, u32 nops, u64 h) {
    for (u32 i = 0; i < nops; i++)
        if (ops[i].dst_pi == ~0u && (ops[i].path_h40 & LOW40) == (h & LOW40)) return 1;
    return 0;
}

static int mod_adds_hash(const Build *B, u64 h) {
    for (u32 i = 0; i < B->nadds; i++)
        if (B->adds[i].f >= 0 && hash40(B->files[B->adds[i].f].dest) == (h & LOW40)) return 1;
    return 0;
}

static int snapshot_subdir(const Build *B, const u32 *pstart, const u32 *pinfo, const u8 *mod_pi,
                           const char *sdir_name, const char *ddir_name, const char *spar, const char *dpar,
                           int add_missing, CloneOp **ops, u32 *nops, u32 *cap, u32 *nrep, u32 *nadd) {
    const Table *T = &B->T;
    long long sd = dir_index(T, sdir_name), dd = dir_index(T, ddir_name);
    if (sd < 0 || dd < 0) return 1;
    u32 ss = rd32(E(T, dirs, (u32)sd) + 0x20), sn = rd32(E(T, dirs, (u32)sd) + 0x24);
    u32 ds = rd32(E(T, dirs, (u32)dd) + 0x20), dn = rd32(E(T, dirs, (u32)dd) + 0x24);
    u64 sh_par = hash40(spar), dh_par = hash40(dpar);

    for (u32 k = 0; k < sn; k++) {
        u32 sinfo = ss + k;
        if (sinfo >= T->infos.count) continue;
        u32 spi = rd32(E(T, infos, sinfo));
        if (spi >= T->paths.count) continue;
        const u8 *sp = E(T, paths, spi);
        if ((rd64(sp + 16) & LOW40) != sh_par) continue;
        u64 fn_h40 = rd64(sp + 24) & LOW40;
        Where sw;
        if (!info_where(T, B->file_section, sinfo, &sw)) continue;

        /* Find matching filename in destination directory under dpar */
        u32 match_pi = ~0u, match_info = ~0u;
        for (u32 j = 0; j < dn; j++) {
            u32 dinfo = ds + j;
            if (dinfo >= T->infos.count) continue;
            u32 dpi = rd32(E(T, infos, dinfo));
            if (dpi >= T->paths.count) continue;
            const u8 *dp = E(T, paths, dpi);
            if ((rd64(dp + 16) & LOW40) == dh_par && (rd64(dp + 24) & LOW40) == fn_h40) {
                match_pi = dpi, match_info = dinfo;
                break;
            }
        }
        if (match_pi != ~0u) {
            if (mod_pi[match_pi]) continue;
            Where dw;
            if (info_where(T, B->file_section, match_info, &dw) &&
                dw.off == sw.off && dw.stored == sw.stored && dw.size == sw.size) continue;
            CloneOp op = {match_pi, (u32)dd, 0, 0, 0, 0, 0, sw};
            if (!push_clone(ops, nops, cap, &op)) return 0;
            (*nrep)++;
        } else if (add_missing && B->new_on && strlen(spar) == strlen(dpar)) {
            u64 spath_h40 = rd64(sp) & LOW40;
            u64 dpath_h40 = hash40_remap_prefix(spath_h40, spar, dpar, (u32)(fn_h40 >> 32));
            if (mod_adds_hash(B, dpath_h40) || clone_has_path(*ops, *nops, dpath_h40)) continue;
            long long epi = path_index_hash(T, dpath_h40);
            if (epi >= 0 && (u32)epi < T->paths.count && pstart[epi + 1] > pstart[epi]) {
                if (mod_pi[epi]) continue;
                Where dw;
                if (info_where(T, B->file_section, pinfo[pstart[epi]], &dw) &&
                    dw.off == sw.off && dw.stored == sw.stored && dw.size == sw.size) continue;
                CloneOp op = {(u32)epi, (u32)dd, 0, 0, 0, 0, 0, sw};
                if (!push_clone(ops, nops, cap, &op)) return 0;
                (*nrep)++;
            } else {
                u32 sflags = rd32(E(T, infos, sinfo) + 12) & ~0x308000u;
                CloneOp op = {~0u, (u32)dd, dpath_h40, rd64(sp + 8) & LOW40, dh_par, fn_h40, sflags, sw};
                if (!push_clone(ops, nops, cap, &op)) return 0;
                (*nadd)++;
            }
        }
    }
    return 1;
}

static int snapshot_single(const Build *B, const u32 *pstart, const u32 *pinfo, const u8 *mod_pi,
                           const char *spath, const char *dpath, CloneOp **ops, u32 *nops, u32 *cap, u32 *nrep) {
    const Table *T = &B->T;
    long long spi = path_index(T, spath), dpi = path_index(T, dpath);
    if (spi < 0 || dpi < 0 || pstart[spi + 1] == pstart[spi] || pstart[dpi + 1] == pstart[dpi]) return 1;
    if (mod_pi[dpi]) return 1;
    Where sw, dw;
    if (!info_where(T, B->file_section, pinfo[pstart[spi]], &sw)) return 1;
    if (info_where(T, B->file_section, pinfo[pstart[dpi]], &dw) &&
        dw.off == sw.off && dw.stored == sw.stored && dw.size == sw.size) return 1;
    CloneOp op = {(u32)dpi, 0, 0, 0, 0, 0, 0, sw};
    if (!push_clone(ops, nops, cap, &op)) return 0;
    (*nrep)++;
    return 1;
}

static int collect_body_clones(const Build *B, int nfiles, const long long *pidx, const char *same, const char *added,
                               const u32 *pstart, const u32 *pinfo, CloneOp **out_ops, u32 *out_n) {
    *out_ops = NULL, *out_n = 0;
    const Table *T = &B->T;
    typedef struct { char fighter[32]; int from, to; } Swap;
    Swap swaps[64];
    int nswaps = 0;
    for (int f = 0; f < nfiles; f++) {
        if (!B->files[f].body_from || (pidx[f] < 0 && !same[f] && !added[f])) continue;
        char fighter[32];
        int to = -1, from = B->files[f].body_from - 1;
        if (!parse_fighter_color(B->files[f].dest, fighter, sizeof fighter, &to) || to == from) continue;
        int dup = 0;
        for (int i = 0; i < nswaps && !dup; i++) dup = swaps[i].to == to && !strcmp(swaps[i].fighter, fighter);
        if (!dup && nswaps < 64) {
            snprintf(swaps[nswaps].fighter, sizeof swaps[nswaps].fighter, "%s", fighter);
            swaps[nswaps].from = from, swaps[nswaps].to = to;
            nswaps++;
        }
    }
    if (!nswaps) return 1;

    u8 *mod_pi = calloc((u64)T->paths.count + 1, 1);
    if (!mod_pi) return 0;
    for (int f = 0; f < nfiles; f++) {
        long long pi = pidx[f] >= 0 ? pidx[f] : (same[f] ? path_index(T, B->files[f].dest) : -1);
        if (pi >= 0 && (u32)pi < T->paths.count) mod_pi[pi] = 1;
    }

    CloneOp *ops = NULL;
    u32 nops = 0, cap = 0;
    for (int s = 0; s < nswaps; s++) {
        const char *f = swaps[s].fighter;
        int from = swaps[s].from, to = swaps[s].to;
        u32 nrep = 0, nadd = 0;
        char sdir[128], ddir[128], spar[160], dpar[160];
        snprintf(sdir, sizeof sdir, "fighter/%s/c%02d", f, from);
        snprintf(ddir, sizeof ddir, "fighter/%s/c%02d", f, to);
        snprintf(spar, sizeof spar, "fighter/%s/model/body/c%02d/", f, from);
        snprintf(dpar, sizeof dpar, "fighter/%s/model/body/c%02d/", f, to);
        /* Only clone extra vanilla body textures when the mod does not bring its own model.numatb
         * (moved_textures() already copies every vanilla texture a mod's material references). */
        char dmat[192];
        snprintf(dmat, sizeof dmat, "fighter/%s/model/body/c%02d/model.numatb", f, to);
        long long dmat_pi = path_index(T, dmat);
        int mod_has_matl = dmat_pi >= 0 && mod_pi[dmat_pi];
        if (!snapshot_subdir(B, pstart, pinfo, mod_pi, sdir, ddir, spar, dpar, !mod_has_matl, &ops, &nops, &cap, &nrep, &nadd)) goto fail;
        snprintf(spar, sizeof spar, "fighter/%s/motion/body/c%02d/", f, from);
        snprintf(dpar, sizeof dpar, "fighter/%s/motion/body/c%02d/", f, to);
        if (!snapshot_subdir(B, pstart, pinfo, mod_pi, sdir, ddir, spar, dpar, 1, &ops, &nops, &cap, &nrep, &nadd)) goto fail;
        snprintf(sdir, sizeof sdir, "fighter/%s/camera/c%02d", f, from);
        snprintf(ddir, sizeof ddir, "fighter/%s/camera/c%02d", f, to);
        snprintf(spar, sizeof spar, "fighter/%s/camera/c%02d/", f, from);
        snprintf(dpar, sizeof dpar, "fighter/%s/camera/c%02d/", f, to);
        if (!snapshot_subdir(B, pstart, pinfo, mod_pi, sdir, ddir, spar, dpar, 0, &ops, &nops, &cap, &nrep, &nadd)) goto fail;
        if (B->sounds_on) {
            char sa[160], da[160], sb[160], db[160];
            snprintf(sa, sizeof sa, "sound/bank/fighter_voice/vc_%s_c%02d.nus3audio", f, from);
            snprintf(da, sizeof da, "sound/bank/fighter_voice/vc_%s_c%02d.nus3audio", f, to);
            snprintf(sb, sizeof sb, "sound/bank/fighter_voice/vc_%s_c%02d.nus3bank", f, from);
            snprintf(db, sizeof db, "sound/bank/fighter_voice/vc_%s_c%02d.nus3bank", f, to);
            long long dpa = path_index(T, da), dpb = path_index(T, db);
            int mod_voice = (dpa >= 0 && mod_pi[dpa]) || (dpb >= 0 && mod_pi[dpb]);
            if (!mod_voice) {
                if (!snapshot_single(B, pstart, pinfo, mod_pi, sa, da, &ops, &nops, &cap, &nrep) ||
                    !snapshot_single(B, pstart, pinfo, mod_pi, sb, db, &ops, &nops, &cap, &nrep)) goto fail;
            }
        }
        if (nrep || nadd)
            fprintf(stderr, "[mods] %s: cross-body clone c%02d -> c%02d (%u replaced, %u added)\n", f, from, to, nrep, nadd);
    }
    free(mod_pi);
    *out_ops = ops, *out_n = nops;
    return 1;
fail:
    free(mod_pi);
    free(ops);
    return 0;
}

static int apply_body_clones(Build *B, const CloneOp *ops, u32 nops, const u32 *pstart, const u32 *pinfo) {
    Table *T = &B->T;
    for (u32 i = 0; i < nops; i++) {
        const CloneOp *op = &ops[i];
        if (op->dst_pi == ~0u) {
            struct Add *q = realloc(B->adds, sizeof *q * (B->nadds + 1));
            if (!q) return 0;
            B->adds = q;
            long long epi = path_index_hash(T, op->path_h40);
            B->adds[B->nadds++] = (struct Add){.f = -1, .d = op->dst_dir, .data = 0, .pi = epi,
                                               .path_h40 = op->path_h40, .ext_h40 = op->ext_h40,
                                               .parent_h40 = op->parent_h40, .file_h40 = op->file_h40,
                                               .flags = op->flags, .w = op->w};
            continue;
        }
        u32 pi = op->dst_pi;
        for (u32 x = pstart[pi]; x < pstart[pi + 1]; x++) {
            u32 info = pinfo[x];
            for (u32 c = B->cstart[info]; c < B->cstart[info + 1]; c++) {
                u32 d = B->child[c].d, k = B->child[c].k, folder, own;
                u8 *i2d;
                if (!place(B, info, d, k, &folder, &own, &i2d)) continue;
                u32 f2 = rd32(i2d), dd = rd32(i2d + 4), fl = rd32(i2d + 8);
                if (fl >> 24 == 1 && f2 < T->folder_offsets.count && dd < T->datas.count) {
                    folder = f2, own = dd;
                    if (B->sounds_on) {
                        u8 *ifl = E(T, infos, info) + 12;
                        wr32(ifl, rd32(ifl) & ~0x8000u);
                    }
                }
                if (f2 != folder || dd != own) {
                    if (fl >> 24 != 0 && fl >> 24 != 3) continue;
                    if (!take_slot(B, own)) {
                        if (B->fresh_on) {
                            u32 nd = fresh_data(B);
                            if (nd == ~0u || !unshare_to(B, info, d, k, pi, nd)) return 0;
                            if (!job_put_at(B, folder, nd, SEG_ARC, op->w.off, op->w.stored, op->w.size, op->w.flags & 3, 1, own)) return 0;
                            continue;
                        }
                        continue;
                    }
                    if (!unshare(B, info, d, k, pi)) return 0;
                }
                if (!job_put(B, folder, own, SEG_ARC, op->w.off, op->w.stored, op->w.size, op->w.flags & 3, 1)) return 0;
            }
        }
    }
    return 1;
}

/* ---- automatic model repairs (mod-support) ---------------------------------------------------
 * 1. Auto-add unlisted real .nutexb files referenced by a real SSBH model.numatb in the same folder.
 * 2. Auto-hide 0-mesh empty model.numshb parts by keeping vanilla geometry and scaling bone 0.
 * 3. Auto-generate / repair missing or mismatched model.numshexb from model.numshb.
 * 4. Patch missing texture refs in model.numatb to built-in defaults and bad/empty material refs in
 *    model.numdlb to a valid material of that directory's model.numatb. */
typedef struct { u32 pi; u64 mem_off, stored, size; int f; const char *leaf; } SynthReplace;   /* (f, leaf: the mod's .numshb, the file made next to it) */

static int eq_ci(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        unsigned char x = (unsigned char)*a, y = (unsigned char)*b;
        if (x >= 'A' && x <= 'Z') x = (unsigned char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (unsigned char)(y + 32);
        if (x != y) return 0;
    }
    return *a == *b;
}

static int eq_ci_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (!x || !y) return 0;
        if (x >= 'A' && x <= 'Z') x = (unsigned char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (unsigned char)(y + 32);
        if (x != y) return 0;
    }
    return a[n] == 0;
}

static int ends_ci(const char *s, const char *suf) {
    size_t sl = strlen(s), fl = strlen(suf);
    return sl >= fl && eq_ci(s + sl - fl, suf);
}

static const char *ssbh_cstr(const u8 *b, u64 n, u64 off) {
    if (off >= n) return NULL;
    return memchr(b + off, 0, (size_t)(n - off)) ? (const char *)(b + off) : NULL;
}

static u8 *read_mod_bytes(Build *B, ModArc *a, int f, u64 *out_n) {
    *out_n = 0;
    if (a->over && a->over[f]) {
        u64 n = a->over_size[f];
        u8 *b = malloc((size_t)(n ? n : 1));
        if (!b) return NULL;
        if (n) memcpy(b, a->over[f], (size_t)n);
        *out_n = n;
        return b;
    }
    u64 n = B->files[f].size;
    if (!n || n > (64u << 20)) return NULL;
    u8 *b = malloc((size_t)n);
    if (!b) return NULL;
    if (!B->io->mod(B->io->ctx, f, 0, b, n)) { free(b); return NULL; }
    *out_n = n;
    return b;
}

static u8 *read_pi_bytes(Build *B, u32 pi, u64 *out_n) {
    *out_n = 0;
    Table *T = &B->T;
    if (pi >= T->paths.count) return NULL;
    u32 ii = (u32)(rd64(E(T, paths, pi)) >> 40);
    if (ii >= T->info_indices.count) return NULL;
    u32 info = rd32(E(T, info_indices, ii) + 4);
    if (info >= T->infos.count) return NULL;
    u32 x = rd32(E(T, infos, info) + 8), nr = rd32(E(T, infos, info) + 12) & 0x8000 ? T->regions : 1;
    Where w = {0};
    int have = 0;
    for (u32 r = 0; r < nr && !have; r++) have = data_where(T, B->file_section, x + r, &w) && (w.stored || nr == 1);
    if (!have) return NULL;
    u8 *b = read_original(B->io, &w);
    if (b) *out_n = w.size;
    return b;
}

static int mem_put_frame(Build *B, const u8 *data, u64 n, u64 *out_off, u64 *out_fs) {
    u64 fs = file_frame_size(n);
    u8 *q = realloc(B->mem, (size_t)(B->nmem + fs));
    if (!q) return 0;
    B->mem = q;
    static const u8 head6[6] = {0x28, 0xB5, 0x2F, 0xFD, 0x00, 0x58};
    memcpy(B->mem + B->nmem, head6, 6);
    put_blocks(B->mem + B->nmem + 6, data, n);
    *out_off = B->nmem;
    *out_fs = fs;
    B->nmem += fs;
    return 1;
}

static int is_ssbh_mesh(const u8 *b, u64 n) {
    return b && n >= 0x98 && !memcmp(b, "HBSS", 4) && !memcmp(b + 0x10, "HSEM", 4);
}

static int numshb_is_empty(const u8 *b, u64 n) { return is_ssbh_mesh(b, n) && rd64(b + 0x90) == 0; }

/* Why a model.numshexb does not fit its model.numshb (NX_OK: it fits, or the mesh is not one to check). */
enum { NX_OK, NX_COUNT, NX_NAME, NX_OFFSETS };
static const char *const NX_WHY[] = {"ok", "count", "name", "bad offsets"};

/* Check MeshEx (ex) against SSBH MESH v1.10 (shb) on what ties them together: the mesh count, the
 * offsets inside the file and, for each mesh, its group's full name equal to its MeshObject's name.
 * The size at 0x00 (0 in files from some tools) and the AllData name offset at 0x50 are not looked
 * at: real mods' files that differ there load fine. A mesh that is not SSBH MESH, or has 0 or more
 * than 2048 meshes, leaves the MeshEx alone (NX_OK). *at gets the MeshEx's count for NX_COUNT and the
 * mesh index for NX_NAME. */
static int numshexb_check(const u8 *ex, u64 ex_n, const u8 *shb, u64 shb_n, u32 *at) {
    *at = 0;
    if (!is_ssbh_mesh(shb, shb_n)) return NX_OK;
    u64 o_off = rd64(shb + 0x88), o_cnt = rd64(shb + 0x90);
    if (!o_cnt || o_cnt > 2048 || o_off > shb_n || 0x88 + o_off + o_cnt * 0xd0 > shb_n) return NX_OK;
    if (!ex || ex_n < 0x30) return NX_OFFSETS;
    u32 ocnt = rd32(ex + 8), gcnt = rd32(ex + 12);
    if (ocnt != o_cnt) { *at = ocnt; return NX_COUNT; }
    u64 aoff = rd64(ex + 0x10), goff = rd64(ex + 0x18), eoff = rd64(ex + 0x20), foff = rd64(ex + 0x28);
    if (!gcnt || gcnt > 2048 || aoff > ex_n || ex_n - aoff < 0x18) return NX_OFFSETS;
    if (goff > ex_n || goff + (u64)gcnt * 32 > ex_n) return NX_OFFSETS;
    if (eoff > ex_n || eoff + (u64)ocnt * 16 > ex_n) return NX_OFFSETS;
    if (foff > ex_n || foff + (u64)ocnt * 2 > ex_n) return NX_OFFSETS;
    for (u32 i = 0; i < ocnt; i++) {
        u64 obj = 0x88 + o_off + (u64)i * 0xd0;
        u64 noff = rd64(shb + obj);
        const char *sn = noff <= shb_n - obj ? ssbh_cstr(shb, shb_n, obj + noff) : NULL;
        u32 gi = rd32(ex + eoff + (u64)i * 16);
        if (!sn || gi >= gcnt) return NX_OFFSETS;
        const char *gn = ssbh_cstr(ex, ex_n, rd64(ex + goff + (u64)gi * 32 + 16));
        if (!gn) return NX_OFFSETS;
        if (strcmp(sn, gn)) { *at = i; return NX_NAME; }
    }
    return NX_OK;
}

/* A bounding sphere: center and radius (the 16 bytes of SSBH's BoundingSphere). */
typedef struct { double c[3], r; } Sphere;

static double sq_root(double x) {   /* (Newton from above: no libm, which the tests do not link) */
    if (!(x > 0)) return 0;
    double g = x > 1 ? x : 1;
    for (int i = 0; i < 200; i++) {
        double n = 0.5 * (g + x / g);
        if (!(n < g)) break;
        g = n;
    }
    return g;
}

static Sphere sphere_read(const u8 *p) {
    float f[4];
    memcpy(f, p, 16);
    Sphere s = {{f[0], f[1], f[2]}, f[3] > 0 ? f[3] : 0};
    return s;
}

static void sphere_write(u8 *p, Sphere s) {
    float f[4] = {(float)s.c[0], (float)s.c[1], (float)s.c[2], (float)s.r};
    memcpy(p, f, 16);
}

/* The sphere around two spheres: the bigger one if it holds the other, else the one touching both
 * on the line through their centers - as the game's files have it (Mario's two eyes, radius 0.66 at
 * z = +-0.775: one group sphere at z = 0, radius 1.435). */
static Sphere sphere_merge(Sphere a, Sphere b) {
    double v[3] = {b.c[0] - a.c[0], b.c[1] - a.c[1], b.c[2] - a.c[2]};
    double d = sq_root(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (d + b.r <= a.r) return a;
    if (d + a.r <= b.r) return b;
    Sphere s;
    s.r = (d + a.r + b.r) / 2;
    double t = (s.r - a.r) / d;   /* (d > 0: else one would hold the other) */
    for (int k = 0; k < 3; k++) s.c[k] = a.c[k] + v[k] * t;
    return s;
}

/* A model.numshexb for an SSBH MESH: one group per distinct MeshObject name, in order of first use,
 * each group's sphere around its meshes' (MeshObject +0x5c) and the AllData sphere around the groups'.
 * With prev (the MeshEx it replaces, NULL if none), a group whose full name prev has keeps prev's
 * sphere, and the k-th mesh of a name keeps the flag of prev's k-th mesh of that group (else 3). */
static u8 *numshexb_build(const u8 *shb, u64 shb_n, const u8 *prev, u64 prev_n, u64 *out_n) {
    *out_n = 0;
    if (!is_ssbh_mesh(shb, shb_n)) return NULL;
    u64 o_off = rd64(shb + 0x88), o_cnt = rd64(shb + 0x90);
    if (!o_cnt || o_cnt > 2048 || o_off > shb_n || 0x88 + o_off + o_cnt * 0xd0 > shb_n) return NULL;
    /* prev, if its tables are inside it */
    u32 p_ocnt = 0, p_gcnt = 0;
    u64 p_goff = 0, p_eoff = 0, p_foff = 0;
    if (prev && prev_n >= 0x30) {
        p_ocnt = rd32(prev + 8), p_gcnt = rd32(prev + 12);
        p_goff = rd64(prev + 0x18), p_eoff = rd64(prev + 0x20), p_foff = rd64(prev + 0x28);
        if (p_ocnt > 4096 || p_gcnt > 4096 || p_goff > prev_n || p_goff + (u64)p_gcnt * 32 > prev_n || p_eoff > prev_n ||
            p_eoff + (u64)p_ocnt * 16 > prev_n || p_foff > prev_n || p_foff + (u64)p_ocnt * 2 > prev_n)
            p_ocnt = p_gcnt = 0;
    }
    u32 ocnt = (u32)o_cnt;
    const char **names = malloc(sizeof *names * ocnt);
    Sphere *gs = malloc(sizeof *gs * ocnt);
    u32 *gidx = malloc(sizeof *gidx * ocnt), *gsrc = malloc(sizeof *gsrc * ocnt);
    u16 *flag = malloc(sizeof *flag * ocnt);
    u8 *out = NULL;
    u32 gcnt = 0;
    if (!names || !gs || !gidx || !gsrc || !flag) goto done;
    for (u32 i = 0; i < ocnt; i++) {
        u64 obj = 0x88 + o_off + (u64)i * 0xd0;
        u64 noff = rd64(shb + obj);
        names[i] = noff <= shb_n - obj ? ssbh_cstr(shb, shb_n, obj + noff) : NULL;
        if (!names[i]) goto done;
        Sphere ms = sphere_read(shb + obj + 0x5c);
        u32 found = gcnt;
        for (u32 g = 0; g < gcnt; g++)
            if (!strcmp(names[gsrc[g]], names[i])) { found = g; break; }
        if (found == gcnt) gsrc[gcnt] = i, gs[gcnt] = ms, gcnt++;
        else gs[found] = sphere_merge(gs[found], ms);
        gidx[i] = found;
        flag[i] = 3;
    }
    /* what prev has by name: a group's sphere, and the flag of its nth mesh for this one's nth */
    for (u32 pg = 0; pg < p_gcnt; pg++) {
        const char *pn = ssbh_cstr(prev, prev_n, rd64(prev + p_goff + (u64)pg * 32 + 16));
        u32 g = 0;
        while (pn && g < gcnt && strcmp(names[gsrc[g]], pn)) g++;
        if (!pn || g == gcnt) continue;
        gs[g] = sphere_read(prev + p_goff + (u64)pg * 32);
        for (u32 i = 0, nth = 0; i < ocnt; i++) {
            if (gidx[i] != g) continue;
            for (u32 pm = 0, k = 0; pm < p_ocnt; pm++)
                if (rd32(prev + p_eoff + (u64)pm * 16) == pg && k++ == nth) { flag[i] = rd16(prev + p_foff + (u64)pm * 2); break; }
            nth++;
        }
    }
    Sphere all = gs[0];
    for (u32 g = 1; g < gcnt; g++) all = sphere_merge(all, gs[g]);

    static const char *const TOKS[] = {"_VIS_O_OBJ", "_VIS_O_", "Shape"};
    u64 str_start = 0x70 + (u64)gcnt * 32, str_len = 0;
    for (u32 g = 0; g < gcnt; g++) {
        const char *fn = names[gsrc[g]];
        size_t fl = strlen(fn), sl = fl;
        for (int t = 0; t < 3; t++) {
            const char *p = strstr(fn, TOKS[t]);
            if (p && p > fn) { sl = (size_t)(p - fn); break; }
        }
        str_len += align(fl + 1, 4) + align(sl + 1, 4);
    }
    u64 eoff = align(str_start + str_len, 16);
    u64 foff = eoff + (u64)ocnt * 16;
    u64 total = foff + align((u64)ocnt * 2, 16);
    out = calloc(1, (size_t)total);
    if (!out) goto done;
    wr64(out, total);
    wr32(out + 8, ocnt);
    wr32(out + 12, gcnt);
    wr64(out + 0x10, 0x40);
    wr64(out + 0x18, 0x70);
    wr64(out + 0x20, eoff);
    wr64(out + 0x28, foff);
    sphere_write(out + 0x40, all);
    wr64(out + 0x50, 0x60);
    memcpy(out + 0x60, "All", 4);
    u64 sp = str_start;
    for (u32 g = 0; g < gcnt; g++) {
        const char *fn = names[gsrc[g]];
        size_t fl = strlen(fn), sl = fl;
        for (int t = 0; t < 3; t++) {
            const char *p = strstr(fn, TOKS[t]);
            if (p && p > fn) { sl = (size_t)(p - fn); break; }
        }
        u64 fo = sp;
        memcpy(out + fo, fn, fl + 1);
        sp += align(fl + 1, 4);
        u64 so = sp;
        memcpy(out + so, fn, sl);
        out[so + sl] = 0;
        sp += align(sl + 1, 4);
        u64 go = 0x70 + (u64)g * 32;
        sphere_write(out + go, gs[g]);
        wr64(out + go + 16, fo);
        wr64(out + go + 24, so);
    }
    const u32 one_f = 0x3F800000u;   /* 1.0f */
    for (u32 i = 0; i < ocnt; i++) {
        u64 eo = eoff + (u64)i * 16;
        wr32(out + eo, gidx[i]);
        wr32(out + eo + 8, one_f);
        wr16(out + foff + (u64)i * 2, flag[i]);
    }
    *out_n = total;
done:
    free(names); free(gs); free(gidx); free(gsrc); free(flag);
    return out;
}

/* Scale bone 0's local 3x3 linear matrix by 0.0001f in an SSBH SKEL v1.0 file to hide a part cleanly. */
static u8 *nusktb_hide_root(const u8 *skt, u64 skt_n) {
    if (!skt || skt_n < 0x58 || memcmp(skt, "HBSS", 4) || memcmp(skt + 0x10, "LEKS", 4)) return NULL;
    u64 lo = rd64(skt + 0x48), lc = rd64(skt + 0x50);
    if (!lc || lo > skt_n || 0x48 + lo + 64 > skt_n) return NULL;
    u8 *out = malloc((size_t)skt_n);
    if (!out) return NULL;
    memcpy(out, skt, (size_t)skt_n);
    u64 base = 0x48 + lo;
    static const int IDX[9] = {0, 1, 2, 4, 5, 6, 8, 9, 10};
    for (int i = 0; i < 9; i++) {
        float v;
        memcpy(&v, out + base + (u64)IDX[i] * 4, 4);
        v *= 0.0001f;
        memcpy(out + base + (u64)IDX[i] * 4, &v, 4);
    }
    return out;
}

/* Whether a real SSBH MATL v1.6 buffer references texture `tex` (length tl) in any String attribute. */
static int matl_names_tex(const u8 *mat, u64 n, const char *tex, size_t tl) {
    if (!mat || n < 0x28 || memcmp(mat, "HBSS", 4) || memcmp(mat + 0x10, "LTAM", 4)) return 0;
    u64 eoff = rd64(mat + 0x18), ecnt = rd64(mat + 0x20);
    if (!ecnt || ecnt > 1024 || eoff > n || 0x18 + eoff + ecnt * 32 > n) return 0;
    u64 ebase = 0x18 + eoff;
    for (u64 i = 0; i < ecnt; i++) {
        u64 eo = ebase + i * 32;
        u64 aoff = rd64(mat + eo + 8), acnt = rd64(mat + eo + 16);
        if (acnt > 256 || aoff > n - (eo + 8) || eo + 8 + aoff + acnt * 24 > n) continue;
        u64 abase = eo + 8 + aoff;
        for (u64 j = 0; j < acnt; j++) {
            u64 ao = abase + j * 24;
            if (rd64(mat + ao + 16) != 11) continue;
            u64 doff = rd64(mat + ao + 8);
            if (doff > n - (ao + 8) || ao + 8 + doff + 8 > n) continue;
            u64 so = ao + 8 + doff;
            u64 soff = rd64(mat + so);
            const char *s = soff <= n - so ? ssbh_cstr(mat, n, so + soff) : NULL;
            if (s && eq_ci_n(s, tex, tl)) return 1;
        }
    }
    return 0;
}

static int tex_present(Build *B, const ModArcFile *files, int nfiles, const long long *pidx, const char *same, const char *added,
                       const CloneOp *clones, u32 nclones, const char *dir, size_t dl, const char *tex) {
    char full[2048];
    if (dl + strlen(tex) + 8 >= sizeof full) return 1;
    snprintf(full, sizeof full, "%.*s%s.nutexb", (int)dl, dir, tex);
    if (path_index(&B->T, full) >= 0) return 1;
    for (int k = 0; k < nfiles; k++)
        if ((pidx[k] >= 0 || same[k] || added[k]) && eq_ci(files[k].dest, full)) return 1;
    if (nclones) {
        u64 h = hash40(full);
        for (u32 c = 0; c < nclones; c++)
            if (clones[c].dst_pi == ~0u && clones[c].path_h40 == h) return 1;
    }
    return 0;
}

static int matl_fb_kind(u64 pid, const char *s) {
    if (pid == 0x60 || ends_ci(s, "_nor")) return 1;
    if (pid == 0x62 || ends_ci(s, "_prm")) return 2;
    if (pid == 0x5e || pid == 0x63 || pid == 0x64 || pid == 0x67 || pid == 0x68) return 3;
    if (ends_ci(s, "_emi") || (pid == 0x61 && !ends_ci(s, "_col"))) return 4;
    return 0;
}

/* Replace missing texture references in a real SSBH MATL v1.6 with built-in SSBU default textures,
 * appending fallback strings at the end so all existing relative offsets remain untouched. */
static u8 *matl_patch_missing_tex(Build *B, const ModArcFile *files, int nfiles, const long long *pidx, const char *same, const char *added,
                                  const CloneOp *clones, u32 nclones, const char *dir, size_t dl, const u8 *mat, u64 n, u64 *out_n, int *nfixed) {
    *out_n = 0, *nfixed = 0;
    if (!mat || n < 0x28 || memcmp(mat, "HBSS", 4) || memcmp(mat + 0x10, "LTAM", 4)) return NULL;
    u64 eoff = rd64(mat + 0x18), ecnt = rd64(mat + 0x20);
    if (!ecnt || ecnt > 1024 || eoff > n || 0x18 + eoff + ecnt * 32 > n) return NULL;
    static const char *const FB[5] = {
        "/common/shader/sfxpbs/default_gray",
        "/common/shader/sfxpbs/default_normal",
        "/common/shader/sfxpbs/default_params",
        "#replace_cubemap",
        "/common/shader/sfxpbs/default_black",
    };
    u64 ebase = 0x18 + eoff;
    int need_fb[5] = {0}, hits = 0;
    for (u64 i = 0; i < ecnt; i++) {
        u64 eo = ebase + i * 32;
        u64 aoff = rd64(mat + eo + 8), acnt = rd64(mat + eo + 16);
        if (acnt > 256 || aoff > n - (eo + 8) || eo + 8 + aoff + acnt * 24 > n) continue;
        u64 abase = eo + 8 + aoff;
        for (u64 j = 0; j < acnt; j++) {
            u64 ao = abase + j * 24;
            if (rd64(mat + ao + 16) != 11) continue;
            u64 pid = rd64(mat + ao), doff = rd64(mat + ao + 8);
            if (doff > n - (ao + 8) || ao + 8 + doff + 8 > n) continue;
            u64 so = ao + 8 + doff;
            u64 soff = rd64(mat + so);
            const char *s = soff <= n - so ? ssbh_cstr(mat, n, so + soff) : NULL;
            if (!s || !s[0] || s[0] == '#' || s[0] == '/') continue;
            if (tex_present(B, files, nfiles, pidx, same, added, clones, nclones, dir, dl, s)) continue;
            need_fb[matl_fb_kind(pid, s)] = 1, hits++;
        }
    }
    if (!hits) return NULL;
    u64 base_tail = align(n, 4), fb_off[5] = {0}, total = base_tail;
    for (int k = 0; k < 5; k++) if (need_fb[k]) { fb_off[k] = total; total += align(strlen(FB[k]) + 1, 4); }
    u8 *out = calloc(1, (size_t)total);
    if (!out) return NULL;
    memcpy(out, mat, (size_t)n);
    for (int k = 0; k < 5; k++) if (need_fb[k]) memcpy(out + fb_off[k], FB[k], strlen(FB[k]) + 1);
    for (u64 i = 0; i < ecnt; i++) {
        u64 eo = ebase + i * 32;
        u64 aoff = rd64(out + eo + 8), acnt = rd64(out + eo + 16);
        if (acnt > 256 || aoff > n - (eo + 8) || eo + 8 + aoff + acnt * 24 > n) continue;
        u64 abase = eo + 8 + aoff;
        for (u64 j = 0; j < acnt; j++) {
            u64 ao = abase + j * 24;
            if (rd64(out + ao + 16) != 11) continue;
            u64 pid = rd64(out + ao), doff = rd64(out + ao + 8);
            if (doff > n - (ao + 8) || ao + 8 + doff + 8 > n) continue;
            u64 so = ao + 8 + doff;
            u64 soff = rd64(out + so);
            const char *s = soff <= n - so ? ssbh_cstr(out, n, so + soff) : NULL;
            if (!s || !s[0] || s[0] == '#' || s[0] == '/') continue;
            if (tex_present(B, files, nfiles, pidx, same, added, clones, nclones, dir, dl, s)) continue;
            wr64(out + so, fb_off[matl_fb_kind(pid, s)] - so);
        }
    }
    *out_n = total, *nfixed = hits;
    return out;
}

/* Fix empty or unknown material names in SSBH MODL v1.7 (.numdlb) by redirecting them to the
 * first valid material label from the directory's model.numatb. */
static u8 *numdlb_patch_bad_mats(const u8 *dlb, u64 dn, const u8 *mat, u64 mn, u64 *out_n, int *nfixed) {
    *out_n = 0, *nfixed = 0;
    if (!dlb || dn < 0x58 || memcmp(dlb, "HBSS", 4) || memcmp(dlb + 0x10, "LDOM", 4)) return NULL;
    if (!mat || mn < 0x28 || memcmp(mat, "HBSS", 4) || memcmp(mat + 0x10, "LTAM", 4)) return NULL;
    u64 moff = rd64(mat + 0x18), mcnt = rd64(mat + 0x20);
    if (!mcnt || mcnt > 1024 || moff > mn || 0x18 + moff + mcnt * 32 > mn) return NULL;
    const char **mlabs = malloc(sizeof *mlabs * (size_t)mcnt);
    u64 nmlabs = 0;
    if (!mlabs) return NULL;
    for (u64 i = 0; i < mcnt; i++) {
        u64 eo = 0x18 + moff + i * 32;
        u64 lo = rd64(mat + eo);
        const char *s = lo <= mn - eo ? ssbh_cstr(mat, mn, eo + lo) : NULL;
        if (s && s[0]) mlabs[nmlabs++] = s;
    }
    if (!nmlabs) { free(mlabs); return NULL; }
    u64 eoff = rd64(dlb + 0x48), ecnt = rd64(dlb + 0x50);
    if (!ecnt || ecnt > 2048 || eoff > dn || 0x48 + eoff + ecnt * 24 > dn) { free(mlabs); return NULL; }
    u64 ebase = 0x48 + eoff;
    int bad = 0;
    for (u64 i = 0; i < ecnt; i++) {
        u64 o = ebase + i * 24;
        u64 mato = rd64(dlb + o + 16);
        const char *s = mato <= dn - (o + 16) ? ssbh_cstr(dlb, dn, o + 16 + mato) : NULL;
        int ok = 0;
        for (u64 j = 0; s && s[0] && j < nmlabs && !ok; j++) ok = !strcmp(s, mlabs[j]);
        if (!ok) bad++;
    }
    if (!bad) { free(mlabs); return NULL; }
    const char *fb = mlabs[0];
    u64 fb_off = align(dn, 4), total = fb_off + align(strlen(fb) + 1, 4);
    u8 *out = calloc(1, (size_t)total);
    if (!out) { free(mlabs); return NULL; }
    memcpy(out, dlb, (size_t)dn);
    memcpy(out + fb_off, fb, strlen(fb) + 1);
    for (u64 i = 0; i < ecnt; i++) {
        u64 o = ebase + i * 24;
        u64 mato = rd64(out + o + 16);
        const char *s = mato <= dn - (o + 16) ? ssbh_cstr(out, dn, o + 16 + mato) : NULL;
        int ok = 0;
        for (u64 j = 0; s && s[0] && j < nmlabs && !ok; j++) ok = !strcmp(s, mlabs[j]);
        if (!ok) wr64(out + o + 16, fb_off - (o + 16));
    }
    free(mlabs);
    *out_n = total, *nfixed = bad;
    return out;
}

static int apply_synth_replaces(Build *B, const SynthReplace *ops, u32 nops, const u32 *pstart, const u32 *pinfo) {
    Table *T = &B->T;
    for (u32 i = 0; i < nops; i++) {
        const SynthReplace *op = &ops[i];
        u32 pi = op->pi;
        for (u32 x = pstart[pi]; x < pstart[pi + 1]; x++) {
            u32 info = pinfo[x];
            for (u32 c = B->cstart[info]; c < B->cstart[info + 1]; c++) {
                u32 d = B->child[c].d, k = B->child[c].k, folder, own;
                u8 *i2d;
                if (!place(B, info, d, k, &folder, &own, &i2d)) continue;
                u32 f2 = rd32(i2d), dd = rd32(i2d + 4), fl = rd32(i2d + 8), slot = own;
                if (fl >> 24 == 1 && f2 < T->folder_offsets.count && dd < T->datas.count + B->nfresh) folder = f2, own = dd;
                if (f2 != folder || dd != own) {
                    const char *mod = B->files[op->f].mod, *dest = B->files[op->f].dest, *sl = strrchr(dest, '/');
                    int dl = sl ? (int)(sl - dest) + 1 : 0;
                    if (fl >> 24 != 0 && fl >> 24 != 3) {
                        fprintf(stderr, "[mods] %s: %.*s%s: child %u of directory %u loads (%u, %u) with load type %u; skipped\n", mod, dl,
                                dest, op->leaf, k, d, f2, dd, fl >> 24);
                        continue;
                    }
                    if (!take_slot(B, own)) {
                        if (B->fresh_on) {
                            u32 nd = fresh_data(B);
                            if (nd == ~0u || !unshare_to(B, info, d, k, pi, nd)) return 0;
                            if (!job_put_at(B, folder, nd, SEG_MEM, op->mem_off, op->stored, op->size, 3, 1, slot)) return 0;
                            continue;
                        }
                        fprintf(stderr, "[mods] %s: %.*s%s: child %u of directory %u has no free FileData to take; skipped\n", mod, dl, dest,
                                op->leaf, k, d);
                        continue;
                    }
                    if (!unshare(B, info, d, k, pi)) return 0;
                }
                if (!job_put_at(B, folder, own, SEG_MEM, op->mem_off, op->stored, op->size, 3, 1, own >= T->datas.count ? slot : own)) return 0;
            }
        }
    }
    return 1;
}

static int build(ModArc *a, Build *B, u64 arc_size, const u8 head[0x38]) {
    Table *T = &B->T;
    const ModArcFile *files = B->files;
    int nfiles = a->nfiles;
    u32 ninfo = T->infos.count;

    /* children: FileInfo -> (directory, child number) */
    B->cstart = calloc((u64)ninfo + 2, sizeof *B->cstart);
    if (!B->cstart) return 0;
    for (u32 d = 0; d < T->dirs.count; d++) {
        u32 s = rd32(E(T, dirs, d) + 0x20), n = rd32(E(T, dirs, d) + 0x24);
        for (u32 k = 0; k < n; k++)
            if ((u64)s + k < ninfo) B->cstart[s + k + 1]++;
    }
    for (u32 i = 0; i < ninfo; i++) B->cstart[i + 1] += B->cstart[i];
    B->child = malloc(((u64)B->cstart[ninfo] + 1) * sizeof *B->child);
    u32 *fill = malloc(((u64)ninfo + 1) * sizeof *fill);
    if (!B->child || !fill) { free(fill); return 0; }
    memcpy(fill, B->cstart, (u64)ninfo * sizeof *fill);
    for (u32 d = 0; d < T->dirs.count; d++) {
        u32 s = rd32(E(T, dirs, d) + 0x20), n = rd32(E(T, dirs, d) + 0x24);
        for (u32 k = 0; k < n; k++)
            if ((u64)s + k < ninfo) B->child[fill[s + k]++] = (Child){d, k};
    }
    /* path -> its FileInfos that some directory loads */
    u32 npaths = T->paths.count;
    u32 *pstart = calloc((u64)npaths + 2, sizeof *pstart), *pinfo = malloc(((u64)B->cstart[ninfo] + 1) * sizeof *pinfo);
    if (!pstart || !pinfo) { free(fill); free(pstart); free(pinfo); return 0; }
    for (u32 i = 0; i < ninfo; i++) {
        u32 pi = rd32(E(T, infos, i));
        if (B->cstart[i + 1] > B->cstart[i] && pi < npaths) pstart[pi + 1]++;
    }
    for (u32 p = 0; p < npaths; p++) pstart[p + 1] += pstart[p];
    u32 *pfill = malloc(((u64)npaths + 1) * sizeof *pfill);
    if (!pfill) { free(fill); free(pstart); free(pinfo); return 0; }
    memcpy(pfill, pstart, (u64)npaths * sizeof *pfill);
    for (u32 i = 0; i < ninfo; i++) {
        u32 pi = rd32(E(T, infos, i));
        if (B->cstart[i + 1] > B->cstart[i] && pi < npaths) pinfo[pfill[pi]++] = i;
    }
    free(pfill);
    free(fill);
    B->referenced = calloc((u64)T->datas.count + 1, 1);
    if (!B->referenced) { free(pstart); free(pinfo); return 0; }
    for (u32 i = 0; i < T->i2d.count; i++) {
        u32 dd = rd32(E(T, i2d, i) + 4);
        if (dd < T->datas.count) B->referenced[dd] = 1;
    }

    /* the mods' files, in path order; whether each is the same as the original first, while the
     * table is still data.arc's */
    int *order = malloc(sizeof *order * (nfiles ? nfiles : 1));
    long long *pidx = malloc(sizeof *pidx * (nfiles ? nfiles : 1));
    char *same = calloc((size_t)(nfiles ? nfiles : 1), 1);   /* (byte for byte the original: nothing to load) */
    char *added = calloc((size_t)(nfiles ? nfiles : 1), 1);  /* (a new file, added to its directory) */
    if (!order || !pidx || !same || !added) { free(order); free(pidx); free(same); free(added); free(pstart); free(pinfo); return 0; }
    for (int i = 0; i < nfiles; i++) order[i] = i;
    sort_files = files;
    qsort(order, (size_t)nfiles, sizeof *order, cmp_dest);
    for (int n = 0; n < nfiles; n++) {
        int f = order[n];
        pidx[f] = path_index(T, files[f].dest);
        if (files[f].dir && (pidx[f] < 0 || pstart[pidx[f] + 1] == pstart[pidx[f]])) {   /* config.json's new file */
            long long d = B->new_on ? dir_index(T, files[f].dir) : -1;
            if (d < 0) {
                fprintf(stderr, "[mods] %s: %s: %s\n", files[f].mod, files[f].dest, B->new_on ? "its directory in config.json is not in data.arc; not loaded"
                                                                                       : "a new file (SSBU_MODS_NEW=0: not loaded)");
                pidx[f] = -1, B->skipped++;
                continue;
            }
            size_t dl = strlen(files[f].dest);
            if (dl > 4 && !strcmp(files[f].dest + dl - 4, ".prc")) {   /* (a new param file: against the same one of another color) */
                char alt[2048];
                snprintf(alt, sizeof alt, "%s", files[f].dest);
                char *c = strstr(alt, "/c0");
                long long api = -1;
                for (int k = 0; c && c[3] >= '0' && c[3] <= '9' && c[4] == '/' && k < 8 && api < 0; k++) {
                    c[3] = (char)('0' + k);
                    api = path_index(T, alt);
                }
                int missing = api >= 0 ? prc_missing_keys(B, f, (u32)api) : 0;
                if (missing) {
                    fprintf(stderr, "[mods] %s: %s was made for another version of the game (%d of the names of %s missing); not loaded\n",
                            files[f].mod, files[f].dest, missing, alt);
                    pidx[f] = -1, B->skipped++;
                    continue;
                }
            }
            {
                char ose_f[64];
                int ose_c = -1, ose_k = parse_ose_path(files[f].dest, ose_f, sizeof ose_f, &ose_c);
                if (ose_k == 1) eff_patch(a, B, f, ose_c);
                else if (ose_k == 2) trail_patch(a, B, f, ose_c);
            }
            struct Add *q = realloc(B->adds, sizeof *q * (B->nadds + 1));
            if (!q) { free(order); free(pidx); free(same); free(added); free(pstart); free(pinfo); return 0; }
            B->adds = q;
            B->adds[B->nadds++] = (struct Add){.f = f, .d = (u32)d, .data = 0, .pi = pidx[f]};
            pidx[f] = -1, added[f] = 1;
            continue;
        }
        if (pidx[f] < 0) { fprintf(stderr, "[mods] %s: %s is not in data.arc\n", files[f].mod, files[f].dest); B->skipped++; continue; }
        if (pstart[pidx[f] + 1] == pstart[pidx[f]]) {
            fprintf(stderr, "[mods] %s: %s: no directory loads it (not handled yet)\n", files[f].mod, files[f].dest);
            pidx[f] = -1, B->skipped++;
            continue;
        }
        if (!files[f].bank_id && identical(B, f, (u32)pidx[f])) { pidx[f] = -1, same[f] = 1, B->identical++; continue; }
        size_t dl = strlen(files[f].dest);
        int missing = dl > 4 && !strcmp(files[f].dest + dl - 4, ".prc") ? prc_missing_keys(B, f, (u32)pidx[f]) : 0;
        if (missing) {
            fprintf(stderr, "[mods] %s: %s was made for another version of the game (%d of its names missing); the game's stays\n",
                    files[f].mod, files[f].dest, missing);
            pidx[f] = -1, B->skipped++;
        }
        if (dl > 9 && !strcmp(files[f].dest + dl - 9, ".nus3bank") && pidx[f] >= 0) bank_patch(a, B, f, (u32)pidx[f]);
    }
    /* A fighter's crowd cheer (sound/bank/fighter_voice/vc_<f>_cheer_*): "Rabbit Hole" Palutena's left
     * the match loading forever while its voice played (mod-support 1.4i); the game's stays */
    for (int f = 0; f < nfiles; f++)
        if (pidx[f] >= 0 && !strncmp(files[f].dest, "sound/bank/fighter_voice/vc_", 28) && strstr(files[f].dest, "_cheer")) {
            fprintf(stderr, "[mods] %s: %s: a crowd cheer, not loaded yet (the game's stays)\n", files[f].mod, files[f].dest);
            pidx[f] = -1, B->skipped++;
        }
    /* A sound is two files: .nus3audio (the samples) and .nus3bank (where each sound is in them). A
     * mod's pair goes in together or not at all: the mod's samples with the game's bank (its bank had
     * no FileData of its own to take) left the match loading forever ("Rabbit Hole" Palutena). */
    for (int f = 0; f < nfiles; f++) {
        const char *d = files[f].dest;
        size_t l = strlen(d);
        if (l < 10 || strcmp(d + l - 10, ".nus3audio")) continue;
        int g = -1;
        for (int k = 0; k < nfiles && g < 0; k++)
            if (strlen(files[k].dest) == l - 1 && !strncmp(files[k].dest, d, l - 10) && !strcmp(files[k].dest + l - 10, ".nus3bank") &&
                !strcmp(files[k].mod, files[f].mod))
                g = k;
        if (g < 0) continue;
        int ok_f = same[f] || added[f] || placeable(B, pstart, pinfo, pidx[f], 1), ok_g = same[g] || added[g] || placeable(B, pstart, pinfo, pidx[g], 1);
        if (ok_f && ok_g) continue;
        if (pidx[f] >= 0 || pidx[g] >= 0)
            fprintf(stderr, "[mods] %s: %s and its .nus3bank go together and %s cannot be loaded; neither is\n", files[f].mod, d,
                    ok_f ? "the bank" : "the samples");
        if (pidx[f] >= 0) pidx[f] = -1, B->skipped++;
        if (pidx[g] >= 0) pidx[g] = -1, B->skipped++;
    }
    /* Auto-add real unlisted .nutexb files in fighter/<f>/model/<part>/cXX/ when a real SSBH
     * model.numatb in the same directory references them (handles missing or typo'd config.json). */
    if (B->new_on && B->repair_on) {
        for (int f = 0; f < nfiles; f++) {
            const char *d = files[f].dest, *slash = strrchr(d, '/');
            size_t l = strlen(d);
            if (pidx[f] >= 0 || same[f] || added[f] || !slash || l < 7 || strcmp(d + l - 7, ".nutexb")) continue;
            if (strncmp(d, "fighter/", 8) || files[f].size < 0x70) continue;
            const char *mpos = strstr(d + 8, "/model/");
            if (!mpos || mpos == d + 8) continue;
            const char *cpos = strstr(mpos + 7, "/c");
            if (!cpos || cpos + 4 != slash || cpos[2] < '0' || cpos[2] > '9' || cpos[3] < '0' || cpos[3] > '9') continue;
            u8 tail[8];
            if (!B->io->mod(B->io->ctx, f, files[f].size - 8, tail, 8) || memcmp(tail, " XET", 4)) continue;
            size_t dl = (size_t)(slash - d) + 1, nl = l - dl - 7;
            int named = 0;
            for (int k = 0; k < nfiles && !named; k++) {
                const char *e = files[k].dest;
                size_t el = strlen(e);
                if (strncmp(e, d, dl) || strchr(e + dl, '/') || el < 7 || strcmp(e + el - 7, ".numatb") || strcmp(files[k].mod, files[f].mod))
                    continue;
                u64 mn = 0;
                u8 *mat = read_mod_bytes(B, a, k, &mn);
                if (mat) named = matl_names_tex(mat, mn, slash + 1, nl);
                free(mat);
            }
            if (!named) continue;
            char adir[128];
            snprintf(adir, sizeof adir, "fighter/%.*s/c%c%c", (int)(mpos - (d + 8)), d + 8, cpos[2], cpos[3]);
            long long di = dir_index(T, adir);
            if (di < 0) continue;
            struct Add *q = realloc(B->adds, sizeof *q * (B->nadds + 1));
            if (!q) { free(order); free(pidx); free(same); free(added); free(pstart); free(pinfo); return 0; }
            B->adds = q;
            B->adds[B->nadds++] = (struct Add){.f = f, .d = (u32)di, .data = 0, .pi = path_index(T, d)};
            added[f] = 1;
            if (B->skipped) B->skipped--;
            fprintf(stderr, "[mods] %s: %s: new texture referenced by material, auto-added to %s\n", files[f].mod, d, adir);
        }
    }
    /* A model folder whose material names a texture the mod brings as a new file (not in data.arc) that
     * config.json does not add (new-dir-files, mod-support 1.4c): the game waits for that texture
     * forever ("Splatsune Inku" Inkling c06 before 1.4c). That folder keeps the game's model; the rest
     * of the mod loads. Only when a .numatb of the mod in the same folder names it. */
    for (int f = 0; f < nfiles; f++) {
        const char *d = files[f].dest, *slash = strrchr(d, '/');
        size_t l = strlen(d);
        if (path_index(T, d) >= 0 || added[f] || strncmp(d, "fighter/", 8) || !strstr(d, "/model/") || !slash || l < 7 || strcmp(d + l - 7, ".nutexb"))
            continue;
        size_t dl = (size_t)(slash - d) + 1, nl = l - dl - 7;
        int named = 0;
        for (int k = 0; k < nfiles && !named; k++) {
            const char *e = files[k].dest;
            size_t el = strlen(e);
            if (strncmp(e, d, dl) || strchr(e + dl, '/') || el < 7 || strcmp(e + el - 7, ".numatb") || strcmp(files[k].mod, files[f].mod) ||
                files[k].size > (64u << 20))
                continue;
            u8 *mat = malloc(files[k].size + 1);
            if (mat && B->io->mod(B->io->ctx, k, 0, mat, files[k].size))
                for (u64 i = 0; i + nl < files[k].size && !named; i++)
                    named = !memcmp(mat + i, slash + 1, nl) && mat[i + nl] == 0 && (i == 0 || mat[i - 1] < 0x20 || mat[i - 1] >= 0x7F);
            free(mat);
        }
        if (!named) continue;
        int dropped = 0;
        for (int k = 0; k < nfiles; k++)
            if (!strncmp(files[k].dest, d, dl) && !strchr(files[k].dest + dl, '/') && !strcmp(files[k].mod, files[f].mod) && pidx[k] >= 0)
                pidx[k] = -1, B->skipped++, dropped++;
        if (dropped)
            fprintf(stderr, "[mods] %s: %.*s: its material needs %s, a new file config.json does not add; the game's model is kept "
                            "there (%d files not loaded)\n", files[f].mod, (int)(dl - 1), d, slash + 1, dropped);
    }

    CloneOp *clones = NULL;
    u32 nclones = 0;
    SynthReplace *synths = NULL;
    u32 nsynths = 0;

    /* Auto-hide 0-mesh empty model.numshb parts: drop the empty model files so vanilla geometry loads
     * valid GPU buffers, and scale bone 0 of that part's model.nusktb to 0.0001 so it stays hidden. */
    for (int f = 0; f < nfiles && B->hide_on; f++) {
        const char *d = files[f].dest;
        size_t l = strlen(d);
        if ((pidx[f] < 0 && !added[f]) || l < 13 || strcmp(d + l - 13, "/model.numshb")) continue;
        u64 sn = 0;
        u8 *shb = read_mod_bytes(B, a, f, &sn);
        int empty = shb && numshb_is_empty(shb, sn);
        free(shb);
        if (!empty) continue;
        size_t dl = l - 12;   /* includes trailing '/' */
        static const char *const DROP[5] = {"model.numshb", "model.numshexb", "model.numdlb", "model.numatb", "model.nuhlpb"};
        for (int k = 0; k < nfiles; k++) {
            const char *e = files[k].dest;
            if (strncmp(e, d, dl) || strchr(e + dl, '/') || strcmp(files[k].mod, files[f].mod)) continue;
            for (int r = 0; r < 5; r++)
                if (!strcmp(e + dl, DROP[r]) && pidx[k] >= 0) pidx[k] = -1, B->skipped++;
        }
        char skt_path[2048];
        snprintf(skt_path, sizeof skt_path, "%.*smodel.nusktb", (int)dl, d);
        int sg = -1;
        for (int k = 0; k < nfiles && sg < 0; k++)
            if ((pidx[k] >= 0 || same[k] || added[k]) && !strcmp(files[k].dest, skt_path)) sg = k;
        if (sg >= 0) {
            u64 kn = 0;
            u8 *skt = read_mod_bytes(B, a, sg, &kn);
            u8 *patched = skt ? nusktb_hide_root(skt, kn) : NULL;
            free(skt);
            if (patched) {
                free(a->over[sg]);
                a->over[sg] = patched, a->over_size[sg] = kn;
                if (same[sg]) { same[sg] = 0; pidx[sg] = path_index(T, skt_path); if (B->identical) B->identical--; }
            }
        } else {
            long long spi = path_index(T, skt_path);
            if (spi >= 0 && pstart[spi + 1] > pstart[spi]) {
                u64 kn = 0;
                u8 *skt = read_pi_bytes(B, (u32)spi, &kn);
                u8 *patched = skt ? nusktb_hide_root(skt, kn) : NULL;
                free(skt);
                if (patched) {
                    u64 mo = 0, fs = 0;
                    if (!mem_put_frame(B, patched, kn, &mo, &fs)) { free(patched); goto fail; }
                    SynthReplace sr = {(u32)spi, mo, fs, kn, f, "model.nusktb"};
                    if (!push(&synths, &nsynths, &sr, sizeof sr)) { free(patched); goto fail; }
                    free(patched);
                }
            }
        }
        fprintf(stderr, "[mods] %s: %.*s: 0-mesh model kept as game's geometry and hidden via skeleton root scale\n",
                files[f].mod, (int)(dl - 1), d);
    }

    /* Auto-generate or repair missing / mismatched model.numshexb from each loaded model.numshb. */
    for (int f = 0; f < nfiles && B->repair_on; f++) {
        const char *d = files[f].dest;
        size_t l = strlen(d);
        if ((pidx[f] < 0 && !added[f]) || l < 13 || strcmp(d + l - 13, "/model.numshb")) continue;
        u64 sn = 0;
        u8 *shb = read_mod_bytes(B, a, f, &sn);
        if (!shb || !is_ssbh_mesh(shb, sn)) { free(shb); continue; }
        size_t dl = l - 12;
        char hx_path[2048];
        snprintf(hx_path, sizeof hx_path, "%.*smodel.numshexb", (int)dl, d);
        int hg = -1;
        for (int k = 0; k < nfiles && hg < 0; k++)
            if ((pidx[k] >= 0 || same[k] || added[k]) && !strcmp(files[k].dest, hx_path)) hg = k;
        if (hg >= 0) {
            u64 en = 0;
            u8 *ex = read_mod_bytes(B, a, hg, &en);
            u32 at = 0;
            int why = numshexb_check(ex, en, shb, sn, &at);
            if (why != NX_OK) {
                u64 gn = 0;
                u8 *gen = numshexb_build(shb, sn, ex, en, &gn);
                if (gen) {
                    free(a->over[hg]);
                    a->over[hg] = gen, a->over_size[hg] = gn;
                    if (same[hg]) { same[hg] = 0; pidx[hg] = path_index(T, hx_path); if (B->identical) B->identical--; }
                    unsigned long long nm = (unsigned long long)rd64(shb + 0x90);
                    if (why == NX_COUNT)
                        fprintf(stderr, "[mods] %s: %s: repaired .numshexb (%llu meshes; count %u vs %llu)\n", files[f].mod, hx_path, nm, at, nm);
                    else if (why == NX_NAME)
                        fprintf(stderr, "[mods] %s: %s: repaired .numshexb (%llu meshes; name at %u)\n", files[f].mod, hx_path, nm, at);
                    else
                        fprintf(stderr, "[mods] %s: %s: repaired .numshexb (%llu meshes; %s)\n", files[f].mod, hx_path, nm, NX_WHY[why]);
                }
            }
            free(ex);
        } else {
            long long hpi = path_index(T, hx_path);
            if (hpi >= 0 && pstart[hpi + 1] > pstart[hpi]) {
                u64 en = 0;
                u8 *vex = read_pi_bytes(B, (u32)hpi, &en);
                u32 at = 0;
                int why = numshexb_check(vex, en, shb, sn, &at);
                if (why != NX_OK) {
                    u64 gn = 0;
                    u8 *gen = numshexb_build(shb, sn, vex, en, &gn);
                    if (gen) {
                        u64 mo = 0, fs = 0;
                        if (!mem_put_frame(B, gen, gn, &mo, &fs)) { free(gen); free(vex); free(shb); goto fail; }
                        SynthReplace sr = {(u32)hpi, mo, fs, gn, f, "model.numshexb"};
                        if (!push(&synths, &nsynths, &sr, sizeof sr)) { free(gen); free(vex); free(shb); goto fail; }
                        fprintf(stderr, "[mods] %s: %s: generated missing .numshexb (%llu meshes; missing, the game's: %s)\n",
                                files[f].mod, hx_path, (unsigned long long)rd64(shb + 0x90), NX_WHY[why]);
                        free(gen);
                    }
                }
                free(vex);
            }
        }
        free(shb);
    }

    if (!collect_body_clones(B, nfiles, pidx, same, added, pstart, pinfo, &clones, &nclones)) goto fail;

    /* Missing-texture fallback in model.numatb & invalid/empty material fallback in model.numdlb. */
    for (int f = 0; f < nfiles && B->repair_on; f++) {
        const char *d = files[f].dest;
        size_t l = strlen(d);
        if ((pidx[f] < 0 && !added[f]) || l < 13 || strcmp(d + l - 13, "/model.numatb")) continue;
        u64 mn = 0;
        u8 *mat = read_mod_bytes(B, a, f, &mn);
        if (!mat) continue;
        u64 pn = 0;
        int nf = 0;
        u8 *patched = matl_patch_missing_tex(B, files, nfiles, pidx, same, added, clones, nclones, d, l - 12, mat, mn, &pn, &nf);
        free(mat);
        if (patched) {
            free(a->over[f]);
            a->over[f] = patched, a->over_size[f] = pn;
            fprintf(stderr, "[mods] %s: %s: replaced %d missing texture reference(s) with game defaults\n", files[f].mod, d, nf);
        }
    }
    for (int f = 0; f < nfiles && B->matfix_on; f++) {
        const char *d = files[f].dest;
        size_t l = strlen(d);
        if ((pidx[f] < 0 && !added[f]) || l < 13 || strcmp(d + l - 13, "/model.numdlb")) continue;
        u64 dn = 0;
        u8 *dlb = read_mod_bytes(B, a, f, &dn);
        if (!dlb) continue;
        size_t dl = l - 12;
        char mat_path[2048];
        snprintf(mat_path, sizeof mat_path, "%.*smodel.numatb", (int)dl, d);
        int mg = -1;
        for (int k = 0; k < nfiles && mg < 0; k++)
            if ((pidx[k] >= 0 || same[k] || added[k]) && !strcmp(files[k].dest, mat_path)) mg = k;
        u64 mn = 0;
        u8 *mat = NULL;
        if (mg >= 0) mat = read_mod_bytes(B, a, mg, &mn);
        else {
            long long mpi = path_index(T, mat_path);
            if (mpi >= 0) mat = read_pi_bytes(B, (u32)mpi, &mn);
        }
        if (mat) {
            u64 pn = 0;
            int nf = 0;
            u8 *patched = numdlb_patch_bad_mats(dlb, dn, mat, mn, &pn, &nf);
            if (patched) {
                free(a->over[f]);
                a->over[f] = patched, a->over_size[f] = pn;
                fprintf(stderr, "[mods] %s: %s: fixed %d invalid material reference(s)\n", files[f].mod, d, nf);
            }
            free(mat);
        }
        free(dlb);
    }

    for (int n = 0; n < nfiles; n++) {
        int f = order[n];
        if (pidx[f] < 0) continue;
        u32 pi = (u32)pidx[f];
        char fighter[64], home[96];
        int color;
        B->home = parse_fighter_color(files[f].dest, fighter, sizeof fighter, &color)
                  && snprintf(home, sizeof home, "fighter/%s/c%02d", fighter, color) < (int)sizeof home ? hash40(home) & LOW40 : 0;
        for (u32 x = pstart[pi]; x < pstart[pi + 1]; x++) {
            u32 info = pinfo[x];
            for (u32 c = B->cstart[info]; c < B->cstart[info + 1]; c++) {
                u32 d = B->child[c].d, k = B->child[c].k, folder, own;
                u8 *i2d;
                if (!place(B, info, d, k, &folder, &own, &i2d)) continue;
                u32 f2 = rd32(i2d), dd = rd32(i2d + 4), fl = rd32(i2d + 8);
                if (fl >> 24 == 1 && f2 < T->folder_offsets.count && dd < T->datas.count) {
                    folder = f2, own = dd;   /* (its own file, where it is: Wii Fit c01 keeps 407 not at start + k, its voice too) */
                    if (B->sounds_on) {      /* (a regional own file - voice, motion, UI: each language's in its folder, region 0 an
                                              * empty placeholder; the mod's, one for all, is not regional, as in unshare_to) */
                        u8 *ifl = E(T, infos, info) + 12;
                        wr32(ifl, rd32(ifl) & ~0x8000u);
                    }
                }
                if (f2 != folder || dd != own) {
                    if (fl >> 24 != 0 && fl >> 24 != 3) {
                        fprintf(stderr, "[mods] %s: %s: child %u of directory %u loads (%u, %u) with load type %u; skipped\n",
                                files[f].mod, files[f].dest, k, d, f2, dd, fl >> 24);
                        continue;
                    }
                    if (!take_slot(B, own)) {
                        if (B->fresh_on && (B->sounds_on || !is_sound(files[f].dest))) {   /* a new FileData of its own, where its slot would be */
                            u32 nd = fresh_data(B);
                            if (nd == ~0u || !unshare_to(B, info, d, k, pi, nd)) goto fail;
                            if (!job_put_at(B, folder, nd, SEG_MOD, (u64)f, file_frame_size(fsize(a, f)), fsize(a, f), 3, 1, own)) goto fail;
                            continue;
                        }
                        fprintf(stderr, "[mods] %s: %s: child %u of directory %u has no free FileData to take; skipped\n",
                                files[f].mod, files[f].dest, k, d);
                        continue;
                    }
                    if (!unshare(B, info, d, k, pi)) goto fail;
                }
                if (B->home && (rd64(E(T, dirs, d)) & LOW40) == B->home) {   /* (its own directory's, kept where it is: the path names it, as unshare_to) */
                    if (!B->at_home && !(B->at_home = calloc(T->paths.count ? T->paths.count : 1, 1))) goto fail;
                    B->at_home[pi] = 1;
                    u8 *path = E(T, paths, pi);
                    wr64(path, (rd64(path) & LOW40) | (u64)rd32(E(T, infos, info) + 4) << 40);
                }
                if (!job_put(B, folder, own, SEG_MOD, (u64)f, file_frame_size(fsize(a, f)), fsize(a, f), 3, 1)) goto fail;
            }
        }
    }

    B->home = 0;   /* (the others: as before) */

    if (nclones) {
        int ok = apply_body_clones(B, clones, nclones, pstart, pinfo);
        free(clones);
        clones = NULL;
        if (!ok) goto fail;
    }
    if (nsynths) {
        int ok = apply_synth_replaces(B, synths, nsynths, pstart, pinfo);
        free(synths);
        synths = NULL;
        if (!ok) goto fail;
    }

    /* the colors that read a replaced FileData directly (load type 0) keep the original */
    u64 *modded = malloc(sizeof *modded * (B->njobs ? B->njobs : 1));
    u32 nmodded = 0;
    if (!modded) goto fail;
    for (u32 i = 0; i < B->njobs; i++) modded[nmodded++] = (u64)B->jobs[i].folder << 32 | B->jobs[i].own;
    qsort(modded, nmodded, sizeof *modded, cmp_u64);
    u32 ni2d = T->i2d.count;
    u32 *istart = calloc((u64)ni2d + 2, sizeof *istart), *iinfo = malloc(((u64)ninfo + 1) * sizeof *iinfo);
    if (!istart || !iinfo) { free(modded); free(istart); free(iinfo); goto fail; }
    for (u32 i = 0; i < ninfo; i++) {
        u32 x = rd32(E(T, infos, i) + 8);
        if (B->cstart[i + 1] > B->cstart[i] && x < ni2d) istart[x + 1]++;
    }
    for (u32 i = 0; i < ni2d; i++) istart[i + 1] += istart[i];
    {
        u32 *ifill = malloc(((u64)ni2d + 1) * sizeof *ifill);
        if (!ifill) { free(modded); free(istart); free(iinfo); goto fail; }
        memcpy(ifill, istart, (u64)ni2d * sizeof *ifill);
        for (u32 i = 0; i < ninfo; i++) {
            u32 x = rd32(E(T, infos, i) + 8);
            if (B->cstart[i + 1] > B->cstart[i] && x < ni2d) iinfo[ifill[x]++] = i;
        }
        free(ifill);
    }
    for (u32 i = 0; i < ni2d; i++) {
        u32 f2 = rd32(E(T, i2d, i)), dd = rd32(E(T, i2d, i) + 4), fl = rd32(E(T, i2d, i) + 8);
        if (fl >> 24 != 0 || !in_sorted(modded, nmodded, (u64)f2 << 32 | dd)) continue;
        for (u32 x = istart[i]; x < istart[i + 1]; x++) {
            u32 info = iinfo[x], dpi = rd32(E(T, infos, info));
            for (u32 c = B->cstart[info]; c < B->cstart[info + 1]; c++) {
                u32 d = B->child[c].d, k = B->child[c].k, folder, own;
                u8 *i2d;
                if (!place(B, info, d, k, &folder, &own, &i2d) || in_sorted(modded, nmodded, (u64)folder << 32 | own)) continue;
                Where w;
                if (!data_where(T, B->file_section, i, &w)) continue;   /* (the source's bytes, before this child changes) */
                if (!w.stored && !w.size && (rd32(E(T, infos, info) + 12) & 0x8000)) {
                    /* A regional shared file's region 0 is an empty placeholder; its original bytes live in
                     * the source FileInfo's regional entries (r = 1..regions-1; region 2 is us_en). */
                    u32 sii = fl & 0xFFFFFFu;
                    int found = 0;
                    if (sii < T->info_indices.count) {
                        u32 sinfo = rd32(E(T, info_indices, sii) + 4);
                        if (sinfo < T->infos.count) {
                            u32 sx = rd32(E(T, infos, sinfo) + 8);
                            if (T->regions > 2 && data_where(T, B->file_section, sx + 2, &w) && (w.stored || w.size))
                                found = 1;
                            for (u32 r = 1; r < T->regions && !found; r++)
                                found = data_where(T, B->file_section, sx + r, &w) && (w.stored || w.size);
                        }
                    }
                    if (!found) continue;
                }
                if (!w.stored && !w.size && (w.flags & 3)) continue;   /* (never emit an empty compressed FileData) */
                int fresh = !take_slot(B, own);
                int sound = 0;   /* (the replaced file a sound: no new FileData) */
                for (u32 jj = 0; jj < B->njobs && !sound; jj++)
                    if (B->jobs[jj].folder == f2 && B->jobs[jj].own == dd && B->jobs[jj].kind == SEG_MOD) sound = is_sound(files[B->jobs[jj].src].dest);
                if (fresh && (!B->fresh_on || (sound && !B->sounds_on))) {
                    fprintf(stderr, "[mods] directory %u child %u: reads a replaced file and has no free FileData; it gets the mod's\n", d, k);
                    continue;
                }
                u32 target = ~0u, slot = own;
                if (fresh && ((target = fresh_data(B)) == ~0u)) { free(modded); free(istart); free(iinfo); goto fail; }
                if (!unshare_to(B, info, d, k, dpi, target)) { free(modded); free(istart); free(iinfo); goto fail; }
                spread_regions(B, info);
                if (target != ~0u) own = target;
                int ok;
                if (w.flags & 3) {   /* compressed already: served from data.arc as it is */
                    ok = job_put_at(B, folder, own, SEG_ARC, w.off, w.stored, w.size, w.flags & 3, 0, slot);
                } else {             /* stored: as a frame (the game takes no uncompressed FileData) */
                    u8 *orig = read_original(B->io, &w);
                    u64 fs = file_frame_size(w.size), cap = B->nmem;
                    ok = orig && grow((void **)&B->mem, B->nmem + fs, &cap, 1);
                    if (ok) {
                        static const u8 head6[6] = {0x28, 0xB5, 0x2F, 0xFD, 0x00, 0x58};
                        memcpy(B->mem + B->nmem, head6, 6);
                        put_blocks(B->mem + B->nmem + 6, orig, w.size);
                        ok = job_put_at(B, folder, own, SEG_MEM, B->nmem, fs, w.size, 3, 0, slot);
                        B->nmem += fs;
                    }
                    free(orig);
                }
                if (!ok) { free(modded); free(istart); free(iinfo); goto fail; }
                B->reshared++;
            }
        }
    }
    /* Spread replaced regional entries after reshare so reshare still saw the source's original regional i2d. */
    for (u32 i = 0; i < ninfo; i++) {
        if (!(rd32(E(T, infos, i) + 12) & 0x8000)) continue;
        u32 x = rd32(E(T, infos, i) + 8);
        if (x >= ni2d) continue;
        u32 f2 = rd32(E(T, i2d, x)), dd = rd32(E(T, i2d, x) + 4), fl = rd32(E(T, i2d, x) + 8);
        if (fl >> 24 == 1 && in_sorted(modded, nmodded, (u64)f2 << 32 | dd)) spread_regions(B, i);
    }
    free(modded);
    free(istart);
    free(iinfo);
    free(order), order = NULL;
    free(pidx), pidx = NULL;
    free(same), same = NULL;
    free(added), added = NULL;
    free(pstart), pstart = NULL;
    free(pinfo), pinfo = NULL;
    if (B->nadds && !plan_adds(B)) goto fail;
    if (!B->njobs) return 0;

    /* every folder a FileData is filled in: rebuilt past data.arc's end */
    qsort(B->jobs, B->njobs, sizeof *B->jobs, cmp_job);
    u64 base = align(arc_size, 0x1000);
    u32 nextra = B->nmoved > B->nfresh ? B->nmoved : B->nfresh;   /* (FileInfo and FileData: one count sizes both) */
    u64 new_size = T->len + 8ull * B->nnew_ii + 40ull * B->nnew_paths + (16ull + 16) * nextra + 12ull * B->nnew_i2d;
    u64 at = base + align(16 + table_frame_size(new_size), 0x1000);
    u64 *users = NULL, nusers = 0, capusers = 0;   /* (folder << 32 | FileData) read through a rebuilt folder */
    {
        u8 *rebuilt = calloc((u64)T->folder_offsets.count + 1, 1);
        if (!rebuilt) goto fail;
        for (u32 j = 0; j < B->njobs; j++) rebuilt[B->jobs[j].folder] = 1;
        for (u32 i = 0; i < ni2d; i++) {
            u32 f2 = rd32(E(T, i2d, i)), dd = rd32(E(T, i2d, i) + 4);
            if (f2 < T->folder_offsets.count && rebuilt[f2] && dd < T->datas.count + B->nfresh) {
                if (!grow((void **)&users, nusers + 1, &capusers, sizeof *users)) { free(rebuilt); goto fail; }
                users[nusers++] = (u64)f2 << 32 | dd;
            }
        }
        free(rebuilt);
        qsort(users, nusers, sizeof *users, cmp_u64);
    }
    u32 *folder_dir = malloc(sizeof *folder_dir * ((u64)T->folder_offsets.count + 1));   /* (the directory loading each folder) */
    if (!folder_dir) { free(users); goto fail; }
    memset(folder_dir, 0xFF, sizeof *folder_dir * ((u64)T->folder_offsets.count + 1));
    for (u32 d = 0; d < T->dirs.count; d++) {
        u32 f = (u32)(rd64(E(T, dirs, d)) >> 40);
        if (f < T->folder_offsets.count && folder_dir[f] == ~0u) folder_dir[f] = d;
    }
    ModArcSeg *seg = NULL;
    u64 nseg = 1, capseg = 0;   /* (the table's goes first) */
    if (!grow((void **)&seg, 1, &capseg, sizeof *seg)) { free(users); free(folder_dir); goto fail; }
    u32 nfolders = 0;
    for (u32 j0 = 0, j1; j0 < B->njobs; j0 = j1) {
        u32 folder = B->jobs[j0].folder;
        for (j1 = j0; j1 < B->njobs && B->jobs[j1].folder == folder; j1++) {}
        u8 *fo = E(T, folder_offsets, folder);
        u64 f_off = rd64(fo), src = B->file_section + f_off;
        u32 decomp = rd32(fo + 8), size = rd32(fo + 12);
        /* the FileData this folder owns: those an info-to-data reads through it, and the ones filled */
        u64 lo = 0, hi = nusers;
        while (lo < hi) { u64 mid = (lo + hi) / 2; if (users[mid] >> 32 < folder) lo = mid + 1; else hi = mid; }
        u64 cap = 0, nmine = 0;
        u32 *mine = NULL;
        for (u64 u = lo; u < nusers && users[u] >> 32 == folder; u++)
            if (!nmine || mine[nmine - 1] != (u32)users[u]) {
                if (!grow((void **)&mine, nmine + 1, &cap, sizeof *mine)) goto fail_layout;
                mine[nmine++] = (u32)users[u];
            }
        for (u32 j = j0; j < j1; j++) {
            if (!grow((void **)&mine, nmine + 1, &cap, sizeof *mine)) goto fail_layout;
            mine[nmine++] = B->jobs[j].own;
        }
        {
            /* sorted, once each */
            u64 *tmp = malloc(sizeof *tmp * (nmine ? nmine : 1));
            if (!tmp) { free(mine); goto fail_layout; }
            for (u64 i = 0; i < nmine; i++) tmp[i] = mine[i];
            qsort(tmp, nmine, sizeof *tmp, cmp_u64);
            u64 w = 0;
            for (u64 i = 0; i < nmine; i++) if (!w || tmp[w - 1] != tmp[i]) tmp[w++] = tmp[i];
            for (u64 i = 0; i < w; i++) mine[i] = (u32)tmp[i];
            nmine = w;
            free(tmp);
        }
        /* their old places: offset -> the longest stored length there (FileData sharing an offset are one file) */
        u64 *real = malloc(sizeof *real * 2 * (nmine ? nmine : 1)), nreal = 0;
        u64 *newat = malloc(sizeof *newat * (nmine ? nmine : 1));
        u64 *place_of = malloc(sizeof *place_of * (j1 - j0 ? j1 - j0 : 1));
        if (!real || !newat || !place_of) { free(real); free(newat); free(place_of); free(mine); goto fail_layout; }
        for (u64 i = 0; i < nmine; i++) {
            const u8 *e = DATA(B, mine[i]);
            if (rd32(e + 4)) real[nreal * 2] = (u64)rd32(e) * 4, real[nreal * 2 + 1] = rd32(e + 4), nreal++;
        }
        qsort(real, nreal, 16, cmp_u64);   /* (by offset: the first of each pair) */
        {
            u64 w = 0;
            for (u64 i = 0; i < nreal; i++) {
                if (w && real[(w - 1) * 2] == real[i * 2]) {
                    if (real[i * 2 + 1] > real[(w - 1) * 2 + 1]) real[(w - 1) * 2 + 1] = real[i * 2 + 1];
                } else real[w * 2] = real[i * 2], real[w * 2 + 1] = real[i * 2 + 1], w++;
            }
            nreal = w;
        }
        /* The order the game reads them in: its loader walks the folder's directory child by child
         * (FileInfo start + k, then each one's info-to-data), reading the folder forward in chunks, so each
         * file must come after the ones the children before it read (in data.arc, offsets increase with
         * the FileData index in every directory, which is also the children's order but for 9). A file
         * behind what it read already makes it copy a size that wrapped around (Wii Fit's crash with the
         * new files laid out before the last file; Inkling's and Min Min's hang), and one past the
         * children's last is never read (Splatsune Inku's copy_inkling_gun, 3.11). So: the directory's
         * children in order, the new ones (plan_adds) after them, then what other directories read here. */
        u32 *visit = malloc(sizeof *visit * (nmine ? nmine : 1));
        u8 *seen = calloc(nmine + 1, 1), *rdone = calloc(nreal + 1, 1), *jdone = calloc((u64)(j1 - j0) + 1, 1);
        u64 nvisit = 0;
        if (!visit || !seen || !rdone || !jdone) { free(visit); free(seen); free(rdone); free(jdone); free(real); free(newat); free(place_of); free(mine); goto fail_layout; }
#define VISIT(idx) do { \
            u64 l_ = 0, h_ = nmine, k_ = (idx); \
            while (l_ < h_) { u64 m_ = (l_ + h_) / 2; if (mine[m_] < k_) l_ = m_ + 1; else h_ = m_; } \
            if (l_ < nmine && mine[l_] == k_ && !seen[l_]) seen[l_] = 1, visit[nvisit++] = (u32)k_; \
        } while (0)
        u32 dir = folder_dir[folder];
        if (dir != ~0u) {
            u32 cs = rd32(E(T, dirs, dir) + 0x20), cn = rd32(E(T, dirs, dir) + 0x24);
            for (u32 k = 0; k < cn && (u64)cs + k < T->infos.count; k++) {
                const u8 *info = E(T, infos, cs + k);
                u32 x = rd32(info + 8), nr = rd32(info + 12) & 0x8000 ? T->regions : 1;
                for (u32 r = 0; r < nr && (u64)x + r < T->i2d.count; r++)
                    if (rd32(E(T, i2d, x + r)) == folder) VISIT(rd32(E(T, i2d, x + r) + 4));
            }
            for (u32 x = 0; x < B->nadds; x++)
                if (B->adds[x].d == dir && B->adds[x].data) VISIT(B->adds[x].data);
        }
        for (u64 i = 0; i < nmine; i++) VISIT(mine[i]);
#undef VISIT
        u64 pos = 0;
#define PUT(j) do { \
            const Job *J_ = &B->jobs[(j)]; \
            if (!grow((void **)&seg, nseg + 1, &capseg, sizeof *seg)) goto fail_folder; \
            seg[nseg++] = (ModArcSeg){at + pos, J_->body, J_->src, J_->kind, 0}; \
            place_of[(j) - j0] = pos; \
            pos = align(pos + J_->body, 0x10); \
        } while (0)
        for (u64 v = 0; v < nvisit; v++) {
            u32 idx = visit[v];
            long long jj = -1;
            for (u32 x = j0; x < j1 && jj < 0; x++) if (B->jobs[x].own == idx) jj = x;
            u64 o = (u64)rd32(DATA(B, idx)) * 4;   /* (its old place: the FileData are written after) */
            int stored = rd32(DATA(B, idx) + 4) != 0;
            if (jj < 0 && !stored) continue;
            u64 l2 = 0, h2 = nreal;
            while (l2 < h2) { u64 m = (l2 + h2) / 2; if (real[m * 2] < o) l2 = m + 1; else h2 = m; }
            int has_r = stored && l2 < nreal && real[l2 * 2] == o;
            if (jj < 0 && has_r && !rdone[l2])   /* (a kept file whose bytes a filled FileData shared: the mod's now) */
                for (u32 x = j0; x < j1 && jj < 0; x++)
                    if (rd32(DATA(B, B->jobs[x].own) + 4) && (u64)rd32(DATA(B, B->jobs[x].own)) * 4 == o) jj = x;
            if (jj >= 0) {
                if (!jdone[jj - j0]) { PUT((u32)jj); jdone[jj - j0] = 1; }
                if (has_r && !rdone[l2] && rd32(DATA(B, B->jobs[jj].own) + 4) && (u64)rd32(DATA(B, B->jobs[jj].own)) * 4 == o)
                    newat[l2] = place_of[jj - j0], rdone[l2] = 1;
            } else if (has_r && !rdone[l2]) {
                newat[l2] = pos, rdone[l2] = 1;
                if (!grow((void **)&seg, nseg + 1, &capseg, sizeof *seg)) goto fail_folder;
                seg[nseg++] = (ModArcSeg){at + pos, real[l2 * 2 + 1], src + o, SEG_ARC, 0};
                pos = align(pos + real[l2 * 2 + 1], 0x10);
            }
        }
        for (u32 x = j0; x < j1; x++) if (!jdone[x - j0]) { PUT(x); jdone[x - j0] = 1; }   /* (none: each is a FileData of mine) */
#undef PUT
        /* the FileData: the filled ones at their new places, the others moved with their bytes */
        for (u64 i = 0; i < nmine; i++) {
            u8 *e = DATA(B, mine[i]);
            long long j = -1;
            for (u32 x = j0; x < j1; x++) if (B->jobs[x].own == mine[i]) j = x;
            if (j >= 0) {
                const Job *J = &B->jobs[j];
                decomp += (u32)J->real - rd32(e + 8);
                wr32(e, (u32)(place_of[j - j0] / 4)), wr32(e + 4, (u32)J->body), wr32(e + 8, (u32)J->real);
                wr32(e + 12, (rd32(e + 12) & ~3u) | J->comp);
            } else if (rd32(e + 4)) {
                u64 o = (u64)rd32(e) * 4, l2 = 0, h2 = nreal;
                while (l2 < h2) { u64 m = (l2 + h2) / 2; if (real[m * 2] < o) l2 = m + 1; else h2 = m; }
                wr32(e, (u32)(newat[l2] / 4));
            }
        }
        wr64(fo, at - B->file_section);
        wr32(fo + 8, decomp);
        wr32(fo + 12, (u32)pos);
        fprintf(stderr, "[mods] folder %u: %u files, %u bytes at %#llx rebuilt at %#llx, %llu bytes now\n", folder, j1 - j0,
                size, (unsigned long long)src, (unsigned long long)at, (unsigned long long)pos);
        at = align(at + pos, 0x1000);
        nfolders++;
        free(visit); free(seen); free(rdone); free(jdone); free(real); free(newat); free(place_of); free(mine);
        continue;
    fail_folder:
        free(visit); free(seen); free(rdone); free(jdone); free(real); free(newat); free(place_of); free(mine);
    fail_layout:
        free(users);
        free(seg);
        free(folder_dir);
        goto fail;
    }
    free(users);
    free(folder_dir);

    /* the new paths go into the hash lookup too: each in its bucket, in hash order */
    u64 h_n = T->hash_to_path.count;
    u64 *lookup = malloc(sizeof *lookup * (h_n + B->nnew_paths + 1));
    if (!lookup) { free(seg); goto fail; }
    for (u64 i = 0; i < h_n; i++) lookup[i] = rd64(E(T, hash_to_path, i));
    for (u32 n = 0; n < B->nnew_paths; n++) {
        u64 h = rd64(B->new_paths + (u64)n * 32) & LOW40, b = h % T->buckets;
        u8 *bk = T->t + T->bucket_table + b * 8;
        u32 start = rd32(bk), count = rd32(bk + 4), k = start;
        while (k < start + count && (lookup[k] & LOW40) < h) k++;
        memmove(lookup + k + 1, lookup + k, (h_n + n - k) * sizeof *lookup);
        lookup[k] = h | (u64)(T->paths.count + n) << 40;
        wr32(bk + 4, count + 1);
        for (u64 bb = b + 1; bb < T->buckets; bb++) {
            u8 *o = T->t + T->bucket_table + bb * 8;
            wr32(o, rd32(o) + 1);
        }
    }
    wr32(T->t + T->bucket_table - 8, (u32)(h_n + B->nnew_paths));   /* the lookup's count */
    u8 *sframe = NULL;
    u64 slen = 0;
    if (!patch_search_table(a, B, head, &sframe, &slen)) { free(lookup); free(seg); goto fail; }
    u64 h_o = T->hash_to_path.o, p_o = T->paths.o, p_end = p_o + 32ull * T->paths.count;
    u64 ii_end = T->info_indices.o + 8ull * T->info_indices.count;
    u64 tlen = 16 + table_frame_size(new_size);
    u8 *blob = malloc(tlen + B->nmem + slen), *nt = malloc(new_size);
    u64 fo_end = T->folder_offsets.o + 28ull * T->folder_offsets.count, inf_end = T->infos.o + 16ull * T->infos.count;
    u64 x_end = T->i2d.o + 12ull * T->i2d.count, d_end = T->datas.o + 16ull * T->datas.count;
    if (!blob || !nt || h_o + 8 * h_n != p_o || p_end != T->info_indices.o || !(ii_end <= fo_end && fo_end <= inf_end && inf_end <= x_end &&
                                                                              x_end <= d_end && d_end <= T->len)) {
        free(sframe); free(blob); free(nt); free(lookup); free(seg);
        if (blob && nt) fprintf(stderr, "[mods] data.arc's table is not laid out as expected\n");
        goto fail;
    }
    relocate(B);
    u64 w = 0;
#define CAT(p, n) (memcpy(nt + w, (p), (n)), w += (n))
    CAT(T->t, h_o);
    CAT(lookup, 8 * (h_n + B->nnew_paths));
    CAT(T->t + p_o, p_end - p_o);
    CAT(B->new_paths, 32ull * B->nnew_paths);
    CAT(T->t + p_end, ii_end - p_end);
    CAT(B->new_ii, 8ull * B->nnew_ii);
    CAT(T->t + ii_end, inf_end - ii_end);
    memset(nt + w, 0, 16ull * nextra);   /* (the moved and new FileInfo, then unused ones: the same count sizes both tables) */
    relocate_infos(B, nt + w), w += 16ull * nextra;
    CAT(T->t + inf_end, x_end - inf_end);
    CAT(B->new_i2d, 12ull * B->nnew_i2d);
    CAT(T->t + x_end, d_end - x_end);
    CAT(B->fresh_datas, 16ull * B->nfresh);
    memset(nt + w, 0, 16ull * (nextra - B->nfresh)), w += 16ull * (nextra - B->nfresh);
    CAT(T->t + d_end, T->len - d_end);
#undef CAT
    free(lookup);
    wr32(nt, (u32)new_size);
    wr32(nt + 4, rd32(nt + 4) + B->nnew_paths);   /* file_info_path_count */
    wr32(nt + 8, rd32(nt + 8) + B->nnew_ii);      /* file_info_index_count */
    wr32(nt + 68, rd32(nt + 68) + nextra);        /* the extra FileInfo and FileData, and its twin (the experiment of task 1) */
    wr32(nt + 76, rd32(nt + 76) + nextra);
    wr32(nt + 80, rd32(nt + 80) + B->nnew_i2d);   /* the extra info-to-data */
    u64 frame = table_frame_size(new_size);
    wr32(blob, 16), wr32(blob + 4, (u32)new_size), wr32(blob + 8, (u32)frame), wr32(blob + 12, (u32)(16 + frame));
    u8 *fh = blob + 16;
    fh[0] = 0x28, fh[1] = 0xB5, fh[2] = 0x2F, fh[3] = 0xFD, fh[4] = 0xE0;   /* single segment, 8-byte content size */
    wr64(fh + 5, new_size);
    put_blocks(fh + 13, nt, new_size);
    free(nt);
    if (B->nmem) memcpy(blob + tlen, B->mem, B->nmem);
    for (u64 i = 1; i < nseg; i++) if (seg[i].kind == SEG_MEM) seg[i].src += tlen;
    seg[0] = (ModArcSeg){base, tlen, 0, SEG_MEM, 0};
    u64 search_at = 0;
    if (sframe) {
        if (!grow((void **)&seg, nseg + 1, &capseg, sizeof *seg)) { free(sframe); free(blob); free(seg); goto fail; }
        memcpy(blob + tlen + B->nmem, sframe, slen);
        free(sframe);
        search_at = align(at, 0x1000);
        seg[nseg++] = (ModArcSeg){search_at, slen, tlen + B->nmem, SEG_MEM, 0};
        at = align(search_at + slen, 0x1000);
    }
    qsort(seg, nseg, sizeof *seg, cmp_seg);

    memcpy(a->header, head, 0x38);
    wr64(a->header + 0x20, base);   /* the file system table, now past data.arc's end */
    if (search_at) wr64(a->header + 0x28, search_at);   /* extended search table for one-slot effects */
    a->n = arc_size, a->total = at;
    a->seg = seg, a->nseg = (u32)nseg;
    a->blob = blob, a->blob_size = tlen + B->nmem + slen;
    if (B->nfresh > B->nadd_infos + B->ncopied)
        fprintf(stderr, "[mods] %u new FileData for children with no slot of their own \n", B->nfresh - B->nadd_infos - B->ncopied);
    if (B->nadd_infos) fprintf(stderr, "[mods] %u new files added to %u directories\n", B->nadd_infos, B->nrelocs);
    fprintf(stderr, "[mods] %d files: %u not used, %u equal to the original; %u FileData filled in %u folders, %u unshared "
                    "(%u other colors given the original), %u source paths kept; data.arc %llu bytes, %llu now\n",
            nfiles, B->skipped, B->identical, B->njobs, nfolders, B->unshared, B->reshared, B->nnew_paths,
            (unsigned long long)arc_size, (unsigned long long)at);
    return 1;
fail:
    free(synths);
    free(clones);
    free(order);
    free(pidx);
    free(same);
    free(added);
    free(pstart);
    free(pinfo);
    return 0;
}

/* The model repairs' switches: repair (all of them), hide (0-mesh parts) and mat (a .numdlb's invalid
 * materials), each on unless its variable is "0"; hide and mat only with repair. */
static void mod_arc_repairs(int *repair, int *hide, int *mat) {
    const char *r = getenv("SSBU_MODS_REPAIR"), *h = getenv("SSBU_MODS_REPAIR_HIDE"), *m = getenv("SSBU_MODS_REPAIR_MAT");
    *repair = !(r && !strcmp(r, "0"));
    *hide = *repair && !(h && !strcmp(h, "0"));
    *mat = *repair && !(m && !strcmp(m, "0"));
}

/* ---- the cache -------------------------------------------------------------------------------- */
/* "SSBUMODS", u32 version, u32 fingerprint length, the fingerprint, u64 n, u64 total, the 0x38-byte
 * header, u32 segment count, u32 0, u64 blob size, the segments, the blob */
static char *fingerprint(const u8 head[0x38], const u8 table_head[16], u64 arc_size, const ModArcFile *files, int n, u64 *len) {
    u64 cap = 320, w;
    for (int i = 0; i < n; i++) cap += strlen(files[i].dest) + strlen(files[i].src) + (files[i].dir ? strlen(files[i].dir) : 0) + 72;
    char *s = malloc(cap);
    if (!s) return NULL;
    const char *fresh = getenv("SSBU_MODS_FRESH");
    const char *voices = getenv("SSBU_MODS_VOICES"), *newf = getenv("SSBU_MODS_NEW");
    int repair, hide, mat;
    mod_arc_repairs(&repair, &hide, &mat);
    w = (u64)snprintf(s, cap, "fresh %d voices %d new %d repair %d hide %d mat %d data.arc %llu ", !(fresh && !strcmp(fresh, "0")),
                      !(voices && !strcmp(voices, "0")), !(newf && !strcmp(newf, "0")), repair, hide, mat, (unsigned long long)arc_size);
    for (int i = 0; i < 0x38; i++) w += (u64)snprintf(s + w, cap - w, "%02x", head[i]);
    for (int i = 0; i < 16; i++) w += (u64)snprintf(s + w, cap - w, "%02x", table_head[i]);
    s[w++] = '\n';
    for (int i = 0; i < n; i++) {
        w += (u64)snprintf(s + w, cap - w, "%s\t%s\t%llu\t%llu\t%s", files[i].dest, files[i].src,
                           (unsigned long long)files[i].size, (unsigned long long)files[i].mtime, files[i].dir ? files[i].dir : "");
        if (files[i].bank_id) w += (u64)snprintf(s + w, cap - w, "\tbank %u", files[i].bank_id);   /* (only then: the tables kept before stay good) */
        if (files[i].body_from) w += (u64)snprintf(s + w, cap - w, "\tbody %u", files[i].body_from);
        s[w++] = '\n';
    }
    *len = w;
    return s;
}

static int patches_alloc(ModArc *a) {
    a->over = calloc((size_t)(a->nfiles ? a->nfiles : 1), sizeof *a->over);
    a->over_size = calloc((size_t)(a->nfiles ? a->nfiles : 1), sizeof *a->over_size);
    return a->over && a->over_size;
}
static void patches_free(ModArc *a) {
    for (int i = 0; a->over && i < a->nfiles; i++) free(a->over[i]);
    free(a->over), free(a->over_size);
    a->over = NULL, a->over_size = NULL;
}

static int cache_load(ModArc *a, const char *file, const char *fp, u64 fplen) {
    FILE *f = fopen(file, "rb");
    if (!f) return 0;
    char magic[8];
    u32 v[2];
    int ok = fread(magic, 8, 1, f) == 1 && !memcmp(magic, CACHE_MAGIC, 8) && fread(v, 8, 1, f) == 1 && v[0] == CACHE_VERSION && v[1] == fplen;
    char *had = ok ? malloc(fplen + 1) : NULL;
    ok = ok && had && fread(had, 1, fplen, f) == fplen && !memcmp(had, fp, fplen);
    free(had);
    u64 nt[2], bs;
    u32 ns[2];
    ok = ok && fread(nt, 16, 1, f) == 1 && fread(a->header, 0x38, 1, f) == 1 && fread(ns, 8, 1, f) == 1 && fread(&bs, 8, 1, f) == 1;
    ModArcSeg *seg = ok ? malloc(sizeof *seg * (ns[0] ? ns[0] : 1)) : NULL;
    u8 *blob = ok ? malloc(bs ? bs : 1) : NULL;
    ok = ok && seg && blob && fread(seg, sizeof *seg, ns[0], f) == ns[0] && fread(blob, 1, bs, f) == bs;
    u32 np = 0;   /* (then the files served changed: u32 count, and u32 file, u32 0, u64 size, the bytes each) */
    ok = ok && patches_alloc(a) && fread(&np, 4, 1, f) == 1;
    for (u32 i = 0; ok && i < np; i++) {
        u32 fv[2];
        u64 w;
        ok = fread(fv, 8, 1, f) == 1 && fread(&w, 8, 1, f) == 1 && fv[0] < (u32)a->nfiles && w <= (64u << 20) && !a->over[fv[0]];
        if (ok) ok = (a->over[fv[0]] = malloc(w ? w : 1)) && fread(a->over[fv[0]], 1, w, f) == w;
        if (ok) a->over_size[fv[0]] = w;
    }
    fclose(f);
    for (u32 i = 0; ok && i < ns[0]; i++)
        ok = seg[i].at >= nt[0] && seg[i].at + seg[i].size <= nt[1] && (seg[i].kind != SEG_MEM || seg[i].src + seg[i].size <= bs) &&
             (seg[i].kind != SEG_MOD || seg[i].src < (u64)a->nfiles) && seg[i].kind <= SEG_MOD;
    if (!ok) { free(seg); free(blob); patches_free(a); return 0; }
    a->n = nt[0], a->total = nt[1];
    a->seg = seg, a->nseg = ns[0];
    a->blob = blob, a->blob_size = bs;
    return 1;
}

static void cache_save(const ModArc *a, const char *file, const char *fp, u64 fplen) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.new", file);
    FILE *f = fopen(tmp, "wb");
    if (!f) { fprintf(stderr, "[mods] cannot write %s\n", tmp); return; }
    u32 v[2] = {CACHE_VERSION, (u32)fplen}, ns[2] = {a->nseg, 0};
    u64 nt[2] = {a->n, a->total};
    fwrite(CACHE_MAGIC, 8, 1, f);
    fwrite(v, 8, 1, f);
    fwrite(fp, 1, fplen, f);
    fwrite(nt, 16, 1, f);
    fwrite(a->header, 0x38, 1, f);
    fwrite(ns, 8, 1, f);
    fwrite(&a->blob_size, 8, 1, f);
    fwrite(a->seg, sizeof *a->seg, a->nseg, f);
    fwrite(a->blob, 1, a->blob_size, f);
    u32 np = 0;
    for (int i = 0; i < a->nfiles; i++) np += a->over && a->over[i];
    fwrite(&np, 4, 1, f);
    for (int i = 0; i < a->nfiles && np; i++)
        if (a->over[i]) {
            u32 fv[2] = {(u32)i, 0};
            fwrite(fv, 8, 1, f);
            fwrite(&a->over_size[i], 8, 1, f);
            fwrite(a->over[i], 1, a->over_size[i], f);
        }
    int ok = !ferror(f);
    ok &= fclose(f) == 0;
    remove(file);   /* (Windows: rename does not replace) */
    if (!ok || rename(tmp, file)) { remove(tmp); fprintf(stderr, "[mods] cannot write %s\n", file); }
}

/* ---- setup and reading ----------------------------------------------------------------------- */
int mod_arc_setup(ModArc *a, uint64_t arc_size, const ModArcIO *io, const ModArcFile *files, int n, const char *cache_file) {
    memset(a, 0, sizeof *a);
    a->files = files, a->nfiles = n;
    mod_arc_from_cache = 0;
    if (n <= 0) return 0;
    u8 head[0x38], th[16];
    if (!io->arc(io->ctx, 0, head, sizeof head) || rd64(head) != 0xABCDEF9876543210ull) {
        fprintf(stderr, "[mods] data.arc: cannot read its header; no mods\n");
        return 0;
    }
    u64 toff = rd64(head + 0x20);
    if (!io->arc(io->ctx, toff, th, sizeof th)) { fprintf(stderr, "[mods] data.arc: cannot read its table; no mods\n"); return 0; }
    u64 fplen;
    char *fp = fingerprint(head, th, arc_size, files, n, &fplen);
    if (!fp) return 0;
    if (cache_file && cache_load(a, cache_file, fp, fplen)) {
        free(fp);
        mod_arc_from_cache = 1;
        a->on = 1;
        a->read_once = calloc((size_t)n, 1);
        fprintf(stderr, "[mods] %d files; the table from %s; data.arc %llu bytes, %llu now\n", n, cache_file,
                (unsigned long long)a->n, (unsigned long long)a->total);
        return 1;
    }
    Build B;
    memset(&B, 0, sizeof B);
    B.io = io, B.files = files, B.file_section = rd64(head + 0x10);
    const char *fresh = getenv("SSBU_MODS_FRESH");   /* (on unless SSBU_MODS_FRESH=0) */
    B.fresh_on = !(fresh && !strcmp(fresh, "0"));
    const char *voices = getenv("SSBU_MODS_VOICES");   /* (on unless SSBU_MODS_VOICES=0) */
    B.sounds_on = !(voices && !strcmp(voices, "0"));
    const char *newf = getenv("SSBU_MODS_NEW");   /* (on unless SSBU_MODS_NEW=0) */
    B.new_on = !(newf && !strcmp(newf, "0"));
    mod_arc_repairs(&B.repair_on, &B.hide_on, &B.matfix_on);   /* (on unless SSBU_MODS_REPAIR=0, ..._HIDE=0, ..._MAT=0) */
    u32 data_start = rd32(th), decomp = rd32(th + 4), comp = rd32(th + 8);
    u8 *ct = malloc(comp ? comp : 1);
    B.T.t = malloc(decomp ? decomp : 1);
    B.T.len = decomp;
    int ok = ct && B.T.t && io->arc(io->ctx, toff + data_start, ct, comp);
    if (ok) {
        size_t r = ZSTD_decompress(B.T.t, decomp, ct, comp);
        ok = !ZSTD_isError(r) && r == decomp;
    }
    free(ct);
    if (!ok || !parse(&B.T)) {
        fprintf(stderr, "[mods] data.arc: cannot read its file system table; no mods\n");
        free(B.T.t);
        free(fp);
        return 0;
    }
    B.A = a;
    ok = patches_alloc(a) && build(a, &B, arc_size, head);
    free(B.T.t); free(B.cstart); free(B.child); free(B.referenced); free(B.jobs);
    free(B.new_paths); free(B.new_ii); free(B.ii_paths); free(B.at_home); free(B.mem);
    free(B.fresh_datas);
    free(B.adds); free(B.relocs); free(B.add_infos); free(B.new_i2d); free(B.moved_folder);
    if (ok) {
        a->on = 1;
        a->read_once = calloc((size_t)n, 1);
        if (cache_file) cache_save(a, cache_file, fp, fplen);
    } else {
        mod_arc_free(a);
        a->files = files, a->nfiles = n;
        fprintf(stderr, "[mods] nothing to replace in data.arc\n");
    }
    free(fp);
    return ok;
}

void (*mod_arc_on_read)(const char *mod, const char *dest);

int mod_arc_read(const ModArc *a, uint64_t at, void *buf, uint64_t size, const ModArcIO *io) {
    u8 *p = buf;
    while (size) {
        u64 n;
        if (at < 0x38) {
            n = 0x38 - at < size ? 0x38 - at : size;
            memcpy(p, a->header + at, n);
        } else if (at < a->n) {
            n = a->n - at < size ? a->n - at : size;
            if (!io->arc(io->ctx, at, p, n)) return 0;
        } else {
            u32 lo = 0, hi = a->nseg;   /* the first segment ending past `at` */
            while (lo < hi) {
                u32 mid = (lo + hi) / 2;
                if (a->seg[mid].at + a->seg[mid].size <= at) lo = mid + 1; else hi = mid;
            }
            const ModArcSeg *g = lo < a->nseg ? &a->seg[lo] : NULL;
            if (!g || at < g->at) {   /* a gap: zeros */
                u64 gap = (g ? g->at : a->total) - at;
                if (!gap || at >= a->total) return 0;
                n = gap < size ? gap : size;
                memset(p, 0, n);
            } else {
                n = g->at + g->size - at < size ? g->at + g->size - at : size;
                u64 o = at - g->at;
                int ok;
                if (g->kind == SEG_ARC) ok = io->arc(io->ctx, g->src + o, p, n);
                else if (g->kind == SEG_MEM) ok = g->src + o + n <= a->blob_size && (memcpy(p, a->blob + g->src + o, n), 1);
                else {
                    ok = g->src < (u64)a->nfiles && read_file_frame(io, (int)g->src, fsize(a, (int)g->src), o, p, n,
                                                                    a->over ? a->over[g->src] : NULL);
                    if (ok && mod_arc_on_read) mod_arc_on_read(a->files[g->src].mod, a->files[g->src].dest);   /* (mod_recovery.h's ring) */
                    if (ok && a->read_once && !a->read_once[g->src]) {   /* (which mod file the game is loading: a hang's last line) */
                        a->read_once[g->src] = 1;
                        fprintf(stderr, "[mods] loading %s: %s\n", a->files[g->src].mod, a->files[g->src].dest);
                    }
                }
                if (!ok) return 0;
            }
        }
        p += n, at += n, size -= n;
    }
    return 1;
}

void mod_arc_free(ModArc *a) {
    free(a->seg);
    free(a->blob);
    patches_free(a);
    free((void *)a->read_once);
    memset(a, 0, sizeof *a);
}

/* ---- one file by its path (the menu's pictures) ---------------------------------------------- */
static struct { Table T; u64 file_section; int state; } game;   /* state: 0 not read, 1 read, -1 unreadable */

static int game_table(const ModArcIO *io) {
    if (game.state) return game.state > 0;
    game.state = -1;
    u8 head[0x38], th[16];
    if (!io->arc(io->ctx, 0, head, sizeof head) || rd64(head) != 0xABCDEF9876543210ull) return 0;
    u64 toff = rd64(head + 0x20);
    if (!io->arc(io->ctx, toff, th, sizeof th)) return 0;
    u32 data_start = rd32(th), decomp = rd32(th + 4), comp = rd32(th + 8);
    u8 *ct = malloc(comp ? comp : 1);
    game.T.t = malloc(decomp ? decomp : 1);
    game.T.len = decomp;
    int ok = ct && game.T.t && io->arc(io->ctx, toff + data_start, ct, comp);
    if (ok) {
        size_t r = ZSTD_decompress(game.T.t, decomp, ct, comp);
        ok = !ZSTD_isError(r) && r == decomp;
    }
    free(ct);
    if (!ok || !parse(&game.T)) { free(game.T.t); memset(&game.T, 0, sizeof game.T); return 0; }
    game.file_section = rd64(head + 0x10);
    game.state = 1;
    return 1;
}

/* A regional path as ARCropolis names it ("ui/message/msg_name+us_en.msbt"): the path without it into
 * base, the region's number (data.arc's order: 1 jp_ja, 2 us_en...); -1 not one */
static int region_path(const char *path, char *base, size_t n) {
    static const char *const R[] = {"", "jp_ja", "us_en", "us_fr", "us_es", "eu_en", "eu_fr", "eu_es", "eu_de", "eu_nl", "eu_it", "eu_ru", "kr_ko", "zh_cn", "zh_tw"};
    const char *slash = strrchr(path, '/'), *plus = strrchr(path, '+'), *dot = strrchr(path, '.');
    if (!plus || (slash && plus < slash) || !dot || dot < plus) return -1;
    for (int r = 1; r < (int)(sizeof R / sizeof *R); r++)
        if (strlen(R[r]) == (size_t)(dot - plus - 1) && !strncmp(plus + 1, R[r], (size_t)(dot - plus - 1))) {
            snprintf(base, n, "%.*s%s", (int)(plus - path), path, dot);
            return r;
        }
    return -1;
}

void *mod_arc_read_path(const ModArcIO *io, const char *path, uint64_t *size) {
    *size = 0;
    if (!game_table(io)) return NULL;
    Table *T = &game.T;
    long long pi = path_index(T, path);
    char base[512];
    int region = pi < 0 ? region_path(path, base, sizeof base) : -1;   /* (msg_name+us_en.msbt: that region's) */
    if (region >= 0) pi = path_index(T, base);
    if (pi < 0 || (u64)pi >= T->paths.count) return NULL;
    u32 ii = (u32)(rd64(E(T, paths, pi)) >> 40);
    if (ii >= T->info_indices.count) return NULL;
    u32 info = rd32(E(T, info_indices, ii) + 4);
    if (info >= T->infos.count) return NULL;
    Where w = {0};
    u32 x = rd32(E(T, infos, info) + 8), nr = rd32(E(T, infos, info) + 12) & 0x8000 ? T->regions : 1;
    int have = 0;
    if (region >= 0 && nr > 1) have = (u32)region < nr && data_where(T, game.file_section, x + (u32)region, &w) && w.stored;
    for (u32 r = 0; r < nr && !have && (region < 0 || nr == 1); r++)   /* (a regional one: the first region with bytes; region 0 is often a placeholder) */
        have = data_where(T, game.file_section, x + r, &w) && (w.stored || nr == 1);
    if (!have) return NULL;
    u8 *out = read_original(io, &w);
    if (out) *size = w.size;
    return out;
}

void mod_arc_read_done(void) {
    free(game.T.t);
    memset(&game, 0, sizeof game);
}
