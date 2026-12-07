# The AppImage's check before the game starts (tools/linux/appimage/AppRun; README-LINUX.md, "Moving
# to another PC"). Sourced after scripts/common.sh, in the data folder.
#
#   preflight_run     before a game launcher: the game's data (missing: an error, the game not
#                     started), the save (none: a new one is made; one copied a folder too deep: moved
#                     into place if the player says so) and the DLC (none: a warning)
#   preflight_report  --check: the same, and the libraries, as a list, asking nothing and changing
#                     nothing. Exit status 0 (all well), 2 (warnings) or 1 (the game cannot start)
#
# Started from the applications menu there is no terminal to print to: the notices go to a dialog -
# zenity, else kdialog, else a notify-send notification (no answer: what changes nothing is taken).
# Every notice and choice is also added to build/preflight.log. WINDOWSMASH_NO_PREFLIGHT=1 skips
# preflight_run.

# The folder the save is in: the console user's (runtime/hle_env.c, account_save_id - the same with
# netplay, whose own user id is mapped back to it)
SAVE_USER_DIR=save/0123456789abcdeffedcba9876543210
PREFLIGHT_LOG=build/preflight.log
NO_DLC_WARNING=.preflight-no-dlc

pf_log() {
    mkdir -p "$(dirname "$PREFLIGHT_LOG")"
    printf '%s %s\n' "$(date '+%F %T')" "${*//$'\n'/ | }" >> "$PREFLIGHT_LOG"
}

# A terminal to talk to (PREFLIGHT_TTY=1 or 0 says outright: the tests)
pf_tty() {
    case "${PREFLIGHT_TTY:-}" in 1) return 0 ;; 0) return 1 ;; esac
    [ -t 1 ] || [ -t 2 ]
}

# A dialog program, usable: there is a display to show it on
pf_tool() {
    [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ] && command -v "$1" >/dev/null 2>&1
}

pf_gb() {
    LC_ALL=C awk "BEGIN { printf \"%.1f\", $1 / 1e9 }"
}

# A folder in the file manager (made first: game/ is empty on a new PC)
pf_open() {
    mkdir -p "$1"
    pf_log "opened $PWD/$1"
    if command -v xdg-open >/dev/null 2>&1; then
        xdg-open "$PWD/$1" >/dev/null 2>&1
    elif command -v gio >/dev/null 2>&1; then
        gio open "$PWD/$1" >/dev/null 2>&1
    fi
}

