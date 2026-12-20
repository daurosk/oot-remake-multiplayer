/* SPDX-License-Identifier: GPL-3.0-or-later
   Hosting and joining from the game's own menu (oot-remake-multiplayer, docs/hookshot.md "Hosting from the game").

   Optional exports of hookshot_coop.dll, found by name (GetProcAddress / dlsym): a module without them is older, and
   the menu then offers no Host or Join. The menu calls them from any thread; each returns at once and the work runs on
   the module's own "coop host" thread, so the menu polls hos_coop_status (cheap: a copy under a lock) each frame.

   Host: the module runs the co-op server inside the game (the same server as coop_server.exe: join password always,
   encrypted traffic, UPnP only when asked, invite code and answer codes), then connects this game to it.
   Join: an invite code goes through the module's own join helper (Join.bat's second window, in-process); a plain
   address connects directly.

   Plain C, fixed-size strings, so both sides' compilers agree on the layout. Every struct starts with its size: a
   caller sets it to sizeof, the module reads only what that covers. */
#ifndef HOS_COOP_HOST_H
#define HOS_COOP_HOST_H
#include <stdint.h>

#define HOS_COOP_HOST_API_VERSION 1u

typedef struct HosCoopHostOptions {
    uint32_t size;          /* sizeof(HosCoopHostOptions) */
    const char *name;       /* this player's nickname, 1 to 16 characters; NULL: coop.ini's */
    const char *password;   /* the join password; NULL or "": a new random one (shown in the status, in the invite) */
    uint16_t port;          /* the game port; 0: 27510. A few after it are tried when it is taken. */
    uint8_t upnp;           /* 1: ask the router to open the port (UPnP); the in-game Host asks unless coop-options.ini upnp = no */
    uint8_t invite;         /* 1: ask a public STUN server for this PC's address and make an invite code */
    uint8_t pvp;            /* 1: players can hurt each other */
    const char *relay_via;  /* a relay "host[:port]"; NULL or "": none */
    const char *relay_key;  /* that relay's host key; NULL: none */
    uint8_t max_players;    /* most players at once, 1 to 16; 0: the server's default (16) */
    uint8_t approve_joins;  /* 1: each new player waits until the host lets them in (/allow, /deny; docs/protocol.md
                               "Host approval") */
    uint8_t same_network_open;   /* 1: players from a private address join without the join password (docs/protocol.md
                                    "Same network"; the menu's default since row 251); 0, every older caller's
                                    reserved byte: they need it as others do */
    uint8_t reserved;
    uint32_t pose_upload_kbps;  /* the host's upload for other players' poses, kilobits a second; 0: no cap */
    const char *relay_room; /* with relay_via: a room name to hold on the relay (issue 261); NULL or "": none */
    const char *relay_list; /* with relay_room: the name the room is shown as on the relay's public room list
                               (coop-options.ini list_room, list_name: the room name without one); NULL or "": not
                               listed */
    uint32_t public_game;   /* 1: a public game (anyone can join, no password): needs relay_via and relay_room; the
                               password is made from the room (password ignored), the room is listed (relay_list,
                               or the room name), relay only (upnp, invite and same_network_open off) */
    const char *bans_file;  /* the host's kept bans (one player key a line, coop-bans.txt beside coop.ini): read at
                               the start, written when a ban by key is made; NULL or "": none kept */
    uint8_t difficulty;     /* the lobby's difficulty, in force from the first player on (docs/play-online.md
                               "Difficulty"; the host can change it in the session): 0 Normal, more as more
                               players join (every older caller), 1 easy, 2 normal, 3 hard, 4 custom (the three
                               values below) */
    uint8_t party_wait;     /* 1: wait for the party (docs/party-wait.md): a player is told on the banner to wait for the
                               others before a boss door, a locked room or a big chest; 0, every older caller's
                               reserved byte: off */
    uint16_t difficulty_life;     /* custom: enemy life, percent (25 to 500, steps of 25) */
    uint16_t difficulty_damage;   /* custom: the damage enemies deal, percent (25 to 400) */
    uint16_t difficulty_enemies;  /* custom: how many enemies, percent (100 to 300) */
    uint8_t difficulty_no_scale;  /* 1: the level of difficulty 1 to 4 does not grow with the players; 0, every
                                     older caller: it does */
    uint16_t difficulty_boss_life;    /* custom: boss life, percent (25 to 500); 0, every older caller: as enemies */
    uint16_t difficulty_boss_damage;  /* custom: boss damage, percent (25 to 400); 0: as enemies */
    uint8_t open_joins;     /* with public_game: 1, new players join at once (the host turned Approve joins off for
                               public games); 0, every older caller: each one waits for the host's answer (a public
                               game's password is public, so it is held by default) */
    uint8_t friends_only;   /* 1: Steam friends only (design-lobby-sections-0144 phase 2): the server listens on 127.0.0.1
                               and the Steam link's lobby is the only way in, for the host's own Steam friends; no invite,
                               relay, UPnP or same-network line (wins over public_game). Hosting fails without the Steam
                               link. 0, every older caller: off */
    uint8_t new_players_open; /* design-perma-ban-0144 Phase 2: 1, after a ban players the host has not played with join
                                 without asking (the host turned "Ask about new players" off); 0, every
                                 older caller: they wait for the host's answer */
} HosCoopHostOptions;

