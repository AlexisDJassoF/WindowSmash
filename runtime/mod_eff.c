/* Native One Slot Effect runtime (mod_eff.h). */
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "mod_eff.h"

/* SSBU 13.0.1 main build ID and offsets verified against dump/exefs/main. */
#define MAIN_BUILD_ID_1301 "3EAE0063B12FD81E99FB5980BA56297049EA94F9"

#define OFF_RES_SERVICE    0x5331f20ull
#define OFF_EFFECT_MGR     0x5333920ull
#define OFF_FIGHTER_NAMES  0x4f80e20ull
#define FIGHTER_KIND_MAX   94

#define OFF_REGISTER_EFF   0x355f8f0ull
#define OFF_UNREGISTER_EFF 0x3563720ull
#define OFF_GET_KIND       0x15cdff0ull
#define OFF_WORK_GET_INT   0x208dbc0ull
#define OFF_GET_FOUNDER_ID 0x2283c80ull
#define OFF_MOD_ACCESSOR   0x2283700ull

#define FIGHTER_INSTANCE_WORK_ID_INT_COLOR 0x10000003u
#define OSE_BANK_ID_BASE   0x20000
#define LOW40              ((1ull << 40) - 1)

/* ---- Hash40 & CRC32 -------------------------------------------------------------------------- */
static u32 crc_tab[256];
static void crc_init(void) {
    if (crc_tab[1]) return;
    for (u32 i = 0; i < 256; i++) {
        u32 c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc_tab[i] = c;
    }
}

static u64 hash40_str(const char *s) {
    crc_init();
    u32 crc = 0xFFFFFFFFu;
    u64 n = 0;
    for (; s[n]; n++) {
        u8 ch = (u8)s[n];
        if (ch >= 'A' && ch <= 'Z') ch = (u8)(ch + 32);
        crc = crc_tab[(crc ^ ch) & 0xFF] ^ (crc >> 8);
    }
    return ((u64)(crc ^ 0xFFFFFFFFu)) | (n << 32);
}

uint64_t mod_eff_hash40_append_slot(uint64_t h, int color) {
    crc_init();
    h &= LOW40;
    u32 len = (u32)(h >> 32);
    if (!len || color < 0 || color >= 256) return 0;
    char suf[16];
    int sl = color < 100 ? snprintf(suf, sizeof suf, "_c%02d", color) : snprintf(suf, sizeof suf, "_c%d", color);
    if (sl <= 0 || len + (u32)sl > 255) return 0;
    u32 crc = ~(u32)h;
    for (int i = 0; i < sl; i++) crc = crc_tab[(crc ^ (u8)suf[i]) & 0xFF] ^ (crc >> 8);
    return ((u64)(len + (u32)sl) << 32) | (u32)~crc;
}

/* ---- Patched slot table & hash set (populated once at mod_arc_setup) ------------------------- */
typedef struct {
    char fighter[64];
    int color;
    u64 vdir_hash;
    int bank_id;
} EffSlot;

static EffSlot *eff_slots;
static int eff_slot_count;
static u64 *patched_set;
static u32 patched_mask;

static void hashset_free(void) {
    free(patched_set);
    patched_set = NULL;
    patched_mask = 0;
}

static int hashset_grow(u32 min_cap) {
    u32 cap = 1024;
    while (cap < min_cap * 2) cap <<= 1;
    u64 *t = calloc(cap, sizeof *t);
    if (!t) return 0;
    u32 mask = cap - 1;
    if (patched_set) {
        u32 old_cap = patched_mask + 1;
        for (u32 i = 0; i < old_cap; i++) {
            u64 v = patched_set[i];
            if (!v) continue;
            u32 idx = (u32)(v ^ (v >> 23)) & mask;
            while (t[idx]) idx = (idx + 1) & mask;
            t[idx] = v;
        }
        free(patched_set);
    }
    patched_set = t;
    patched_mask = mask;
    return 1;
}

static u32 patched_used;

static void hashset_add(u64 h) {
    h &= LOW40;
    if (!h) return;
    if (!patched_set || (patched_used + 1) * 2 > patched_mask + 1)
        if (!hashset_grow(patched_used + 64)) return;
    u32 idx = (u32)(h ^ (h >> 23)) & patched_mask;
    while (patched_set[idx]) {
        if (patched_set[idx] == h) return;
        idx = (idx + 1) & patched_mask;
    }
    patched_set[idx] = h;
    patched_used++;
}

