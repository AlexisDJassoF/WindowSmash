#!/usr/bin/env bash
# Starts the game as a netplay player joining a host's relay (or a standalone relay,
# tools/ssbu_relay.py). No port forwarding needed here. See NETPLAY.md. The log goes to build/play.log.
cd "$(dirname "$(readlink -f "$0")")" || exit 1
. ./scripts/common.sh
find_game_data || exit 1
check_libraries || exit 1
read -r -p "Host's address (IP or IP:port, from the host's netplay_address.txt): " SSBU_NET_RELAY
if [ -z "$SSBU_NET_RELAY" ]; then echo "An address is needed - ask the host for theirs."; exit 1; fi
read -r -p "Your player name [$USER]: " SSBU_NET_NAME
read -r -p "Room name - the same as the host's [smash]: " SSBU_NET_ROOM
export SSBU_NET_RELAY SSBU_NET_NAME="${SSBU_NET_NAME:-$USER}" SSBU_NET_ROOM="${SSBU_NET_ROOM:-smash}"
export SSBU_NET_MODE=launcher   # (this launcher's choice, not netplay.ini's: the menu's Network page starts on As launched)
mkdir -p build
echo
echo "Starting the game, joining room \"$SSBU_NET_ROOM\" at $SSBU_NET_RELAY..."
echo "In the game: Online > Local Wireless, then pick the host's room from the Rooms List."
echo "The overlay (F2) shows whether the relay is reached and the ping to it."
elsewhere=$(mods_elsewhere)   # (the other folder of the game here, its mods set otherwise: said, and kept in the log)
[ -z "$elsewhere" ] || printf '%s\n' "$elsewhere"
{ [ -z "$elsewhere" ] || printf '%s\n' "$elsewhere"; ./ssbu dump/modules --status 30; } > build/play.log 2>&1