typedef struct HosCoopJoinOptions {
    uint32_t size;          /* sizeof(HosCoopJoinOptions) */
    const char *name;       /* NULL: coop.ini's */
    const char *target;     /* an invite code, the host's address "host[:port]", or through a relay
                               "<join code or room name>@relay[:port]" (issue 261) */
    const char *password;   /* for an address; an invite code holds its own */
} HosCoopJoinOptions;

enum {
    HOS_COOP_IDLE = 0,       /* nothing hosted or joined */
    HOS_COOP_STARTING = 1,   /* the host thread is starting the server / the helper */
    HOS_COOP_HOSTING = 2,    /* the server listens; invite holds the code once the STUN round is over */
    HOS_COOP_JOINING = 3,    /* trying the host (an invite code: directly first) */
    HOS_COOP_WAIT_HOST = 4,  /* the host could not be reached directly: answer holds the ANSWER CODE for the host */
    HOS_COOP_CONNECTED = 5,  /* the way to the host is open and this game was told to connect */
    HOS_COOP_FAILED = 6      /* message says why; hos_coop_leave, then try again */
};

/* What went wrong, as a number, so the game's own menu can say it in its own words (its message system); message holds
   the same in English for the log. */
enum {
    HOS_COOP_PROBLEM_NONE = 0,
    HOS_COOP_PROBLEM_ALREADY_RUNNING = 1,    /* hosting or joining already: leave first */
    HOS_COOP_PROBLEM_BAD_NAME = 2,           /* longer than 16 characters */
    HOS_COOP_PROBLEM_BAD_PASSWORD = 3,       /* a space, a control character or too long */
    HOS_COOP_PROBLEM_NO_PASSWORD = 4,        /* joining an address needs the host's join password */
    HOS_COOP_PROBLEM_PORT_TAKEN = 5,         /* another program (a server window?) has the port and the next ones */
    HOS_COOP_PROBLEM_NETWORK = 6,            /* the sockets did not start */
    HOS_COOP_PROBLEM_NO_INVITE_CODE = 7,     /* no STUN answer and no router forward: LAN or VPN only (still hosting) */
    HOS_COOP_PROBLEM_UPNP_REFUSED = 8,       /* the router did not open the port (still hosting) */
    HOS_COOP_PROBLEM_RELAY_FAILED = 9,       /* the relay could not be used (still hosting) */
    HOS_COOP_PROBLEM_BAD_CODE = 10,          /* an invite or answer code that is not one, or not for this session */
    HOS_COOP_PROBLEM_NO_TARGET = 11,         /* nothing typed, or an address this PC cannot find */
    HOS_COOP_PROBLEM_HELPER_PORT_TAKEN = 12, /* the join helper's local port is taken (a Join.bat window open?) */
    HOS_COOP_PROBLEM_CLIENT_FAILED = 13,     /* this game's co-op did not start (the log says why) */
    HOS_COOP_PROBLEM_INTERNAL = 14,          /* the host thread stopped on an error (the log says which) */
    HOS_COOP_PROBLEM_SYMMETRIC_NAT = 15,     /* a hint: friends may not get through this router (still hosting) */
    HOS_COOP_PROBLEM_RELAY_JOIN = 16,        /* the relay did not let this game in: no such code or room, too many
                                                tries, a full host, or no answer */
    HOS_COOP_PROBLEM_NO_WAY = 17,            /* joining, still WAIT_HOST: no way through the routers was found after
                                                the helper's wait (both strict, or CGNAT): a VPN network is the way */
    HOS_COOP_PROBLEM_UPNP_PORT_TAKEN = 18,   /* the router did not open the port: it already forwards it to another
                                                device, or to an old address of this PC (UPnP error 718; still
                                                hosting) */
    HOS_COOP_PROBLEM_STEAM = 19              /* joining by Steam code: the Steam link said why it could not (Steam not
                                                running, a wrong code, the host gone; design-steam-relay-0144) */
};