static int hashset_has(u64 h) {
    h &= LOW40;
    if (!h || !patched_set) return 0;
    u32 idx = (u32)(h ^ (h >> 23)) & patched_mask;
    while (patched_set[idx]) {
        if (patched_set[idx] == h) return 1;
        idx = (idx + 1) & patched_mask;
    }
    return 0;
}

static int parse_ose_dest(const char *dest, char *fighter, size_t fn, int *color) {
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

static int ensure_slot(const char *fighter, int color) {
    for (int i = 0; i < eff_slot_count; i++)
        if (eff_slots[i].color == color && !strcmp(eff_slots[i].fighter, fighter)) return i;
    EffSlot *q = realloc(eff_slots, sizeof *q * (size_t)(eff_slot_count + 1));
    if (!q) return -1;
    eff_slots = q;
    int idx = eff_slot_count++;
    memset(&eff_slots[idx], 0, sizeof eff_slots[idx]);
    snprintf(eff_slots[idx].fighter, sizeof eff_slots[idx].fighter, "%s", fighter);
    eff_slots[idx].color = color;
    char vdir[160];
    if (color < 100) snprintf(vdir, sizeof vdir, "effect/fighter/%s_c%02d", fighter, color);
    else snprintf(vdir, sizeof vdir, "effect/fighter/%s_c%d", fighter, color);
    eff_slots[idx].vdir_hash = hash40_str(vdir);
    eff_slots[idx].bank_id = OSE_BANK_ID_BASE + idx;
    return idx;
}

static u16 rd16_le(const u8 *p) { u16 v; memcpy(&v, p, 2); return v; }

void mod_eff_load_arc(const ModArc *a) {
    free(eff_slots);
    eff_slots = NULL;
    eff_slot_count = 0;
    hashset_free();
    patched_used = 0;
    if (!a || !a->on || !a->files || !a->over) return;

    u32 n_eff_names = 0, n_trails = 0;
    for (int f = 0; f < a->nfiles; f++) {
        if (!a->over[f]) continue;
        char fighter[64];
        int color = -1;
        int kind = parse_ose_dest(a->files[f].dest, fighter, sizeof fighter, &color);
        if (!kind) continue;
        const u8 *buf = a->over[f];
        u64 sz = a->over_size[f];
        if (kind == 1) {
            if (sz < 0x10 || memcmp(buf, "EFFN", 4)) continue;
            i16 c_eff = (i16)rd16_le(buf + 8);
            i16 c_a = (i16)rd16_le(buf + 10);
            i16 c_c = (i16)rd16_le(buf + 12);
            i16 pages = (i16)rd16_le(buf + 14);
            if (c_eff <= 0 || c_a < 0 || c_c < 0 || pages <= 0) continue;
            u64 vfxb_off = (u64)pages << 12;
            u64 pos = 0x10 + (u64)c_eff * 16 + (u64)c_c * 4 + (u64)c_a;
            if (vfxb_off > sz || pos >= vfxb_off) continue;
            if (ensure_slot(fighter, color) < 0) continue;
            for (int i = 0; i < c_eff; i++) {
                const u8 *nul = memchr(buf + pos, 0, vfxb_off - pos);
                if (!nul) break;
                hashset_add(hash40_str((const char *)(buf + pos)));
                n_eff_names++;
                pos = (u64)(nul - buf) + 1;
            }
        } else {
            if (sz < 0x70 || memcmp(buf + sz - 0x70, " XNT", 4) || memcmp(buf + sz - 8, " XET", 4)) continue;
            char nm[64];
            memcpy(nm, buf + sz - 0x6c, 63);
            nm[63] = 0;
            if (!nm[0]) continue;
            if (ensure_slot(fighter, color) < 0) continue;
            hashset_add(hash40_str(nm));
            n_trails++;
        }
    }
    if (eff_slot_count > 0)
        fprintf(stderr, "[mods] one-slot-effect: %d fighter color slots (%u effects, %u trails) ready\n",
                eff_slot_count, n_eff_names, n_trails);
}

/* ---- Runtime EffectModuleImpl interception --------------------------------------------------- */
static u64 main_base;
static SRWLOCK inst_lock = SRWLOCK_INIT;

#define INST_CAP 512
enum { INST_EMPTY = 0, INST_NONE = 1, INST_ACTIVE = 2 };
typedef struct {
    u64 eff_mod;
    int slot_idx;
    u8 state;
    u8 registered;
} InstEntry;
static InstEntry inst_tab[INST_CAP];
static u32 inst_live;

static int inst_find(u64 eff_mod) {
    u32 h = (u32)((eff_mod >> 4) ^ (eff_mod >> 17)) & (INST_CAP - 1);
    for (u32 i = 0; i < INST_CAP; i++) {
        u32 p = (h + i) & (INST_CAP - 1);
        if (inst_tab[p].eff_mod == eff_mod) return (int)p;
        if (inst_tab[p].state == INST_EMPTY && inst_tab[p].eff_mod == 0) return -1;
    }
    return -1;
}

static void inst_set(u64 eff_mod, u8 state, int slot_idx, u8 registered) {
    u32 h = (u32)((eff_mod >> 4) ^ (eff_mod >> 17)) & (INST_CAP - 1);
    int free_slot = -1;
    for (u32 i = 0; i < INST_CAP; i++) {
        u32 p = (h + i) & (INST_CAP - 1);
        if (inst_tab[p].eff_mod == eff_mod) {
            if (inst_tab[p].state == INST_EMPTY && state != INST_EMPTY) inst_live++;
            else if (inst_tab[p].state != INST_EMPTY && state == INST_EMPTY && inst_live > 0) inst_live--;
            inst_tab[p].state = state;
            inst_tab[p].slot_idx = slot_idx;
            inst_tab[p].registered = registered;
            return;
        }
        if (inst_tab[p].state == INST_EMPTY && free_slot < 0) free_slot = (int)p;
    }
    if (free_slot >= 0) {
        if (state != INST_EMPTY) inst_live++;
        inst_tab[free_slot] = (InstEntry){eff_mod, slot_idx, state, registered};
    }
}

/* Save guest registers (preserving host thread/TLS fields), call guest function on a scratch
 * stack frame strictly below the caller's stack arguments, and restore all registers. */
static u64 call_guest(Cpu *c, u64 addr, u64 a0, u64 a1, u64 a2) {
    u64 saved_x[31], saved_sp = c->sp;
    V128 saved_v[32];
    u32 saved_fpcr = c->fpcr, saved_fpsr = c->fpsr;
    memcpy(saved_x, c->x, sizeof saved_x);
    memcpy(saved_v, c->v, sizeof saved_v);

    c->sp = (saved_sp - 0x80) & ~15ull;
    c->x[0] = a0;
    c->x[1] = a1;
    c->x[2] = a2;
    rt_call(c, addr);
    u64 ret = c->x[0];

    memcpy(c->x, saved_x, sizeof saved_x);
    memcpy(c->v, saved_v, sizeof saved_v);
    c->sp = saved_sp;
    c->fpcr = saved_fpcr;
    c->fpsr = saved_fpsr;
    return ret;
}

static u32 find_search_path_idx(u64 path_hash40) {
    if (!main_base) return 0xffffffu;
    u64 res_svc = *P(u64, main_base + OFF_RES_SERVICE);
    if (!res_svc) return 0xffffffu;
    u64 fs_pair = *P(u64, res_svc + 0x78);
    if (!fs_pair) return 0xffffffu;
    u64 sfs = *P(u64, fs_pair + 8);
    if (!sfs) return 0xffffffu;
    u64 hdr = *P(u64, sfs + 8);
    u64 pl_addr = *P(u64, sfs + 0x20);
    if (!hdr || !pl_addr) return 0xffffffu;
    u32 picnt = *P(u32, hdr + 4);
    u32 pcnt = *P(u32, hdr + 8);
    const u64 *pl = P(const u64, pl_addr);
    u32 lo = 0, hi = pcnt;
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2;
        u64 h = pl[mid] & LOW40;
        if (h < path_hash40) lo = mid + 1;
        else if (h > path_hash40) hi = mid;
        else {
            u32 idx = (u32)(pl[mid] >> 40);
            return idx < picnt ? idx : 0xffffffu;
        }
    }
    return 0xffffffu;
}

