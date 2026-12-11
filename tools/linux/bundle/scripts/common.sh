# Shared by the launchers (sourced from the folder the game is in).
#
# The game's data - its RomFS, about 17 GB - stays in the files it came in, read in place. For
# the original game that is one NCA. For an update (tools/update.py) it is pieced together from
# several files by the layer map dump/modules/romfs.layers: the base game's NCA and the update's
# own data, romfs_patch.bin. dump/modules/romfs.cfg says where those files are. On the first run
# (or when one has moved) the launchers look for each by name and size, and write that down:
# they search this folder, ./game, VMware's shared folders (/mnt/hgfs), /media, /mnt and your
# home folder (GAME_SEARCH_DIRS: other places). SSBU_NCA=<path> (the NCA) and SSBU_ROMFS_PATCH=<path> (romfs_patch.bin) name a
# file outright.

# Filled in by tools/linux/package_linux.py: "plain" (the RomFS in place in the NCA, from byte
# ROMFS_OFFSET on) or "layered", and the files, in romfs.cfg's order, one per line:
#   <variable naming it outright>|<name>|<size in bytes>|<its folder where the package was made>
ROMFS_KIND="@ROMFS_KIND@"
ROMFS_OFFSET="@ROMFS_OFFSET@"
ROMFS_FILES='@ROMFS_FILES@'
ROMFS_MAP=dump/modules/romfs.layers

# romfs.cfg (runtime/hle_fs.c) for the files at the given paths
romfs_cfg_text() {
    if [ "$ROMFS_KIND" = layered ]; then
        printf 'layered\n%s\n' "$PWD/$ROMFS_MAP"
        printf '%s\n' "$@"
    else
        printf '%s\n%s\n' "$1" "$ROMFS_OFFSET"
    fi
}

file_size() {
    stat -L -c %s "$1" 2>/dev/null
}

# The files' paths romfs.cfg names now, one per line, if it is of this package's kind
romfs_cfg_paths() {
    local cfg=dump/modules/romfs.cfg
    [ -f "$cfg" ] || return 0
    if [ "$ROMFS_KIND" = layered ]; then
        [ "$(head -n 1 "$cfg")" = layered ] && tail -n +3 "$cfg"
    else
        [ "$(head -n 1 "$cfg")" != layered ] && head -n 1 "$cfg"
    fi
}

find_game_data() {
    # FIND_GAME_QUIET=1 (the AppImage's preflight check, scripts/preflight.sh): nothing printed, every
    # file looked for, and what is missing left in GAME_MISSING, a line each:
    #   <variable naming it outright>|<name>|<size in bytes>|<a file of that name, of another size>
    # (GAME_ERROR: a problem that is not a missing file). While a file is searched for,
    # game_search_started <name> is called if it is defined.
    local cfg=dump/modules/romfs.cfg old=() paths=() i=0 var name size windir path d text other
    local quiet=${FIND_GAME_QUIET:-}
    # (where to look, in order; GAME_SEARCH_DIRS, an array, says otherwise: the AppImage's check)
    local dirs=("$PWD" "$PWD/game" /mnt/hgfs /media /mnt "$HOME")
    [ -n "${GAME_SEARCH_DIRS+x}" ] && dirs=("${GAME_SEARCH_DIRS[@]}")
    GAME_MISSING= GAME_ERROR=
    if [ "$ROMFS_KIND" = layered ] && [ ! -f "$ROMFS_MAP" ]; then
        GAME_ERROR="$ROMFS_MAP is missing: copy the whole ssbu-linux folder again."
        [ -n "$quiet" ] || echo "$GAME_ERROR"
        return 1
    fi
    mapfile -t old < <(romfs_cfg_paths)
    while IFS='|' read -r var name size windir; do
        path="${!var}"
        if [ -n "$quiet" ]; then
            # (named outright but of another size: reported as such, then looked for as usual)
            if [ -n "$path" ] && [ "$(file_size "$path")" != "$size" ]; then
                other=$path path=
            else
                other=
            fi
        fi
        # (where romfs.cfg already has it, if it is still there)
        if [ -z "$path" ] && [ -f "${old[i]}" ] && [ "$(file_size "${old[i]}")" = "$size" ]; then
            path="${old[i]}"
        fi
        # (where it was when this folder was made, if that is a folder here: a package made on Linux)
        if [ -z "$path" ] && [ -f "$windir/$name" ] && [ "$(file_size "$windir/$name")" = "$size" ]; then
            path="$windir/$name"
        fi
        if [ -z "$path" ]; then
            if [ -n "$quiet" ]; then
                declare -F game_search_started >/dev/null && game_search_started "$name"
            else
                echo "Looking for the game data ($name)..."
            fi
            for d in "${dirs[@]}"; do
                [ -d "$d" ] || continue
                path=$(find -L "$d" -maxdepth 9 -name "$name" -type f -size "${size}c" -print -quit 2>/dev/null)
                [ -n "$path" ] && break
            done
        fi
        if [ -n "$quiet" ] && { [ -z "$path" ] || [ ! -f "$path" ]; }; then
            # (a file of that name where the player would put it, of another size: another game version)
            if [ -z "$other" ]; then
                for d in "$PWD/game/$name" "$PWD/$name"; do
                    [ -f "$d" ] && { other=$(readlink -f "$d"); break; }
                done
            fi
            GAME_MISSING+="$var|$name|$size|$other"$'\n'
            i=$((i + 1))
            continue
        fi
        if [ -z "$path" ] || [ ! -f "$path" ]; then
            echo
            echo "Cannot find the game data: $name ($(awk "BEGIN { printf \"%.1f\", $size / 1e9 }") GB)."
            echo "When this folder was made, it was in  $windir"
            echo "Copy it into $PWD/game/, or share that folder with this VM (VMware: VM > Settings >"
            echo "Options > Shared Folders), or run with $var=/path/to/$name bash run.sh"
            return 1
        fi
        if [ "$(file_size "$path")" != "$size" ]; then
            echo "$path is not the game data this folder needs: $name of $size bytes."
            return 1
        fi
        paths+=("$(readlink -f "$path")")
        i=$((i + 1))
    done <<< "$ROMFS_FILES"
    [ -z "$GAME_MISSING" ] || return 1
    GAME_PATHS=("${paths[@]}")
    text=$(romfs_cfg_text "${paths[@]}")
    if [ "$text" != "$(cat "$cfg" 2>/dev/null)" ]; then
        printf '%s\n' "$text" > "$cfg"
        [ -n "$quiet" ] || printf 'Game data: %s\n' "${paths[@]}"
    fi
    return 0
}

