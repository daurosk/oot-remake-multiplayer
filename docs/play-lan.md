# Playing on the same network (LAN)

For players on the same home network (the same router, wired or Wi-Fi). Every player has done [setup.md](setup.md) first, with the same release.

One player is the **host**: their PC runs the server, and they play on it too. The others **join**.

## In the game: the Multiplayer tab

Host and Join are in the game's menu, first tab **Multiplayer** ([setup.md](setup.md) step 5 says how to open it; no `.bat` file):

1. **The host** opens **Host a game** in the Multiplayer tab and chooses **Start hosting** (another **Port**, 1 to 65535, default 27510: Settings > Hosting > **Port when you host**), then **Your game** > **Connection** > **Copy address: network** (friends in the same house) or **Copy address: VPN** (friends on Radmin VPN, Hamachi, ZeroTier, Tailscale or WireGuard with you). The game shows one line and has copied it: on the same network just the address and port, for example `192.168.1.20:27510` (no password: the host lets its own network in without it), else, for example on Radmin VPN or Hamachi, `26.12.34.56:27510 abcdefghijklmnopqrst` (a space, then the session's join password). **Copy address: VPN** finds the VPN program's network card by its name and uses its address (Radmin VPN `26.x.x.x`, Hamachi `25.x.x.x`, Tailscale `100.x.x.x`, ZeroTier and WireGuard whatever they give); with no VPN running it says **No VPN found**.
2. The host pastes that line into a chat with the friends (Ctrl+V), or tells them the address, the port and, when the line has one, the password (the word after the address). A line with the join password stays among friends.
3. **The others** open **Join a game** in the Multiplayer tab and either press **Paste code and join** with the line copied (or Ctrl+V on the page), or open **Type an address** and type the host's address into **Type a room or address**, then **Port** and **Password** (the word after the address), then choose **Join**. On the same network (an address such as `192.168.x.x`, `10.x.x.x`, `172.16.x.x` to `172.31.x.x` or `169.254.x.x`) leave the password empty: the host lets its own network in without it (Settings > Hosting, **Password on this network**: **Not needed**; the host decides by the address your connection really comes from, so a player on the internet still needs the password). A host who set it to **Needed** turns an empty password away with *this host asks for its join password on its own network too*: type the password then. Choose **Needed** on a network you do not trust: a tunnel, a VPN or a port forward on it brings players from the internet in from such an address too. The pause menu's Multiplayer tab, **Join a game** > **Games near you**, lists the games on this network; pick one and **Join** (no password to type unless its host chose Needed; [protocol.md](protocol.md), "Same network").
4. If Windows asks about the firewall on the host's PC, allow the game on private networks.

The invite code is for friends over the internet: it holds the host's internet address, which many routers do not let back into the same house. A joiner on a newer version than 0.10.1 also tries this PC and the home network with it, so the invite code then works in the same house and on the same PC too (with Host.bat's own password, or one of 20 letters or more: a short password is not sent across the home network). On 0.10.1, use the **Same house** address. **Code** on the Host screen brings the invite code back (A copies it).

Host, Join and Firewall below are for the older emulator kits (up to the early test release of 2026-11-12, the last with the emulator) with `Host.bat` / `Join.bat`; the firewall rule also applies to `start-server.cmd`.

## Host

1. Double-click `Host.bat`. The first time it asks for your player name.
2. A server window opens with a box that starts **Give your friends ONE of these**, for example:

   ```
   Give your friends ONE of these (they type it in Join.bat):

     192.168.1.20          Same house (friends on your home network or Wi-Fi)
   ```

   Keep that window open while you play; closing it ends the session for everyone.