static u64 get_effect_mgr(void) {
    if (!main_base) return 0;
    u64 p = *P(u64, main_base + OFF_EFFECT_MGR);
    return p ? *P(u64, p) : 0;
}

static int register_slot_bank(Cpu *c, int slot_idx) {
    u64 mgr = get_effect_mgr();
    if (!mgr) return 0;
    u32 sidx = find_search_path_idx(eff_slots[slot_idx].vdir_hash);
    if (sidx == 0xffffffu) return 0;

    u64 saved_x[31], saved_sp = c->sp;
    V128 saved_v[32];
    u32 saved_fpcr = c->fpcr, saved_fpsr = c->fpsr;
    memcpy(saved_x, c->x, sizeof saved_x);
    memcpy(saved_v, c->v, sizeof saved_v);

    u64 idx_addr = (saved_sp - 0x40) & ~15ull;
    *P(u32, idx_addr) = sidx;
    c->sp = idx_addr - 0x40;
    c->x[0] = mgr;
    c->x[1] = (u64)(u32)eff_slots[slot_idx].bank_id;
    c->x[2] = idx_addr;
    rt_call(c, main_base + OFF_REGISTER_EFF);
    int ok = (int)(c->x[0] & 1);

    memcpy(c->x, saved_x, sizeof saved_x);
    memcpy(c->v, saved_v, sizeof saved_v);
    c->sp = saved_sp;
    c->fpcr = saved_fpcr;
    c->fpsr = saved_fpsr;
    return ok;
}

