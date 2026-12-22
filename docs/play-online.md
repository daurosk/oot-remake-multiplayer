# Playing over the internet

For players in different places. Every player has done [setup.md](setup.md) first, with the same release. One player is the **host** (their PC runs the server); the others **join**.

## Contents

- [In the game: Host and an invite code (the Longshot kit)](#in-the-game-host-and-an-invite-code-the-longshot-kit)
- [On an emulator kit: Host.bat and an invite code](#on-an-emulator-kit-hostbat-and-an-invite-code)
- [Public games: play with anyone, no password (0.11.8)](#public-games-play-with-anyone-no-password-0118)
- [Steam: a Steam code and the Friends section (0.15.0)](#steam-a-steam-code-and-the-friends-section-0150)
- [When the invite code does not work: a free VPN network](#when-the-invite-code-does-not-work-a-free-vpn-network)
- [Without a VPN: port forwarding](#without-a-vpn-port-forwarding)
- [Advanced: relay with join codes](#advanced-relay-with-join-codes)
- [Radmin VPN step by step (and ZeroTier, Tailscale)](#radmin-vpn-step-by-step-and-zerotier-tailscale)
- [Who can join](#who-can-join)
- [Playing from the host's save](#playing-from-the-hosts-save)
- [Lobby](#lobby)
- [PvP: players hurting each other](#pvp-players-hurting-each-other)
- [Heroes vs Villains (0.15.0)](#heroes-vs-villains-0150)
- [Lifting a young player (0.13.0, row 317)](#lifting-a-young-player-0130-row-317)
- [Down but not out](#down-but-not-out)
- [Difficulty](#difficulty)
- [Your name](#your-name)
- [Your colour](#your-colour)
- [Buttons](#buttons)
- [On Longshot](#on-longshot)
- [When you are done](#when-you-are-done)
- [Does shared progress stay in my save after I disconnect?](#does-shared-progress-stay-in-my-save-after-i-disconnect)
- [Troubleshooting](#troubleshooting)

## In the game: Host and an invite code (the Longshot kit)

Host and Join are in the game's menu, **Multiplayer** tab ([setup.md](setup.md) step 5 says how to open it); there is no `.bat` file to start.

1. **The host** opens **Host**. The Host screen's first row, **Code**, shows the invite code, which is on your clipboard already. The game starts the server on UDP port `27510` by default (or the **Port** chosen in **Host** / **Settings -> Port when you host**), asks your router to open it while it runs (UPnP), makes a random join password and puts your internet address and that password in the code. Send the code to your friends in a DM (Discord, a text), never in a public channel. Press **Code** to put it back on the clipboard, and **Port** lets you change the hosting port at any time (changing it while hosting restarts hosting: friends join again with the new code).
2. **The others** open **Join a game** > **Type an address**, type the host's room name (through the relay) or address into **Type a room or address**, then **Password**, and press **Join**; a code or an address line on the clipboard joins too: **Paste code and join** on Join a game (A with a controller), or Ctrl+V on the page. A name without a dot is tried as a PC on your home network first, then as a room. The room line the host's game copies (on hosting, and with **Code**) has the join password after it (`forest-gang@relay:27530 PASSWORD`): pasted (Paste code and join, Join.bat), it joins with nothing to type. Like the invite code, it lets anyone who has it in: send it in a DM only. Over a port forward or VPN: the host's address, **Port** and **Password** (the word after the address on the host's Same network or VPN line).
3. **No connection?** Try a free VPN (Radmin VPN, Hamachi, ZeroTier, Tailscale; below): everyone joins the same VPN network, the host picks **Copy address: VPN** (or **Copy address: network**) on Your game > **Connection** and sends that one line instead of the invite code ([play-lan.md](play-lan.md#in-the-game-the-multiplayer-tab)), or the guests type that line's address, **Port** and **Password** on Join a game > **Type an address**. Or forward that UDP port (27510 by default) on the host's router to the host's PC by hand (below) and use the invite code or the address and **Port** again.

The host's settings (who may join, a fixed join password, `server_port`, `upnp`, `pvp`) are lines in `coop-options.ini` in the kit's `Squadala files` folder ([Who can join](#who-can-join)). **Leave** in the Multiplayer tab ends your session; the host's leaving stops the server.

The sections below (from "On an emulator kit") were written for the emulator kits (up to the early test release of 2026-11-12, the last with the emulator), where `Host.bat` and `Join.bat` do what the Multiplayer tab does. The network parts (the VPNs, port forwarding, the firewall, who can join, PvP, down but not out, difficulty, saves) are the same in the Longshot kit: where they say `Host.bat`, use **Host** in the game; where they say `Join.bat`, use **Join**. The places they give for files are the emulator kit's: in a 0.14.0 kit `check-hosting.cmd` is in `Tools\`, `coop-options.ini` and `server\` are in `Squadala files\`, and `collect-logs.cmd` is in the kit folder.

## On an emulator kit: Host.bat and an invite code

No router settings, no VPN, no server of ours.

1. **The host** double-clicks `Host.bat`. A few seconds later the server window shows `invite code: XXXXX-XXXXX-...` and has copied it to the clipboard. Paste it to your friends (a private message, not a public channel).
2. **The others** double-click `Join.bat`, paste the invite code and press Enter. A second window opens, the **join helper**: keep it open while you play. Nobody types an address or a password.
3. If the helper says `the host's server answered directly`, the game connects by itself. If instead it shows an **ANSWER CODE** (also copied to the clipboard), send it back to the host. **The host** pastes it into the server window (right-click pastes) and presses Enter. Within a few seconds the helper says `the way through both routers is open` and the game connects.

What Host.bat does for this, by itself:

- It makes a **new random join password** each time it starts (20 letters, 100 random bits) and puts it in the invite code, so nobody has to type it. If you set your own `server_password` in `coop-options.ini` (at least 6 characters, from 0.15.0: a shorter one falls to guessing; the server, Host.bat and the game's Host refuse it, while joining an older host's shorter one still works), that one is used instead (an empty `server_password =` line is the same as none: a new random one). **With a room name** (`relay_room`, or Settings > Hosting > **Room name**) the password is made once and kept for that name (`kept_password` and `kept_password_room` in `coop-options.ini`), in the game's Host and in `Host.bat`, so a friend's **Join again** works after you start again. Another room name gets a new one. For a new one with the same name: press Enter on an empty **Change join password** in the game, or delete the `kept_password` line. **Every session has a join password**: the server does not start without one. Hosting from the game, you can change it while you host: the pause menu, System, Multiplayer, Hosting, **Join password**, **Change join password** (the list on the right turns into typing keys: Letter, Delete, OK, Cancel; the PC keyboard types too). Players who join after that need the new one; players already in stay in (one who drops gets back in on its own, with the password it joined with), and the invite code is made again with it: copy the new one from the Hosting page.
- With the join password the **game traffic is encrypted** (X25519 and XChaCha20-Poly1305, from the password and the join messages; the password itself is never sent). Someone on the path (a shared Wi-Fi, a VPN, a relay) can neither read nor change it. The co-op panel's first line ends in `, encrypted`. Every session is encrypted: there is no plain mode, and a game does not join a server that does not encrypt.
- It asks your router to **forward the game's UDP port** (UPnP) while the server runs; see [Let the router forward the port](#let-the-router-forward-the-port-upnp). Many routers have UPnP off; the invite code then still works for most friends through the answer code.
- It asks a free public **STUN server** (Google's `stun.l.google.com`, then Cloudflare's `stun.cloudflare.com`) which internet address and port your router gives the game's port. That address goes into the invite code.

**Keep the invite code among friends.** It contains your internet address and the join password: anyone who has it can join while your server runs. It stops working when the server window closes, and Host.bat makes a new one each time (with a room name the password inside stays the same, so an old code can work again while you host: change the password to shut it out). It is never written to the server's log or into `collect-logs` output.

**The host's game closed or crashed?** Leave the server window open and start `Host.bat` again: it says `Your server is still running: joining that session again as the host` and starts only the game, with the same join password and invite code. Your friends stay connected and you are player 1 again. Only closing the server window ends the session.

**Privacy:** the STUN server sees your internet address (as every website you visit does), nothing of the game. To not use it, write `invite = no` in `coop-options.ini`; `stun_servers = name:port, ...` picks other ones. The friend's join helper asks the same servers.

**Windows Firewall:** the first time the server runs, Windows may ask whether `coop_server.exe` may use the network. For the answer-code way nothing more is needed (Windows lets in the answers to what the server sent). If friends should connect directly through a UPnP forward, allow it for the network you are on, or run the rule `check-hosting.cmd` prints.

### Emulator kit troubleshooting

For the emulator kits only (up to the early test release of 2026-11-12).

| What you see | What to check |
|---|---|
| The panel stays on `connecting` (Join.bat says "Not connected yet") | Wrong address: the host reads it again from the server window's "Give your friends ONE of these" box. Is the server window still open? The host runs `check-hosting.cmd` and does what it prints. With a VPN: are you both online in the same VPN network? With port forwarding: the router rule is UDP, not TCP, and points at the host's Same-house address. |
| `refused: name taken` | Another player uses that name, or you restarted after a crash and the server still holds it: wait a few seconds, or run `play.cmd change` and pick another name. A join made in the game (the title, the Multiplayer tab, Nucleus's "Join a game on this network") asks again for 12 seconds, then joins as "Name (2)" for that session ("(3)" and on if that is taken too; the saved name stays). |
| `refused: another co-op version` | You and the host run different co-op releases (older and newer are never let play together): the older kit runs `Update.bat` ([setup.md](setup.md#updating)). The host's server window says which release each side has. |
| `refused: wrong protocol version` (or a game build mismatch) | Not everyone has the same release: everyone runs `Update.bat` in their kit, the host too ([setup.md](setup.md#updating)); the server's window says which side is older and which release that is (the host's kit names it). Everyone also needs the same game version (`coop: game build ...` in the log). |
| `connection lost; reconnecting` | The host's connection dropped or the server window was closed. It reconnects on its own when the server is back. |
| High ping (over about 150 ms) or the others jump around | Distance or a slow connection. With a virtual LAN, try port forwarding instead. Close downloads and streams. |
| The others show as a dot, not as Link | You have no puppet pack yet ([setup-emulator.md, step 4](setup-emulator.md#4-the-puppet-pack)), or they are in another area. |
| Something else | Close the game, run `collect-logs.cmd` in the kit folder, then type `/bugreport` on the [Squadala! Discord](https://discord.gg/GwtRKAqng5) with a short description and the zip attached, never on a public issue. Addresses in it are masked. |

The log is `emulator\user\log\eden_log.txt`; the co-op lines start with `coop:`. The server's log is in the host's `logs\` folder.

### When the invite code does not connect

- `answer code not used: ...` in the server window: the line says why (a letter wrong or missing, an answer older than 10 minutes, or one made from an old invite code). Ask for a new answer code: closing the join helper and starting Join.bat again makes one.
- The helper keeps waiting and after 3 minutes says **No way through the routers was found**: both routers change the port for every address (symmetric NAT), or a provider shares one internet address between many homes (CGNAT). That happens on some mobile and dorm connections. Use a [free VPN network](#when-the-invite-code-does-not-work-a-free-vpn-network) (always works), or the host forwards the port by hand ([port forwarding](#without-a-vpn-port-forwarding)).
- The server window says `no invite code: no STUN server answered`: the PC has no internet, or a firewall blocks UDP. Same help as above.
- The server window says `your router gives every address its own port (symmetric NAT)`: the answer-code way will probably not work for this host; a VPN will.

### How the invite code works (design note)

- **Invite code** (`server/nat_codes.hpp`): a kind and version byte, the host's internet IPv4 address and port, the join password (a made password packed in 13 bytes, or your own as text) and the first 4 bytes of its SHA-256, written as letters from 32 that cannot be mixed up (no I, O, 0, 1) in groups of five. A mistyped or missing letter is caught by the checksum; a code from a newer version says so. It is made only with a join password, and only for a real internet address. Join.bat reads it in `tools/release/kit/scripts/invite.ps1`; both sides are tested against the same codes.
- **STUN** (`server/stun.hpp`, RFC 5389): one Binding request from the game server's own UDP socket (the join helper uses its own socket the same way), so the address in the answer is the one friends' packets reach. Only an answer from the server we asked, with our 96-bit transaction id, is used, and every length in it is checked before it is read (unit tests with every shortened copy and 20000 random answers). When two STUN servers see different ports, the window warns about symmetric NAT.
- **Direct try:** the join helper sends signed probes to the invite address for 3 seconds. The server answers a probe only when it is signed with the join password, and its answer is no bigger than the probe.
- **Answer code:** the helper's internet address and port (from STUN), a random 8-byte nonce and the time, signed with HMAC-SHA256 under a key made from the join password (truncated to 8 bytes), plus a 2-byte checksum. The server takes it only when the signature is right, it is at most 10 minutes old, and the address is an internet address. A stranger cannot make the server send packets anywhere: it only punches toward an address in a signed answer code that the host pasted.
- **Punches** (`server/punch.hpp`): 72-byte datagrams starting with `OCP` and version 1 (ENet never sends that), with the type, the nonce, the time, both addresses and an HMAC-SHA256 over all of it. The key is HMAC-SHA256(password, "oot-coop nat punch v1"), so it is never the same as a join proof. The server drops a punch that is unsigned, more than 60 seconds off its clock, or for a nonce it was not given; it checks at most 10 datagrams a second from one address and 100 from all before it computes any signature. After the host pastes an answer code, the server punches toward that address 5 times a second for 10 seconds, and answers that helper's punches (toward the answer code's address, never toward the sender) for 10 minutes. Both routers then let the other side's packets in, and ENet connects over the same ports; the helper forwards the game's datagrams between 127.0.0.1 and that socket.
- The game, the join password check, the 5-wrong-passwords block, the half-open limit and `server_allow` are unchanged: the punch only opens the way. A port scan finds nothing new: without the password the server answers no punch.
- Tests: `tests/server/nat_test.cpp` (codes, STUN, punches, the host's rules: every mistyped letter, forged and stale codes, a stranger without the password gets nothing, rate limit, punches only toward the answer address), `tests/server/nat_loopback_test.cpp` (a real server, the join helper, a fake STUN server and an ENet game over 127.0.0.1: answer code, punches, the game reaches the server; a helper with another password never gets a punch back; the direct way), `tools/release/tests/hosting_test.ps1` (Join.bat's reader, the defaults, UPnP and the invite need a password). 127.0.0.1 has no routers: a real two-network test is still to do.

## Public games: play with anyone, no password (0.11.8)

Every game is **private** unless you choose otherwise: friends join with your code or room name and the password.

**Host a public game.** On the Multiplayer tab's **Host a game** page, set **Who can join** to **Anyone (public list)**. A ready room name is
offered (like `forest-4821`); change it if you like. Then **Start hosting**. Your game shows in **Public games** for
everyone with the kit, and they join with one press, no password. Your choice is remembered (`public_game = on` in
`coop-options.ini`, which Host.bat uses too). While you host, Your game > Who can join says which kind of game it is; a change
applies at your next Host.

**The official public game.** **Official public game** is always first in Public games: an always-on server
with no host game (the first player in hosts its progress). The mark is signed: a room that only has the same name
never shows it. See docs/official-game.md.

**Join a public game.** Open **Join a game** in the − menu's **Multiplayer** tab, then **Public
games**, the list of the games on the game list (the kit's relay). A public game says *Public game, Players 2/8*: press it to
join. A private one says *Needs the host's password*: pressing it opens Join with the room typed in and the password
field chosen. If nothing is listed it says *No public games right now*; if the list cannot be reached it says so and
what to do.

**A randomizer game says its seed (0.12.0, row 281).** A host playing a randomizer seed is listed with it: *Public
game, Players 2/8, Randomizer N2BTEYKM (keysanity)* (the seed word and the host's settings: its preset, or the start of
its `OOTRR1-` settings string). Pick a game on the seed you play, or join any: a player on another seed is held out of
the host's world until it plays the host's seed (docs/mods.md). A game without a tag plays the base game. The tag
needs a relay of 0.12.0 or later (relay messages `ROOM_TAG` 0x0A, `LIST_TAGS` 0x15, `ROOM_TAGS` 0x94); an older
relay drops it and the list shows no tags.

**More games than fit: pages.** Every list of games turns its pages the same way (row 264): **ZL** the page before,
**ZR** the page after, round at both ends (ZR on the last page goes to the first). The list says it pages only when it
does: on the - menu's lists (Join a game > Public games or Games near you) the heading says **Page 2/3** with the game's own ZL and ZR button icons
either side of it (your own controls' buttons or keys), and on the title's Join a game the line under Back says
**Page 2/3 (ZL/ZR)**. In the − menu (Multiplayer tab, Join a game, a list) a
**Page < 2/3 >** row above the games turns it with Left and Right (or A), the same round.

**What a public game keeps safe** (the host's side):

- **Your address stays hidden.** A public game is reached only through the relay: no router forward, no invite code,
  no answer codes, no same-network line and no same-network announce, and its game port listens on 127.0.0.1 only.
  The list holds the room name, the players and the version, never an address. Every player through the relay comes
  from the relay, so no player sees another's address either.
- **The traffic is still encrypted.** The join password of a public game is made from its room name (anyone who sees
  the list knows it), and the traffic keys still mix in a fresh key exchange per player. A private game can never use
  a password of that shape, so a public game's password never opens a private one.
- **Older kits are never sent the public password.** A public game is marked on the list (its version has the public
  bit); a listing without the mark is treated as private, so an older host's wrong-password count is never touched.
- **You stay in charge.** Kick, ban and mute (voice and chat) are in the Lobby tab. **A ban is kept and follows the
  player, their PC and, where Steam proves it, their Steam account, so a new name, a new key or a fresh copy of the kit
  does not get them back in.** `coop-banlist.txt` beside `coop.ini` holds your bans. The Lobby tab's **Banned players**
  page lists them by name and day (never an id or an address, so it is safe on a stream) and **Unban** lifts one at once,
  no restart; **Turned away** lists who the list kept out today, with **Let in anyway** for someone it took by mistake (a
  housemate on a banned player's PC). `/bans` in your chat lists them too and `/unban N` lifts one (or delete its line). Someone on the same network as a banned player is asked about in a
  private game and kept out of a public one for 30 days. **Someone who changes the program itself can look like a new
  player.** To recognise PCs, the game makes a scrambled PC id from two of Windows' and the board's own ids, different
  for every host you join, banned or not; a host sees only that value, never your PC's id, address or Steam account.
  Keep `coop-host-key.txt` with the list: without it (a new PC) your bans stop knowing the players (their names stay);
  the kit carries both to a new version. **After your first ban the game asks you before it lets in anyone you have
  not played with** (10 minutes together, or Let in always): a friend you played with joins at once; a new player, or
  an older version of the game (it cannot prove who it is), waits for **Let in** as with Approve joins, and the chat says
  why. `coop-known.txt` beside `coop.ini` keeps who you played with; no older file knows that, so in the first days
  after the update a friend from before is asked once (the chat line says so). Settings > Hosting > **Ask about new
  players** (also under Approve joins on Your game > Who can join) turns it off. A host busy in a fight is
  reminded once; with no answer in 10 minutes the player is told the host did not let them in and can try again. The
  most players (Players) work as in a private game. The server limits each player's message rate.
- **Each new player waits for your answer.** A public game asks you about every new player (**Approve joins**, on by
  default for public games: Host a game, the title's Host page, or `public_approve_joins = off` in `coop-options.ini` to
  let them in at once; Host.bat passes `--open-joins` then). Its password is public, so without this a stranger would be
  in with no step of yours. The banner and the Lobby tab's **Let in** page show who asks; `/allow` and `/deny` answer. A
  player you let in once, a rejoin after a dropped connection and your own game are never asked about. The official
  public game (`--dedicated`, no host to answer) lets players in at once. A guest's game adds one split-screen player at
  most (`SessionConfig::max_guest_seats`), so a stranger cannot fill the room; your own game adds as many as it holds.
- **Guests cannot touch your files.** No player writes a file on your PC or runs a command there, and every message is
  size- and bounds-checked before it is read (`tests/protocol/codec_test.cpp`, `tests/protocol/fuzz_test.cpp`). What
  players *can* change is the shared progress co-op shares (flags, items, opened chests), as in any co-op game, and that
  lands in the save you host from: host a public game from a multiplayer save you don't mind (see "Solo or
  multiplayer saves" below).
- **Nothing of your PC is shown.** The list shows the room name (Host.bat and the game list it under that, not your
  player name or PC name); collect-logs masks user and PC names.

Not there yet (said plainly): a ban made by name only (a player without a key) is not kept after the session; there is
no server-wide block list or report button; chat has the per-player rate limit but no word filter.

## Steam: a Steam code and the Friends section (0.15.0)

With Steam open on both PCs, a friend can join through Steam instead of an invite code. Nobody's internet address
reaches anyone: Valve's relays carry the game between the PCs.

- **Host**: Host a game as usual. With Steam open, the Host page shows a **Steam code** row first (`S-` and 13 letters
  or digits), above the usual Code. Press A on it: the Steam code and your join password go on the clipboard. Send it
  to a Steam friend.
- **Join**: Join a game > Paste code and join takes a Steam code like any code. Or open **Friends** (the first list,
  above Public games and Games near you): every co-op game a Steam friend has open, named after its host ("Saria's
  game"). A friend's public game joins at once, no password; any other asks the host's join password, then Join. On a
  list, the **Section** row on top flips between Friends, Public games and Games near you with Left and Right. The
  title's Browse games lists your friends' games first too (marked Friend). A friend's public game is in both Friends
  and Public games.
- The join password, Approve joins and everything else work as with an invite code. Players with Steam and without it
  can be in one game: friends without Steam use the Code row.
- Only Steam friends can use your Steam code (Steam keeps the game to friends). That goes for a public game too:
  everyone else joins it from Public games.
- **Steam friends only**: Host a game > Who can join has a third value with Steam open: **Steam friends only**. Your game
  then shows only in your Steam friends' Friends section, and only they get in (your game checks your own Steam friends
  list; anyone else with the code is turned away: "this game lets in only its host's Steam friends"). They still type
  your join password. There is no invite code, network address or public list for it: the Host page shows the Steam
  code, the password and the players. Steam must stay open: if the Steam link stops, the game goes on for those in it,
  but nobody new gets in until you host again. A friend who is Invisible on Steam, or has Steam closed, does not see it.
  Host.bat does not host it (`friends_only = on` in `coop-options.ini`): host from the game's Multiplayer menu.

**Steam first, by itself**: joined by a room name or from Public games, and both of you have Steam open? Once you are
in, your game opens a second way to the host through Steam and plays over it; the room on the relay stays connected
beside it. If Steam gets worse or stops (Steam closed, a lost line), play goes on over the relay by itself, and back
over Steam once it is good again. Joined with an invite code, an address or on the same home network, your game keeps
that straight way first and uses Steam only when it is quicker. Two guests with Steam in the same place also send their
movements straight to each other through Steam instead of through the host. No address is shared. The official public game has no host with Steam, so your way to its server stays on the relay; but two
players there who both have Steam open, in the same place, send their movements straight to each other over Steam (and
back through the relay by themselves if Steam stops). Your game tells the server your Steam id there only once it can
link this way. Without Steam everything works as before.

**What it costs**: in any game, public ones too, the games of players who both have Steam open learn each other's Steam
id (the number of your public Steam profile, not your address). The game never shows it, but a changed program could
read it, so a stranger in a public game could find your Steam profile. To avoid that, answer **No** to "Use Steam?" (or
turn off **Settings > Use Steam**): you then play over the relay as before (and have no Steam code).

**Use Steam?** Nothing of Steam starts until you say yes. The first time you open **Host a game** or **Join a game** (or
join a Steam code), the game asks once: **No** (also B) or **Yes**. The answer is kept in the kit's `coop-options.ini`
(`LICHII_COOP_STEAM = on` or `off`) and survives updates; **Settings > Use Steam** changes it at any time. With No
(and before you answer): no Steam link starts, Join a game has no Friends section, Who can join has no Steam friends
only, and your game never offers a Steam way, so other players' Steam falls back to the relay or direct way for you.
Passwords, rooms, invite codes, addresses and LAN all work as before. Kits that used Steam before 0.15.1 ask once too;
a kit that already had `LICHII_COOP_STEAM = off` counts as No.

What you need:

- Steam open and signed in, on both PCs. The kit carries the Steam link (`squadala-steam-link`, a small program of its
  own beside the co-op module). It uses Steam's free test app **Spacewar** (App 480), which you do not need to
  install: the kit carries Steam's library. If the Steam code row says **Off**, open Steam, sign in and host again. (Only
  when the library is missing, as in a test kit: install Spacewar once from Steam, `steam://install/480`.)
- Steam's library in the kit (`steam_api64.dll`; Linux: `libsteam_api.so`) is Valve's, shipped under the Steamworks SDK
  agreement; only the separate Steam link (MIT) loads it, never the co-op module.
- Your Steam friends see you "Playing Spacewar" while you host, while you are in a game (however you joined it, public
  ones too), and while you look at the Friends list (or the title's Browse games). It ends with the
  session, or about 15 seconds after the list closes.
- Your yes to "Use Steam?" (**Settings > Use Steam**). Off: no Steam rows, nothing of Steam starts.

**Steam Deck**: in Game Mode, Steam may not let the game's Steam link in as Spacewar (the Steam code row says **Off**).
Then switch to Desktop Mode, open Steam there, and start Squadala from Desktop Mode: the Steam code works there.

Solo play never starts anything of Steam: only Host, Join with a Steam code, or the Friends list do.

## When the invite code does not work: a free VPN network

1. **Everyone** installs [Radmin VPN](https://www.radmin-vpn.com) (free, no account). The host clicks **Network > Create network**, picks a name and a password, and sends both to the others; the others click **Network > Join network** and type them in. ([Hamachi](#hamachi) works the same way.)
2. **The host** double-clicks `Host.bat`. The server window shows **Give your friends ONE of these**, with the **Over Radmin VPN** address (`26.x.x.x`) first, and has already copied it (the invite code replaces that copy a few seconds later; copy the address from the window then). Send it with the join password: the window shows it as `Join password for this session: ...` (only in the window, never in the log), or set your own `server_password`.
3. **The others** double-click `Join.bat`, paste that address and press Enter. Join.bat says when you are connected.

**Hosting from Longshot's Multiplayer tab on a VPN (or in the same house)?** Co-op on Longshot has its own tabs in the game's **−** menu: press **F1**, or **−** and then **R** to **Multiplayer** (then **Lobby** and **Mods**). (On the title screen **−** opens the same co-op rows.) Its **Commands** page (Settings > Controls > Commands) lists the chat commands and the key that opens the chat (every command the game takes: `/teleport`, `/tp`, `/pvp`, `/dbno`, `/difficulty`, `/kick`, `/ban`, `/mute`, `/unmute`, `/allow`, `/deny`; a unit test keeps the page and the game's commands the same); **Settings** changes that key (You > Chat key), and picks which controller the game reads (Controls > Controller).

1. **The host** chooses **Host a game** > **Start hosting** on the Multiplayer tab, then **Your game** > **Connection** > **Copy address: network** (friends in the same house) or **Copy address: VPN** (friends on Radmin VPN, Hamachi, ZeroTier, Tailscale or WireGuard with you). The game shows one line and has copied it: on the same network just the address and port, for example `192.168.1.20:27510` (no password: the host lets its own network in without it), else, for example on Radmin VPN or Hamachi, `26.12.34.56:27510 abcdefghijklmnopqrst` (a space, then the session's join password). **Copy address: VPN** finds the VPN program's network card by its name and uses its address (Radmin VPN `26.x.x.x`, Hamachi `25.x.x.x`, Tailscale `100.x.x.x`, ZeroTier and WireGuard whatever they give); with no VPN running it says **No VPN found**.
2. The host pastes that line into a chat with the friends (Ctrl+V). It holds the join password, so keep it among friends.
3. **The others** choose **Join a game** on the Multiplayer tab and press **Paste code and join** with the line copied (or Ctrl+V on the Join page). Nothing else to type.
4. If Windows asks about the firewall on the host's PC, allow the game on private networks.

The invite code is for friends over the internet: it holds the host's internet address, which often does not work from inside the same house. **Code** on the Host page brings the invite code back (A copies it).

Nobody touches a router. Only people with the network password can reach the server. If the others cannot connect, the host runs `check-hosting.cmd` in the kit folder while the server window is open: it prints exactly what is wrong and the command that fixes it (usually one firewall line for Radmin addresses; it changes nothing by itself).

## Without a VPN: port forwarding

Only if the host can change their router and has a public IP address (no CGNAT: your router's WAN address is the one [api.ipify.org](https://api.ipify.org) shows and does not start with `100.64.` to `100.127.`). Anyone on the internet who learns your address can try to connect, so do the safety steps too.

**Host:**

1. Start `Host.bat` once and read the server window: the **Same house** line is your PC's address (for example `192.168.1.20`), the **Over the internet** line your public address.
2. On your router's settings page (often `192.168.1.1`; the address and password are usually on a sticker on the router), under **Port forwarding**, add: protocol **UDP**, port **27510**, to your PC's Same-house address.
3. **Safety:** ask the others for their public address (they open [api.ipify.org](https://api.ipify.org)) and put them in `coop-options.ini` beside `Host.bat`: remove the `#` in front of `server_allow` and write, for example, `server_allow = 81.2.3.4,82.5.6.7`. Then nobody else can join ([Who can join](#who-can-join)). Keep the **join password** on (Host.bat makes one each time unless you set `server_password`; the server window shows it): give it to the others with the address, or send the invite code. Their addresses can change; the password still keeps strangers out when you have to widen `server_allow`.
4. Run `check-hosting.cmd` while the server window is open and run the firewall command it prints under **Over the internet with port forwarding** (in Command Prompt as administrator). It allows only `coop_server.exe`, and with `server_allow` set only those addresses. It applies on networks Windows calls Private: if the check says your home network is Public, switch it to Private as it says.
5. Close and start `Host.bat` again, and send the **Over the internet** address and the join password to the others.

**Others:** double-click `Join.bat` and paste the host's address.

**When you stop playing:** delete the port forward on the router and the firewall rule ([When you are done](#when-you-are-done)). Your public address can change from time to time: read it again in the server window before each session.

### Let the router forward the port (UPnP)

Instead of step 2, the server asks the router itself: Host.bat does this by default (`upnp = no` in `coop-options.ini` turns it off). It maps only the game's UDP port, only to this PC, with a 10-minute lease renewed while the server runs, and removes it when the server stops or its window closes. Every session has a join password, which is what keeps strangers out of the open port (`server_allow` alone would not be enough: it opens your PC's port to the whole internet while the server runs). The server window then says in plain words what happened, and the server log keeps the line:

- `UPnP: the router now forwards UDP port 27510 to this PC (192.168.1.20) for 10 minutes at a time, renewed while the server runs` and your internet address for the others. The forward is removed when the server stops or its window closes; after a crash the router drops it within 10 minutes. Some routers only take a permanent forward: then the window says `until the server stops` and, because after a crash such a forward stays until you remove it by hand, to remove it in the router's page if the server crashes. A renewal asks the router while the server runs; a router that does not answer holds the server up for at most a second each time (then it tries again a minute later).
- `router forward: ... PCP / NAT-PMP`: when UPnP does not open the port, the server asks the router the other two ways routers take (PCP and the older NAT-PMP, used by Apple and many other routers), under the same switch (`upnp = no` turns all three off). Same rules: only the game's UDP port, only to this PC, a 10-minute lease renewed while the server runs, removed when it stops. The router may give another outside port; the invite code then holds that one. The line says `the router now forwards UDP port ... (PCP)` or `(NAT-PMP)`.
- `no router answered`: UPnP, PCP and NAT-PMP are off on the router (many have them off, some players turn them off on purpose: Host.bat never turns them on for you). Forward the port by hand (step 2) or use a VPN.
- `the router's own internet address is 100.x / 192.168.x / 10.x`: your router is behind your provider's (CGNAT) or another router; no forward on it can let anyone in. The invite code may still get through with an answer code; otherwise use a VPN.
- `UPnP: could not forward UDP port 27510: the router already forwards it to another device (or to an old address of this PC)` (UPnP error 718): an old forward, by hand or for an earlier address of this PC, holds the port. The server window then says `the router did not open the port: it already forwards it to another device`, the Host page says `Your router already forwards this port to another device: remove that in its settings.` and the pause tab's port row says `UDP 27510 forwarded elsewhere`. Remove that forward on the router's page, or use another port. When PCP or NAT-PMP still opens the port, this is not shown.

The firewall rule (step 4) is still needed, and stays your choice: the kit prints it and never adds it.

## Advanced: relay with join codes

Off, and not needed for most players: the invite code above does the same without a third PC. For hosts who cannot open a port at all (CGNAT, a dorm or a phone hotspot) and players who do not want a VPN. Someone whose UDP port is reachable from the internet runs a **relay**: a friend who has forwarded a port, or a small rented server. Nothing is hosted by this project and no other service is used.

1. **Relay owner:** run `start-relay.cmd` in a kit (or `coop_server --relay` on any PC with the server). It listens on UDP port **27530**: forward that port and allow `coop_server.exe` in the firewall as in [Without a VPN](#without-a-vpn-port-forwarding). Give the hosts your address. Optional: `start-relay.cmd --relay-key-env NAME` with a host key in that environment variable, so only hosts with the key can use it.
2. **Host:** in `coop-options.ini` remove the `#` in front of `relay =` and write the relay's address (`relay = relay.example.net:27530`; `relay_key =` if the owner gave you one). Start `Host.bat`. A few seconds later the server window shows `relay: join code ABCD-EFGH. Give your friends ABCD-EFGH@relay.example.net:27530` and copies it. Your router needs no change: the server connects out to the relay. A **join password is required** (`server_password`): without one Host.bat does not use the relay and says so. The join code only finds your server; the password is the lock. `server_allow` does not help here, because every guest through the relay reaches your server from your own PC (127.0.0.1).
3. **Others:** double-click `Join.bat` and paste the whole `ABCD-EFGH@relay...` text. Join.bat sends the code to the relay, says `Join code accepted`, and the game connects through the relay. Next time Enter offers it again; the code changes each time the host starts the server.

**A room name instead of a code** (issue 261): the host also writes `relay_room = forest-gang` in `coop-options.ini` (3 to 24 letters, digits, `-` or `_`), or sets it in the game: Settings > Hosting, **Room name** (and the relay itself, **Relay**, which writes `relay =`). The server window then says `room "forest-gang" is yours` and copies `forest-gang@relay.example.net:27530`; friends type that into Join.bat, in any case, and it stays the same every session. The room is the host's while the server runs and is free again 30 seconds after it stops; if someone else holds it, the window says so and tries again every 30 seconds. Like the code, the name only finds the server: the join password is still the lock. A relay from before room names does not answer them (Join.bat says so); join codes still work there. In the game itself: the Multiplayer tab's Host uses the same `relay` and `relay_room` lines and shows `Room forest-gang@...` in its lines; friends type `forest-gang` in Join a game > Type an address's **Type a room or address** (the relay set in their Settings, or the whole `forest-gang@relay.example.net`; with the host's join password), and the game asks the relay to let it in, then connects through it. Before that it looks for a way straight to the host (the direct way, below): the relay passes the game's answer code to the host's server, so nobody pastes codes by hand, and when the routers let it through the game plays directly with the host and the relay only found it; otherwise it goes through the relay as before, a few seconds later. A public game always goes through the relay. A name that could also be a join code (8 code letters, like `lake-gang`) is tried as a code first, then as a room.

**The relay's room list** (off unless the host asks): a host with a room name can also put the room on the relay's public list, so players can pick it from a list instead of typing its name. `coop_server --relay-list` (with `--relay-room`) lists it under the room name, or `--relay-list NAME` under a name the host picks (never their account or player name unless they type it), with the number of players, the most it takes and the co-op protocol version. Never the join password: a player who picks a room from the list still needs it from the host. The room leaves the list when its host stops or goes quiet. In the game, the − menu's Multiplayer tab has it under **Join a game**: **Public games** lists the rooms of the kit's `relay` (asked only while that list shows, every 10 seconds; the name shown, then the room name in brackets when that is another; a room picked there fills in Type an address with its name), and **List my room: On** (Settings > Hosting) (`list_room = on` in `coop-options.ini`) puts the host's own room on the list while it hosts with `relay_room`. `list_name = Saria's forest` in `coop-options.ini` picks the name shown; without it the list shows the room name. A game that never opens that list asks the relay nothing for it, and a host without `list_room` sends no listing.

**Trade-offs:** the relay owner sees every player's address and when and how much you send. The game traffic itself is encrypted with the join password, so the relay cannot read or change it (docs/protocol.md, "Encrypted traffic"). Each packet takes the detour through the relay, so the delay is the host-relay plus relay-player delay. Pick a relay near all of you, run by someone you trust. All relayed players share one address on the host's server (127.0.0.1), so its per-address limits are shared too: when one of them types a wrong join password 5 times, every new relayed player is turned away for 60 seconds (players already in stay in), and at most 4 can be connecting at the same moment.

### How the relay works (design note)

- The relay is `coop_server --relay` (`server/relay.hpp`): one UDP port, its own small messages (`server/relay_wire.hpp`, all starting with `OCR` and version 1) next to the game's plain ENet datagrams. No game code changes: the game talks ENet to the relay's address as to any server.
- The host's server with `--relay-via` (`server/relay_link.hpp`) sends **REGISTER** with a random 64-bit session token and gets a **join code**: 8 letters from 32 that cannot be mixed up (no I, O, 0, 1), 40 bits. A **KEEPALIVE** every 5 seconds keeps the code and the host's router path open; 30 seconds of silence ends the code. The token, not the address, says it is the same host, so a router that renumbers the host's port does not break it. A **BYE** on stop ends the code at once.
- A guest's Join.bat sends **LOOKUP** with the code. A right code lets that guest's internet address send to that host for 30 minutes after its last packet; datagrams from addresses without a code are dropped unread. Each guest port is a **flow**: the relay wraps its datagrams for the host's link, and the link gives each flow its own UDP socket on 127.0.0.1, so the server sees every guest as a separate player at 127.0.0.1 (with `server_allow` set, 127.0.0.1 is let in). The relay lets in an **address**, not a person: anyone else behind the same internet address (CGNAT, a dorm, a hotspot, an office) can reach the host for those 30 minutes without the code. So the code only finds the host, and the server never starts without a join password: the password is the lock.
- **Room names** (issue 261, the relay's part; the Join page's comes next): a host's server with `--relay-room NAME` sends **REGISTER_NAME** (the token, the key and the name) instead of REGISTER and gets its join code and the room name (**REGISTERED_NAME**). A room name is 3 to 24 letters, digits, `-` or `_`, compared without case (`Forest-Gang` and `forest-gang` are one room). It is the session token's, like the code: kept across a renumbered port, freed at BYE or after 30 seconds of silence, so a host that restarts within 30 seconds may see "another host has this room name" once and gets it on the next try (every 30 seconds). Another token asking for a held name is refused (**name taken**); a name that is not one is refused too. A guest sends **LOOKUP_NAME** with the name and is let in as with LOOKUP. Wrong names and wrong codes count together in one window per address, judged by the answer (design-relay-lockout-shared-address-0145): the same wrong one again counts once; after 10 different wrong ones in 10 minutes further wrong ones get "slow down" while a right code or name still gets in; after 30 different ones the address waits for the window's end, right ones too. So nobody can walk a list of guesses, and other people's typos on a shared address (a house, a school, a mobile network) cannot cost you a right code. The name only finds the room, as the code does: the join password stays the lock. These are three new kinds under the same `OCR` version 1: an older relay answers them with nothing (a host with a room name then says the relay may be too old), and hosts and guests with join codes work with either relay.
- **The room list** (three more kinds under the same `OCR` version 1): a host's link with a room and a listing (`--relay-list [NAME]`) sends **LIST_ROOM** (the token, listed or not, players, most players, protocol version, the name shown: 1 to 32 bytes of UTF-8, no control characters, the room name unless the host gave one) with each keepalive, so a restarted relay has it back within 5 seconds and the players' number stays current. The relay lists a session only while it holds a room name (a join code alone is never listed) and fills in the room itself; a listing from a token it does not know is refused (unknown session), so the link registers again. Anyone may send **LIST_ROOMS** (the place to start from, padded with zeros to 512 bytes) and gets one **ROOM_LIST** page: the total, the start and the rooms from there that fit 1400 bytes (about 20), newest listed first, at most 50 in all. Each entry is the room name, the name shown, players, most players, protocol version and a flag for "a join password is needed" (always set: every session has one). The password, the join code and the host's address are never in it. Two limits keep the list from being a weapon: an ask must be padded to 512 bytes and a page is at most 1400, so a forged sender address gets less than three times what was sent, and one address gets 30 pages a minute (more get no answer). Listing has limits of its own, per address: 30 LIST_ROOM a minute (a link sends 12, and an address holds at most 2 hosts) and 6 rooms put on the list in ten minutes, a room taken off and listed again counted each time (or it could go back to the top as often as it liked). More are ignored, not answered: the room stays as it was, or off the list, until the window is over. The room leaves the list at BYE, after 30 seconds of silence, or when its host sends LIST_ROOM with listed 0. An older relay answers none of the three: the list stays empty there and everything else works.
- **The direct way** (issue 261's last step; four more kinds under the same `OCR` version 1): a game that joins by room name or join code first asks for a way straight to the host, so the relay only carries the game when there is none. Its join helper asks a STUN server for this PC's internet address and makes an answer code (as Join.bat's does, signed with the join password), and the game sends it with the room or code: **DIRECT** (by: 0 code, 1 room; the code or name; the answer code, 16 to 96 code letters or `-`). The relay passes it to that host's link with a ticket number (**DIRECT_ANSWER**: the token, the ticket, the answer code). The host's server checks it as a pasted one: only a code made with the join password starts its punches toward the guest, and only then does the link answer with the host's internet address (**DIRECT_REPLY**: the token, the ticket, the address and port, or address 0 when it did not take the code). The relay passes that back to the guest (**DIRECT_FOUND**: a lookup result, the address and port). So a room name alone never shows anyone the host's address: the guest needs the join password for it, as it does for an invite code. The room shows before the host's server knows its own internet address (its STUN round takes up to 3 seconds): an answer code that comes in that time waits for it, at most 5 seconds and at most 8 at once, instead of being turned down, and the guest's resends keep their one ticket. The host's log says the outcome, never an address: `coop: host: direct way: guest let through, after N ms` or `coop: host: direct way: no, <another join password | code too old or a PC clock is off | no internet address here | unreadable code>`. Problem reports keep these lines in their own section, "Ways to the host", and never count them as problems. The guest's helper then tries the host directly and through both routers; the game connects through it once the way opens. The guest's log says the outcome, never an address: `coop: join: direct way: result <straight | punched | none: REASON>, N ms`. No answer in 6 seconds (an older relay or host), address 0, or no way open 8 seconds after the reply: the game goes through the relay as before. A host in the same house is reached on this PC or the local network when its router does not loop its own internet address back (the probes go there too, as for an invite code; the local network only with a long or made join password). A direct way that dies (nothing back from the host for as long as the game's client waits before it calls the link lost: 10 seconds while connecting, 30 once in) goes to the relay: the helper asks the relay to let this PC in and sends there from then on, on the same 127.0.0.1 port, so the game reconnects by itself as after any drop (`coop: join: direct way: silent N s, now through the relay`). A **public game** never takes the direct way: its host has no invite code and answers address 0, and a guest with a public game's password does not send its answer code at all, so neither side learns the other's address. Wrong rooms and codes count with the lookups' limit; one address sends at most 20 DIRECT in ten minutes (more get no answer), a host has at most 8 answer codes waiting (then `full`; a resend from the same guest address and port keeps its ticket), and a passed one waits 10 seconds for its host's reply. A DIRECT is always longer than its DIRECT_FOUND. DIRECT lets no address in for the relay's own way: that still takes a LOOKUP. Join.bat's `relay-join.ps1` still goes through the relay only. Tests: `tests/server/relay_test.cpp` (the messages and the relay's rules), `tests/server/nat_loopback_test.cpp` (relay + host's server + helper + a game over 127.0.0.1: the game reaches the host's server through the helper and not one game datagram goes through the relay; another password, a host without an invite code, and an unknown room get no address).
- Limits: 10 different wrong codes or room names per address per 10 minutes (then further wrong ones wait and a right one still gets in; at 30 all wait until the window ends; the game's notice says to check the code with the host, and its log line `coop: join: relay lockout: this game sent N wrong asks (M different) in the last 10 minutes` tells this game's asks from others' on the same address), 6 registrations per address per 10 minutes, 2 hosts per address, 64 hosts, 32 flows and 16 guest addresses per host, 1400-byte datagrams (ENet's are 1100, so a relayed one stays under a 1200-byte path, issue 143). The code is not a lock: the join password (required) and the server's own checks are.
- Tests: `tests/server/relay_test.cpp` (the rules, room names and the room list included, and a host's server + link + relay + a guest joining over 127.0.0.1; a guest without the code never connects), `tests/server/options_test.cpp` (`--relay-room`), `tests/server/upnp_test.cpp` and `tests/server/pcp_test.cpp` (fake routers on 127.0.0.1: UPnP, PCP, NAT-PMP), `tools/release/tests/hosting_test.ps1` (Join.bat's part).

## Radmin VPN step by step (and ZeroTier, Tailscale)


Radmin VPN is free and needs no account. ZeroTier and Tailscale work the same way (see below).

**Everyone:**

1. Install Radmin VPN from [radmin-vpn.com](https://www.radmin-vpn.com) and start it.
2. **The host:** click **Network > Create network**, choose a network name and a password, and send both to the others.
3. **The others:** click **Network > Join network** and enter that name and password.
4. Everyone now sees each other in the Radmin VPN window. Each PC has a Radmin address that starts with `26.` (shown at the top of the window, for example `26.12.34.56`).

**Host:** double-click `Host.bat` and send the others the **Over Radmin VPN** address (`26.x.x.x`) from the server window; it is already copied. If they cannot connect, run `check-hosting.cmd`, or allow the server in the firewall for Radmin addresses only by hand. Windows treats the Radmin VPN adapter as a Public network, so this rule uses `profile=any`, kept narrow by `program=` (only the co-op server) and `remoteip=` (only Radmin addresses). In **Command Prompt as administrator**, in your kit folder (put in your own path):

```
cd /d "C:\Games\oot-coop"
netsh advfirewall firewall add rule name="OoT co-op server UDP 27510" dir=in action=allow program="%CD%\server\coop_server.exe" protocol=UDP localport=27510 profile=any remoteip=26.0.0.0/8
```

For ZeroTier use your network's range instead of `26.0.0.0/8` (my.zerotier.com shows it), for Tailscale `100.64.0.0/10`.

**Others:** double-click `Join.bat` and paste the host's `26.x.x.x` address.

**ZeroTier:** everyone installs ZeroTier and joins the same network ID; the network's owner approves each PC on my.zerotier.com. Use the host's ZeroTier address (the one in the network's member list).

**Tailscale:** everyone signs in to the same tailnet (or the host shares their PC with the others). Use the host's Tailscale address, `100.x.y.z` (the Tailscale window, or `tailscale ip -4`).

### Hamachi

Hamachi (LogMeIn) works the same way as Radmin VPN. Its addresses start with `25.`.

1. Everyone installs Hamachi and joins the same network. The host creates the network and sends its ID and password to the others.
2. **The host:** your Hamachi IPv4 address is at the top of the Hamachi window (for example `25.12.34.56`). Use the IPv4 address, not the IPv6 one. Double-click `Host.bat`, keep the server window open, and send that `25.x.x.x` address to the others.
3. **The others:** double-click `Join.bat` and paste the host's `25.x.x.x` address.

**Firewall (host only).** Windows treats the Hamachi adapter as a **Public** network. The server listens on **UDP port 27510** (or the port in `emulator\user\config\coop.ini`), so `coop_server.exe` must be allowed on Public networks, for Hamachi addresses only. Only the server has to be allowed: the emulator only connects out, on the host's PC too. Either:

- Open **Command Prompt as administrator** in your kit folder (put in your own path) and allow only the co-op server, only from Hamachi addresses (`25.x.x.x`):

  ```
  cd /d "C:\Games\oot-coop"
  netsh advfirewall firewall add rule name="OoT co-op server UDP 27510" dir=in action=allow program="%CD%\server\coop_server.exe" protocol=UDP localport=27510 profile=any remoteip=25.0.0.0/8
  ```

- Ticking **Public networks** when Windows Firewall asks about `coop_server.exe` also works, but then the server can be reached from any Public network your PC is on (a café or hotel Wi-Fi too). Prefer the rule above.

Only join Hamachi networks of people you know: everyone in the network can reach your server.

**Check that it works.** When someone joins, the host's server window shows `player 2 joined: <name>`. The joining player's log (`emulator\user\log\eden_log.txt`) has `coop: welcomed as player 2 on 25.x.x.x:27510`. If the joiner's panel stays on `connecting`, see Troubleshooting below. Check first that both of you are shown as online (green) in the Hamachi window.

A virtual LAN adds a little delay when it cannot connect the PCs directly; the ping in the game's co-op panel shows how much.

**Dropped every 15-20 seconds?** Older kits sent packets too big for some VPNs and tunnels (Hamachi, Tailscale, DS-Lite internet lines, a VPN inside another VPN): small things got through, but the big ones (the shared flags sent when you join) were lost, and the game was cut after 10 s and joined again, over and over. The packets now fit Hamachi and lines down to 1200 bytes, and a game whose line still loses them switches by itself to the smallest size once (the host's server window shows `its path lost our 1100-byte datagrams ...; told it to connect again with 576-byte ones`, one short reconnect) and then stays in. Both players need the same, current kit. Still dropped? Run `collect-logs.cmd` on both PCs and send the zips.

## Who can join

By default anyone who can reach the server's port may join. Three lines in the host's `coop-options.ini` (beside `Host.bat`) narrow that:

- `server_password = ...`: the **join password** (protocol 9). Without this line `Host.bat` makes a new random one each time (with a room name: once, kept for that name) and puts it in the invite code (the server window shows it too, never the log); set your own here to keep the same one (`server_password =` empty is the same as no line: every session has a password, and the traffic is encrypted with it). Without an invite code, send it to your friends with the address. `Join.bat` asks for it each time (Enter keeps the last one) and keeps it in `emulator\user\config\coop.ini`. A player with a wrong or no password is turned away and their `Join.bat` window says `wrong join password`. The password itself never goes over the network: the server sends a random number, and the game answers with a proof made from the password and that number (HMAC-SHA256), which is no good for any other connection. No spaces, at most 128 characters; pick a long one (12 characters or more; three random words joined by dashes work) that you use nowhere else, since a short or common word can be guessed. To change it, change the line and start `Host.bat` again; delete the line to get a made one again. `check-hosting.cmd` says whether one is set.
- `server_allow = 25.1.2.3,25.4.5.6`: only these addresses may connect; anyone else is turned away at once. Use the others' Hamachi (`25.`), Radmin (`26.`) or Tailscale (`100.`) addresses, or with port forwarding their public addresses (api.ipify.org on their PC). A whole range: `26.0.0.0/8`.
- `server_bind = 25.1.2.3`: the server listens only on this address of your own PC (your Hamachi or Radmin address), so it cannot be reached through your home network or Wi-Fi at all.

**A password is not enough on its own.** Use it together with a VPN (Radmin, Hamachi, Tailscale: only people in your network can reach the port at all) or, with port forwarding, together with `server_allow`. With port forwarding the port is open to the whole internet, and the password is then what keeps strangers out.

For `server_allow` and `server_bind`: remove the `#` in front of the line, put in the addresses and start `Host.bat` again. The server window then says `listening on port 27510 (only 25.1.2.3, ...)` and `only the N address range(s) given with --allow may connect`. A player who is turned away is counted as `not allowed` when the server stops. More in [SECURITY.md](../SECURITY.md).

## Playing from the host's save

Everyone plays from the host's save: when you join, the host's game sends the save it is playing to yours, and your game keeps it in its own co-op save folder (your own saves are never touched). Your rupees, ammo, bottle contents, life and magic are your own, kept per host save (0.14.3, design-join-host-items-0143). The first time you join a host's save you start with the host's counts: the host's rupees, arrows, bombs, seeds, sticks, nuts, bombchus, Magic Beans and bottle contents, with full life and magic (this replaces row 328's empty start, by the owner's newer word: "players spawn in with what the host has"). From then on your game remembers what you hold in that game: it writes your counts from the running game, at most once a second and only when one changed, to `gold-race/own-values/<game>.txt` beside `coop.ini` (one small file per host save; nothing about you leaves your PC). When you come back (a drop, a crash, quit to title, the next day, Resync from host, after a host change) you get exactly what you left with, never the host's and never a refill. If the group got a bigger bag, quiver, bullet bag, stick or nut capacity or magic while you were away, that count is filled to the new size, as the game itself does at an upgrade; a bigger wallet keeps your rupees, a new bottle comes empty. The host's own game is never changed. Delete `own-values` and your next join into that save is a first join again (the host's counts once more). A guest that last played an older version keeps its old values once: they are taken as its record for the first host save it joins, and the old `coop-own-values.txt` is renamed `coop-own-values.adopted.txt`, never deleted. The log says which happened: `coop: save: first join of this game: the host's values kept, N values`, `coop: save: our own N values of this game put back` (`, K filled for a bigger bag`), `coop: save: values kept by an older version taken as ours for this game`. Nothing is pressed for you; the chat says when to load:

1. **"Host save loading, don't load a save."** The host's save is on its way. Wait on the title screen (it takes a few seconds).
2. **"Success, load any save."** It is in: press Continue (or pick any save in Load). At the title every save there is the host's.
3. During play (you joined while playing, or the host loaded another save) it says **"Success, load any save for changes to occur."**: load a save (Load in the menu) to stand where the host's save starts.

If you load a save before Success, the chat says so: the host's save still comes in while you play, and when you go back to the title screen the chat says Success and you load it from there. A save that comes late is still kept and announced. If the host's game ends before the save came, the title says so and Continue plays your own save. The title's bottom-left line says the same while it waits.

### Solo or multiplayer saves

Contributed by Navi (outside pull request 236). Multiplayer tab, **Settings > Game > Saves**: *Solo* plays your own saves, *Multiplayer* a separate set beside them (`<account>-mp`) so co-op progress never mixes with your own. The first time, the multiplayer set is made as a copy of your solo saves: the copy goes to a temporary folder (`<account>-mp.part`) and is renamed only when it is complete, so a failed copy never leaves a half set (an earlier try's leftover is removed). Your solo saves are only read, never written. The switch happens on the title screen with no file loaded and no session, and the title shows the new set's saves at once (Continue and Load, the same save-list re-read as after the host's save, player report 124); the choice is kept in `coop-saves.ini`. Joining a session works the same with either set (Playing from the host's save, above): with multiplayer saves the host's save comes into `<account>-mp-coop`, and the Lobby tab's Resync from host uses that folder too. A host on multiplayer saves sends the slot its game plays from that set.

## Lobby

Longshot: the **Lobby** tab of the − menu, right after **Multiplayer**. Multiplayer is for starting and stopping a game; the Lobby is the game you are in, so it has its own tab, one press away, instead of a page inside Multiplayer.

**Where things moved (0.14.0).** The Multiplayer tab's old Session, Host, Join, Players and Chat views are gone; each thing has one home now:
- **Host a game**, **Join a game** (Games near you, Public games, Type an address), **Your game** (codes, passwords, Connection's network / VPN lines) and **Invite a friend**: the **Multiplayer** tab.
- **Players** (a player's page: Teleport, mutes, the host's Kick and Ban), **Chat** and **Let in**: the **Lobby** tab.
- **Settings** (You, Voice, Controls with Commands, Map, Hosting, Game), **Customize Link** and **Local co-op**: the **Multiplayer** tab; the host's rules on **Game rules** (Host a game, or Your game while hosting).

**Hide name tags or map positions.** Multiplayer > Settings > **Map**: **Name tags** Off hides the other players' names over their heads (and, in the plain look, the arrows at the screen's edge); **Show players on map** Off takes the other players off your minimap and the Map page; **Names on map** Off keeps their arrows without names. Each counts at once, on your screen only: nothing is sent and the others see no change. A name the host's Heroes vs Villains rules hide stays hidden either way. Saved in `coop-options.ini` (`LICHII_COOP_NAME_TAGS=0`, `LICHII_COOP_MAP=0`, `LICHII_COOP_MAP_NAMES=0`).

- **Everyone sees** the players (name, colour, the host, the ping, where they are, downed or fainted, talking, muted), the places left (the host's list), the invite code with **Copy** (the host's), and the host's game: where its Link is and its hearts.
- **On a player, everyone can**: **Mute their voice (only you)** and **Mute their chat (only you)**: in your own game only, nobody is told, and it holds when they leave and come back. **Teleport to them** (as `/teleport`). Typing `/mute <player>` or `/unmute <player>` (add `voice` or `chat` for only that) does the same when you do not host.
- **The host also has**: **Mute their voice for everyone**, **Mute their chat for everyone** (the server stops passing them on; the chat tells everyone), **Kick** (they are taken out with a plain message and can join again) and **Ban** (kicked, and kept out of every game you host under any name, key or copy of the kit until you unban them; a host who took over from another is not on the hosting PC, so their bans last this session only). Kick and Ban take a second press. The same in the chat: `/kick <player>`, `/ban <player>`, `/mute <player> [voice|chat]`, `/unmute <player> [voice|chat]` (a name, the start of one, or the number). The server checks each of them: only the host's count.
- **Banned players** (the host's game on the hosting PC only; design-perma-ban-0144 Phase 3): the top page's **Banned players (n)** lists every ban and every **Let in anyway** by name and day, seven a page (Left and Right, A or ZL/ZR turn it). A name opens its page: when it was made, how many ids of theirs it holds (never which, never shown) and **Unban** (or **Take back Let in anyway**), which asks first and counts at once. **Turned away (n)** comes while the list kept somebody out today: each row says why (*same PC as Max*), and **Let in anyway** (asks first) lets that player in from now on while the ban itself stays. A player on an older version cannot be let in past a ban (it cannot prove who it is). A guest never sees either page.
- **A guest also has** **Resync from host** (under the host's game): your game asks the host for its save again, as on joining. Nothing changes while you play; back on the title, the host's save is switched to once the chat says Success. Your own saves are never touched. Use it when the host's save did not arrive. (Joining while a file is loaded asks by itself now: the chat tells you to go back to the title and load a save after Success.) Going back to the title after playing also asks by itself (Quit, or Game Over's Quit Game): the next Load or Continue is the host's save, not the file you were in, and the chat says so; nothing is said when no ask goes (one already waiting, a game that keeps its own saves). The pause menu's Load and Game Over's Continue load the co-op folder as it is, without the title. `LICHII_COOP_TITLE_RESYNC=0` turns the title's ask off ([flags.md](flags.md)). Not shown to the host, and not when you play alone.
- **Letting players in** (issue 261; off by default): with `approve_joins = on` in the host's `coop-options.ini`, or the **Approve joins** row (Host a game, or Your game > Who can join) in the game (read at the next Host; the game's own Host in the Lobby tab; `coop_server --approve-joins` for a server window), each new player who gave the right join password waits until the host answers. The host's chat says `Riley wants to join: /allow or /deny`; `/allow` lets them in, `/deny` turns them away (with several waiting, add the name: `/allow Riley`). The host's game also holds the line on the game's banner until it is answered (`Riley asks to join. Open the menu (-) to answer.`, or `Riley and 2 more ask to join. ...`; let go a few seconds each half minute so waiting chat still shows, and under the down but not out line), opening the − menu then goes to the Lobby tab's **Let in** page, and the title screen's first row is **Let in Riley**, so a host in a cutscene or a menu still sees and answers it. In a Chinese game these lines read in Chinese. Add `always` to remember the answer past this hosting too: `/allow Riley always` lets that player in without asking from then on (their player key, never just the name), `/deny Riley always` bans them, as `/ban` does. The joiner's chat says it waits for the host, and their Lobby tab runs a clock (`The host has not answered yet (1:05).`, with a hint that the host may be in a cutscene); with no answer in 10 minutes, or when the host leaves, it is turned away (`the host did not let you in`) and may ask again. A player you let in once is not asked about again until you stop hosting, also after a game restart or as "name (2)" (unless you kick them). The host's own game, a rejoin after a dropped connection and split-screen seats are never asked about. Host.bat and Host.sh pass it to their server window too (`--approve-joins`), and say so when it starts.
- **Gold Skulltulas** (Game rules > Shared items, the game's page or the Hookshot overlay; `gold_skulltulas = own` in the host's `coop-options.ini`): **Shared** (the default) drops a killed Gold Skulltula's token in every game, and one pickup counts once for everyone. **Not shared** is a race: each player's Gold Skulltulas, tokens and count are their own, and so are the Skulltula House's rewards: each player claims the 10, 20, 30, 40 and 50 token rewards for themselves, and the wallets and the Stone of Agony they give are that player's own. The 40 and 50 rewards' bombchus and heart piece count for everyone, as every bombchu and heart piece does. The host's choice is used at its next Host; changing it during a game takes effect when the host stops and hosts again.
- **Item pickups** (0.14.3; Game rules > Shared items, the game's page or the Hookshot overlay; `pickups = shared` in the host's `coop-options.ini`): **Not shared** (the default) keeps everyone's rupees, hearts and ammo their own. **Shared**: a rupee, heart, magic jar, arrows, seeds, sticks, nuts or bombs one player picks up (or finds in a chest they open) are added for everyone too, wherever they are, up to each player's own wallet and bags. Buying, minigame prizes and potions stay your own. Not in race mode or Heroes vs Villains. Applies at the host's next Host.
- **When the host leaves**, the next host (the lowest player number) gets the controls; mutes and bans stay.
- **Who is muted or banned**: the player, not the name. Each kit makes its own player key once (`player-key.txt` beside `coop.ini`) and the game sends it to the server sealed (nobody on the way can read it), so a muted or banned player who changes their name is still muted or banned, also over the relay, while a different player who happens to take that name is not. Housemates behind the same router are not hit by a ban of one of them. Only a player whose game sends no key (an older build) is banned by name and by address, and that address ban keeps out everyone joining from behind the same router. Deleting `player-key.txt` makes a new key, so a ban is a strong hint, not a lock: ban again if they come back. If you copy your kit to a friend, delete `player-key.txt` in the copy (if you forget, the one who joins second is muted and banned by name, never together with you; a ban by name keeps that name out, whatever kit comes with it).
- **Split screen**: kicking or banning a player on someone's split screen takes out only that seat; the rest of that game stays.
- **Not there**: "make host" (the server runs in the host's game, so the session ends when that game closes either way) and "bring them to me" (`/teleport` moves only your own Link; the other player's game must agree to move theirs, which no message does yet).

### Chat: everyone and private (0.14.3)

- **Everyone (the default).** What anyone in your game says shows as short lines in the bottom left corner, the
  name in the player's colour and the words in the game's own; each line stays 10 seconds, then fades. Up to five
  lines show; a long one wraps to three. Menus, loads, cutscenes and talk hide them for a moment (nothing is lost).
- **Typing.** **T** opens the chat there: the last lines over a soft panel and a line to type on (`All: hello`).
  **Tab** picks who it goes to: everyone, then each other player in turn (`To Saria: hello`). **Up** / **Down** (a row),
  **PageUp** / **PageDown** (a page) and the mouse wheel scroll back through the session's chat. Enter sends, Esc closes. **H** shows the panel without a typing line for
  a few seconds while you keep playing (it takes no key from the game).
- **Private lines.** `/w <player> <text>` (a number or the start of a name) sends to one player only; `/r <text>`
  answers the last one who wrote to you. A private line to you comes in the game's talk window with the sender's
  name on its plate; nobody else sees it. Your own copy is in your chat as `you -> Saria: ...`. On the pad: − menu,
  **Lobby**, **Chat**, its **To** row (A steps through the players), then Say something or a quick message.
- **Stop seeing someone.** **Mute their chat** on their page in the Lobby tab hides their lines in your game, both
  everyone's and private ones, until you unmute them; nobody is told. The host's **Mute their chat for everyone**
  stops both too. Each player can send at most 5 lines in any 5 seconds.
- Playing alone, nothing changes: T opens the chat box and says to Host or Join first.
- `LICHII_COOP_CHAT_LOG=0` in `coop-options.ini` puts the chat back in the talk window as in 0.14.2. A game whose
  pack has no `CoopChat_00` (an older pack, or a mod that changes the talk window) does that by itself.

## PvP: players hurting each other

Off unless the host turns it on. With PvP on, your sword, arrows, seeds and bombs hurt the other players' Links as they hurt enemies, and theirs hurt you; with it off, nothing changes.

- **The host decides, for everyone.** In the host's coop-options.ini: `pvp = on` (the line is `pvp = off` in a new kit; Host.bat passes it to the server). A guest's own `pvp` line does nothing, so nobody is hurt in a session whose host did not choose it. In the game the host sets it with the **PvP** row (Multiplayer tab, Host a game > Game rules, or Your game > Game rules while hosting), which changes it at once in a game they host and is saved for their next Host; while playing, the host can also type `/pvp on` or `/pvp off` in the chat; anyone can type `/pvp` to see it. The co-op panel shows "PvP on" while it is on, and the chat says when it changes.
- **The attacker's screen decides (0.12.1, row 388).** Every hit that lands on the attacker's screen hurts you, for every weapon and item: there is no invincible time between PvP hits (a fast combo hits every time, also right after you get up), and lag never takes a landed hit away. Only a Link that cannot be hurt at all takes nothing: one that is down or dead, in a cutscene or talk, in a menu, paused or loading.
- **How much:** a sword hit takes half a heart, a seed or the boomerang a quarter, an arrow (fire and ice too) a heart, a light arrow or a bomb two hearts; a Deku nut stuns nobody and hurts nobody. The chat says who hit whom ("Saria hit you (-1/2 heart)", "you defeated Mido").
- **Heroes vs Villains:** with the mode on, hits between a Hero and a possessing Villain need no `/pvp`: the mode turns them on between the two sides whatever the PvP setting is ([heroes-villains.md](heroes-villains.md), "Hurting whom"). Hero to Hero follows the host's friendly fire setting; Villain to Villain never.
- **Not yet:** the sword is read where the area has the game's grass (outdoor areas); a sword swing indoors is not seen yet. A shot hits only when it ended (hit something or went off) beside the other player. Shown in the debug log as lines with `coop: pvp:`.

## Heroes vs Villains (0.15.0)

The host sets it up on one page: the title's **Host a game > Heroes vs Villains** (before or after Start hosting), or **Game rules > Game modes > Heroes vs Villains** in a session. Pick the sides, the place and the rules, then **Start**: it stays grey, and says why, until every player's puppet pack, mods, randomizer seed and co-op release match the host's. A joiner sees the same page, fixed, with their own fix first ("Your mods differ: open the Mods tab"). With a dungeon as the place, a round starts only with the host inside it (the chat says so otherwise). **Copy setup** on the checklist copies the `hv setup:` line for a report. The rules: [heroes-villains.md](heroes-villains.md).
## Lifting a young player (0.13.0, row 317)

Any Link can pick up another player's **young** Link the way Link lifts Ruto: walk up to him and press **A** when
the game shows **Lift**. You carry him as you carry Ruto and can walk, set him down or throw him; on his screen his Link
rises into your hands and follows you. He breaks free by mashing the stick and buttons, as from an enemy's grab. An
adult Link is never lifted. **A downed teammate can be carried too** (to safety, or to the others): press A beside
him to lift him, B to revive him (no revive while you carry him; he can still break free by mashing, as any lifted player); set
down or broken free, he crawls again where he lands. Nothing to set up: the kit's puppet pack makes the young copies liftable (with their own body), and the game has it
on. While carried, his Link takes Ruto's own carried pose (should the game not make that pose's copy, it falls back to Link's own held pose for the session, one log line `carry twin ... -> the plain copies`). To turn it off on your PC, add `LICHII_COOP_LIFT_PLAYER=0` to the game's start
environment. Solo and co-op idle: there are no copies, so nothing of it runs.

## Down but not out

On by default in co-op (the Longshot kit, whose game build has patch 0007). The host changes it while hosting with the **Down but not out**, **Bleed-out time**, **Revive hold** and **Revive hearts** rows (Multiplayer tab, Your game > Game rules > Down but not out), the same as `/dbno`; a guest sees the host's values there. At no hearts you are not dead: you are **down**. You crawl slowly and can use nothing (no sword, items or roll; pause and the camera still work), nothing hurts you, and a clock counts down your bleed-out time (45 s by default) in a ring at the bottom of the screen. Enemies leave you alone and go after the nearest player still standing. With nobody else standing (or nobody else in the session) you are not downed: death is the game's own.
- **A fairy in a bottle saves you first (0.11.8, tracker row 162).** While one of your bottles holds a fairy, a hit that would take your last heart is not held back: the game's own death runs and its fairy revives you, as in the solo game, and you are never downed. Down but not out takes over again once your bottles hold no fairy. How: each frame the hook reads your bottles with the game's own flag getters (`PlayerStatus.AssignableItem.BottleInfo.Bottle<A-E>.IsValid` and `.BottleItem` = `Fairy`, `coop::host::bottled_fairy`), and the life guard stays off while one holds a fairy (log `coop: dbno: a fairy in our bottle: ...`). If the game's death ends in its Game Over anyway, you are out, as before. Without a fairy nothing changed: the bleed-out clock, the revive and watching are as below.
- **Crawling.** Down, your Link goes into the game's own crawl (the crawlspace crawl: its animation and its crawl camera), moved with the stick at the game's own crawl speed. (Issue 337: the verb alone was taken but did not crawl: the game starts its crawl from the `CrawlAnchor` actor at a crawlspace's mouth. Co-op now makes the game's own `CrawlAnchor` just in front of a downed child, facing him as a mouth's anchor faces an arriving Link, moves it with him, and deletes it when he is up. The stick is slowed to 30% only while the game is not crawling him: an adult, or a child before the crawl runs.) (0.13.0: in open ground the game's crawl found room to stand up at once and got him up, so a downed child lay still with no crawl camera, and a Link held lying had the game's walk skipped too, so nothing moved him. Now co-op answers the crawl's own room-to-stand-up check, main+0x301ac50, with "no room" for its downed child only (Hookshot patch 0046), so the game's crawl lasts the down; and a Link held in a lying pose, an adult or a child whose crawl could not go on, keeps the game's own walk, so he slides lying at the slow stick.) (0.13.0, row 337: the game offered its crawl only when its attention pick chose the anchor, and the pick takes the first target with an action in the first group of the receiver's sorted list only, so a target in front of him, such as the Deku Tree's Talk, hid the anchor: no crawl offer, no crawl camera, and he was laid down still. Now co-op answers that pick, main+0x206d80, for its downed child's receiver with the list's Crawl target, the anchor (Hookshot patch 0051), so the game offers and starts its own crawl wherever the anchor is in the list.) (Rows 44 + 337: the game's crawl goes along the line its start took from the anchor, as a tunnel is straight, so a downed child could crawl only straight on. Now co-op turns that line toward the stick, as the camera sees it, at most 120 degrees a second, in the crawl's own move step, main+0x27d3640 (Hookshot patch 0055); the game's own step then crawls him along it and turns his body with it. Stick back is the game's back crawl along the same line, never a half turn.) (Rows 44 + 337, held lying: a downed adult, and a child laid down when the game's crawl could not go on, lay still: held in the lying pose, the game's ground move follows the playing clip's own motion, and the pose has none. Now co-op moves him along the stick, as the camera sees it, with the game's own move and body turn, main+0x2e78250, at a slow crawl (1 m/s at a full stick), and while it does, the game's own writes to his mover, main+0x9352f0, are skipped (Hookshot patch 0056), so the game's stops cannot cancel it. Let go of the stick and he stops. Push the stick to a side, or back, and he turns toward it at most 120 degrees a second while he creeps, his body always along his move (rc17: a held-back stick moved him backwards while the game's body turn swung him round, about 97 degrees, so body and steer parted). The low crawl camera (the first person view of a crawlspace) comes with the game's own crawl, so a downed child has it; an adult has no crawl, so his camera stays the normal one.) (Before row 190's fix the game never took that request, in any game: it takes one action request per slot a frame and answers 3 to a second one, and its own Walk or Wait always came first, so a downed Link stood and walked. Now the game's own request on that slot is skipped while the crawl is asked.) Getting up (revived, or the host turning it off) asks the game's own standing Wait and the normal camera. The others see your Link crawl (the crawl's animation, as any other). How: the player's AI enters a crawlspace by asking its action verb 234 (Crawl); co-op asks the same through the game's own function, and skips every other action the game asks for a downed Link (Hookshot/Longshot with the boss wraps of patch 0013).
- **Down as an adult (row 190).** The crawl's animations are the child's only (the adult has none), so before this fix a downed adult stood upright in his own game and his puppet stood bent on the others' screens. Now a downed adult lies on the ground in the game's own pose: the first frame of the game's own stand-up from lying, held while he is down: its animation command `DamageLStandStartPose`, one clip, so he lies the same way every time (0.15.0: it was the stand-up command `DamageLStand` itself, whose clip the game picks by the direction of the last hit, the slope and the item in hand, so he lay face down, on his back or on a side, and changed pose when it was played again); the stick still moves him slowly, and with the stick let go he lies still (rc17n: he slid across the field on his own, because between stick pushes the game's own movers still moved him; now his move is co-op's every frame he is held lying: the stick's slow move, or speed 0). Revived, he gets up with the game's own stand-up (`DamageLStand`, and the game's `LDamageStandUp`, verb 85, that plays it). The others see him lie and get up the same way (Link puppets copy his pose; Character Select puppets play the command he plays). On a horse you stay on it while down (no crawl is asked there); you go down once you are off. How: co-op plays the command on your Link's animation slot through the game's own play call (main+0x2022a0) at rate 0, plays it again if the game put another on that slot, and on getting up plays `DamageLStand` at rate 1 and asks verb 85 (`coop_dbno_body.h`). A child is unchanged.
- **Hits while down.** You are shielded by the game's own invincibility (as its `OneShotLifeSetInvincible` gives it, with no reaction): hits take nothing and no reaction stands you up (0.11.0: a hit's knockback put a downed Link back on its feet, player report 34). Falls, slopes, water and the void still move you as the game does; you crawl again once you are back on the ground. (downed-ledge-0122: the game's own crawl never checks for these: its scheduler, `Player.scheduler.crawl`, only goes on to Crawl, Wait, Walk and the lock-on moves, because in the game a crawl is inside a tunnel. So a downed Link crawling over a ledge, into deep water or onto a steep slope was never asked to fall, swim or slide. Now, each frame while you crawl, co-op calls the game's own checks the other schedulers use, in the game's order (Swim, Fall, Slide; `CoopDbno::Body::kWorldChecks`), and on a yes asks that verb for you the way the game's own Walk or Wait would. You then fall, swim or slide as the game does, a pit's void takes you back as it does, and you crawl again on the ground. Child and adult alike, also after a teammate puts you down and at a water's edge. Log `coop: dbno: our downed Link: the game's own check wants Fall (33) where he crawls ...: asked and taken`.)
- **Enemies ignore you.** Your Link's perception is switched off the game's own way (as its `OneShotPerceptionSetEnableOrDisable` does), so in your game no enemy or boss notices you, and your Link as the others see it is switched off the same way in their games; the enemies you were fighting are handed to the nearest player still standing, whose game they then chase. A PvP hit counts like any other: one that would take your last life downs you, and none goes past that (0.11.0 wrote the PvP hit's life directly after the game's own hit had downed you, which killed a downed Link: player report 34).

- **Only with a teammate nearby (rows 318 + 334).** You are downed only while a teammate who is standing is nearby: one the game can show from where you are (your area and, in a dungeon, your room, the same rule the watching camera uses; one who walked out of view less than 1 s ago, or is passing through a door or loading zone from beside you, still counts). With teammates standing but none nearby, a hit that would take your last heart is not a Game Over and does not down you: you go straight to the entrance of your area (the game's own start point) and are up with 3 hearts, as after watching. The same when the last teammate nearby leaves while you are down (you do not wait for your clock), when your clock runs out with nobody nearby to watch, or when the one you watch leaves your area or room: no watching someone far away, straight to the entrance. With nobody else standing anywhere, the Game Over below is unchanged. The chat says "No teammate is near: you are back at the entrance" (log `coop: dbno: our Link: event 8`).
- **Reviving.** Stand beside a downed teammate (within 2.5 m) and hold **B** (0.13.0, row 317; it was A before): the ring fills on both screens (5 s by default; letting go or walking away stops it, and their clock stands still while you hold). When it is full they get up with 3 hearts (by default, given through the game's own Life step as its heal) and nothing can hurt them for 2 s.
- **Longer in boss fights (0.14.3).** In a boss fight (from its intro to its outro; mini-boss rooms do not count), each time the same player goes down again their revive is held a quarter longer: 5 s, then 6.3, 7.5, 8.8 and at most 10 s (never more than three times the Revive hold). 10 s after the fight it is back to normal. The host turns it off with the **Revives take longer in boss fights** row (Your game > Game rules > Down but not out; on by default) or `/dbno boss off`.
- **Watch until the boss falls (0.15.0).** In a boss fight (from its intro to its outro; mini-boss rooms do not count), a player who bled out or gave up watches the others until the boss falls, even while no enemy is near them: no coming back up mid-fight. The boss's death and its outro over (or its defeat heard from another game), they come back up beside the one they watch once no enemy is near, as anywhere else. Nobody left standing is still the Game Over for everyone. `LICHII_COOP_BOSS_DOWN_SPECTATE=0` in coop-options.ini turns this off (the usual rule: back up once no enemy is near).

- **Not revived in time: you watch.** When the clock runs out you stop crawling and the camera follows a teammate who is still standing nearby (rows 318 + 334: never one far away): the game's own camera, moved onto them, so the right stick still turns it. Press A to watch the next nearby one. Nothing can hurt you and you cannot move. The line at the bottom says whom you watch; "(out of sight)" shows for a moment while they pass through a door or loading zone (the camera stays on you meanwhile); once they are in another area or dungeon room for 1 s, you go to the entrance as above.
- **Giving up (row 330).** While you are down, nobody is reviving you and a teammate is standing, the line at the bottom shows "Hold A: give up". Hold A for 2 s (a fresh press: A held as you went down counts only once you let go; "Giving up 50%" shows the hold): you watch the teammate nearby at once, as when your clock runs out, and come back beside them as below. Giving up never runs the game's Game Over, so you are never sent to your last save, however far away it is. With nobody else standing (alone, or everyone down) there is no give up: the Game Over below is unchanged. Log `coop: dbno: our Link: event 9`.
- **Died anyway while the others play on (row 330).** When the game's own death takes you while a teammate stands (a fairy in a bottle that could not save you, a scripted death), its Game Over runs in your game only; once you are back from its Try Again (at your last save) your Link is moved beside a teammate (as /teleport does): the one nearest in your area, else the lowest player number. The chat says "You are back: you go to Saria". After the Game Over for everyone nothing is moved.
- **Back in the fight.** Once no enemy has been near the player you watch, or anyone standing in their area, for 3 s (they beat them, or got 15 m away), your Link is first moved beside them (as /teleport does), then you are up with 3 hearts (the game's Game Over continue, given through the game's own Life step as its heal). If they cannot take you (in a cutscene or a boss fight, or /teleport is off), you go to the entrance of your area (the game's own start point) instead; if even that cannot be done, you get up where you lie, but only with no enemy near you; otherwise you keep watching and it tries again. You watch for at least 3 s.
- **Game Over for everyone.** When nobody is left standing for 3 s (everyone down, watching or out), every game runs its own death and Game Over: a fairy in a bottle still saves its player as without co-op. The last player standing who dies counts as out only once the game's Game Over shows (or after 8 s at no hearts), so a fairy that saves them never ends the others' game. A player passing through a door or a loading zone still counts as standing, however long the load takes, as long as they are connected. Try Again follows the host's save (docs/flags.md: the host's Try Again keeps the group's progress; a guest loads as at a join).
- **With PvP on**, a player standing near another counts as a threat too, so someone downed in a duel does not come back in the middle of it.
- **Mixed versions.** A 0.11.3 game never says whether enemies are near it. A player watching such a teammate is not held back by it: they come back 3 s after they start watching, even mid-fight.
- **The host decides, for everyone.** Host.bat's server has it on (`coop_server --dbno off` turns it off). While playing, the host can type `/dbno on` or `/dbno off`, `/dbno time 60` (bleed-out seconds, 10 to 240), `/dbno hold 5` (seconds to hold A, 0.5 to 10, 5 by default; halves allowed), `/dbno hearts 3` (hearts a revived player gets; halves allowed), `/dbno boss on` or `off` (revives take longer in boss fights); anyone can type `/dbno` to see the rules. The chat says when someone is down, revived or out.
- **Not on the emulator kit:** there the game's Life step does not call co-op, so death stays the game's own.

## Difficulty

With more players the enemies get harder: more life, harder hits, and more of them. Three values, in percent of the game's own: enemy life, the damage enemies deal to you, and the number of enemies.

- **A level, scaled with the players.** The level is Easy, Normal, Hard or Custom, and **Scale with players** (on by default) multiplies it by the number of players (in Heroes vs Villains only the Heroes count): the second player adds 50% enemy life and each further one 30%, up to 300% (7 players); damage grows by only 5% for each further player, up to 125%; enemies by 25%, up to 200% (5 players). So Hard is harder than Normal at every party size, and Easy easier. Alone, Normal is the game as it is. Normal with scaling is the default (the game lists call it Automatic). Someone joining or leaving changes the values for everyone, and the chat says so ("Difficulty: Normal (3 players): life 180%, damage 110%, enemies 150%; bosses: life 220%, damage 110%"). With scaling off the level's own values stay whoever joins or leaves.
- **Damage taken.** Each player can set their own in Settings > Game: 50, 75, 100, 125 or 150% of what an enemy's hit would take from their Link. Guests can use it too, and nobody else is changed.
- **Enemy hearts.** Settings > Game > Enemy hearts (Off by default) shows the life of the enemy you Z-target as a row of hearts at the top middle of your HUD, counted in real hits at the difficulty in force: on Hard an enemy with twice the life shows twice the hearts. Past 20 hearts each quarter counts more, and the line over them says how many times ("x3"). A boss shows the life its owner's game has, the same on every screen; players, forms and puppets show nothing. Each player's own: only on their screen. It needs the pack of this release (an older pack shows no enemy hearts).
- **Bosses with scaling.** Bosses and mini-bosses (`Enemy_DungeonBoss_*`, `Enemy_MiddleBoss_*`, Twinrova's battle manager, and their parts under those names) have their own curve: the boss factor, which multiplies the level's boss life, adds 60% for the second and third player and 50% for each further one, up to 800%. On Normal that is 100% for 1 player, 160% for 2, 270% for 4; on Hard (200%) 4 players make 540%; never more than 1600%. A boss fight in a boss room is counted for the players in that room (not those paused or down) when the boss takes its first hit: someone who comes later fights the same boss and adds no life, someone who leaves takes none away, and the count starts again when the room is empty. Their damage grows as the other enemies' does. A boss then lasts about as long whatever the number of swords. This holds for every level. A Custom level has its own **Boss life** and **Boss damage**, which this curve multiplies. With "Scale with players" off, bosses take the level's own boss values (on Easy, Normal and Hard the same as the other enemies'). Before 0.11.2 the boss values reached the chat but not the fight (issue 55: the game's Life step read them as 100%); the debug log now says every 5 s what boss hits were scaled (`coop: difficulty: bosses: N Life steps with damage, N damage in, N taken (boss life N%)`).
- **Picked when you make your lobby (0.12.0).** The Host page (the title's **Host a game**, or the − menu's Multiplayer tab, Host a game > Game rules > **Difficulty**) has a **Level** row (Easy, Normal, Hard or Custom, with its **Custom values** page) and a **Scale with players** row before you start. Your game starts with it for everyone, and the game lists (Join a game > Public games, Games near you) show it on your room's line, so friends see it before they join. The row keeps your choice for your next lobby (`coop-difficulty.ini`). `coop_server --difficulty hard` (or `auto`, `easy`, `normal`, `custom:150,125,200`) does the same for a server you run yourself. Put `,fixed` after it (`hard,fixed`, `custom:150,125,200,fixed`) to keep that level as it is: it does not scale with the number of players.
- **The host can still change it.** On Longshot: the − menu's Multiplayer tab, Your game > **Game rules** > **Difficulty**, while you host: **Level** goes through Easy, Normal, Hard and Custom, and **Scale with players** is On or Off (A or either arrow flips it). In a session two read-only rows, **In force: enemies** and **In force: bosses**, say the life and damage as they are now. On Custom, **Custom values** opens a page with **Enemy life**, **Enemy damage**, **Enemies**, **Boss life** and **Boss damage**: they set the level's own values, which scaling then multiplies. A boss value follows its enemy value while the two are the same. The chat says the new values once everyone has them. Guests see the rows dimmed under Your game > **Game rules** > **Difficulty** (the help says the values in force); with no game on, it is your next lobby's choice. Or in the chat: `/difficulty easy`, `/difficulty normal`, `/difficulty hard`, `/difficulty scale on` or `off`, `/difficulty custom 150 125 200` (life, damage, enemies; bosses the same), or `/difficulty auto` (Normal, scaled); anyone can type `/difficulty` to see the values. The levels: Easy (life 75%, damage 50%), Normal (the game as it is), Hard (life 200%, damage 150%, enemies 150%) or Custom (life 25% to 500%, damage 25% to 400%, enemies 100% to 300%, boss life and damage within the same ends, in steps of 25). The choice stays whoever joins or leaves, also if the host leaves. Only the host can change it; everyone, late joiners too, plays with the same values.
- **Kept for next time.** The host's game remembers its player's last choice (`coop-difficulty.ini` beside `coop.ini`) and uses it again when that player hosts a new session. A session that empties starts again on the lobby's choice.
- **How it applies (Longshot):** through the game's own Life step, where each frame's damage is taken off (patch 0007). An enemy (bosses too) at life 300% takes a third of every hit, so it lasts three times as many hits; the parts of a point add up over the next hits, starting from half of its first hit, so an enemy's hits to kill are rounded to the nearest hit (a 1-life enemy at 125% or 140% takes one sword hit, at 175% two; an 8-life one at 125% takes 10). Your Link takes damage% of each hit whose attacker is an enemy or an enemy's shot; falls, fire, water and PvP hits stay as they are. Each game scales the hits dealt in it, so all players see the same life, and a change while playing counts from the next hit (a hurt enemy stays as hurt). The debug log says every 5 s how many hits were scaled (`coop: difficulty: the Life step scaled ...`).
- **More enemies:** above 100%, ordinary placed enemies get extra ones of the same kind near them: at 200% one each, at 300% two, at 150% one for every second enemy (the same ones in every game and every visit, picked by the enemy's placement). Each extra stands apart, never on top of another enemy, and only where the game's own data says there is floor: the game is not asked where its floor is (no ground or navmesh query is mapped yet), so an extra goes only on a floor marker placed in that area (where the game puts Link down at a door, an entrance or a warp, where it puts him back after a fall, where he starts, or a tuft of grass; a door's landing only for an enemy in front of it, so never one in the next room behind the door), within 8 m of its enemy and at most 1 m higher or lower, and at least 2.5 m from every enemy placed there and every other extra (3.5 m for big ones such as Moblins, Lizalfos and Stalfos, 2 m for small ones such as Keese and Octoroks). Never a point worked out between two others. The spots and which enemies get them come from the area's placement data only (`tools/puppet_pack/extra_spots.py` writes the table from the Banc files), decided once when you enter the area, so every game makes the same extras in the same spots whatever it has loaded. Water enemies (Stingers, Shell Blades, Octoroks) never get copies: the markers are all on land. An enemy with no such spot for all its extras gets none, and its weight instead: its life and its hits on you times itself plus the extras it would have had (at 150%, one enemy in two is twice as strong and the other as it is, the same enemies as would get an extra; a patrol, which never gets extras, is 1.5 times as strong); that is most enemies today (about a fifth of the placed enemies have a marker near enough). A count raised while you are in an area takes effect the next time you enter it. The log says `coop: difficulty: N more placed enemies in <area> with no ground for copies: weight instead`. They are the game's own enemies, made when the scene loads, and shared like the placed ones: one game runs each, the others show it, its hits, death and drop are everyone's. Never in a boss room; at most 32 in one area (the first enemies by placement, the same in every game; the ones past that get their weight instead). A lower count later takes none away until the area is left. The log says `coop: difficulty: N extra enemies to make in <area>`. **Dungeons too (player report 111):** dungeon enemies get extras like everywhere else. The extra Deku Baba in the Deku Tree that never came out of the ground for either player was the copy's own wake being put back to its owner's rest (player report 109, fixed in 0.11.4), not its dungeon room: the game gives a made extra the room it stands in (proof runs 2026-11-16, Deku Tree 1F and room 7 at 125%: the room-7 extra rose and attacked with or without its placed Baba's room copied in).
- **With the randomizer's Difficulty page (OOTRR 0.8.x):** enemies that mod adds (its "more enemies", hordes) are placements our table does not have: they get no copies and no folded weight (not even for kinds that fold, such as ReDeads or Like Likes): the enemy count setting does nothing to them, so it does not stack on the mod's count. The life and damage percentages still apply to them as to every enemy. Its runtime helpers (backup calls, the spawn combo) are not shared: each game has its own. Players need the same kit and the same Difficulty settings; the seed's files are compared at the join (the "built unlike the host's" line).
- **Which enemies get copies, which get their weight instead.** A copy has none of its original's placement data (its rail, its links, its event), so an enemy the game builds an encounter around gets no copy. It gets the copies' weight instead: its life and its damage are multiplied by the enemy count, on top of the life and damage values (enemies 200%: twice the life and twice the damage; with Hard, life 200% x 1.5 = 300% and damage 150% x 1.5 = 225%). Its shots stay at the plain damage. This also holds in a boss room, where no copies are made: a set-piece enemy there (not the boss, which already scales) gets its weight all the same. Two lists decide, both in `lichii/hook/coop_difficulty.cpp` (one table with a reason per entry):
  - *From the game's own placements* (`coop_difficulty_placements.inc`, made by `tools/puppet_pack/designed_enemies.py` from the game's Banc files, 424 placements): an enemy that follows a rail (a patrol: the Sacred Forest Meadow Moblins, the Big Poes, the Bottom of the Well's big Green Bubbles), one a shutter or door waits for (Wolfos in the Ice Cavern, the Stalfos and Iron Knuckles of the castle's trial rooms), one an event or a manager uses (an EventRequestActor, an NPC, a painting, a timer), one plays an event when hit or talked to, one linked with another enemy (pairs that fight together: Lizalfos, Dinolfos, Stalfos), and one with a set drop (a small key).
  - *By kind, where the number or the spot is the puzzle:* Armos statues, Beamos, Like Likes, Wallmasters, Floormasters, Dead Hand, Big Poes, the four Poe sisters, Sharp and Flat, Shabom bubbles, ReDeads, Torch Slugs, Anubis, Iron Knuckles, the big Guay, the meadow's club Moblin, flying pots, enemies hidden for the Lens of Truth (`_Truth`), and ones that come back at their spot (`AlwaysRespawn`) or appear for an event (`ClimaxOnly`).
  - *Nothing more, as placed:* bosses and mini-bosses (their life and damage scale already), parts of bigger enemies (Dead Hand's hands, Anubis's fire field, eggs, larvae, Baby Dodongos), picture-book and cutscene stand-ins, scrubs (shops, talks, the Deku Tree's order puzzle), Gold Skulltulas, enemies on walls, Crazy floor tiles, fake doors and Skull Kid. Gerudo Fortress guards are not enemies (`Npc_`): nothing changes for them.
- **Beat-them-all rooms keep their copies, and copies never hold them shut.** The room's counter (`Obj_EnemyCounter`) counts the enemies it links to in the game's placements (its AI asks `QueryEnemyCounterDstActorCount`); a copy has no such link, so it is never counted. The room opens when its own enemies are beaten, as in the game; copies still alive then stay to be fought or left. A shutter that waits for one enemy keeps that enemy without copies (above).
- **The night horde (Hyrule Field's Stalchild).** The game's own night spawner rolls Stalchild around a Link, and where players stand together one game keeps the rolls and shares them. Above 100% enemies, that game makes more Stalchild near each of its rolls (only where one of the game's own rolls rose before in this visit, within 8 m, apart from every enemy and from you; a roll with no such spot gets none until there is one), with the game's own create request, the more players stand within 40 m of the roll (the roll range): one more per player beyond the first, at most 3 beside one roll; never more than 18 rolled Stalchild at once in that game (the game's own included: each night area of the field allows 1 to 6, its `StalchildAutoPlacementArea` placement's `CreateStalchildCountMax`), and at most 48 made in one visit of the field; one the game does not make within 4 s is given up. They are shared like the game's own rolls: everyone sees the same ones, one game runs each. Alone near a roll you get the game's own count. They go away as the game's own do: each follows the roll it was made beside, and when the spawner takes that roll away alive (dawn, the area turning it off, a Stalchild sinking back) ours are deleted with the game's own delete request. If the roll was killed, ours fight on and follow another living roll; with none left for 30 s (day: the spawner makes no more) they go too. The log says `coop: difficulty: night horde: N more Stalchild in <area>`. (The spawner itself is not changed: its roll code was never traced, docs/objects.md "Rolled spawns"; the horde goes through the same create request as the extras.)
### New Game+

Contributed by Navi (outside pull request 236). Beating Ganon unlocks the next New Game+ level (up to 9) and keeps the most hearts you had then; pick a level in the Multiplayer tab, **Settings, New Game+** (kept in `coop-ngplus.ini` beside `coop.ini`).

- **Tougher enemies.** Each level multiplies the difficulty in force: enemy and boss life by 1 + 0.5 x level, the damage they deal by 1 + 0.25 x level; the number of enemies stays. In a session the host's level counts for everyone (a guest's own level is not used); alone, your own.
- **Your hearts, on a new file only.** With a level on, a new file (one that starts with the game's opening) gets your kept hearts, through the game's own maximum-life value (`PlayerStatus.MaxLife`, its own setter), never lowered. A save you load gets nothing, however it is loaded (the title, the System menu's Load, Game Over's Try Again, the host's save: any save load the game starts ends the new file), and on the emulator, where those loads are not seen, no hearts are given. Only the host's game (or a game alone) gives them: a guest plays the host's save, so a guest's level never raises it. In a session the hearts reach the guests as the host's save does. They go in at the first load between scenes after the opening (for example leaving Link's house), the same way alone and hosting: while Link is in the scene his own heart counter writes its maximum back into that value, so the game makes him with it on the next load, as it does for a save you load (the log says `our Link was made with MaxLife N: the kept hearts hold`, or that it tries again at the next load). With New Game+ off nothing is read.
- For tests only: `OOT_COOP_TEST=1` with `OOT_COOP_TEST_NGPLUS_BEAT=1` counts Ganon beaten once Link is in a save. Without `OOT_COOP_TEST=1` it does nothing.

## Your name

Your co-op name shows to everyone in the session (name tags, the chat, the player list). It is never taken from your PC: a new player gets a random name such as *Goron-4821* (the game writes it into `coop.ini`; `Host.bat`/`Join.bat` offer one too, Enter keeps it). A name saved by an older release that is your Windows user name (Linux: your user name) or your PC's name is changed once to a random one, and the chat says: *Your co-op name was your Windows user name; it is now Goron-4821. Change it in the Multiplayer tab.* A name you chose yourself stays, also your user name if you type it in again later (the game checks once; `coop-name-checked.txt` beside `coop.ini` marks it). Change it in **Multiplayer**, **Settings**. A name changed while you are in a session is saved and the others see it at once (if you or the host run an older version, from your next Host or Join). When a kit update moves to a newer Longshot, your name, your co-op settings and your player key (how the host knows you again) go with it.

The invite code holds your internet address and the join password (no name). Share it in DMs only, never in a public channel. `collect-logs` removes invite codes and masks addresses, your user name and PC name in the zip.

## Your colour

Every player's Link wears that player's colours on every screen, so you can tell each other apart. In the Longshot kit pick them in the game: Multiplayer tab, **Customize Link** (with Character Select in the game, which every kit has since 0.11.9, the colours are on his screen instead: **−** menu, **Characters** tab (the first), pick Link, **Customize**; the Multiplayer tab's Customize Link page then holds only your name): the tunic and each part of the gear (shields, swords, boots, gauntlets), on your own Link and on the others' screens, saved for the next start ([puppet.md, The Link customizer](puppet.md#the-link-customizer)). With no colour picked, each player wears the colour of their player number.

The tunic colour is also the `color =` line in `coop-options.ini` in the kit's `Squadala files` folder: one of red, orange, yellow, green, cyan, blue, purple, pink, white, black, brown, gray, or any colour as `#RRGGBB` (for example `color = #FF8020`). Your own Link wears that exact colour; the other players see your tunic in the nearest of ten tunic colours. Two players may pick the same colour; nothing stops it, so agree on yours. The Goron and Zora tunics are other models. The kit makes the puppet pack (the textures the colours are drawn with) from your own game by itself, and again after an update that changes it.

## Buttons

Co-op adds no button to play itself except the enemy forms button, and binds no D-pad button: the game's buttons and
the randomizer's (OOTRR) stay as they are. Keys are Longshot's keyboard; the co-op keys are set in Settings.

| Button or key | What it does | Whose |
|---|---|---|
| Left stick | Move | the game |
| Right stick; pressed in | Rotate Camera; Reset Camera | the game |
| A; B, X; Y; ZL; ZR | Actions (held: Dash; also lifts and throws another player: [Lifting](#lifting-a-young-player-0130-row-317)); Jump, Put Away and the like; Attack; Target; Use Item | the game |
| L, R held | Quick Select Items | the game |
| D-pad Up | tap: put a mask or the Lens on or off; **hold: the next mask or the Lens** | the game; the hold is OOTRR's |
| D-pad Down | tap: Toggle Boots; **hold (adult): Iron and Hover Boots** | the game; the hold is OOTRR's |
| D-pad Left / Right | Play Ocarina / Talk to Navi (in a randomizer seed Navi can also take you back) | the game; OOTRR |
| Both sticks in + D-pad Up or Down | Spawn enemies (OOTRR's Difficulty page, off by default) | OOTRR |
| +, − | Open Menu, Open Map; − then **R** to the co-op tabs (Multiplayer, Lobby, Mods) | the game; co-op tabs |
| Left stick held in 0.5 s (or the right stick: Mods > Enemy forms > Forms button) | the forms menu, only with a form unlocked or while in a form; a tap does nothing ([enemy-forms.md](enemy-forms.md)) | co-op |
| B held beside a downed teammate | Revive ([Down but not out](#down-but-not-out)) | co-op |
| **F1** | the Multiplayer tab | co-op |
| **T** / **H** | open the chat / show the chat for a moment ([Chat](#chat-everyone-and-private-0143)) | co-op |
| **F6** | the player list | co-op |
| **V** held | talk, in Push to talk mode ([voice.md](voice.md)) | co-op |
| **Insert** | Longshot's own menu | Longshot |

## On Longshot

The Longshot kit runs the game as a native PC program ([Longshot](https://git.magicbean.dev/MagicBeanDev/Longshot), Team MagicBean and contributors, GPL-3.0; its changes are being merged into [Hookshot](https://git.notrexed.dev/Hookshot/Hookshot)), built on your PC from your own game files ([setup.md](setup.md)). Longshot and emulator players cannot play together: every player needs the same release. The co-op features are drawn over the game's picture: chat with **T** (another key in Settings), the player list with **F6**, the panel with **F7**; name tags and edge arrows show over the other players.

**Voice chat** (Longshot only) is off by default: no microphone, nobody heard, and your HUD line says **You (mic off)**. Turn it on with the Proximity voice chat row in the game's co-op settings, or the line `LICHII_COOP_VOICE=open` in `coop-options.ini`; on, your microphone opens only while you are in a co-op session (never solo). On, it is **open mic**: just talk (silence and quiet noise are not sent). The **Voice mode** row under it switches to **Push to talk (V)**: then hold **V** to talk (`LICHII_COOP_VOICE=ptt`). The others hear you from where your Link stands, up to about 30 m in the same scene, and only players who turned it on hear or talk. "(talking)" or "(muted)" after a name in the player HUD shows who is talking (yours in a **You** row). On speakers rather than headphones, push to talk keeps the others' voices from echoing back. Your microphone: the **Microphone** row right under Proximity voice chat (Left and Right: **Default** or one of the microphones plugged in; `LICHII_COOP_VOICE_MIC`); Default is the one chosen in Longshot's Insert menu (Gameplay: Microphone). More in [voice.md](voice.md).

## When you are done

Our programs change no firewall rule. The router forward Host.bat asks for (UPnP) ends when the server window closes (after a crash, within 10 minutes; a router that only takes permanent forwards keeps it until you remove it on its page, and the server window says so). The invite code stops working when the window closes, and nothing listens then. What you opened by hand stays open until you close it:

- **The firewall rule:** Command Prompt as administrator, `netsh advfirewall firewall delete rule name="OoT co-op server UDP 27510"`.
- **The router's port forward** (if you made one): delete the UDP 27510 rule on the router's Port forwarding page.
- **The virtual LAN:** leave or close the Radmin VPN or Hamachi network when you are not playing.

Add them again the next time you host.

## Does shared progress stay in my save after I disconnect?

Yes, once your game has saved. Shared progress means the items, songs, chests, keys and pickups that other players shared with you. Co-op writes them into your game the same way your own pickups are written: through the game's own flag store, into the copy the game saves. So they behave like progress you made yourself:

- **What is written into your save:** shared key items and upgrades, songs, bottles (empty), maps, compasses, boss keys, small keys, Gold Skulltula tokens, heart pieces, and the chests and one-time pickups that are shared ([host.md](host.md), [items.md](items.md)). They go into the save file the next time **the game** saves (an autosave, for example after you get an item yourself, or when you save from the menu). Co-op never saves the game itself: receiving a shared item does not save by itself. If you close the game before it has saved, the newest changes are lost, as in normal play.
- **Nothing is undone when you disconnect.** Leaving, losing the connection or the host stopping takes nothing out of your game. You keep playing alone with everything you had, and the game saves it as usual.
- **What is not shared, so it is only ever yours:** rupees, ammo, life and magic right now, what is in your bottles, your equipped gear and item buttons ([items.md](items.md), "Rules").
- **While you are away**, you get nothing from the others. When you join again while the host is still hosting, you get what they found in the meantime. You also keep what you found alone: the server merges both, and an item you have is never taken away.
- **Shared progress is not saved by the host's server.** The server is part of the host's game. It keeps the list of shared progress in memory only and stops when the host leaves or closes the game. When the host hosts again, the list fills again from the host's running game, so progress lasts in the players' saves.

## Troubleshooting

For the Longshot kit, with **Host** and **Join** in the game. (Emulator kits: [Emulator kit troubleshooting](#emulator-kit-troubleshooting).) Find the words you see on the screen: the card or the note on **Host** / **Join**, or a line in the chat. Cannot find them? See [Still stuck](#still-stuck).

Some messages still name `Join.bat` or a server window. In the Longshot kit there is neither: use **Join** and **Host** in the game. To update, take **Update now** in the Squadala window or run `Update.bat` in the kit's `Tools` folder ([setup.md, Updating](setup.md#updating); Linux: [setup-linux.md](setup-linux.md#steps)).

### Host fails

| What you see | What to do |
|---|---|
| `cannot listen on port 27510 or the ... after it: another program has it (is a co-op server window open already?)` | Close the other program that uses the port (a second game, an old server), or pick another number with **Port**, then host again. |
| `Forward UDP 27510 to this PC` (Port `shut`), `the router did not open the port ...` | Your router did not open the port. Friends may still get in with the invite code or a room. If not, [forward the UDP port](#without-a-vpn-port-forwarding) or use a [VPN](#when-the-invite-code-does-not-work-a-free-vpn-network). |
| `UDP 27510 forwarded elsewhere` or `Port forwarded elsewhere` | The router already sends that port to another device. Press **Port** and pick another one. Friends then need the new code. |
| `Only this network can join`, or `no invite code: no STUN server answered ...` | No internet address was found. Check your internet connection and that a firewall does not block UDP, then host again. On the same network or VPN, friends can still join. |
| `Strict router: try a relay` (`your router gives every address its own port, so friends may not get through`) | Host with a room name ([relay](#advanced-relay-with-join-codes)), or use a [VPN](#when-the-invite-code-does-not-work-a-free-vpn-network). |
| `relay: ...` (for example `cannot find the relay`) | Check your internet and the **Relay** setting (leave it empty to use Squadala's). A room name is 3 to 24 letters, digits, `-` or `_`. If another host has your room name, wait 30 seconds or pick another. |
| `the join password is shorter than 6 characters`, `the join password has a space; use one without` | Change the join password, or leave it empty to get a random one. |
| `the join password is ...` (longer than 128 bytes, has a control character), `join password not changed: ...` | Pick another join password of 6 or more characters, without spaces. |
| `answer code not used: ...`, `there is no invite code this session, so no answer code`, `paste the friend's ANSWER CODE`, `an answer code is for the host's game` | Paste the friend's whole answer code while you host. If it is older than 10 minutes, or made from an old invite code, ask them to join again and send a new one. |
| `that join password is kept for public games; choose another one` | Choose another join password. |
| `a public game needs the game list's server (Relay) and a room name` | Set a room name, and leave **Relay** as it is, then host again. |
| `Steam friends only needs Steam: turn on Settings > Use Steam ...`, `Steam: ...` | Start Steam, turn on **Use Steam**, host again. See [Steam](#steam-a-steam-code-and-the-friends-section-0150). |
| `Steam stopped: host again to let friends in` | Those already playing stay. Host again to let more friends in. |
| `the server runs, but this game's co-op did not start (see the log)`, `the co-op host stopped: ...` | Leave, restart the game and host again. If it happens again, send the logs ([Still stuck](#still-stuck)). |
| `the name is longer than 16 characters` | Pick a shorter name in **Co-op Settings**. |
| `the network did not start (ENet)` | Restart the game and host again. |
| `already hosting: leave first ...` or `already in a session: leave first ...` | Press **Leave** in the Multiplayer tab, then try again. |

### Join fails

After a refusal the game says `Turned away: <reason>` (on the title screen: `Your friend's game turned this one away: <reason>.`). The reason can stop at the first colon of the message below.

| What you see | What to do |
|---|---|
| `wrong join password: ask the host for it, then start Join.bat again and type it`, or `this host asks for its join password on its own network too ...` | Ask the host for the password, type it on **Join a game**, join again. A new invite code or room line carries it. |
| `the host restarted its server (it has a new join password now) ...` | Ask the host for the new invite code, then join with it. |
| `another co-op version ...`, `wrong protocol version ...`, `the code is from a newer co-op version ...` | You and the host have different releases. Everyone updates to the newest one. |
| `Runs 0.14.3`, `Older version` or `Newer version` on a game in the list | That game runs another release. The older side updates. |
| `wrong game build` | Everyone needs the same game version (1.1.1, update v131072). |
| `server full`, a game marked `(full)`, `This game is full. Try again when someone leaves.` | Wait for a free place. |
| `name taken` | The game asks again for a few seconds, then joins as "Name (2)". If it still says this, change your name in **Co-op Settings**. |
| `bad name`, `the name is longer than 16 characters` | Pick a name of 16 characters or fewer in **Co-op Settings**. |
| `the host took you out of the game: you can join again` | The host kicked you. Join again. |
| `the host banned you from this game` (`You cannot join that game again.`) | The host banned you. Joining again will not work. |
| `the host did not let you in` | Ask the host, or try again later. |
| `Waiting for the host to let you in` | The host has to accept you. Wait, or ask them. |
| `the host plays another randomizer seed than this game ...`, `... plays a seed made outside the game`, `... plays without the randomizer`, `...'s randomizer is switched off`, `...'s randomizer settings changed`, `Your copy of seed ... is not the host's` | If the game offers to set up the host's seed, choose **Yes**; it restarts, then joins again. Otherwise follow what the card says. |
| `your mods differ from the host's (a public game)` | Your game switches your mods to match when you are at the title screen. Then join again. |
| `the host's game is still checking its randomizer seed: join again in a moment` | Wait a moment and join again. |
| `public games need this game's player key ...` | Close the game, start it again, then join. |
| `the server did not ask for the join password, so the game did not join it unencrypted ...` | Ask the host to update, then try again with a new invite code. |
| `invite code not used: this is not a code ...`, `... a letter of the code is wrong or missing ...`, `... the code does not make sense ...`, `... this is the other kind of code ...`, `... the address in the code is not an internet address` | Copy the whole code again and use **Paste code and join**. An invite code goes into **Join**. An answer code goes to the host, who uses **Paste answer code**. |
| `paste the invite code the host sent you, or type the host's address`, `'...' is neither an invite code nor an address this PC can find` | Paste the code or type the address exactly as the host sent it. |
| `type the join password the host sent you (every session has one)` | Type the password. |
| `the relay knows no join code or room ...`, `the relay has no room ...`, `the relay does not know this join code ...` | Check the name or code with the host. A join code changes every time the host starts. |
| `the relay did not let this code or room name in: too many wrong ones ...` | Check the code with the host and **Join** again. If it is right and you still see this, wait 10 minutes. It counts your whole network. |
| `that host already has the most players the relay lets in` | Wait for a free place. |
| `no answer from the relay ...`, `cannot find the relay ...` | Check your internet, and the **Relay** setting. |
| `the host's PC did not answer directly: send the host this ANSWER CODE ...` | Send the host your answer code in a DM. They press **Paste answer code**. |
| `still no way in after 3 minutes ...` | Both routers block a direct way. Use a [VPN](#when-the-invite-code-does-not-work-a-free-vpn-network). |
| `a Steam code needs Steam: turn on Settings > Use Steam ...` | Start Steam, turn on **Use Steam**, join again. |
| `Steam: the host plays another co-op version (protocol ..., this game ...)` | Everyone updates to the newest release. |
| `Steam: that is not a Steam code ...`, `Steam: that Steam code is not a Squadala co-op game`, `Steam: that lobby has no host`, `Steam: the host left that game` | Ask the host for the current Steam code. |
| `Steam: Steam did not let this game into that lobby (a wrong code, the host left, or not friends)`, `Steam: this game lets in only its host's Steam friends` | Check the code, and be Steam friends with the host. |
| `Steam: the host's game did not answer through Steam`, `Steam: nothing from the host through Steam for a minute`, `Steam: the Steam link ended` | Check that both have Steam running and the host is still hosting, then try again. |
| `... (is a Join.bat helper window open? close it)` | Another game or an old helper window on this PC holds the port. Close it, or restart the PC, then join again. |
| It stays on `Connecting...` | Wrong address, or nothing reaches the host. Ask the host for the code again. With port forwarding the rule is UDP, not TCP. With a VPN, both must be in the same VPN network. |
| `this game's co-op did not start (see the log)`, `the network did not start (ENet)`, `Co-op did not start.`, `the co-op join helper stopped: ...`, `the relay join stopped: ...`, `the Steam link stopped: ...` | Restart the game and try again. If it happens again, send the logs. |
| `Co-op came with the game's start: start the game again to change it.` | Close the game and start it again with `Start Squadala`. |

### Dropped while playing

| What you see | What to do |
|---|---|
| `connection lost, reconnecting` | Wait: it tries to get back in. If co-op stops, the game tries the last game again up to 5 times (after 5 seconds, then every 15). After that, use **Join** yourself. |
| `The connection to the host keeps dropping (...). Co-op stopped: choose Join again to retry.` | The game got in and was dropped 4 times in a row within 5 minutes, each time in under a minute, so it stopped trying. You play on alone. The words in brackets say how the last one ended. Use **Join** to try again: the same game's code, room or address keeps the game you are playing, as long as you did not go back to the title. If it keeps happening, send the logs. |
| `The connection was lost and could not be made again. Co-op stopped: choose Join again to retry.` | The 5 tries after a drop all failed. Check that the host still plays, then use **Join**. |
| `connection too slow for the game's traffic, reconnecting` | Close downloads and streams. It gets you back in by itself. |
| `the server could not send this game a message, reconnecting` | Wait: you get everything again when you are back. |
| `The host ended the session.` | The host left or closed the game. Play on alone, or join again when they host. The game does not retry. |
| `Turned away: the host took you out of the game` or `... banned you ...` | See the kick and ban rows above. |
| High ping (over about 150 ms), others jump around | Distance or a slow line. With a VPN, try port forwarding instead. |
| Others show as a fairy, or only as a name, not as Link | Their Link models are not in this game: close it and start it again with `Start Squadala`. If the chat says a mod is in the way, turn that mod off. |

### After the session

| What you see | What to do |
|---|---|
| `Co-op stopped. You play on alone.` | Normal. **Host** or **Join** to play together again. |
| Shared items after leaving | See [Does shared progress stay in my save after I disconnect?](#does-shared-progress-stay-in-my-save-after-i-disconnect) |

### Still stuck

Close the game. On Windows run `collect-logs.cmd` in the kit folder; on Linux run `bash collect-logs.sh`. Then type `/bugreport` on the [Squadala! Discord](https://discord.gg/GwtRKAqng5) with a short description and the zip attached, never on a public issue. Addresses in it are masked.

The game log on Windows is `%LOCALAPPDATA%\Squadala\profile\squadala-run.log`. On Linux it is `longshot_log.txt` (the zip collects it). Co-op lines start with `coop:`.
