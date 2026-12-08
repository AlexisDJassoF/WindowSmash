/* Native One Slot Effect: per-color fighter .eff and trail_cXX runtime support.
 *
 * mod_arc.c patches per-color effect/fighter/<f>/ef_<f>_cXX.eff (appending "_C<XX>" to each
 * EFFN effect name) and effect/fighter/<f>/trail_cXX/*.nutexb (appending "_C<XX>" to each
 * XNT texture name), and indexes virtual directories effect/fighter/<f>_cXX[/trail] in
 * data.arc's search table. This module registers each active fighter color's effect bank
 * lazily with EffectManager, rewrites EffectModuleImpl effect/trail Hash40 arguments to the
 * color-suffixed hash when present, and unregisters the bank when the fighter/weapon finalizes. */
#pragma once
#include <stdint.h>
#include "mod_arc.h"

/* Install EffectModuleImpl hooks in main's dispatch table (called once at boot after load()). */
void mod_eff_install(void);

/* Populate the active per-color effect/trail slot table and patched-hash set from a ready ModArc
 * (works identically for fresh builds and table.bin cache loads). */
void mod_eff_load_arc(const ModArc *a);

/* Append "_c<XX>" (lowercase) to a 40-bit SSBU Hash40 using incremental CRC32. */
uint64_t mod_eff_hash40_append_slot(uint64_t h, int color);