static void unregister_slot_bank(Cpu *c, int slot_idx) {
    u64 mgr = get_effect_mgr();
    if (!mgr) return;
    call_guest(c, main_base + OFF_UNREGISTER_EFF, mgr, (u64)(u32)eff_slots[slot_idx].bank_id, 0);
}

static int find_slot_by_fighter(const char *fighter, int color) {
    for (int i = 0; i < eff_slot_count; i++)
        if (eff_slots[i].color == color && !strcmp(eff_slots[i].fighter, fighter)) return i;
    return -1;
}

/* Resolve (and lazily register the EffectManager bank for) an EffectModuleImpl instance.
 * Returns slot index >= 0 if this fighter/weapon uses a one-slot effect, or -1 otherwise. */
static int resolve_instance(Cpu *c, u64 eff_mod) {
    if (!eff_slot_count || !eff_mod || !main_base) return -1;

    AcquireSRWLockShared(&inst_lock);
    int pos = inst_find(eff_mod);
    if (pos >= 0 && inst_tab[pos].state != INST_EMPTY) {
        int res = inst_tab[pos].state == INST_ACTIVE ? inst_tab[pos].slot_idx : -1;
        ReleaseSRWLockShared(&inst_lock);
        return res;
    }
    ReleaseSRWLockShared(&inst_lock);

    u64 boma = *P(u64, eff_mod + 8);
    if (!boma) return -1;
    u32 obj_id = *P(u32, boma + 8);
    u32 cat = obj_id >> 28;
    if (cat == 1) {
        /* Weapon/article: follow founder_id back to the owning fighter. */
        u32 founder_id = (u32)call_guest(c, main_base + OFF_GET_FOUNDER_ID, obj_id, 0, 0);
        if ((founder_id >> 28) != 0) {
            AcquireSRWLockExclusive(&inst_lock);
            inst_set(eff_mod, INST_NONE, -1, 0);
            ReleaseSRWLockExclusive(&inst_lock);
            return -1;
        }
        boma = call_guest(c, main_base + OFF_MOD_ACCESSOR, founder_id, 0, 0);
        if (!boma) return -1;
    } else if (cat != 0) {
        AcquireSRWLockExclusive(&inst_lock);
        inst_set(eff_mod, INST_NONE, -1, 0);
        ReleaseSRWLockExclusive(&inst_lock);
        return -1;
    }

    int kind = (int)(i32)call_guest(c, main_base + OFF_GET_KIND, boma, 0, 0);
    if (kind < 0 || kind >= FIGHTER_KIND_MAX) {
        AcquireSRWLockExclusive(&inst_lock);
        inst_set(eff_mod, INST_NONE, -1, 0);
        ReleaseSRWLockExclusive(&inst_lock);
        return -1;
    }
    u64 name_ptr = *P(u64, main_base + OFF_FIGHTER_NAMES + (u64)kind * 8);
    const char *fname = name_ptr ? P(const char, name_ptr) : NULL;
    if (!fname || !fname[0]) return -1;

    int color = (int)(i32)call_guest(c, main_base + OFF_WORK_GET_INT, boma, FIGHTER_INSTANCE_WORK_ID_INT_COLOR, 0);
    int slot_idx = find_slot_by_fighter(fname, color);
    if (slot_idx < 0) {
        AcquireSRWLockExclusive(&inst_lock);
        inst_set(eff_mod, INST_NONE, -1, 0);
        ReleaseSRWLockExclusive(&inst_lock);
        return -1;
    }

    int reg_ok = register_slot_bank(c, slot_idx);
    int dup_reg = 0;
    AcquireSRWLockExclusive(&inst_lock);
    int ex = inst_find(eff_mod);
    if (ex >= 0 && inst_tab[ex].state == INST_ACTIVE && inst_tab[ex].registered) {
        dup_reg = reg_ok;
    } else {
        inst_set(eff_mod, reg_ok ? INST_ACTIVE : INST_NONE, slot_idx, (u8)reg_ok);
    }
    ReleaseSRWLockExclusive(&inst_lock);
    if (dup_reg) unregister_slot_bank(c, slot_idx);
    return reg_ok ? slot_idx : -1;
}

