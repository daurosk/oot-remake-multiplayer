# Local co-op (split screen)

Status: in work, not in any release. What is in the code today: the layout maths, the switchboard
the menu talks to, the second player's own Player and controller on Hookshot, and each local player
as its own player online (below), with unit tests. Nothing here has run in the game yet except the research run. Player 1's view goes into its part of the picture (step 3a); the other players' views come next.

## The goal

Two to four players on one PC, each with a controller (or the keyboard and mouse) and a view of
their own, in **one** running game: one world simulation, not one game per player. A split-screen
game can host or join an online session, where each local player is a player of their own (number,
name, colour), so the others see every local Link and the local players see everyone else.
The cost over single player should stay small: the views together draw about as many pixels as one
full picture.

## Frame rate with one game per player (today)

Until split screen in one game is in a release, local co-op is one game per player. While two to four
Squadala games run on one PC, each holds itself to 60 FPS at most (`hookshot/src/coop_local_pace.h`,
Hookshot patch 0071 `frame_cap`; reports/design-unfocus-436.md): the window in front can no longer take
the PC with a higher or uncapped cap and leave the others uneven. A game alone keeps its own cap; the
Insert menu keeps showing it. `LICHII_COOP_LOCAL_PACE=off` keeps a game's own cap. A PC that cannot hold
60 in every window still gives the windows behind uneven frames: `local_fps = 30` (coop-options.ini).

## Music with one game per player

Only game 1 plays the game's music (field, battle, boss, fanfares, song jingles, cutscene music); every game plays
its own sound effects. `local_music = all` in `coop-options.ini` (in `Squadala files`) gives every game its music, as
before 0.15.0; `one` (the default) or any other value: game 1 alone. Games 2..N start with `LICHII_COOP_MUSIC=off`
for that run (patch-v4 0064), and their log says `coop: local co-op: LICHII_COOP_MUSIC=off: music off in this game`.
Split screen in one game, a game started alone, online play: the music as always.

## Choosing the layout

Where each player's game goes is set in the kit's `coop-options.ini` (in `Squadala files`). The **setup window** writes it
(design-local-coop-layouts phase 2, `scripts/local-setup.ps1`): it opens before any game, from
`Start Squadala Local Co-op.bat` (always, filled in with the last setup) or when S, 2, 3 or 4 is pressed
while `Start Squadala.bat` starts. It has the number of players, a game each or split screen, the layout
with a picture of the monitors and each player's box where the game will open, the monitor and the screen (full screen or window) per player,
the picture's shape, each player's name and tunic colour (empty = keep), and the Notes and Problems of
the plan. Enter = Start (every key saved), Esc = Start alone. New in the window: `auto` is chosen when
nothing is saved yet. With a saved setup the start's blue line offers **L = last setup**: it starts the
saved setup without the window when its plan has no Problems (a monitor gone, too few monitors for
`monitors`); with a Problem the window opens with it in red. `"Start Squadala Local Co-op.bat" 3`
(2 or 4) skips the window the same way. No window possible (no desktop): the console question as
before. The window also writes `local_players` and `local_split`. Without any of these keys nothing
changes: the main monitor, side by side for 2 players, quarters for 3-4.

| Key | Values | What it does |
|---|---|---|
| `local_layout` | `tile` (default), `monitors`, `auto`, `side`, `stacked`, `quarters`, `free` | `monitors`: each game on its own monitor, full screen unless `local_full` says `window`. `auto`: `monitors` when there are enough, else shared. `side` / `stacked` / `quarters`: all on one monitor. `free`: the windows stay where the games open them (F11 in a game for full screen). |
| `local_monitors` | e.g. `\\.\DISPLAY2, \\.\DISPLAY1` or `2, 1` | Each player's monitor, by Windows' device name or by our number (1 = leftmost, then top to bottom). `side` / `stacked` / `quarters` use player 1's. |
| `local_full` | e.g. `window, full` | Each player's screen when alone on a monitor: `full` (full screen), `window` (fills the monitor as a window), empty = auto (full screen under `monitors` / `auto`). A player who shares a monitor is always a window. |
| `local_share` | `side` (default), `stacked`, `quarters` | How 2+ players on one monitor share it under `monitors` / `auto`. |
| `local_fit` | `fill` (default), `16:9` | `fill`: each picture takes its window's shape. `16:9`: the game's own picture, black bars. |

