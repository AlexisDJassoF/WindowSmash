/* Netplay: the game's own Local Wireless mode, on a virtual LAN carried through a relay.
 *
 * Each player's game gets an address in 10.13.0.0/16 from the relay; local wireless
 * (runtime/hle_net.c emulates nn::ldn) and the game's sockets live in that network, and their
 * datagrams - broadcasts included - travel to the other players through the relay
 * (runtime/net_relay.c), or straight to them once the online lobby has introduced the players
 * of a room to each other and their games have punched through their routers. Clients only
 * send to the relay (and those players), so no player needs port forwarding. The relay is
 * either the online lobby (tools/ssbu_relay.py on a server: it lists every player's Local
 * Wireless rooms to the others and carries each room's traffic between its players only) or a
 * private room's relay inside the host player's game (its port opened with UPnP).
 *
 * Configured by the launchers (Play SSBU.bat, Host/Join SSBU Netplay.bat) through the environment:
 *   SSBU_NET_HOST=1         run the relay here and join it (port SSBU_NET_PORT, 39420)
 *   SSBU_NET_RELAY=addr     join the lobby or relay at addr[:port]
 *   SSBU_NET_ROOM           the lobby code (a relay's room); smash, the default, is the public lobby
 *   SSBU_NET_NAME           player name
 *   SSBU_NET_DIRECT=0       no direct connections: all of a room's traffic through the lobby, and the
 *                           lobby gives this player's internet address to nobody
 *   SSBU_NET_LOG=1          log every socket/network call (debugging)
 *   SSBU_NET_LAN=1          LAN mode instead: no relay, no virtual LAN - the game's sockets are
 *                           this PC's own, on its own network, where a Switch in the game's LAN
 *                           mode (Local Wireless, then L+R+left stick) plays with it.
 *                           SSBU_NET_LAN_IP picks the address (else the one the PC goes out on)
 * With none set the game stays offline, as before. */
#pragma once
#include "recomp.h"

#define NET_SUBNET      0x0A0D0000u   /* 10.13.0.0 */
#define NET_MASK        0xFFFF0000u
#define NET_GATEWAY     0x0A0D0001u   /* 10.13.0.1: the relay's own address */
#define NET_BROADCAST   0x0A0DFFFFu
#define NET_DEFAULT_PORT 39420
#define NET_PROTOCOL    2
#define NET_LDN_PORT    65511         /* local wireless's own messages (hle_net.c): always through the relay */

/* Finding private rooms on the LAN (the start-up menu's Network page, net_discover.c): a NET_FIND_QUERY
 * datagram to a network's broadcast address on the relay's port; a hosting relay answers one from a
 * private address with NET_FIND_ANSWER, its port (2 bytes, big-endian), its room and its host's
 * name (NET_FIND_TEXT bytes each, zero-padded), then (newer relays) the room's players and its most
 * (a byte each). A query padded to NET_FIND_ANSWER_SIZE bytes - the menu asking one address, the last
 * room joined - is answered from anywhere: its answer is no bigger than it. SSBU_NET_ANNOUNCE=0: the
 * relay does not answer. */
#define NET_FIND_QUERY  "SSBUNET?"
#define NET_FIND_ANSWER "SSBUNET!"
#define NET_FIND_TEXT   32
#define NET_FIND_SIZE   (8 + 2 + 2 * NET_FIND_TEXT)
#define NET_FIND_ANSWER_SIZE (NET_FIND_SIZE + 2)

void net_stop(void);                 /* leave the relay and close the router's port (before the program starts again) */
/* The network as the SSBU_NET_* variables ask for it now (net_settings_apply), while the game runs:
 * another room or relay joined, this PC's relay started or stopped, or offline. LAN mode, to or from,
 * needs the program started again (the game's sockets are other ones); and not while the game is in
 * a local wireless network (its players would be cut off): left as it is then. */
enum { NET_SWITCH_DONE, NET_SWITCH_BUSY, NET_SWITCH_RESTART };
int net_switch(void);
void net_room_mods_handled(void);    /* prestart room_phase already asked this private room's host */

int net_configured(void);            /* netplay asked for (host or join) */
int net_log(void);                   /* SSBU_NET_LOG */
u32 net_local_ip(void);              /* this player's virtual address (host order), 0 until the relay gives one */
const char *net_player_name(void);
int net_unreachable(void);           /* asked for, but the relay has not answered for a while: offline */

/* The online lobby: rooms are listed by the lobby, not found by their broadcasts. */
int net_lobby(void);                 /* joined to a lobby (not a private room's relay) */
void net_lobby_list(u32 seq);        /* ask for the rooms; they come back through ldn_listing, then ldn_list_end */
/* (hle_net.c) One room of the list asked for as seq (owner: its host's address), and the list's end. */
void ldn_listing(u32 seq, u32 owner, const u8 *info);
void ldn_list_end(u32 seq);

/* A datagram from one of this player's sockets to another player (or the room: NET_BROADCAST). */
void net_send(u32 src_ip, u16 src_port, u32 dst_ip, u16 dst_port, const void *data, u32 len);
/* (hle_net.c) A datagram for this player's sockets, from the relay, another player directly, or looped back. */
void vsock_deliver(u32 src_ip, u16 src_port, u32 dst_ip, u16 dst_port, const void *data, u32 len);
/* (hle_net.c) Whether this player is in a local wireless network now, the player at ip one of its
 * nodes: only then do that player's direct packets reach the game. */
int ldn_in_network(u32 ip);
/* (hle_net.c) 1 this player hosts a local wireless network now, 2 it is in another's (*host: that
 * network's host's address), 0 neither */
int ldn_role(u32 *host);

/* This player's network: the virtual LAN's, or in LAN mode the PC's own (host order). */
u32 net_mask(void);
u32 net_gateway(void);
u32 net_broadcast(void);

/* LAN mode: each of the game's datagram sockets (by its fd) is a socket of the PC's, bound to the
 * same port on every address of the PC. */
int net_lan(void);
int net_lan_open(int fd, u16 *port);   /* bind to *port (0: one the system picks, written back): 0, or -1 */
void net_lan_close(int fd);
int net_lan_send(int fd, u32 dst_ip, u16 dst_port, const void *data, u32 len);   /* 0, or -1 */
/* (hle_net.c) A datagram the PC's socket for fd (bound to port) received. */
void vsock_lan_deliver(int fd, u16 port, u32 src_ip, u16 src_port, const void *data, u32 len);

/* One line about the connection for the overlay (empty when netplay is off). */
void net_status(char *out, size_t n);