static void release_instance(Cpu *c, u64 eff_mod) {
    if (!eff_slot_count || !eff_mod) return;
    int slot_to_unreg = -1;
    AcquireSRWLockExclusive(&inst_lock);
    int pos = inst_find(eff_mod);
    if (pos >= 0 && inst_tab[pos].state != INST_EMPTY) {
        if (inst_tab[pos].state == INST_ACTIVE && inst_tab[pos].registered)
            slot_to_unreg = inst_tab[pos].slot_idx;
        inst_tab[pos].state = INST_EMPTY;
        inst_tab[pos].registered = 0;
        inst_tab[pos].slot_idx = -1;
        if (inst_live > 0 && --inst_live == 0) memset(inst_tab, 0, sizeof inst_tab);
    }
    ReleaseSRWLockExclusive(&inst_lock);
    if (slot_to_unreg >= 0) unregister_slot_bank(c, slot_to_unreg);
}

static u64 maybe_remap_hash(u64 h, int color) {
    u64 cand = mod_eff_hash40_append_slot(h, color);
    return (cand && hashset_has(cand)) ? cand : h;
}

/* ---- Hooked EffectModuleImpl methods --------------------------------------------------------- */
static GuestFn *orig_dtor, *orig_dtor_del, *orig_init, *orig_finalize;
static GuestFn *orig_req, *orig_req_on_joint, *orig_req_attach_ground, *orig_req_follow;
static GuestFn *orig_req_continual, *orig_req_emit, *orig_kill_kind, *orig_detach_kind;
static GuestFn *orig_end_kind, *orig_req_common, *orig_req_screen, *orig_req_screen_sys;
static GuestFn *orig_req_after_image2, *orig_req_after_image_np;

static void hook_init(Cpu *c) {
    u64 eff_mod = c->x[0];
    release_instance(c, eff_mod);
    orig_init(c);
}

static void hook_finalize(Cpu *c) {
    u64 eff_mod = c->x[0];
    orig_finalize(c);
    release_instance(c, eff_mod);
}

static void hook_dtor(Cpu *c) {
    u64 eff_mod = c->x[0];
    orig_dtor(c);
    release_instance(c, eff_mod);
}

static void hook_dtor_del(Cpu *c) {
    u64 eff_mod = c->x[0];
    orig_dtor_del(c);
    release_instance(c, eff_mod);
}

static inline void dispatch_x1_hash(Cpu *c, GuestFn *orig) {
    if (eff_slot_count) {
        int slot_idx = resolve_instance(c, c->x[0]);
        if (slot_idx >= 0) c->x[1] = maybe_remap_hash(c->x[1], eff_slots[slot_idx].color);
    }
    orig(c);
}

static void hook_req(Cpu *c)               { dispatch_x1_hash(c, orig_req); }
static void hook_req_on_joint(Cpu *c)      { dispatch_x1_hash(c, orig_req_on_joint); }
static void hook_req_attach_ground(Cpu *c) { dispatch_x1_hash(c, orig_req_attach_ground); }
static void hook_req_follow(Cpu *c)        { dispatch_x1_hash(c, orig_req_follow); }
static void hook_req_continual(Cpu *c)     { dispatch_x1_hash(c, orig_req_continual); }
static void hook_req_emit(Cpu *c)          { dispatch_x1_hash(c, orig_req_emit); }
static void hook_kill_kind(Cpu *c)         { dispatch_x1_hash(c, orig_kill_kind); }
static void hook_detach_kind(Cpu *c)       { dispatch_x1_hash(c, orig_detach_kind); }
static void hook_end_kind(Cpu *c)          { dispatch_x1_hash(c, orig_end_kind); }
static void hook_req_common(Cpu *c)        { dispatch_x1_hash(c, orig_req_common); }
static void hook_req_screen(Cpu *c)        { dispatch_x1_hash(c, orig_req_screen); }
static void hook_req_screen_sys(Cpu *c)    { dispatch_x1_hash(c, orig_req_screen_sys); }

