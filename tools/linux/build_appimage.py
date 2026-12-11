#!/usr/bin/env python3
"""The Linux build as one AppImage: WindowSmash-x86_64.AppImage, to copy to another PC and start.

Usage: build_appimage.py [--out <dir>] [--port <dir>] [--build <build-linux dir>] [--no-cache] [--install]

It packages the build clean - package_linux.py --no-save into a folder of its own, never the one you
play from: no save, no mods, no settings, no logs - puts that in an AppDir with
tools/linux/appimage/AppRun, and makes the AppImage of it (the AppImage project's type 2 runtime,
downloaded once into the toolchain's downloads/, then a squashfs of the AppDir appended). The
AppImage in <out> (default dist-linux/ssbu-linux, beside the folder you play from) is replaced - written beside it first, so a game started from
the old one keeps running - and the folder it was made in is removed. --install also installs it on
this PC (AppRun --install: ~/Applications/WindowSmash.AppImage and the applications menu).

The game's data (the NCA and romfs_patch.bin, about 18 GB) stays out, as in the package: each PC
needs its own, which the launchers look for (best put in the data folder's game/). Like the
package, the AppImage holds the game's code: it is for your own PCs, not for sharing.

On the PC that runs it, everything it writes goes to the data folder,
${XDG_DATA_HOME:-~/.local/share}/WindowSmash (WINDOWSMASH_HOME another): save/, mods/, cache/, the
settings and build/play.log - see AppRun. `WindowSmash.AppImage --data` says where."""
import os
import re
import shutil
import struct
import subprocess
import sys
import urllib.request
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
from toolchain import TOOLCHAIN   # noqa: E402

RUNTIME_URL = "https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-x86_64"
NAME = "WindowSmash-x86_64.AppImage"


def arg(name, default=None):
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else default


OUT = os.path.abspath(arg("--out", os.path.join(REPO, "dist-linux", "ssbu-linux")))
STAGE = os.path.join(REPO, "build-linux-appimage")

# How AppRun lays each of the package's files out in the data folder (see AppRun):
SEED = ("dump/shadercache", "dump/nro")              # folders the game adds to: copied where missing
KEEP = ("online_server.txt", "dump/modules/aoc.cfg", "display.ini")  # the player's to change: copied if missing
COPY_EXT = (".sh", ".md", ".py")                     # launchers, guides, tools: copied (a launcher cd's to its own folder)
SKIP = ("build",)                                     # (empty folders the data folder has of its own)


def runtime():
    path = os.path.join(TOOLCHAIN, "downloads", "appimage-runtime-x86_64")
    if not os.path.isfile(path):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        print(f"downloading the AppImage runtime ({RUNTIME_URL})")
        with urllib.request.urlopen(RUNTIME_URL) as r, open(path + ".partial", "wb") as f:
            shutil.copyfileobj(r, f)
        os.replace(path + ".partial", path)
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"\x7fELF":
        raise SystemExit(f"{path} is not the AppImage runtime: delete it to download it again")
    return data


def icon_png(size=256):
    """A plain icon: a dark tile with a light window and a crack across it (no game's art)."""
    rows = []
    for y in range(size):
        row = bytearray([0])
        for x in range(size):
            r, g, b, a = 32, 36, 48, 255
            inside = 40 <= x < size - 40 and 56 <= y < size - 40
            if inside:
                r, g, b = 90, 160, 230
                if 40 <= x < size - 40 and 56 <= y < 80:
                    r, g, b = 230, 236, 245   # (its title bar)
                if abs((x - 60) - (y - 80) * 0.9) < 4 or abs((x - 130) + (y - 150) * 1.2) < 3:
                    r, g, b = 250, 250, 250   # (the crack)
            corner = min(x, y, size - 1 - x, size - 1 - y)
            if corner < 4:
                a = 0
            row += bytes((r, g, b, a))
        rows.append(bytes(row))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b""))


def default_display_ini():
    """The display.ini the game writes when there is none (runtime/gpu_display.c's DEFAULT_INI, its Linux
    side), with the port's own Vulkan renderer: the one the visual fixes are in. A start from the AppImage
    gets it; the player changes it in the menu as ever."""
    src = open(os.path.join(REPO, "runtime", "gpu_display.c"), encoding="utf-8").read().splitlines()
    start = next(i for i, line in enumerate(src) if line.startswith("static const char DEFAULT_INI[] ="))
    out, keep, stack = [], True, []
    for line in src[start + 1:]:
        t = line.strip()
        if t.startswith("#if"):
            stack.append(keep)
            keep = keep and (t.startswith("#ifndef _WIN32") or (t.startswith("#if") and "_WIN32" not in t))
        elif t == "#else":
            keep = stack[-1] and not keep
        elif t.startswith("#endif"):
            keep = stack.pop()
        elif keep and t.startswith('"'):
            body = t[1:t.rindex('"')]
            out.append(body.encode().decode("unicode_escape"))
        if t.endswith(";") and not t.startswith("#"):
            break
    text = "".join(out)
    if "\nrenderer = dxvk\n" not in text:
        raise SystemExit("runtime/gpu_display.c's DEFAULT_INI has no 'renderer = dxvk' line any more: see default_display_ini")
    return text.replace("\nrenderer = dxvk\n", "\nrenderer = vulkan\n")


# common.sh's lines naming the game's data (package_linux.py fills them in for the PC it was made on)
ROMFS_BLOCK = re.compile(r"^ROMFS_KIND=.*?^ROMFS_MAP=[^\n]*$", re.S | re.M)


