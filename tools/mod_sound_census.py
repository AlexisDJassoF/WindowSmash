#!/usr/bin/env python3
"""Fighter sound banks in data.arc and what mods do to them (mod-normalizer, task 1).

Usage:
  mod_sound_census.py banks [--tree <dir>]            every vc_/se_ bank of every fighter and color: name, ID, sounds
  mod_sound_census.py ids [--tree <dir>]              the IDs of every .nus3bank in data.arc, as ranges
  mod_sound_census.py mods <mods dir> [--tree <dir>]  each mod's .nus3audio: slot, bank brought or not, the game's
                                                      bank ID for that slot and how many colors share it

A bank's BINF section holds its name and ID; the game keeps a path per color (vc_<f>_c00..c07) but most
point at one bank shared by all colors (same name, same ID).
"""
import argparse
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import arc as A  # noqa: E402


def lookup(a, path):
    """Path index of `path`, or None."""
    h = A.hash40(path)
    start, count = struct.unpack_from("<2I", a.t, a.bucket_table + (h % a.buckets) * 8)
    lo, hi = start, start + count
    while lo < hi:
        mid = (lo + hi) // 2
        v = a._entry("hash_to_path", mid, "<Q")[0]
        if v & A.LOW40 == h:
            return v >> 40
        lo, hi = (mid + 1, hi) if v & A.LOW40 < h else (lo, mid)
    return None


def file_bytes(a, path_index):
    """The bytes of a path (a regional one: the first region that has any)."""
    full = a._entry("paths", path_index, "<Q")[0]
    info = a._entry("info_indices", full >> 40, "<2I")[1]
    _, _, to_data, flags = a._entry("infos", info, "<4I")
    for r in range(a.regions) if flags & 0x8000 else (0,):
        w = a._data(to_data + r)
        if not w or not w[1]:
            continue
        data = a.read(w[0], w[1])
        return A.zstd_decompress(data) if w[3] & 3 else data
    return None


def bank_info(b):
    """(name, ID, number of TONE entries) of a .nus3bank, or None."""
    if not b or b[:4] != b"NUS3" or b[8:16] != b"BANKTOC ":
        return None
    tsize, count = struct.unpack_from("<2I", b, 16)
    p, secs = 20 + tsize, {}
    for i in range(count):
        magic, size = b[24 + 8 * i:28 + 8 * i], struct.unpack_from("<I", b, 28 + 8 * i)[0]
        secs[magic] = b[p + 8:p + 8 + size]
        p += 8 + size
    bi = secs.get(b"BINF")
    if not bi or len(bi) < 9:
        return None
    n = bi[8]
    name = bi[9:9 + n].rstrip(b"\0").decode(errors="replace")
    o = 9 + n
    o += (4 - o % 4) % 4
    tone = secs.get(b"TONE")
    return (name, struct.unpack_from("<I", bi, o)[0] if o + 4 <= len(bi) else None,
            struct.unpack_from("<I", tone, 0)[0] if tone and len(tone) >= 4 else None)


def game_bank(a, path):
    pi = lookup(a, path)
    return bank_info(file_bytes(a, pi)) if pi is not None else None


def slot_ids(a, kind, f):
    return [(game_bank(a, f"sound/bank/{kind}_{f}_c0{c}.nus3bank") or (None, None, None))[1] for c in range(8)]


def cmd_banks(a):
    for f in A.NRO_NAMES:
        for kind in ("fighter_voice/vc", "fighter/se"):
            ids = slot_ids(a, kind, f)
            if any(ids):
                print(f"{kind.split('/')[1]}_{f}\t{len(set(ids))} distinct\t{ids}")


def cmd_ids(a):
    ext, ids = A.hash40("nus3bank"), set()
    off, size, count = a.tab["paths"]
    for i in range(count):
        exth = struct.unpack_from("<Q", a.t, off + i * size + 8)[0]
        if exth & A.LOW40 == ext:
            bi = bank_info(file_bytes(a, i))
            if bi and bi[1] is not None:
                ids.add(bi[1])
    k = sorted(ids)
    ranges, s, p = [], k[0], k[0]
    for x in k[1:]:
        if x != p + 1:
            ranges.append((s, p))
            s = x
        p = x
    ranges.append((s, p))
    print(f"{len(k)} IDs, {k[0]}..{k[-1]}: " + ", ".join(f"{x}-{y}" if x != y else str(x) for x, y in ranges))


SOUND = re.compile(r"^sound/bank/(fighter_voice/vc|fighter/se)_([a-z0-9]+?)(_cheer)?(?:_c(\d\d))?(\+[a-z]{2}_[a-z]{2})?\.nus3audio$")


def cmd_mods(a, mods):
    for m in sorted(os.listdir(mods)):
        root = os.path.join(mods, m)
        if not os.path.isdir(root):
            continue
        rels = set()
        for d, _, fs in os.walk(root):
            rels.update(os.path.relpath(os.path.join(d, f), root).replace(os.sep, "/").lower() for f in fs)
        for rel in sorted(rels):
            mm = SOUND.match(rel)
            if not mm:
                continue
            kind, f, cheer, col, region = mm.groups()
            bank = re.sub(r"(\+[a-z]{2}_[a-z]{2})?\.nus3audio$", ".nus3bank", rel)
            tags = [region and "region " + region[1:], cheer and "cheer", col is None and "no slot",
                    "with bank" if bank in rels else "audio only"]
            if col is not None and not cheer:
                g = game_bank(a, f"sound/bank/{kind}_{f}_c{col}.nus3bank")
                if g:
                    tags.append(f"game ID {g[1]} shared by {slot_ids(a, kind, f).count(g[1])} colors")
                if bank in rels:
                    with open(os.path.join(root, bank), "rb") as fh:
                        tags.append(f"mod bank {bank_info(fh.read())}")
            print(f"{m} | {rel} | " + ", ".join(t for t in tags if t))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["banks", "ids", "mods"])
    ap.add_argument("mods", nargs="?")
    ap.add_argument("--tree", default=A.ROOT)
    o = ap.parse_args()
    a = A.Arc(os.path.join(o.tree, "dump", "modules", "romfs.cfg"))
    {"banks": lambda: cmd_banks(a), "ids": lambda: cmd_ids(a), "mods": lambda: cmd_mods(a, o.mods)}[o.cmd]()


if __name__ == "__main__":
    main()