/* EffectModuleImpl::req_after_image2 (vtable +0x120): struct at x1 carries tex1 (+0x00),
 * tex2 (+0x08), and optional effect (+0x58). Restore original struct fields after the call. */
static void hook_req_after_image2(Cpu *c) {
    if (eff_slot_count && c->x[1]) {
        int slot_idx = resolve_instance(c, c->x[0]);
        if (slot_idx >= 0) {
            int col = eff_slots[slot_idx].color;
            u64 s = c->x[1];
            u64 o0 = *P(u64, s + 0x00), o1 = *P(u64, s + 0x08), o2 = *P(u64, s + 0x58);
            u64 n0 = maybe_remap_hash(o0, col), n1 = maybe_remap_hash(o1, col), n2 = maybe_remap_hash(o2, col);
            if (n0 != o0) *P(u64, s + 0x00) = n0;
            if (n1 != o1) *P(u64, s + 0x08) = n1;
            if (n2 != o2) *P(u64, s + 0x58) = n2;
            orig_req_after_image2(c);
            if (n0 != o0) *P(u64, s + 0x00) = o0;
            if (n1 != o1) *P(u64, s + 0x08) = o1;
            if (n2 != o2) *P(u64, s + 0x58) = o2;
            return;
        }
    }
    orig_req_after_image2(c);
}

static void hook_req_after_image_np(Cpu *c) {
    if (eff_slot_count) {
        int slot_idx = resolve_instance(c, c->x[0]);
        if (slot_idx >= 0) {
            int col = eff_slots[slot_idx].color;
            c->x[1] = maybe_remap_hash(c->x[1], col);
            c->x[2] = maybe_remap_hash(c->x[2], col);
        }
    }
    orig_req_after_image_np(c);
}

void mod_eff_install(void) {
    const char *bid = NULL;
    u64 base = rt_module_base("main", &bid);
    if (!base || !bid || strcmp(bid, MAIN_BUILD_ID_1301)) {
        fprintf(stderr, "[mods] one-slot-effect: skipped (unsupported main build %s)\n", bid ? bid : "unknown");
        return;
    }
    main_base = base;
    struct { u64 off; GuestFn *hook; GuestFn **orig; } hooks[] = {
        {0x447bc0, hook_dtor,               &orig_dtor},
        {0x447c20, hook_dtor_del,           &orig_dtor_del},
        {0x44bf70, hook_init,               &orig_init},
        {0x44c010, hook_finalize,           &orig_finalize},
        {0x44de70, hook_req,                &orig_req},
        {0x44e200, hook_req_on_joint,       &orig_req_on_joint},
        {0x44f4c0, hook_req_attach_ground,  &orig_req_attach_ground},
        {0x44f880, hook_req_follow,         &orig_req_follow},
        {0x44fee0, hook_req_continual,      &orig_req_continual},
        {0x450840, hook_req_emit,           &orig_req_emit},
        {0x450920, hook_kill_kind,          &orig_kill_kind},
        {0x450a90, hook_detach_kind,        &orig_detach_kind},
        {0x450d20, hook_end_kind,           &orig_end_kind},
        {0x450e20, hook_req_after_image2,   &orig_req_after_image2},
        {0x451000, hook_req_after_image_np, &orig_req_after_image_np},
        {0x451cf0, hook_req_common,         &orig_req_common},
        {0x452430, hook_req_screen,         &orig_req_screen},
        {0x452570, hook_req_screen_sys,     &orig_req_screen_sys},
    };
    int installed = 0;
    for (size_t i = 0; i < sizeof hooks / sizeof hooks[0]; i++) {
        *hooks[i].orig = rt_hook_code(base + hooks[i].off, hooks[i].hook);
        if (*hooks[i].orig) installed++;
    }
    if (installed != (int)(sizeof hooks / sizeof hooks[0])) {
        fprintf(stderr, "[mods] one-slot-effect: hooked %d/%zu EffectModuleImpl methods\n",
                installed, sizeof hooks / sizeof hooks[0]);
    }
}