3. Tell the others the **Same house** address. Without a VPN program it is already copied: paste it into a chat with Ctrl+V. Also give them the line **Join password for this session** from the same window: `Host.bat` makes a new password each time it starts, unless you set your own with `server_password` in `coop-options.ini`. (The window also shows an invite code; that is for friends over the internet, see [play-online.md](play-online.md).)
4. The first time, Windows Firewall asks about `coop_server.exe`: tick **Private networks** and click **Allow access**. If you missed it, see [Firewall](#firewall).
5. Start the game in the emulator and load your save.

## Join

1. Double-click `Join.bat`.
2. Paste or type the host's address (for example `192.168.1.20`) and press Enter, then the join password the host gave you (Join.bat says when you are connected, or what is most likely wrong). Next time Enter keeps the last address and password. The first time it also asks for your player name; use a different one from the others.
3. Start the game and load your save.

In the server window you see `player 2 joined: <name>`, and in each game the panel in the top-left corner lists the other players with their distance. In the same area, each player sees the others as Link.

## Firewall

Only the host needs this, and only UDP port 27510 (or the port in `emulator\user\config\coop.ini`). Joining players connect out and need nothing.

If the others cannot connect, run `check-hosting.cmd` in the kit folder while the server window is open: it checks the server and the firewall and prints the exact command to fix what is wrong (it changes nothing itself). Or allow the server by hand: open **Command Prompt as administrator** on the host, go to your kit folder (the one with `Host.bat`; put in your own path) and add the rule (a 0.14.0 kit has `check-hosting.cmd` in `Tools\` and the server in `Squadala files\server\`; put those paths in):

```
cd /d "C:\Games\oot-coop"
netsh advfirewall firewall add rule name="OoT co-op server UDP 27510" dir=in action=allow program="%CD%\server\coop_server.exe" protocol=UDP localport=27510 profile=private remoteip=localsubnet
```

The rule lets in only what it must:

- `program=...`: only the co-op server, not any other program that might listen on that port later.
- `profile=private`: only on networks Windows calls Private (your home), never on a café or hotel Wi-Fi.
- `remoteip=localsubnet`: only PCs on your own network, not the whole internet.

Windows must also see your home network as **Private** (Settings > Network & internet > your connection > Network profile type). On a **Public** network the rule does not apply: switch your home network to Private rather than widening the rule. Never allow the port on Public networks for every address.

If you move the kit to another folder, delete the rule and add it again from the new folder.

### When you are done

The server opens nothing by itself: when its window is closed, nothing listens. The rule stays until you delete it, so remove it when you stop playing for a while (Command Prompt as administrator):

```
netsh advfirewall firewall delete rule name="OoT co-op server UDP 27510"
```

## Two to four players on one PC

One kit, one click: each player gets a game of their own in a window, with their own controller (below). **Split screen in one game** (0.13.0, now off and experimental): `local_split = on` in the kit's `coop-options.ini` tries ONE game with a view per player instead, each controller its own Link once a save is loaded; when the game cannot make the views, the start says why once and opens a window per player. It was on by default in 0.13.0 and 0.13.1, and players who pressed 2 said nothing happened, so 0.13.2 opens a window per player again.

**A window per player** (the default): each player gets a game of their own in a window, with their own controller. The games fill the screen side by side (2 players, each the whole height of its half) or in quarters (3 or 4), and each game draws its picture at its own window's size and shape, so a half shows a full, narrower picture (no black bars, nothing stretched), with the HUD and menus fitted to it. This also works on a 4K screen at 150 % or any other Windows scaling. Each game needs about 10 GB of memory (RAM + page file; 2 players about 20 GB, 4 about 40 GB) and about 4 GB of video memory (2 players: an 8 GB card, 4 players: 16 GB). From 0.14.3 the start gives each game its share of the card (the start window says it: `each of the 2 games gets 4096 MB of video memory`) and, when a share would be under 4 GB, starts no game and says so: play with fewer players on that PC, or online with a second PC.

1. **Plug in the controllers** before you start. They are numbered in the order they were connected: the first one plugged in is controller 1. Every game on the PC uses the same numbers, also a game started after the controllers were plugged in. A controller that turns off or is unplugged gets its number back when it returns. Steam Controller / Steam Deck pads with Steam Input on show twice (the real pad and Steam's stand-in): choose the stand-in in the game, and it gets no motion controls from it.
2. **Double-click `Start Squadala Local Co-op.bat`** (new in 0.13.0; the setup window from 0.14.0). It starts as `Start Squadala.bat` does (the same checks, update and game build) and, before any game opens, shows the **Local co-op setup** window, filled in with your last setup: how many players (2, 3 or 4), a game each or split screen, the layout (one monitor each, full screen or a window per player; side by side, top and bottom, quarters, free windows) with a picture of your monitors showing where each game will open, each player's monitor, screen (full screen or window), name and tunic colour, and each player's controller: in the window, each player presses **A** or **B** on their controller (it goes to the first player still on *Press A or B on your controller*; a row lights up while it is held), and player 1 may pick **Keyboard + mouse** instead. The controller is saved by its device (`local_pads` in `coop-options.ini`, never a path), and drives that player's game whatever order Windows lists the controllers in (also on Longshot 4, where the launcher reads the controllers through the same SDL3 the game's builder uses. Limits on Longshot 4: two controllers of the same model are told apart only by their order, and can swap when one is unplugged and plugged back while the games run; an `SDL_` controller switch set for the game is not used by the launcher, so with one the claim may not find the controller; the builder's own controllers (a Switch 2 Pro Controller over USB, a GameCube adapter) cannot be picked with A, so that player stays on *Press A or B* and gets the next free controller); a player with none picked gets the next free one. **Enter = Start** (it is saved for next time), **Esc = Start alone**. A shortcut to `"Start Squadala Local Co-op.bat" 3` (or 2 or 4) skips the window and uses the saved layout (it opens anyway when something is wrong, such as a monitor that is gone). **Or double-click `Start Squadala.bat`, then press a key** in its window while it starts; its first lines say so in blue: **S** or **2-4** opens the setup window, **L** starts the last setup without it (shown only once a setup is saved). The key counts at any moment before the game opens, also while another line or question is on screen. A quick start (no update, no game build) waits 3 seconds with the line *Local co-op: press L, S, 2, 3 or 4 now (the game starts in 3 s ...)*, so there is time to press it. No key: just you, one game, nothing asked. **The simple way, with no key at the start:** start Squadala as usual, then in the game open the **−** menu, **Multiplayer**, **Local co-op** and press **Start the games** (below, "From the game").
3. **The games start one after another.** Game 1 is your kit's own game, with your saves; it **hosts** the session itself (only the games of this PC can join it). Games 2 to 4 join it by themselves. Each player loads their save, or presses **Continue**, as in any join: players 2 to 4 get the host's save when they join. Their own files (saves, logs, name, controller and look) stay in `%LOCALAPPDATA%\Squadala\profileB`, `profileC` and `profileD` (0.13 kits: `hookshot\game\local-players\player2` to `player4` in the kit).
4. **Controllers:** game 1 reads controller 1 and the keyboard and mouse (when its window is in front); game 2 reads controller 2, game 3 controller 3, game 4 controller 4, each also while another window is in front. A game that reads the wrong one: its **Multiplayer** tab, **Settings > Controls > Controller** (it applies at once and is kept for that player).
5. **Names and colours:** players 2 to 4 are "Player 2" to "Player 4" until they type a name in their game; each wears the colour of their player number until they pick one in **Customize**.
6. **Frame rate:** while two or more games run on this PC, each runs at 60 FPS at most, so the window in front can no longer take the PC and leave the others choppy. A higher or uncapped frame cap comes back when you play alone; the Insert menu keeps showing your own cap. `LICHII_COOP_LOCAL_PACE=off` in the kit's `coop-options.ini` keeps your own cap. On a PC that cannot hold 60 in every window the games can still look uneven: set `local_fps = 30` in `coop-options.ini` and every game runs at the same steady 30.
7. **Settings** in the kit's `coop-options.ini` and those changed in any game's **Settings** count for every game (each player's controller, **Aim with the left stick** and look are their own, in their game's `coop-player.ini`).
8. **To stop**, close game 1: the other games get "the host left" and can be closed. `collect-logs.cmd` takes every game's log.

**From the game:** in a game started alone, open the **−** menu, **Multiplayer**, **Local co-op**. Pick **Games on this PC** (2, 3 or 4, this game included) and press **Start the games** twice (**save first**: this game restarts so that its picture fills its part of the screen, and you load your save or press Continue again): this game hosts the session (this PC's games only) and the other games open in their own windows beside it, each its own player (controller 2 to 4, its own colour and name, its own folder as above) and join it. This game reads controller 1 and the keyboard from then on (unless you chose another controller in Settings). The page then says **Players in: 2 of 3** and what the start did ("Did not start: player 3." with the reason in the Start row's help). A game that did not start, or that a player closed: **Start missing games** on the same page starts only the missing ones into the same session (a game closed by mistake comes back with its player's save, controller, colour and name). Raise the count later the same way. Game 1 closed while the others stay open: start it again and press **Start the games**: it hosts the same session again, and the others join it from their **Multiplayer** tab (or by themselves with Auto-rejoin on). A game's picture takes its shape when the game starts, which is why this game restarts: every window then fills its part, no black bars. If it cannot restart (its window did not close), it keeps running as it is, with bars in its part, and the other games still start. The page is not offered in a friend's game or one you host online (leave it first), and not on Linux. The games started this way run at 60 FPS at most while two or more are open, as in step 6; for the same steady `local_fps` in every game, start them from `Start Squadala.bat` as in step 2.

Friends on other PCs cannot join this session (it is this PC's only). To play with them too, host from game 1's **Multiplayer** tab instead (with 1 player on this PC), or use Nucleus Co-op below.

### By hand, with two kits

The way before 0.12.0 still works: two kits, each started once, each game with its own controller (`LICHII_COOP_PAD=1` in kit 1's `coop-options.ini`, `LICHII_COOP_PAD=2` or `none` in kit 2's, or the **Multiplayer** tab's **Settings > Controls > Controller** row), **Host a game** then **Your game > Connection > Copy address: network** in kit 1's game (it copies one line), **Join** in kit 2's (the line is filled in). `LICHII_COOP_KEYBOARD=off` keeps the keyboard out of a controller game; `always` makes a game read the keys even behind the other window (no mouse).

Each game's log (from 0.14.0 `squadala-run.log` in that player's profile folder under `%LOCALAPPDATA%\Squadala`; 0.13 kits: `longshot_log.txt` in the `logs` folder of its game folder) says what it chose: `hid: this game's controller: one pad (1)` and `coop: controller 1, keyboard focus`. The default (no line, or `LICHII_COOP_PAD=auto`) is the game's own way: every controller, in the window in front only. A log line `this Hookshot cannot choose a controller` means that kit's game is older than the kit: start `Start Squadala.bat` again and let it update the game.

## Split screen (experimental)

[Nucleus Co-op](https://github.com/SplitScreen-Me/splitscreenme-nucleus) is a free Windows tool. It does what the section above does by hand, in one click, for 2 to 4 players: it starts one copy of the game per player and places the windows to fill the screen (or several screens). Player 1's game hosts on this PC, and the others join it. Longshot only.

**Nucleus Co-op is for 0.13.x kits.** On 0.14.0 use `Start Squadala Local Co-op.bat` ([local-coop.md](local-coop.md#two-monitors): *One monitor each*, chosen before the games open); it needs no Nucleus.

Split screen is **experimental** in this release: each player runs a **full game**. Each copy takes about 10 GB of RAM, so 2 players need about 20 GB free and 4 need about 40 GB (the start says so in one line when this PC has less free, page file included), and a strong graphics card, with its memory for each copy. Without Nucleus, `Start Squadala.bat` does the same from one kit ([above](#two-to-four-players-on-one-pc)); Nucleus adds friends on other PCs joining the same session. Native split screen (one game, one world, every player's view in it; [local-coop.md](local-coop.md)) comes in a later release.

1. **Once:** install Nucleus and our handler as [tools/nucleus/README.md](../tools/nucleus/README.md) says (unzip Nucleus, copy `OoTCoop.js` from the kit's `nucleus` folder into Nucleus's `handlers` folder, then **+ / Add game** and pick the `longshot.exe` of your kit's co-op game; the handler is not on Nucleus's handler hub). After that, each `Start Squadala.bat` and `Update.bat` puts the kit's handler over that copy. The co-op game must be built from this release or a later one. With an older one, every copy reads the same controller: start `Start Squadala.bat` once, so it brings the game up to date.
2. **Plug in the controllers**, start Nucleus and choose **OoT Co-op (Longshot)**. Drag each controller (and the keyboard, for a keyboard-and-mouse player) onto a part of the screen, give each player a name. Under **This PC**, keep **Host on this PC**, or choose **Join a game on this network** when another PC on your network hosts ([below](#join-a-game-on-this-network)). Nucleus keeps the choice in a saved profile. Then press **Play**.
3. **The first time**, Windows asks to let Nucleus make changes. Nucleus makes the links to the game's files as administrator. Later starts do not ask.
4. The games start one after another, about 15 seconds apart. With **Host on this PC**, player 1's start also opens the server in a window of its own (below). Each game on this PC joins it by itself: the players on this PC need nothing else. Player 1 hosts and plays their own saves. Players 2 to 4 get the host's save when they join, and their own files stay in `nucleus-players\player2` to `player4` beside the game.
5. Each controller works in its own window, even while another window is in front. The keyboard and mouse go to the keyboard player's window when it is in front: click it to play there. If a game reads the wrong controller, choose the right one on its **Multiplayer** tab, under **Settings > Controls > Controller** (it applies at once).
6. **To stop**, end the session in Nucleus. It closes the games and the server. It closes **every** `coop_server.exe` on this PC, so do not host with `Host.bat` or `start-server.cmd` at the same time. If one of those (or a session not ended) is still running when you press **Play**, nothing is started and the handler says so: this PC's games would join that old session as guests (with whoever took over as host there) instead of hosting. Close that server window, end the session and press **Play** again.
7. **"Access is denied"** (Nucleus says it "failed setting up the handler", or the handler names these steps): Windows refused a link or the game's start. Nucleus needs one of these: your antivirus may block Nucleus's own helper `utils\StartGame.exe`, which makes the links (also for an administrator): restore it from the quarantine (Windows Security > Protection history) and add the Nucleus folder and the kit folder to the antivirus's exclusions; or run `NucleusCoop.exe` as administrator; or in Windows Security > Ransomware protection allow `NucleusCoop.exe` and `longshot.exe` (or turn Controlled folder access off); or keep the kit and Nucleus on the same NTFS drive; or delete `C:\NucleusApp\content\OoTCoopLongshot` and press **Play** again. The supported way is the kit's own local co-op (`Start Squadala Local Co-op.bat`, [above](#two-to-four-players-on-one-pc)), no Nucleus needed. If it still fails, run `collect-logs.cmd` before you start Nucleus again (Nucleus empties its log at its start): its zip has Nucleus's own `app.log`, its error files and `debug-log.txt`.

### The server and friends on other PCs

Player 1's start runs the kit's own `start-server.cmd`, as `Host.bat` does:

- The server listens on every address of this PC, on the kit's port (`port` in the kit's `coop.ini`, else 27510), with the kit's join password (`server_password` in `coop-options.ini`, else a new one for this session). `server_bind` and `server_allow` in `coop-options.ini` count too; the players on this PC are always let in.
- It asks your router to forward the port (UPnP; `upnp = no` turns it off) and shows an **invite code** in its window a few seconds later, already copied to the clipboard. Send it to your friends in DMs only: it holds your internet address and the join password.
- Each friend on another PC opens **Join** in the Multiplayer tab of their own game, pastes the code (it is filled in already when it is on their clipboard) and chooses **Join** ([play-online.md](play-online.md#in-the-game-host-and-an-invite-code-the-longshot-kit)).
- The players on this PC join by themselves at 127.0.0.1.
- The first time, Windows may ask to let `coop_server.exe` through its firewall: allow it ([Firewall](#firewall) above). The Nucleus windows may cover the prompt and the server window: press Alt+Tab to find them.

### Two PCs, two or more players on each (Join a game on another PC)

PC 1 uses Nucleus with **This PC: Host on this PC** (above) and its server window shows the invite code. On **PC 2**, Nucleus can join that host too, with every game of PC 2:

1. On PC 2, run `Update.bat` of the newer kit, or copy `OoTCoop.js` from its `Squadala files\nucleus` folder into Nucleus's `handlers` folder (the handler of 0.11.7 or older has no such choice).
2. Put the host's invite code (or, for a VPN or the same network, its line `address:port password`) as the **first line** of `nucleus-players\join.txt` beside the game (make the file; the folder appears at the first start), or just copy it: with no `join.txt`, the handler reads the clipboard. Nucleus's options are lists of choices, so there is no box to type it in.
3. Under **This PC** choose **Join a game on another PC**, set up the players and press **Play**. No server is started on PC 2: every game there writes its `coop.ini` to join the host directly, with the host's join password.
4. A code the handler cannot read (a letter missing, an answer code, a code from a newer version) is told to you in a message box (and Nucleus's log) and nothing is started (the first game's start is abandoned with an error, no game opens); fix `join.txt` and press **Play** again.

Ending the session closes only the games: this mode closes no `coop_server.exe`, so a server of your own on PC 2 keeps running. The games connect straight to the host's address from the code, with no join helper (the helper window of `Join.bat` serves one game only). That works when the host's router forwards the port (UPnP) or you are on a VPN or the same network (use the host's **Copy address: network** or **Copy address: VPN** line then); if the answer-code way through the routers is the only one that works for you, play one game per PC with the game's own **Join** instead.

**"Co-op is already running" when starting a second game by hand:** `play.ps1` refuses a second copy of the same kit's exe. Nucleus makes one folder per player, so this mode does not meet it; by hand, use a second kit folder (as above).

The game windows start in front of the server window. To see the invite code again, Alt+Tab to the window named **Squadala server**, or paste the clipboard right after the start.

### Join a game on this network

With **This PC: Join a game on this network**, nobody on this PC starts a server. Each game joins the first game hosted on your network that it can join, with no password: a host lets its own network in. To join one host only, put `join_lan_host = <host's name>` in the kit's `coop-options.ini`. With no host found after 60 seconds, the game says so: pick one in the pause menu's Multiplayer tab, **Join a game** > **Games near you**. Saves, controllers and the 15 seconds between starts are as above. Ending the session closes only the games: this mode closes no `coop_server.exe`, so a server of your own on this PC keeps running.

### Join a game on another PC

With **This PC: Join a game on another PC**, nobody on this PC starts a server and every game joins one host elsewhere. Copy the host's invite code (or its Same network / VPN line, `address:port password`), or put it as the first line of `nucleus-players\join.txt` beside the game, then press Play. Each game connects directly to the host's address, so the host needs a router forward, a VPN or the same network. A missing or wrong code starts nothing and says why.

## Something does not work

Find the message you see in [play-online.md, Troubleshooting](play-online.md#troubleshooting): the Host, Join and dropped-while-playing tables apply on a home network too. On a LAN also check:

- **No game under Games near you:** both PCs on the same network (not a guest Wi-Fi), the host is hosting, and Windows Firewall lets the host's game through.
- **A wrong version on a game in the list** (`Runs ...`, `Older version`, `Newer version`): everyone updates to the same release.
- **Still stuck:** [send the logs](play-online.md#still-stuck).