- Full screen is the game's own (the Insert menu's Fullscreen row, the message `WM_APP + 7`): the
  launcher puts the window on its monitor first, then asks; on Longshot 4 that game runs Borderless, so a
  click on another monitor never minimises it. The start writes `window N full screen on monitor M: yes/no`.
- A saved Fullscreen monitor in a game's Insert menu wins over the window's monitor. When a game goes full
  screen on the wrong monitor the launcher puts it back as a window filling its monitor and says to set
  that setting to Auto. Players 2-4 on Longshot 3 always run with it on Auto.
- Every game still starts windowed, so several games never stack full screen on one monitor.
- Longshot 4: a game restarted from its own settings (Output resolution, then Restart now) comes back in
  the same session, in its place (full screen or a window on its own monitor, or its part of the shared screen), with
  the launcher's run values (they are never saved); a setting you changed in that game is yours. A window
  you dragged or resized by hand comes back where you left it.
- Longshot 4, window memory: each game remembers its own window. Drag or resize a game's window, or put it
  full screen with F11 (or take it out of full screen), and at the next local co-op start (also Start missing
  games) that game opens there again, on that monitor. It is remembered for that player's part of the setup:
  another layout, player count or monitor uses the setup's place, and the remembered one comes back when that
  setup does. A place whose monitor is gone, or with less than 100 pixels on the screen, is not used (the
  start says why). The start says "your own place" for such a window. **Place the windows** puts every game
  back in the setup's places and forgets the remembered ones, so they stay there at the next start. A game
  started alone is never affected.
- Monitors are known by their identity, not only by their number: the setup window saves each chosen monitor's
  identity (`local_monitor_ids`, written by the window beside `local_monitors`; not to be typed), so a monitor
  that Windows numbers again after it is unplugged and plugged back keeps its player, and its remembered window
  place. A monitor that is unplugged is a Problem and its player plays on another monitor; when it is back, the
  next start puts the player there again, at their own place. A remembered place on a monitor that moved comes
  along with it; on a monitor that changed size it is not used (the start says so).
- The start says the plan (and writes it to `logs\local-coop.log`): Notes (the start goes on), Problems
  (a monitor in `local_monitors` that is gone, fewer monitors than players for `monitors`). The start
  still goes on with a Problem: the shared or other monitor it says.
- Monitor names: "Windows: n" is the number in the device name `\\.\DISPLAYn`; it is usually, not
  always, the number Windows Settings shows.
- A game that moves to a monitor with another scale (DPI) is sized for that monitor's scale.
- `local_players` (2-4, the window's count; a 0.13.x `hookshot\local-players.txt` is still read once
  for it and no longer written).

### From the game

Multiplayer > Local co-op has two rows for these keys, in the pause tab and in the overlay menu:
**Layout** (`local_layout`) and **Picture** (`local_fit`). They save to `coop-options.ini`; nothing is
written until a row is changed, and a game writes only the row it changed (the games of a PC share the
file). In split screen (`local_split = on`, 0.13 kits only: Longshot 4 has no split screen, so the line
counts for nothing there) the one-monitor layouts and Picture are not offered: those belong to the game's
own views.

**Start the games** opens no window and uses the saved choice. When every game runs, the row reads
**Place the windows** and puts each running game where the plan says. A full-screen window that the plan
wants as a window, or on another monitor, leaves full screen first; one already right is left alone, and
`free` moves nothing. With no saved layout, a full-screen window stays as it is.

A game takes its picture's shape when it starts. On Longshot v4 kits, when a new Layout or Picture gives a
running game another shape, **Place the windows** refits it in two presses. The first press moves what can
move and names the games that must restart ("Everyone save, press again: restarts 2, 3."). Everyone saves,
then the second press restarts exactly those games; they come back in the same session, in their new place
and shape, at the title (load a save or press Continue). When game 1 must restart, all games restart with it
("all games restart"). Each then takes its part's picture again; a picture a player chose in the game comes
back if they choose it again. Leaving the page (Back) or changing Games on this PC, Layout or Picture drops
the ask: the next press asks again. A game whose shape still fits is only moved.

- "Placed; not refit: 2": game 2 was not started by the kit's last start, or its player chose its own full
  screen, mode or monitor in the game. It is moved only. Close it and press **Start missing games** to refit
  it. Game 1 listed there: restart Squadala to refit it (this happens when the launcher runs inside game 1's
  job, where it must never close game 1). A frame cap, mouse camera or Field of view changed in a game does
  not count: that game is still refit.