check_libraries() {
    chmod +x ./ssbu 2>/dev/null
    # (the program finds lib/ by its own folder, $ORIGIN - but a --link package's ssbu is a link
    # into the build, whose folder has no lib/: name the package's outright, for the game too)
    export LD_LIBRARY_PATH="$PWD/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    local missing
    missing=$(ldd ./ssbu 2>/dev/null | grep "not found")
    if [ -n "$missing" ]; then
        echo "Some libraries the game needs are not installed:"
        echo "$missing"
        echo "Install them with:  bash install-deps.sh"
        return 1
    fi
    if ! vulkan_installed; then
        echo "No Vulkan driver is installed (the renderer needs one). Install them with:  bash install-deps.sh"
        return 1
    fi
    return 0
}

# The Vulkan loader, and a driver for it: a manifest in any of the loader's folders (most systems
# have only some of them), or one named outright
vulkan_installed() {
    local f
    { ldconfig -p 2>/dev/null || /sbin/ldconfig -p 2>/dev/null; } | grep -q "libvulkan.so.1" ||
        [ -e /usr/lib/x86_64-linux-gnu/libvulkan.so.1 ] || [ -e /usr/lib64/libvulkan.so.1 ] || return 1
    [ -n "$VK_ICD_FILENAMES$VK_DRIVER_FILES" ] && return 0
    for f in /usr/share/vulkan/icd.d/*.json /usr/local/share/vulkan/icd.d/*.json /etc/vulkan/icd.d/*.json; do
        [ -f "$f" ] && return 0
    done
    return 1
}

# Online play (see NETPLAY.md): the lobby is the first line of online_server.txt that is not a
# comment - host:port, then an optional lobby code (only players with the same code see each
# other's rooms) - or "off". SSBU_NET_RELAY (and SSBU_NET_ROOM) set beforehand name a lobby
# outright. The name the other players see is kept in online_name.txt, asked for the first time.
go_online() {
    local relay code rest name pick
    unset SSBU_NET_HOST
    if [ -z "$SSBU_NET_RELAY" ] && [ -f online_server.txt ]; then
        while read -r relay code rest || [ -n "$relay" ]; do
            relay=${relay%$'\r'} code=${code%$'\r'}
            case "$relay" in '' | '#'*) relay= code= ; continue ;; esac
            break
        done < online_server.txt
        [ "${relay,,}" = off ] && relay=
        SSBU_NET_RELAY=$relay
        [ -n "$code" ] && SSBU_NET_ROOM=$code
    fi
    if [ -z "$SSBU_NET_RELAY" ]; then
        unset SSBU_NET_RELAY
        echo "Playing offline (no lobby in online_server.txt)."
        return 0
    fi
    if [ -z "$SSBU_NET_NAME" ]; then
        if [ ! -s online_name.txt ]; then
            pick="Player$((RANDOM % 9000 + 1000))"
            echo "Online, other players see your name (it is kept in online_name.txt)."
            read -r -p "Your online name [$pick]: " name || echo
            printf '%s\n' "${name:-$pick}" > online_name.txt
        fi
        IFS= read -r SSBU_NET_NAME < online_name.txt
        SSBU_NET_NAME=${SSBU_NET_NAME%$'\r'}
    fi
    # "off" in online_direct.txt: all of a room's traffic through the lobby (no direct connections,
    # so the players in your rooms don't learn your internet address)
    if [ -z "$SSBU_NET_DIRECT" ] && [ -f online_direct.txt ]; then
        local direct
        while read -r direct rest || [ -n "$direct" ]; do
            direct=${direct%$'\r'}
            case "$direct" in '' | '#'*) continue ;; esac
            [ "${direct,,}" = off ] && export SSBU_NET_DIRECT=0
            break
        done < online_direct.txt
    fi
    export SSBU_NET_RELAY SSBU_NET_NAME
    [ -n "$SSBU_NET_ROOM" ] && export SSBU_NET_ROOM
    echo "Online: lobby $SSBU_NET_RELAY${SSBU_NET_ROOM:+ (lobby code $SSBU_NET_ROOM)}, as $SSBU_NET_NAME. To play offline: bash run-offline.sh"
}

# ---- the mods' settings of the other folder of the game on this PC (openspec mod-room-consistency) ----
# The AppImage's data folder (${WINDOWSMASH_HOME:-~/.local/share/WindowSmash}) and an ssbu-linux folder
# each have their own mods/windowsmash.toml (the colors moved or left out) and cache/mods/verdicts.txt (the
# normalizer's choices): a room hosted from one is not the one hosted from the other. Where they differ for
# a mod both have, it is said; nothing is changed. The ssbu-linux folder the AppImage's knows of: the one its
# launchers last started from, or --import's (.package-folder there).

# The AppImage's data folder, from an ssbu-linux folder
appimage_data_folder() {
    printf '%s\n' "${WINDOWSMASH_HOME:-${XDG_DATA_HOME:-$HOME/.local/share}/WindowSmash}"
}

# The other folder of the game here, "" none: from the AppImage's data folder (.appimage-files in it) the
# ssbu-linux folder it knows of; from an ssbu-linux folder the AppImage's data folder (told of this one)
other_game_folder() {
    local other
    if [ -f .appimage-files ]; then
        [ -f .package-folder ] && IFS= read -r other < .package-folder
    else
        other=$(appimage_data_folder)
        [ -f "$other/.appimage-files" ] || other=
        [ -n "$other" ] && [ -w "$other" ] && printf '%s\n' "$PWD" > "$other/.package-folder" 2>/dev/null
    fi
    [ -n "$other" ] && [ -d "$other/mods" ] && [ "$(readlink -f "$other")" != "$(readlink -f "$PWD")" ] && printf '%s\n' "$other"
}

# A folder's settings of its mods, "<mod>\t<what>\t<value>" a line: <fighter>.c0X = c0Y|off from
# windowsmash.toml (not its names), and "check" = fix|keep from verdicts.txt (a mod's last line)
mods_settings() {
    local d=$1
    [ -f "$d/mods/windowsmash.toml" ] && awk '
        /^\[mod\."/ { m = $0; sub(/^\[mod\."/, "", m); sub(/"\][ \t\r]*$/, "", m); gsub(/\\"/, "\"", m); next }
        /^\[/ { m = ""; next }
        m != "" && /^[ \t]*[A-Za-z0-9_]+\.c[0-9][0-9][ \t]*=/ {
            k = $0; sub(/[ \t]*=.*/, "", k); gsub(/[ \t]/, "", k)
            v = $0; sub(/^[^=]*=[ \t]*/, "", v); sub(/[ \t\r]*(#.*)?$/, "", v); gsub(/"/, "", v)
            print m "\t" k "\t" v
        }' "$d/mods/windowsmash.toml"
    [ -f "$d/cache/mods/verdicts.txt" ] && awk -F'\t' '!/^#/ && NF >= 3 { sub(/\r$/, "", $3); print $3 "\tcheck\t" $2 }' "$d/cache/mods/verdicts.txt"
}