def refresh_play_folder(game, folder):
    """The launchers (*.sh) and scripts/ of the ssbu-linux folder the AppImage is written beside - the one
    played from with run.sh - made this AppImage's, so that one is not left with older ones (openspec
    mod-room-consistency: its common.sh was three weeks behind the AppImage's). Its own lines naming the
    game's data (ROMFS_*) are kept; nothing else of it (mods, save, settings) is touched. A folder that is
    not a package (no scripts/common.sh): left alone. The files changed, as relative paths."""
    if not os.path.isfile(os.path.join(folder, "scripts", "common.sh")):
        return []
    rels = [f for f in sorted(os.listdir(game)) if f.endswith(".sh") and os.path.isfile(os.path.join(game, f))]
    rels += ["scripts/" + f for f in sorted(os.listdir(os.path.join(game, "scripts")))]
    changed = []
    for rel in rels:
        src, dst = os.path.join(game, rel), os.path.join(folder, rel)
        text = open(src, encoding="utf-8").read()
        old = open(dst, encoding="utf-8").read() if os.path.isfile(dst) else None
        if rel == "scripts/common.sh" and old is not None:
            mine = ROMFS_BLOCK.search(old)
            if mine:
                text = ROMFS_BLOCK.sub(lambda _m: mine.group(0), text, count=1)
        if text == old:
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        os.chmod(dst, 0o755 if "/" not in rel else 0o644)
        changed.append(rel)
    return changed


def how(rel):
    if rel in KEEP:
        return "keep"
    if rel.endswith(COPY_EXT) or rel.startswith("scripts/"):
        return "copy"
    return "link"


def main():
    rt = runtime()
    if os.path.isdir(STAGE):
        shutil.rmtree(STAGE)
    pkg = os.path.join(STAGE, "pkg")
    cmd = [sys.executable, os.path.join(HERE, "package_linux.py"), "--out", pkg, "--no-save"]
    for opt in ("--port", "--build"):
        if arg(opt):
            cmd += [opt, arg(opt)]
    if "--no-cache" in sys.argv:
        cmd.append("--no-cache")
    subprocess.run(cmd, check=True)

    appdir = os.path.join(STAGE, "AppDir")
    game = os.path.join(appdir, "game")
    os.makedirs(appdir)
    shutil.move(os.path.join(pkg, "ssbu-linux"), game)
    for d in SKIP:
        shutil.rmtree(os.path.join(game, d), ignore_errors=True)
    with open(os.path.join(game, "display.ini"), "w", newline="\n") as f:
        f.write(default_display_ini())
    lines = [f"seed {d}" for d in SEED if os.path.isdir(os.path.join(game, d))]
    for root, dirs, files in os.walk(game):
        rel_root = os.path.relpath(root, game)
        if any(rel_root == d or rel_root.startswith(d + "/") for d in SEED):
            dirs[:] = []
            continue
        for f in sorted(files):
            rel = os.path.normpath(os.path.join(rel_root, f))
            lines.append(f"{how(rel)} {rel}")
    with open(os.path.join(game, ".appimage-files"), "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    shutil.copy(os.path.join(HERE, "appimage", "AppRun"), os.path.join(appdir, "AppRun"))
    os.chmod(os.path.join(appdir, "AppRun"), 0o755)
    with open(os.path.join(appdir, "windowsmash.png"), "wb") as f:
        f.write(icon_png())
    shutil.copy(os.path.join(appdir, "windowsmash.png"), os.path.join(appdir, ".DirIcon"))
    with open(os.path.join(appdir, "windowsmash.desktop"), "w") as f:
        f.write("[Desktop Entry]\nType=Application\nName=WindowSmash\nExec=AppRun\nIcon=windowsmash\nTerminal=false\nCategories=Game;\n")

    fs = os.path.join(STAGE, "game.squashfs")
    print("making the squashfs (a few minutes)...")
    subprocess.run(["mksquashfs", appdir, fs, "-root-owned", "-noappend", "-comp", "zstd", "-Xcompression-level", "15",
                    "-processors", str(os.cpu_count() or 4), "-quiet"], check=True)
    os.makedirs(OUT, exist_ok=True)
    out = os.path.join(OUT, NAME)
    with open(out + ".partial", "wb") as o, open(fs, "rb") as i:
        o.write(rt)
        shutil.copyfileobj(i, o, 16 << 20)
    os.chmod(out + ".partial", 0o755)
    os.replace(out + ".partial", out)   # (the old one replaced)
    refreshed = refresh_play_folder(game, OUT)
    if refreshed:
        print(f"{OUT}: its launchers made this AppImage's ({', '.join(refreshed)})")
    shutil.rmtree(STAGE)                # (and what it was made in, cleaned)
    print(f"{out}: {os.path.getsize(out) / 2**30:.2f} GB")
    print("On another PC: copy it, then  chmod +x WindowSmash-x86_64.AppImage && ./WindowSmash-x86_64.AppImage --install")
    print("  then copy the game data and your save into its data folder and run  --check  (README-LINUX.md, \"Moving to another PC\")")
    print("Its data folder there: ~/.local/share/WindowSmash (./WindowSmash-x86_64.AppImage --data)")
    if "--install" in sys.argv:
        subprocess.run([out, "--install"], check=True)


if __name__ == "__main__":
    main()