- A game that was only moved keeps the old place in its builder: if Longshot restarts it by itself (Output
  resolution, Restart now), it comes back there, and game 1 moves it back into its part within a few seconds.
  Nothing is started then, and a game closed on purpose stays closed. When game 1 itself restarts that way the
  session ends as before; one press of Place the windows puts its window back.
- Games 2-4 restarted from game 1 run inside game 1's job when Windows does not let the launcher out of it:
  closing game 1 closes them too, as with the games it starts.
- On a Longshot v3 kit nothing restarts: the windows are only placed.

**Each game's controller.** Game 1 reads the controller the start gave it (and the keyboard and mouse while its
window is in front); games 2 to 4 read only their own controller, never the keyboard, also while their window is
behind. Each player's choice is in their game's `coop-player.ini`: on Longshot v3 beside that game, on Longshot 4 in
its profile's `squadala` folder (`profileB\squadala`), as `CoopTitleMenu::PlayerOptionsDir` reads it. 0.14.0 rc1
read it beside the module home, which every profile shares, so games 2 to 4 found none and read every controller and
the keyboard: one controller drove both games (fix-local-controller-fov). Its log line says the seat:
`coop: controller 2, keyboard off`.

**Field of view.** Every game keeps its player's own Field of view, as a game started alone. Before 0.14.0 the kit
started each game at 150% (row 325); that is undone (owner, 2026-12-08).

## Two monitors

One monitor each: every player's game opens on its own monitor, at that monitor's size: full screen, or a window
filling it when that player's **Screen** says **Window** (`local_full`).
Choose it **before the games open**, in the setup window of `Start Squadala Local Co-op.bat`:

1. Open the setup window (Enter on the bat; or **S** while `Start Squadala.bat` starts).
2. Set **a game each** and the layout **One monitor each** (`local_layout = monitors`). The picture of your
   monitors shows each player's box; pick the monitor for each player (`local_monitors`) and their **Screen**:
   Auto or Full screen (full screen), or Window (a window filling that monitor) (`local_full`).
3. Press **Enter**. Each game opens on its monitor. The picture's shape follows that monitor, so a full
   screen is not a narrow band: a game takes the shape of its part of the screen when it starts, which is why the
   choice has to be made before the games open.

**Place the windows** (Multiplayer > Local co-op) moves running games onto their monitors too, but each
picture keeps the shape it started with until that game is started again.

If you pick a shared layout (side by side, top and bottom, quarters) the games share one monitor in windows.

Use **Start Squadala Local Co-op** for this, not Nucleus Co-op. Nucleus Co-op is for 0.13.x kits only; on
0.14.0 the kit's own local co-op does the same job and also has this setup window.

Changing the resolution in a game (Insert menu, Output resolution, Restart now): in 0.14.0 the game comes
back in the same session, and the run's values the kit gave it (resolution, frame rate cap, field of view,
Skip title) outlive Longshot's own restart. They are never saved to `settings.toml`: a setting the player
changes in game wins. A window dragged or resized by hand comes back in the place the kit gave it.

## On Linux and Steam Deck

The Linux kit (Longshot 4) has the same local co-op with one game window per player (design-linux-local-coop).
Start `bash start-squadala-local-coop.sh` in the kit folder instead of `start-squadala.sh`, or the menu entry
**Squadala Local Co-op** (the first start adds it beside **Squadala**). It shows your last setup:

- **Enter** starts with it (no answer in 15 s: the same). **c** changes it: how many players (2-4), the layout (the
  Windows list: auto, own monitor each, side by side, top and bottom, quarters, shared monitor, free), each player's
  monitor (with two or more), each player's name and tunic colour, and **Save as** a name. A saved setup's number
  loads it (then Enter starts, or c changes one answer of it). Up to 3 saved setups.
- From the menu entry (no terminal) the same questions come as dialogs: kdialog (KDE, Steam Deck Desktop Mode), else
  zenity (one form; an empty field keeps what it was). With neither, the saved setup starts as it is. Closing the first
  dialog opens one game (just you).