# The enabled mods of a folder (mods/'s folders not starting with "."), a line each
mods_enabled() {
    local f
    for f in "$1"/mods/*/; do
        [ -d "$f" ] || continue
        f=${f%/}
        printf '%s\n' "${f##*/}"
    done
}

# The mods both folders have, set differently: "  <mod>: <what> <here> here, <there> in <other>" a line,
# headed by one line; nothing when they agree or there is no other folder
mods_elsewhere() {
    local other
    other=$(other_game_folder) || return 0
    [ -n "$other" ] || return 0
    local lines
    lines=$({
        mods_settings . | sed 's/^/H\t/'
        mods_settings "$other" | sed 's/^/O\t/'
        LC_ALL=C comm -12 <(mods_enabled . | LC_ALL=C sort) <(mods_enabled "$other" | LC_ALL=C sort) | sed 's/^/B\t/'
    } | awk -F'\t' -v other="$other" '
        $1 == "B" { both[$2] = 1; next }
        { k = $2 SUBSEP $3; if ($1 == "H") h[k] = $4; else o[k] = $4; keys[k] = 1 }
        END {
            for (k in keys) {
                split(k, p, SUBSEP)
                if (!(p[1] in both)) continue
                a = (k in h) ? h[k] : (p[2] == "check" ? "not chosen" : "as it is")
                b = (k in o) ? o[k] : (p[2] == "check" ? "not chosen" : "as it is")
                if (a != b) printf "  %s: %s %s here, %s in %s\n", p[1], p[2], a, b, other
            }
        }' | sort)
    [ -n "$lines" ] || return 0
    echo "Mods set otherwise in $other (this start uses this folder's; nothing was changed):"
    printf '%s\n' "$lines"
}
