# squadala-steam-link

A small separate program (MIT, see LICENSE) that carries a co-op session through Valve's Steam Datagram Relay
(App ID 480, "Spacewar"), so no player learns another player's internet address. The design is
reports/design-steam-relay-0144 (coordination folder); this folder is phases 0, 1, 2 (Steam friends), 3 (Linux) and
5 (guest links).

- It is not linked with the GPL co-op code. The game's module starts it as its own process and talks to it only over
  127.0.0.1 UDP: opaque game datagrams plus a few text control lines ("SQSL 1 ..."). It shares no code with the GPL tree.
- It loads Steam's own library (steam_api64.dll / libsteam_api.so) at run time through Steam's flat C API. No Steamworks
  SDK headers are in this repository and the build does not need the SDK: steam_flat.hpp declares the few functions used.
- It looks for that library next to itself, then in an installed Spacewar (steam://install/480), or where --dll says.
  The release kits carry it beside the helper (Valve's file, unchanged, from the maintainer's Steamworks SDK copy outside
  this repository: tools/release/steam_sdk.ps1); the repository itself never holds a Valve file (tools/check_content.py).

## Control lines (127.0.0.1 UDP; every line starts "SQSL 1 ")
- game to helper: `HOST <server port> <friends|public|invisible|private|friendsonly> <protocol> <room or -> [host name]`
  (the room: a public game's, put in its lobby data; public makes a friends lobby as well, so Steam's lobby search never lists its host; friendsonly: a friends lobby whose HELLO lets in only the host's own
  Steam friends, the others get NOTFRIEND; FAIL when Steam's friends-list calls are missing), `JOIN <steam code>`, `FRIENDS` (the Steam friends hosting a co-op game), Steam ways (below): `MEET <protocol>`, `DIAL <member>`, `LINK` (guest links with no host to dial), `EXPECT <member>` (ignored by a friendsonly host), `FORGET <member>`, `ALIVE` (every 2 s; 15 s without one and the helper quits), `QUIT`.
- helper to game: `STEAM on`, `RELAY <state>`, `READY <steam code>`, `OPEN <local port> [<link port>]`,
  `PING <who> <ms>`, `PEER <n> in <port> <member>` / `PEER <n> out <port>` (the host's 127.0.0.1 port for that Steam
  player toward the server, and its Steam member id: the server tells Steam guests apart by it), `FRIEND <steam code> <protocol> <f|p|o> <room or -> <Steam name>` (one per co-op lobby a friend HOSTS, after FRIENDS: f a
  friends' game, p a public one with its room, o Steam friends only; the lobby data `owner` names the host),
  `FRIENDS <count>` (the list is complete), `ME <member>` (this account's Steam id: after MEET, and the host's after READY), `NO WAY <why>` (a dialled way ended; the helper waits for a new DIAL), `LINK <port>` / `NO LINK <why>` (LINK's answer), `FAIL <why>`, `BYE`.

## Between helpers (ISteamNetworkingMessages)
- channel 0: the game's datagrams, unreliable, no Nagle (ENet keeps its own resends).
- channel 1: `HELLO squadala 1` / `WELCOME squadala 1` / `FULL` / `NOTFRIEND` / `PING t` / `PONG t` / `BYE`. A peer that
  is not in the host's lobby and not EXPECTed, or never says HELLO, gets nothing through; with friendsonly, EXPECT is ignored and
  a member who is not the host's immediate Steam friend gets NOTFRIEND (no socket, no PEER), and its session is closed 2 s later.
- channel 2 (guest links, phase 5): `[u16 link][sealed message]` between two guests, unreliable.
- ICE (direct UDP between the PCs) is turned off: only Valve's relays carry the traffic.

## Guest links (phase 5; reports/design-direct-links-0142 "r4")
The host's server offers two guests who both joined through Steam a link of their own for their player streams
(PEER_OFFER: the other's Steam member id, never an address). On the link port (127.0.0.1) the game sends frames
`[u8 kind][u16 link, little-endian]`: 1 OPEN + u64 member (not the host, not itself; no lobby needed), 2 DATA + the sealed
message, 3 CLOSE. The helper sends DATA to that member on channel 2 and hands the game channel 2 data only from the
member a link names; a Steam session from another guest is taken only once an OPEN names it.

## Steam ways (reports/design-direct-connection-0144)
A guest that joined another way (invite code, room, address) says `MEET <protocol>`: no lobby; the helper says `ME <member>`
and the game hands it to the server, sealed. The server answers with the host's member, and the game says `DIAL <member>`:
HELLO to the host as a Steam code guest does, then `OPEN <game port> <link port>` as today. The host's helper takes HELLO and
sessions from members its game said `EXPECT` (the server's word: that player is in, password passed) as from its lobby's
members; `FORGET` ends that and that player's tunnel. A dialled way that ends says `NO WAY <why>` and the helper waits.
Every MEET game says `LINK` right after `ME` (Addendum 0151, fix-steam-host-no-steam-0151): the helper opens its guest
link port at once and says `LINK <port>` (`NO LINK <why>` without one). The game tells the server its Steam id only once
that port is known, so two guests link up with no DIAL where nobody can be dialled (the official game, a host without
Steam); a later OPEN names the same port.
Ways run in every game, public and official ones too (design-direct-connection-0144 Addendum 0151); they need no lobby,
so a public game's lobby stays a friends lobby and Steam's lobby search never lists its host.

## Self test (phase 0 owner check)
On PC 1 with Steam open: `squadala-steam-link --selftest` prints a code. On PC 2: `squadala-steam-link --selftest <code>`.
Both print a line every 5 s: round trip in ms and, per probe size (1100, 1200, 1400 bytes), sent and echoed counts.