typedef struct HosCoopStatus {
    uint32_t size;           /* the caller sets sizeof(HosCoopStatus) */
    int32_t state;           /* HOS_COOP_* */
    uint16_t port;           /* the port the server listens on (host) */
    uint16_t players;        /* players in the session (host) */
    uint8_t invite_done;     /* the STUN round is over (invite may still be empty: message says why) */
    uint8_t upnp_open;       /* the router forwards the port */
    uint8_t same_network_open;   /* host: players from a private address join without the join password (the
                                    options' same_network_open), so a line for them needs none; 0 in older modules */
    uint8_t no_invite;       /* host: this session makes no invite code (HosCoopHostOptions::invite off: local co-op,
                                a test host, a public game), so none is coming; 0 in older modules (was reserved) */
    char invite[160];        /* the invite code for friends (host) */
    char relay_code[160];    /* "<code>@<relay>" (host with a relay) */
    char answer[160];        /* the ANSWER CODE to send to the host (guest, WAIT_HOST) */
    char password[132];      /* the join password (host); show it only when the player asks */
    char message[256];       /* the last problem or hint, plain English; "" when none */
    int32_t problem;         /* HOS_COOP_PROBLEM_* for message */
    uint32_t stream_kbps;    /* host: other players' samples and poses sent in the last second, kilobits (the upload) */
    char relay_room[160];    /* "<room>@<relay>" (host with a relay room, once the relay holds it) */
    char steam_code[32];     /* host: "S-" + 13 letters/digits once the Steam link has a lobby (steam_state READY);
                                "" otherwise and in older modules (design-steam-relay-0144) */
    uint8_t steam_state;     /* host: HOS_COOP_STEAM_*; 0 (off) in older modules */
    uint8_t steam_reserved[3];
} HosCoopStatus;

/* HosCoopStatus::steam_state: the host's Steam link (squadala-steam-link, a separate program). */
enum {
    HOS_COOP_STEAM_OFF = 0,       /* not started: no Steam link program, steam = off, local co-op, a test host */
    HOS_COOP_STEAM_STARTING = 1,  /* started; asking Steam for a lobby */
    HOS_COOP_STEAM_READY = 2,     /* steam_code is the code for friends with Steam */
    HOS_COOP_STEAM_FAILED = 3     /* it could not (Steam not running...): the log says why; other ways in still work */
};

/* The module's exports (extern "C"). */
typedef int (*hos_coop_host_start_fn)(const HosCoopHostOptions *options);   /* 1: started; 0: refused (status) */
typedef int (*hos_coop_join_fn)(const HosCoopJoinOptions *options);         /* 1: started; 0: refused (status) */
typedef int (*hos_coop_host_answer_fn)(const char *answer_code);  /* the host pastes a friend's ANSWER CODE; 0: bad */
typedef void (*hos_coop_leave_fn)(void);                          /* stops what start/join began; safe when idle */
typedef void (*hos_coop_status_fn)(HosCoopStatus *out);            /* fills up to out->size */

#endif