# pf_dialog <error|warn|info> <title> <text> <default> [<other choice>...]: a notice whose buttons are the
# choices (at most three in all), the one chosen in CHOSEN. The default is what closing the window, or
# having no way to ask, gives: the choice that changes nothing.
pf_dialog() {
    local level=$1 name=$2 title="WindowSmash: $2" text=$3 def=$4 out rc i ans
    shift 4
    local extra=("$@") args=()
    CHOSEN=$def
    pf_log "[$level] $name: $text"
    if pf_tty; then
        printf '\n%s: %s\n%s\n' "${level^^}" "$name" "$text"
        if [ ${#extra[@]} -gt 0 ]; then
            printf '  %d) %s\n' 0 "$def (Enter)"
            for i in "${!extra[@]}"; do printf '  %d) %s\n' $((i + 1)) "${extra[i]}"; done
            while read -r -p "Choose: " ans; do
                [ -z "$ans" ] || [ "$ans" = 0 ] && break
                [[ "$ans" =~ ^[0-9]+$ ]] && [ "$ans" -le ${#extra[@]} ] && { CHOSEN=${extra[ans - 1]}; break; }
            done
        fi
        echo
    elif pf_tool zenity; then
        for i in "${extra[@]}"; do args+=(--extra-button="$i"); done
        case "$level" in error) level=error ;; warn) level=warning ;; *) level=info ;; esac
        out=$(zenity --"$level" --no-markup --width=520 --title="$title" --text="$text" \
              --ok-label="$def" "${args[@]}" 2>/dev/null)
        [ -n "$out" ] && CHOSEN=$out
    elif pf_tool kdialog; then
        case ${#extra[@]} in
        0)  case "$level" in error) level=--error ;; warn) level=--sorry ;; *) level=--msgbox ;; esac
            kdialog --title "$title" "$level" "$text" 2>/dev/null ;;
        1)  kdialog --title "$title" --warningyesno "$text" --yes-label "${extra[0]}" --no-label "$def" 2>/dev/null
            [ $? = 0 ] && CHOSEN=${extra[0]} ;;
        *)  kdialog --title "$title" --warningyesnocancel "$text" --yes-label "${extra[0]}" \
                --no-label "${extra[1]}" --cancel-label "$def" 2>/dev/null
            rc=$?
            [ $rc = 0 ] && CHOSEN=${extra[0]}
            [ $rc = 1 ] && CHOSEN=${extra[1]} ;;
        esac
    elif pf_tool notify-send; then
        case "$level" in error) rc=critical ;; warn) rc=normal ;; *) rc=low ;; esac
        notify-send -a WindowSmash -u "$rc" "$title" "$text" 2>/dev/null
    fi
    [ ${#extra[@]} -eq 0 ] || pf_log "chosen: $CHOSEN"
}

# While the game's data is searched for (the first time on a PC it can take a while): said where the
# player would otherwise see nothing
game_search_started() {
    pf_tty && { echo "Looking for the game data ($1)..."; return; }
    pf_tool notify-send && notify-send -a WindowSmash -u low "WindowSmash" "Looking for the game data ($1)..." 2>/dev/null
}

# ---- the checks: each sets CHECK_STATUS (OK, INFO, WARN or FAIL) and CHECK_TEXT -------------------

# Where the game's data is looked for the first time on a PC: the data folder's game/ first, the
# removable drives (where a USB drive is mounted) last - so that a copy on the PC wins over the one on
# the drive it was brought on
GAME_SEARCH_DIRS=("$PWD/game" "$PWD" "$HOME" /mnt/hgfs /mnt /run/media /media)
REMOVABLE_DIRS=(/media /run/media)   # (where desktops mount USB drives)

check_game() {
    local var name size other p d text= removable=()
    if FIND_GAME_QUIET=1 find_game_data; then
        CHECK_STATUS=OK
        while IFS='|' read -r var name size other; do
            text+="${text:+, }$name ($(pf_gb "$size") GB)"
        done <<< "$ROMFS_FILES"
        CHECK_TEXT="Game data: $text"
        for p in "${GAME_PATHS[@]}"; do
            for d in "${REMOVABLE_DIRS[@]}"; do
                [[ "$p" == "$d"/* ]] && { removable+=("$p"); break; }
            done
        done
        if [ ${#removable[@]} -gt 0 ]; then
            CHECK_STATUS=WARN
            CHECK_TEXT+=$'\n'"The game data is read from a removable drive: ${removable[*]}"
            CHECK_TEXT+=$'\n'"Loading is slower from there, and the game cannot start without that drive. Copy the files into $PWD/game/, then delete dump/modules/romfs.cfg so they are looked for again."
        fi
        return 0
    fi
    CHECK_STATUS=FAIL
    if [ -n "$GAME_ERROR" ]; then
        CHECK_TEXT=$GAME_ERROR
        return 1
    fi
    text="The game data is missing, so the game cannot start:"
    while IFS='|' read -r var name size other; do
        [ -n "$name" ] || continue
        text+=$'\n'"  - $name ($(pf_gb "$size") GB)"
        if [ -n "$other" ]; then
            text+=$'\n'"    $other is $(pf_gb "$(file_size "$other")") GB: another version of the game, not the one this AppImage is for."
        fi
    done <<< "$GAME_MISSING"
    text+=$'\n\n'"Copy the game's files from your other PC into"$'\n'"  $PWD/game/"
    text+=$'\n'"(or anywhere in your home folder), then start the game again."
    CHECK_TEXT=$text
    return 1
}

# The DLC the game sees: aoc.cfg's lines that start with an index above 0 (runtime/hle_env.c, aoc_load)
dlc_count() {
    awk '!/^#/ && $1 ~ /^[+]?[0-9]/ && $1 + 0 > 0 { n++ } END { print n + 0 }' dump/modules/aoc.cfg 2>/dev/null || echo 0
}

check_dlc() {
    local n
    if [ ! -f dump/modules/aoc.cfg ]; then
        CHECK_STATUS=WARN
        CHECK_TEXT="No DLC: dump/modules/aoc.cfg (the list of your DLC) is missing, so the game starts without the DLC fighters."
        return
    fi
    n=$(dlc_count)
    if [ "$n" -gt 0 ]; then
        CHECK_STATUS=OK CHECK_TEXT="DLC: $n"
    else
        CHECK_STATUS=WARN
        CHECK_TEXT="No DLC: dump/modules/aoc.cfg (the list of your DLC) lists none, so the game starts without the DLC fighters."
    fi
}

# The save: in its folder (OK); none at all (INFO: a new one is made); none, but something else in
# save/ (WARN: most likely a save copied a folder too deep - STRAY lists what)
check_save() {
    local e
    STRAY=()
    if [ -n "$(ls -A "$SAVE_USER_DIR" 2>/dev/null)" ]; then
        CHECK_STATUS=OK CHECK_TEXT="Save: $PWD/$SAVE_USER_DIR"
        return
    fi
    for e in save/*; do
        [ -e "$e" ] && [ "$e" != "$SAVE_USER_DIR" ] && STRAY+=("${e#save/}")
    done
    if [ ${#STRAY[@]} -eq 0 ]; then
        CHECK_STATUS=INFO
        CHECK_TEXT="No save found: the game makes a new one at its first start. To play with the save of your other PC, copy its folder ${SAVE_USER_DIR#save/} (the whole folder) into $PWD/save/ first."
    else
        CHECK_STATUS=WARN
        CHECK_TEXT="No save in $PWD/$SAVE_USER_DIR/, but save/ has: ${STRAY[*]}. A save copied a folder too deep? The game would make a new one: its folder is ${SAVE_USER_DIR#save/}."
    fi
}

check_netplay_id() {
    CHECK_STATUS=INFO
    if [ -s netplay_id.txt ]; then
        CHECK_TEXT="Netplay id: $(head -n 1 netplay_id.txt) (each PC has its own: never copy netplay_id.txt to another PC)"
    else
        CHECK_TEXT="Netplay id: none yet (made at the first online or LAN game; never copy netplay_id.txt from another PC)"
    fi
}

# ---- before a game launcher ----------------------------------------------------------------------

OPEN_GAME="Open the game folder"
OPEN_SAVE="Open the save and cache folders"

open_save_and_caches() {
    mkdir -p dump/shadercache dump/spirvcache
    pf_open save
    pf_open dump
}

where_text() {
    printf '%s\n' "Where things go (from your other PC's ~/.local/share/WindowSmash):" \
        "  game:   $PWD/game/" \
        "  save:   $PWD/save/  (the whole folder ${SAVE_USER_DIR#save/})" \
        "  caches: $PWD/dump/shadercache/ and $PWD/dump/spirvcache/ (optional: the shaders compiled there)"
}

preflight_run() {
    local notes=() level=info dlc_note= text
    [ "${WINDOWSMASH_NO_PREFLIGHT:-}" = 1 ] && return 0

    if ! check_game; then
        if pf_tty; then
            pf_dialog error "The game data is missing" "$CHECK_TEXT"$'\n\n'"$(where_text)" "Close"
        else
            pf_dialog error "The game data is missing" "$CHECK_TEXT" "Close" "$OPEN_GAME" "$OPEN_SAVE"
            case "$CHOSEN" in
            "$OPEN_GAME") pf_open game ;;
            "$OPEN_SAVE") pf_open game; open_save_and_caches ;;
            esac
        fi
        return 1
    fi

    [ "$CHECK_STATUS" = WARN ] && { notes+=("$CHECK_TEXT"); level=warn; }

    check_save
    case "$CHECK_STATUS" in
    INFO) notes+=("$CHECK_TEXT") ;;
    WARN)
        local move="Move save_data into place" quit="Quit" keep="Continue with a new save"
        if [[ " ${STRAY[*]} " == *" save_data "* ]] && [ -d save/save_data ]; then
            pf_dialog warn "Your save is not where the game looks" "$CHECK_TEXT"$'\n\n'"\"$move\" puts save/save_data in $SAVE_USER_DIR/ (a copy of save/ is kept in save_backups/ first)." "$keep" "$move" "$quit"
        else
            pf_dialog warn "Your save is not where the game looks" "$CHECK_TEXT" "$keep" "$quit"
        fi
        case "$CHOSEN" in
        "$quit") pf_log "not started"; return 1 ;;
        "$move") move_save || return 1 ;;
        esac ;;
    esac

    if [ ! -e "$NO_DLC_WARNING" ]; then
        check_dlc
        [ "$CHECK_STATUS" = WARN ] && { notes+=("$CHECK_TEXT"); level=warn; dlc_note=1; }
    fi

    [ ${#notes[@]} -gt 0 ] || return 0
    text=$(printf '%s\n\n' "${notes[@]}")
    text=${text%$'\n\n'}
    if pf_tty; then
        [ -n "$dlc_note" ] && text+=$'\n\n'"(To not be warned about DLC again: touch $PWD/$NO_DLC_WARNING)"
        pf_dialog "$level" "Before you play" "$text"$'\n\n'"$(where_text)" "OK"
        return 0
    fi
    local quiet="Don't warn about DLC again" choices=("$OPEN_SAVE")
    [ -n "$dlc_note" ] && choices+=("$quiet")
    pf_dialog "$level" "Before you play" "$text"$'\n\n'"\"$OPEN_SAVE\" doesn't start the game, so you can copy your files in first." "Play" "${choices[@]}"
    case "$CHOSEN" in
    "$OPEN_SAVE") open_save_and_caches; pf_log "not started"; return 1 ;;
    "$quiet") : > "$NO_DLC_WARNING"; pf_log "DLC warning turned off ($NO_DLC_WARNING)" ;;
    esac
    return 0
}

# save/save_data moved into the save's folder, save/ copied to save_backups/ first
move_save() {
    local backup
    backup="save_backups/preflight-$(date +%Y%m%d-%H%M%S)"
    if ! mkdir -p "$backup" || ! cp -a save/. "$backup/"; then
        pf_dialog error "Cannot move the save" "Could not copy save/ to $PWD/$backup/: nothing was moved." "Close"
        return 1
    fi
    if ! mkdir -p "$SAVE_USER_DIR" || ! mv save/save_data "$SAVE_USER_DIR/"; then
        pf_dialog error "Cannot move the save" "Could not move save/save_data into $PWD/$SAVE_USER_DIR/ (a copy is in $PWD/$backup/)." "Close"
        return 1
    fi
    pf_log "save/save_data moved into $SAVE_USER_DIR/ (backup: $backup)"
    return 0
}

# ---- --check -------------------------------------------------------------------------------------

preflight_report() {
    local out rc=0 lib tmp
    out="WindowSmash check - data folder: $PWD"
    report() {
        local tag
        case "$CHECK_STATUS" in OK) tag="[ OK ]" ;; INFO) tag="[INFO]" ;; WARN) tag="[WARN]" ;; *) tag="[FAIL]" ;; esac
        out+=$'\n'"  $tag ${CHECK_TEXT//$'\n'/$'\n'         }"
        [ "$CHECK_STATUS" = FAIL ] && rc=1
        [ "$CHECK_STATUS" = WARN ] && [ $rc = 0 ] && rc=2
    }
    check_game; report
    check_dlc; report
    check_save; report
    if lib=$(check_libraries 2>&1); then
        CHECK_STATUS=OK CHECK_TEXT="Libraries and Vulkan driver"
    else
        CHECK_STATUS=FAIL CHECK_TEXT="${lib:-Libraries or Vulkan driver missing}"$'\n'"(WindowSmash.AppImage --deps installs them)"
    fi
    report
    check_netplay_id; report
    pf_log "check (exit $rc):"$'\n'"$out"
    if pf_tty; then
        printf '%s\n' "$out"
    else
        tmp=$(mktemp) && printf '%s\n' "$out" > "$tmp"
        if pf_tool zenity; then
            zenity --text-info --title="WindowSmash check" --width=760 --height=420 --filename="$tmp" 2>/dev/null
        elif pf_tool kdialog; then
            kdialog --title "WindowSmash check" --textbox "$tmp" 760 420 2>/dev/null
        elif pf_tool notify-send; then
            notify-send -a WindowSmash "WindowSmash check" "$out" 2>/dev/null
        fi
        rm -f "$tmp"
    fi
    return $rc
}