- `bash start-squadala-local-coop.sh 3` asks nothing (3 players, the saved layout).
- The answers are saved in `coop-options.ini` with the same keys as Windows (`local_players`, `local_layout`,
  `local_monitors`, `local_share`, `local_fit`, `local_full`, `local_preset_1..3`, player 1's `color`), so one kit
  folder means the same on both. Names and colours go to each player's own files (below).

Everything a normal start does runs first (update, build, checks); then game 1 opens (keyboard and controller 1, it
hosts on this PC) and, once it runs, games 2-4 (controllers 2-4, mouse camera off), already joined to it.
`start-squadala.sh` alone still opens one game.

- Each player has a Squadala profile of their own beside yours (`~/.local/share/squadala/profileB`, `profileC`,
  `profileD`): own saves, own name and colour (`profileB/squadala/coop.ini`), own controller
  (`profileB/squadala/coop-player.ini`, `LICHII_COOP_PAD`). Your mods are mirrored into theirs at each start (hard
  links: no extra space on the same disk).
- On an X11 desktop or XWayland each window goes to its place of the layout (its part of a monitor, or its own monitor,
  full screen where `local_full` says so) and its picture has that shape. Without X, your desktop places them.
- Window memory (as on Windows): on X11 (or XWayland) a game you moved, resized or put full screen comes back there at
  the next start, and after Longshot's own restart of that game; the plan line says "your own place". The game writes
  `profileB/squadala/window-now.txt`, the start keeps it in `window-places.txt` per layout slot. A monitor is known by
  its X name (DP-1, HDMI-1); unplugged, the layout's place is used and the remembered one kept for when it is back.
  Move a window back to its place to forget it (Place the windows does not move running games on Linux). A game on
  Wayland without XWayland has no window position: nothing is remembered there (its log says so).
- `local_fps = 30` or `60` in `coop-options.ini` caps every game, as on Windows.
- Only game 1 plays the music (every game its sound effects); `local_music = all` gives every game its music, as on
  Windows.
- The kit's log: `Squadala files/data/logs/local-coop.log`; each game's output: `data/logs/game-output-player<N>.log`
  (`bash start-squadala.sh --logs` takes them).
- Steam Deck: Desktop Mode only. Game Mode shows one window at a time, so there the start says so and opens one game.
  Start Steam in Desktop Mode first, so the controllers act as controllers (without it they move the mouse).
- From the game (as on Windows): in a game started alone, **Multiplayer > Local co-op > Games on this PC** and **Start
  the games** opens the others, already joined to this game (it keeps its save and its window); **Start missing
  games** opens only the ones not running (a game that closed). Each new window goes to its place of the layout. The
  launcher's own log: `data/logs/local-coop-start.log`. Game 1 is never restarted on Linux to refit its picture: start
  it with `start-squadala-local-coop.sh` for that.

## How it is built

| Part | How |
|---|---|
| Players | Each local player after the first is the game's own `Player_Child` / `Player_Adult`, made as the other players' real Link is (the native player work) and run by the game's own player code. |
| Input | The game's own controller code: a pad a local player takes is the game's Npad No.2 to No.4, and that player's Player asks the game for that controller (below). The first player keeps every device nobody else took. |
| Views | The game's renderer draws in layers; the world is the layer `Main_3D_0`, and layer numbers 1 to 4 are free. The plan is one more world layer and one more camera per local player, each with its own part of the picture, made the game's own way, so culling and drawing per view are the engine's, and everything per scene is done once. |
| HUD | The first player keeps the game's HUD inside their view. The others get co-op's own HUD (hearts and items) first. |
| Online | One connection; every local player joins as their own player through it (types 460 to 469, [protocol.md](protocol.md#local-players-protocol-11)). |

The facts this stands on were read from the game's code (build `e0f3ccfa`), not yet seen in play:
where a second world layer keeps its camera and viewport, and the camera actor's name, come from a
first run with a log.

## The second player (Hookshot)

`lichii/hook/coop_local_game.{h,cpp}` is `CoopLocal::Game` on Hookshot; `coop_local_input.h` is the
input routing, with no game code (`tests/lichii/local_game_test.cpp`).

- **The Player.** Local player k (2 to 4 on screen, 1 to 3 in the code) is a target of the puppet
  Director with the number 16 + k (17 to 19: past every session number, offline and online), made
  beside the first Link as `Player_<Age>` and then left to the game's player code
  ([native-player.md](native-player.md)). After a scene change the Director makes it again, and the
  input follows the new actor.
- **The pad** (Hookshot patch 0016, on top of pad-select's 0015, `host/pad_sdl.c`, `host/nn_hid.c`):
  the exe exports `hos_coop_pad_info`, `hos_coop_pad_read` and `hos_coop_pad_take`
  (`hookshot/src/hos_coop_pads.h`), found by name as patch 0008's. Pads are named as 0015 names
  them, by their place in SDL's list (from 1); 0015's filter of this game's pads keeps a taken pad
  too. A taken pad leaves the first player's merged pad (and its motion), its rumble stops, and the
  game's reads of Npad No.(k+1) get it (with the menu's button binds). The keyboard and mouse stay the
  first player's. Without the patch, local co-op is not offered. Patch 0017 is native-puppets-b2's
  wraps alone (its draft 0010, renumbered so 0010 stays b2's number; after 0005 and 0007). On the Longshot pin (hookshot/PIN) 0016 is ported (only its context: Longshot's comments and 0015's HD-rumble block); 0001-0005, 0007-0009, 0012, 0015, 0016 and 0017 apply there in number order. A pad that reconnects (a new opening) goes back to the first
  player in Hookshot; the seat takes it again at the next frame.
- **The read.** The Player's two pad reads (wraps 16 and 17) ask the controller manager's
  getController (main+0x3b25e00, wrap 19) for controller 0. While the Player of local player k
  reads, that ask becomes controller k, if the manager has one; every other reader (menus, the
  Ocarina, the first Link) still gets controller 0. So the game makes its own held, pressed and
  released words for that pad.
- **Not yet seen in a run:** that the game reads Npad No.2 once its style says connected (the log
  says `hid: the game supports npads ...` and `hid: the game reads npad 0x1`), that the manager's
  controller k is Npad No.(k+1), and that controller 0 does not follow every Npad (else the second
  pad would move both Links). If the manager has no controller k, the log says
  `local co-op: player 2: the game has no controller 1, so that Link gets no input`: the Player's
  input-off check (wrap 18) answers off for it, so it never reads the first player's pad.
- **Test switch:** `LICHII_COOP_LOCAL=<pad slot>` starts player 2 on that pad at the first frame in
  play, without the menu.

## Online

`lichii/hook/coop_local_net.{h,cpp}` (tests in `tests/lichii/local_game_test.cpp`; the server's in
`tests/server/session_test.cpp`): while the game is connected, each extra player in play asks the
server for a number of its own (`LOCAL_JOIN`, [protocol.md](protocol.md#local-players-protocol-11)),
again after a reconnect. A joined seat's samples, status and equipment are read from its own Player
(the same reader and sampler as the first Link's, pointed at that actor; scene, age and cutscene are
the first Link's) and go out in envelopes. The others see it as any player. Its colour is the seat's.
A refused seat (name taken, session full) plays on this PC only, and the log says why. Hosting or
joining is the same connection, so a split-screen game can do either.

## The research run

`LICHII_COOP_LOCAL_PROBE=1` (`lichii/hook/coop_local_probe.h`, module only, reads only) logs
`coop: local probe n: ...` every 10 s, five times:

- **Layers:** the object behind main+0x4e81cf0 (count at +0x20, array at +0x28 by layer id; the
  game's layer creator checks a new id is free there). Hookshot's FOV code reads the same object
  as the cameras' manager, with the gameplay `sead::LookAtCamera` at element 0's +0x78; so each
  layer likely holds its own camera there. Per layer: vtable, flags (+0x88), name (+0x8b0), the
  camera at +0x78 and whether it is a `LookAtCamera`, and where four floats look like a viewport.
- **Controllers:** the manager behind main+0x4e92f10 and its controllers 0 to 4 as getController
  picks them; a controller 1 that is there means a second player can read its own.

Pass: the report gets the layer fields (camera, viewport, flags) and whether controllers 1 to 3
exist; then the views (step 3) are code.

What it found (Hookshot, 2026-11-13): controllers 0 to 4 are all there (one type), so the game's
manager is built for five pads. The world layer is id 0 (`gsys::Layer3D`, its own `LookAtCamera`
at +0x78); `UI_3D_0` (id 6) is made later the same way with its own camera. Every layer has the
picture's rect, 0 0 1280 720, at +0x30 and +0x58, and 0 0 1 1 at +0x380. Ids 1 to 4 stay empty.

## The views

`lichii/hook/coop_local_layout.h` (no game code; `tests/lichii/local_test.cpp`):

- Two players: side by side or stacked (a setting). Three or four: a quarter each; with three, the
  third sits in the middle of the bottom row, so all views have one shape.
- The views never overlap and stay inside the picture; with an odd number of pixels the second
  column or row is the pixel larger.
- **View scale**, 50 to 100 percent: the size a view is rendered at, in steps of 8 pixels, never
  under 160 x 88. Two views at 100% render one full picture's pixels; at 70% about half.

### Player 1's view (step 3a, `lichii/hook/coop_local_view.h`)

The game sets a layer's viewport itself, with its AI node `OneShotLayerViewport`
(main+0x28e70e0). It finds the layer by its tag, then writes min x and min y at +0x30 and max x and
max y at +0x38. On the layer's projection (+0x80) it writes the ratio w / h at +0xb0 and 1 at +0x8,
which makes the projection again. The module does the same write each frame for the world layer
while local co-op is on, so player 1's view is its rect of the split. It writes only when the rect
is not the one wanted, and gives the whole picture back once when local co-op stops.
`LICHII_COOP_LOCAL_VIEWS=2` (tests) splits the picture with no second player. Seen in the game
(Longshot, 2026-11-14): the world is drawn in the left half at the half's ratio (Link is not
stretched); the HUD stays on the whole picture. Tests:
`tests/lichii/local_view_test.cpp`.

### The other players' views (step 3b, not built yet)

Static facts for the next step:

- The game makes its 3D layers in one place (main+0xe35a50, once): the creator main+0x1174420
  (kind, scene) finds a layer by its name first and makes one only when the name is new. Its name
  table (main+0x3f085b0) has only `Main_3D_0`, `UI_2D`, `UI_3D_0`, `UI_2D_Overlay`, `Tool_2D` and
  `Tool_2D_Super`, so a second world layer needs its own name and a direct call of the maker
  main+0x1174640. Its descriptor is 0x28 bytes (heap, a 0x100-byte part with the scene name `Main`,
  1, the layer name, the id). Then main+0x11745c0 (layer, 0) and main+0x336f5a0, which ties the layer
  to the render pipeline `GameScene` with the setup `Master_Field` through a 0x180-byte descriptor.
- `gsys::SystemTask::DrawMainScreen` (main+0x36ae750) calls the renderer's draw (its object's +0xe0,
  vtable slot 5) once a frame; each layer is drawn from there.
- Two ways remain open: a second `Main_3D_1` layer made at that same set-up (a wrap of main+0xe35a50
  that runs the maker again, in a game patch), or the one world layer drawn a second time in the
  renderer's draw with player 2's camera and rect. Both need a run to see whether the `GameScene`
  pipeline takes a second layer.
- The probe saw `UI_3D_0` appear during play, so the engine makes layers while the game runs.

Research switch `LICHII_COOP_LOCAL_LAYER=1` (`lichii/hook/coop_local_layer.h`, module only, needs
patch 0004's call and scratch): 5 s into play it makes one more world layer, once, as the set-up
does. It calls the maker main+0x1174620 (named `3D_0`, the tail of the game's `Main_3D_0` string, id
1), then main+0x11745c0 and main+0x336f5a0 with the set-up's own descriptors. After that, each frame
the layer gets the right half and its camera (+0x78) looks at the first Link from in front. Every
step and pointer goes to the log as `local co-op: layer research: ...`. A pass is a second picture
of the world in the right half.

Seen in the game (Longshot, 2026-11-14): the maker makes the layer (id 1, its own `LookAtCamera`
at +0x78 and its own projection at +0x80), the binder runs, and the game runs on for a minute with
it. But nothing is drawn in the right half: the layer is not in the pipeline's draw yet. Next: what
the set-up does after the binder for the first layer, and the layer's flags (+0x88).

Why nothing was drawn (static reading of main, 2026-11-29): main+0x336f5a0 only fills the set-up's descriptor. The
scene is set up by main+0xc5aa20 (system, descriptor), once per scene, from the descriptor's layer list (u32 +0x8 how
many, up to 16; the layers at +0xd8; u32 +0xc the scene, 0 = Main). Each listed layer gets its draw steps
(main+0xc5b000, steps 4 and 5) and its camera's index (main+0xc5a9a0), and the ModelScene is made for that many views
(+0x8 goes into its create at main+0xc5ac5c). The world set-up lists `Main_3D_0` alone and calls main+0xc5aa20 only
while Main has no ModelScene yet, so a layer made later is in no scene. The engine itself is built for several views
per scene.

So the views are made at that set-up (Hookshot patch 0052, wrap 34 on main+0xc5aa20; `CoopLocalLayer::SetUp`): for a
split-screen start only (`LICHII_COOP_LOCAL_SPLIT=2..4`, read once at boot), at the wrap's phase 0 for scene 0 with one
layer, the module makes one more world layer per extra player as the game's creator main+0x1174420 does (the maker
main+0x1174620 with the creator's descriptor, in a block of the game's malloc; then main+0x11745c0), ids 1 to 3, named
by tails of the game's `Main_3D_0` string, and adds them to the list. The game's set-up then runs as always. Any
failure (a list that is not one layer, an id taken, no owner or heap, a layer not made) leaves the game's one view; the
log says why once, and `coop-local-split.txt` beside the game says `on <views>` or `failed: <why>` for the kit's
launcher (which then starts one window per player, as before). Unset, the wrap does nothing at all (solo untouched).
A later set-up of a Main scene gets the same layers again (none made again) while the renderer still holds them under
their ids; otherwise that scene keeps one view and the log says so once.

Each frame from then on (`CoopLocalView::Others`, from `CoopLocalGame::Game::See`; in play or not, so no extra layer
ever draws over a whole picture): player 1's layer gets its part of a split for that many players (`Views`, which
also takes a new whole picture when the game changes its size mid-split), and each extra layer the next part of the
same split, its projection's ratio made again. Its camera (+0x78) sits behind its own Link (5 m back, 2.2 m up,
looking 1.3 m above it, turning after the way that Link faces), and shows what player 1's camera shows while that
player has no Link (not joined yet, a load, the title). A layer the renderer no longer holds under its id is never
written. Local co-op starts by itself at the first frame in play (`CoopLocalGame::SplitStart`): player 1 the keyboard
(and the first controller when there is one for every player), players 2 to N the next connected controllers, as
many as there are (it waits for one). The split stays for N players however many joined.

Off by default in the kit since row 439 (it was on in 0.13.0 and 0.13.1; never seen working in a player's game: players who
pressed 2 said nothing happened). `local_split = on` in `coop-options.ini` turns it on
(`tools/release/kit/scripts/local-coop.ps1` `Start-KitLocalSplit`, from `Start-KitLocalCoop`):
a local co-op start of 2 to 4 players starts ONE game with `LICHII_COOP_LOCAL_SPLIT=<players>` (every controller, no
session hosted, the player's own Field of view), after taking away an earlier `coop-local-split.txt`, and waits up to 120 s for its
answer. `on N`: that game plays. `failed: <why>`, no answer (the module not loaded yet at the world's set-up) or the
game closed: said once, the game is closed, and one window per player starts as before. Without the line it is skipped:
one window per player. A solo start (1 player) never gets here.

### With no session

Split screen needs no server. With co-op off, `lichii/hook/coop_hook.cpp`'s `LocalFrameOff` reads
the first Link itself for local co-op's frame step (views, seats, the layer research). While
local co-op has extra players, it also runs the puppet Director, which makes their Players.

## The switchboard

`lichii/hook/coop_local.h` (`namespace CoopLocal`) is what the pause menu's Local co-op page calls.
Any thread may call it; nothing of the game is touched from the menu's thread.

| Call | What it does |
|---|---|
| `Devices()` | The input devices a player can take: slot, name, keyboard or pad. Empty when this build has no local co-op. |
| `Start(config)` | Seats (device, name, colour for 2 to 4 players), split, view scale. Answers at once: `Ok`, or why not (`Text(why)` is a line for the menu). |
| `Stop()` | Turns it off, also while it is starting. |
| `Get()` | `Off`, `Starting`, `On` or `Stopping`; the seats; which seat's controller is unplugged; why the last start failed. |
| `SetSplit`, `SetScale`, `SetDevice` | Changes while it is on. |

The game side implements `CoopLocal::Game` and calls `Core::Frame()` at the frame hook. It makes
the extra players one at a time; if the game cannot make one (or it does not appear within 600
frame hooks), every player made so far is removed again and `Get()` says `Failed`. A controller
that is unplugged leaves its player in the game, marked lost, until it is back or the seat gets
another device.

## What stays shared in the first version

- One save: items, rupees and the world's flags are the first player's.
- Menus, talks and cutscenes belong to the whole screen, and the world pauses for everyone.
- A loading zone taken by one local player takes all of them.
