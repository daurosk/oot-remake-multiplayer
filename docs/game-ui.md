# The game's own UI

How the game's own UI system works, for building co-op's screens natively (issue #264, piece 1). The 1.0 goal: every
co-op screen is built from the game's own UI system and assets, and co-op is a tab in the game's own pause menu. Today
co-op's Multiplayer, Lobby and Mods tabs are in Longshot's own pause menu (Dear ImGui), not the game's.

Names, addresses, offsets and notes only: nothing from the game's files is here (the hard rule in
[CONTRIBUTING.md](../CONTRIBUTING.md)). Every function, vtable, global and string below is also in the names file,
[tools/game_scan/game_names.tsv](../tools/game_scan/game_names.tsv) ([below](#the-names-file)); call sites, vtable slot
words, hashes, segment bounds and the one address given as "near" are not.

## Addresses and conventions

- Game: version 1.1.1, main build id `e0f3ccfaf50065ae`, the only build co-op supports ([game-builds.md](game-builds.md)).
- Longshot loads rtld at `0x80000000` and main at **`0x80020000`**. `main+X` is `0x80020000 + X`: the title's vtable
  `0x84c106e8` is stored by `main+0x3406710`, which is `0x83426710`. `f_8xxxxxxx` is the function at that address
  (Longshot's names for the lifted code).
- On 1.1.1 main's text is `0x80020000..0x83c661d0`, ro `0x83c67000..0x8486c080`, data `0x8486d000..0x84d66b80`, and
  bss runs to `0x84ec0000`.
- Slot N of a vtable is the 8-byte word at vtable + N * 8. `+0x28` is a byte offset in an object; `*(x+0x28)` the
  pointer stored there; `**0x84c9e098` a global read twice.
- A screen is an object of a `UI...Screen` class. A layout is a Layout2 layout (`.buil` in a `.blarc` archive). A pane
  is one node of a layout; a part is a pane that holds another layout (names `Pa_...`).

Each fact ends with its status:

- **(checked)**: checked with the study tools: read on 1.1.1 with `tools/game_scan` ([game-study.md](game-study.md))
  and the readers in `tools/puppet_pack`; the address, slot, call or name is as written.
- **(code)**: from code, not run in a game by co-op: read in Longshot's code (GPL-3.0: `host/oot_menu.c`,
  `host/hos_wide_ui.c`, `host/oot_text_size.c`, `nx2/oot_wide.py`), which calls or reads it.
- **(notes)**: from the maintainer's notes: the maintainer's research notes and docs, mostly read from main's code and
  never run in a game; not checked again here.
- **(inferred)**: follows from what the study tools read, but was not read itself; a run or more reading must settle
  it.
- **(run)**: co-op's module used it in a game run; the doc named with it says which run.

## Screens

### The UIScreen table

- The game's screens are rows of a table in the romfs, `RSDB/UIScreen.Product.111.rstbl.byml.zs`: 62 rows on 1.1.1.
  Fields: `Name` (the screen's name, for example `Title_00`), `Class` (for example `UITitleScreen`), `BodyLayoutFile`
  (its layout), `ArchiveCategory` (a list), `LifetimeGroup`, `SortKey`, `DrawUnitId` (ints), `IsEnableControl`,
  `IsHeapReverse`, `IsPauseLower`, `IsAllocTextureDataOnInitialize` (bools) and `HeapInitialSize`. Not every row has
  every field. (checked)
- `UI/LayoutArchiveCategory.Product.100.byml.zs` lists the layout archives by category (`Boot`, `Common`, ...). 57 rows
  are in the `Common` category. 31 rows are `Resident`, 6 `NoUnload`, 25 have no group. (checked)
- Four rows have no `Class`: `AppLoadingMessage_00`, `MenuBG_00`, `SystemBG_00`, `TitleMenuBG_00`. They are
  backgrounds: a layout with no screen logic. A label or banner of ours could be such a row. (checked)
- The row parser `f_805c2760` reads a row into a record: `+0x28` `DrawUnitId`, `+0x2c` `HeapInitialSize`, `+0x30`
  `SortKey`, then bools `+0x34` `IsAllocTextureDataOnInitialize`, `+0x35` `IsCheckExclusiveInput`, `+0x36`
  `IsEnableControl`, `+0x37` `IsHeapReverse`, `+0x38` `IsIgnorePick`, `+0x39` `IsLockRequestForceCancel`, `+0x3a`
  `IsPauseLower`, `+0x3b` `IsPauseLowerInput`, `+0x3c` `IsPreventedInputByExcludingDown`, `+0x3d` `IsTouch`. The
  game's own rows use none of `IsCheckExclusiveInput`, `IsIgnorePick`, `IsLockRequestForceCancel`,
  `IsPauseLowerInput`, `IsPreventedInputByExcludingDown`, `IsTouch`; a row of ours may set them. (checked)
- In memory the rows are `0x38`-byte entries of a table object: `+8` the count, `+0x10` the array, `+0x18` hash buckets,
  `+0x24` the bucket count. An entry's `+0` is the row's `Name`, `+8` its `Class`. Table slots 12 and 28 read the ints
  at `+0x28` and `+0x2c`, slots 13 and 29 the bytes at `+0x30` and `+0x31`, slots 14, 15 and 18 to 25 bits of the u16 at
  `+0x32`. Which bit is `IsEnableControl`, and the code that packs a row into an entry, are not found. (checked)
- The table's vtables are `0x84c945d8` and `0x84c94708`: 30 slots each, the same functions in slots 4 to 29, not
  named by the game. Slot 4 `f_80aaf200` makes a screen (below), slot 5 `f_83beb570` gives a row's `Name`, slot 6
  `f_83beb590` the count, slot 8 `f_83beb5a0` looks a hash up, slot 17 `f_80aaf320` gives a row's `Class`. (checked)
- The game also names two table classes: `engine__rsdb__UIScreenTable` (vtable `0x84c9d190`) and
  `eui__UIScreenBaseTable` (`0x84c9d240`). How they relate to the two vtables above is not mapped. (checked)

### Factories

- Each screen class has one static factory object; the title's is `0x84e9ce18`, made at start-up by `f_80e4ee00`.
  (checked)
- A factory's vtable has 4 slots: 0 the destructor (`f_837a24c0` for every factory: it unlinks the factory), 1 the
  deleting destructor, 2 its name function (returns the class name), 3 `create(factory, heap)`. The title's:
  `0x84c10a50` with `f_837a24c0`, `f_834270a0`, `f_834270d0`, `f_834270e0`. (checked)
- The title's factory vtable comes right after its 107-slot screen vtable. Counted from the screen's vtable, the name
  function is "slot 111" (`0x84c106e8 + 111 * 8 = 0x84c10a60`); it is slot 2 of the factory's vtable. (checked)
- The factory base constructor `f_80e4ea00` links each factory into one global list: head `0x84ea4530` (next at `+8`),
  count `0x84ea4540`, node offset `0x84ea4544` (8: the node is at factory+8), guard `0x84ea4548`. Unlink:
  `f_837a2450`, `f_837a24c0`. (checked)
- `vtables.py` names the screen classes through their factories: it names 58 `UI...Screen` vtables, all with 107 slots
  (one base class). The full list is in the names file. (checked)

### Making a screen

- Slot 4 of the table, `f_80aaf200(table, heap, index)`, takes the row's `Class` (slot 17), walks the factory list
  comparing each factory's name (its slot 2) with `strcmp`, and tail-calls the match's slot 3 `create(factory, heap)`.
  It returns 0 when no factory has that name. (checked)
- A create, for example `f_834270e0`, calls the game's allocator `f_8005ebe0(size, heap, alignment)` with
  `(0x2f0, heap, 8)`, then the constructor `f_83426710`, which stores the vtable `0x84c106e8`. So a `UITitleScreen` is
  `0x2f0` bytes. (checked)
- So a screen is made once, when its row is loaded, and kept in the UI manager's array. (checked)
- For co-op: a new screen can be one more row in the table, generated from the player's own game at pack time, with an
  existing `Class` and a layout of ours as `BodyLayoutFile`. The game then makes it as it makes its own. Not tried yet.

### The UI manager

- `**0x84c9e098` (`main+0x4c7e098`) is the UI manager: `+8` the screen count, `+0x10` the screens' array, `+0x48` the
  table the name lookup uses. (checked)
- A screen's layout is `*(screen+0x28)`. (code, `oot_menu.c`; the maintainer's notes say the same)

### Opening a screen by name

The Sequence node `SeqOneShotOpenScreen` (vtable `0x84bd4a98`; its properties `ScreenName` and `Option` are bound in
slot 28 `f_80997670`) opens a screen in its slot 39 `f_80c86420` (checked):

1. `mgr = **0x84c9e098`;
2. `h = f_801939e0(ScreenName, 0)`: MurmurHash3 x86_32 with seed 0 (constants `0xcc9e2d51`, `0x1b873593`,
   `0xe6546b64`). It gives `0x6d47deab` for `SystemWindow_00` and `0xe1932d84` for `TitleSystemWindow_00`;
3. `index` = slot 10 of the table at `mgr+0x48`, called with `h`;
4. `screen = mgr->screens[index]` (0 when out of range), then slot 5 `open(screen, mode)`, with mode 2 for `Option` 0,
   3 for `Option` 2, else 1.

- Screen names are not strings in main: the Sequence graphs (`romfs/Sequence`) name them, and code finds a screen by the
  hash of its name. Co-op can open any loaded screen the same way: hash the name, look it up, call slot 5. (checked;
  not run)
- Two more lookups: `f_82919fb0(*(*0x84c9e098), hash)`, used with the two system window hashes above, and
  `f_832e4ed0(mgr, hash)`. (notes) The notes give `f_832e4ed0` with `0xc5a49707` for the banner, but `0xc5a49707` is
  the MurmurHash3 of `ShortCutBG_00`; `SimpleInfo_00`'s is `0x42a6f5fe`. (checked) So `f_832e4ed0` takes the same name
  hash, and the banner's is `0x42a6f5fe`. (inferred)
- Hashes of screens named in this page (checked): `PlusMenu_00` `0xc0a4dec4`, `MenuOverlay_00` `0x20d55c5a`,
  `SystemOverlay_00` `0xaf02e7d3`, `MenuBG_00` `0xf5b7168b`, `MapMenu_00` `0xc3332ad4`, `ImportantMenu_00`
  `0x7ecad8bd`, `ChallengeMenu_00` `0x3bc00454`, `SimpleInfo_00` `0x42a6f5fe`, `MessageInGame_00` `0xfdeb5cd7`,
  `MessageDialog_00` `0xf91df64d`, `SystemWindow_00` `0x6d47deab`, `TitleSystemWindow_00` `0xe1932d84`.
- Another way, from the notes: walk the manager's array (count `+8`, array `+0x10`) and match each screen's vtable.
  (notes)
- The game opens screens from its Sequence graphs, not from C++: `OpenTitle.module.ainb` loads and opens `Title_00`,
  `SeqOneShotOpenSystemWindow` opens a system window with a preset, `Event.module.ainb` opens `MessageLog_01`, and
  `CloseHUD` / `OpenCloseUnuseUIFor*` hide the HUD's screens in events and menus. (notes)
- The other screen nodes, by vtable (checked): Sequence `SeqOneShotLoadScreen` `0x84bd3448`, `SeqOneShotCloseScreen`
  `0x84bce368`, `SeqExecuteLoadAndOpenScreen` `0x84bc67d8`, `SeqExecuteOpenScreen` `0x84bc7360`,
  `SeqExecuteCloseAndUnloadScreen` `0x84bc4cb8`, `SeqOneShotUnloadScreen` `0x84be25b0`, `SeqOneShotOpenSystemWindow`
  `0x84bd4be8`; AI `OneShotLoadScreen` `0x84a2b688`, `OneShotOpenScreen` `0x84a32c88`, `OneShotCloseScreen`
  `0x84a17c88`, `OneShotUnloadScreen` `0x84a61c70`, `ExecuteOpenScreen` `0x849d3058`, `OneShotOpenSystemWindow`
  `0x84a32f28`, `OneShotRequestOpenSimpleInfo` `0x84a48310`. Their class's own slots are 3, 28 and 39, as for the open
  node. Those slots lead to where the game loads, closes and unloads a screen by name: not followed yet.

### Closing a screen

- Slot 6, `f_802f6990(screen, -1)`, the same function in every screen looked at. (checked) The message window closes
  itself this way when its timer runs out. (notes)
- A system window is closed only by a Sequence that waits on it. (notes)

### A screen's state

- `+0x170` the screen's index in the UI manager. `+0x1a4` a byte given at initialisation (slot 16 `f_80793b80` ->
  `f_80793b90`, its argument w6). (checked)
- `+0x1a5` the request: open (slot 5) raises it to the mode, close (slot 6) lowers it to the negative value. `+0x1a6`
  the state: 2 is open, set by slot 72 `f_802eda10`; the update checks for 3; the destructor (`f_80aa2ad0`) takes 1 and
  2 as open. `+0x1a7`, `+0x1a8`, `+0x1ae` are flags. (checked) What each state means is read from code, not seen in a
  run. (inferred)
- Open also copies the screen's `+0x1a4` into the UI manager's byte array at `mgr+0x20` (count `mgr+0x18`), at the
  screen's index; the update writes `0xff` there on one path (state 3, no request pending). `mgr+0xd8`: two bytes the
  update clears. (checked) Inferred: the array is the open screens and their input group, and `0xff` is a screen
  closing.

### Shared slots

Every screen vtable has 107 slots. Slots 5, 6, 17 and 40 hold the same function in every screen vtable looked at (ten
classes for 5, 6 and 17: the title, the pause menu, the tab strip, the HUD, the balloons, the banner, the message
window, the system window, the options and the save screen; seven of them for 40). So do slots 16 and 72 in the three
checked for them (the title, the tab strip and `UICommonScreen`). The slots co-op uses:

| Slot | Function | What it does |
|---|---|---|
| 0, 1 | the class's | destructor, deleting destructor (checked) |
| 5 | `f_804d6100` | open `(screen, mode)`; the open node passes 1, 2 or 3 (checked) |
| 6 | `f_802f6990` | close `(screen, -1)` (checked) |
| 16 | `f_80793b80` | initialisation: stores `+0x1a4` (checked) |
| 17 | `f_802f1380` | update, each frame (below) (checked) |
| 40 | `f_802f12b0` | a step delta from `*(screen+0x20)+0x68`; the message window counts its timer down by it (checked; the meaning: notes) |
| 46 | the class's | on focus: a button or pane got the focus (checked for the title and the pause menu) |
| 50 | the class's, base `f_8379bd50` | on decide; the base one does nothing (checked) |
| 72 | `f_802eda10` | sets the state `+0x1a6` (checked) |
| 93 | the class's | set-up, after the screen's layout is made (checked) |
| 96 | the class's | a per-frame step; the title's "active" step (checked) |

### Slot 17: the update

- `f_802f1380(screen)` runs each frame, before the screen's UI controller (`screen+0x38`) runs the buttons' requests. It
  runs for the HUD's, the menus' and the title's screens, on several game threads. Longshot's `oot_menu.c` hooks it to
  track the screens. (code)
- It drains the requests a Sequence node posts on the screen (`f_81006110`, see [Buttons and focus](#buttons-and-focus)).
  (notes)

### Slot 93: the set-up

- Every screen sets itself up in slot 93, after its layout is made: `UITitleScreen` `f_834267d0`,
  `UIMenuOverlayScreen` `f_83405cc0`, `UIPlusMenuScreen` `f_80f99400`, `UIMapMenuScreen` `f_833fed60`. (checked)
- The title's set-up, as an example: its animations by name (`f_8045c7a0`) into `+0x2b0`, `+0x2b8`, `+0x2c0`; it counts its
  `Pa_Button_%02d` parts (`f_8045e140` until 0) into `+0x2c8` (count) and `+0x2d0` (array); it makes each button with
  `f_80df5410(*(screen+0x38) the UI controller, pane)` and sets `0x20` in `button+0x40`; it puts the focus on button 0
  with `f_8088ffc0(screen, button, 0)` (`+0x2e0` the focused button); `+0x2d8` is the `N_BtnPos_00` pane. (notes)

### The screens co-op cares about

All vtables (checked); a full list of the 58 is in the names file.

| Class | Vtable | Screen and layout |
|---|---|---|
| `UITitleScreen` | `0x84c106e8` | the title, `Title_00` ([hookshot.md](hookshot.md#the-multiplayer-tab)) |
| `UIPlusMenuScreen` | `0x84c0baa8` | the pause menu, `PlusMenu_00` |
| `UIMenuOverlayScreen` | `0x84c08aa0` | the pause menu's tab strip and the panel's frame, `MenuOverlay_00` |
| `UIMapMenuScreen` | `0x84c08300` | the HUD and its maps, `MapMenu_00` (the Map page has no screen of its own) |
| `UIImportantMenuScreen` | `0x84c07798` | the Key Items panel |
| `UIChallengeMenuScreen` | `0x84c04a18` | the Threads of Time panel (list `N_SlideList_00`) |
| `UIShortCutScreen` | `0x84c0d430` | the R button's item choice (list `N_SlideList_00`) |
| `UISystemWindowScreen` | `0x84c0fbf8` | the system dialogs, `SystemWindow_00`, `TitleSystemWindow_00` |
| `UISystemSaveLoadScreen` | `0x84c0f840` | the save and load questions |
| `UISystemLoadListScreen` | `0x84c0eba0` | the save list |
| `UISystemOptionScreen` | `0x84c0f108` | the options, `SystemOption_00` |
| `UIMessageInGameScreen` | `0x84c09678` | the voice subtitle line, `MessageInGame_00` |
| `UISimpleInfoScreen` | `0x84c0d7c8` | the banner, `SimpleInfo_00` |
| `UIBalloonMessageScreen` | `0x84c042e8` | the balloons over actors, `BalloonMessage_00` |
| `UIMessageLogScreen01` | `0x84c09a10` | the dialogue log, `MessageLog_01` |
| `UIDemoNicknameScreen` | `0x84c056b8` | the big name card, `DemoNickname_00` |
| `MessageDialogScreen` | `0x84c091f8` | the message dialog, `MessageDialog_00` (factory `0x84c095d8`; not a `UI...` name, so not among the 58) |

The HUD's hearts and magic are `PlayerStatus_00`. The pack adds hidden copies of its two heart part layouts and one line
of its text (`PaEnemyLocation_00`) under `N_ScaleL_00` (`tools/puppet_pack/party_hud.py`): three player slots
`Pa_CoopHeart_*`, `Pa_CoopGauge_*`, `Pa_CoopName_*`, the lines `Pa_CoopMore_0` and `Pa_CoopSelf_0`, and the enemy
hearts' own set `Pa_CoopFoeName_0`, `Pa_CoopFoeHeart_00..19`, `Pa_CoopFoeGauge_0` (Settings > Map > Enemy hearts,
the top middle; `hookshot/src/coop_party_hud.h`). A pack without the enemy set shows no enemy hearts.
Two more, `Pa_CoopBack_0` (drawn under the players' set) and `Pa_CoopFoeBack_0` (under the enemy's line), are the game's
black band behind a menu's message, `PaMenuMessage_00` with its picture `P_MessageBase_00`: `PaEnemyLocation_00` is light
text with nothing dark behind it, lost on bright snow and grass. The module gives the picture the size of what shows
(`BackingFor`) and full alpha (stored at 0.5), and hides the part's own text (`T_Message_00`). The picture
(`MenuMessageBase_00`, 1467 x 240, black) stretches as one: its alpha goes from 0 at each side to 0.73 at 14% and is
even from a quarter in; its top 33 and bottom 31 rows are clear. So it is larger than what it covers. An older pack has
no band. Not usable for this: `PaImportantInfo_00`'s window `W_Bg_00` (`CtrlGuideBG_00`: full dark in its middle alone;
sized to a list it showed as a dark block about 90 px wide), and the dialogue log's `PaMessageLogSplitBg_00` (a cream
tint that darkens nothing).
Three more copies, `Pa_CoopBar_0..2`, show `PaCoopBar_00`, the pack's copy of the game's magic gauge layout
`PaMpGauge_00` made red: the players' health as a bar (Settings > Map > Party health). The gauge's pictures are green
themselves, so the copy's materials get a red white colour and a red black colour (a multiply would only darken them);
Link's own magic gauge keeps its layout. In the copy the empty body gets a grey (the game's is near black, not seen on a
dark scene), the fill and the empty body one height (48), and the flash panes `P_Flash_00/01` are hidden: a soft light 120
high that stays lit behind the fill, so the full part looked thicker than the empty one. The bar's fill `FunctionalAnimGaugeRatio` is stopped at life / most life (full
at frame 0). A pack without
them keeps the hearts.

## Layouts and panes

- Layouts are in the romfs, `UI/Layout2Archive/*.blarc.zs` (SARC, zstd), their textures in `.bntx` files. The groups are
  `Boot`, `Common`, `Title` and `ZeldaNotes`; `Common` holds 157 layouts. (checked)
- Every layout's canvas is 3840 x 2160. (code, `hos_wide_ui.c`) Places are from its middle, y up: the HUD's
  `P_MiniMapFrame_00` is at 1536, -690, right of and below the middle ([overlay.md](overlay.md#players-on-the-map)).
  (run)
- A layout object: `+0xf8` its resource (the file's header: `+0x18` its name, `+0x20` its pane names), `+0x100` the pane
  array, `+0x13c` the pane count. A pane is `0xb0` bytes. (code, `hos_wide_ui.c`)
- A pane: `+0x18` its layout, `+0x28` its global 3x4 matrix (by column; xx at `+0x28`, yy at `+0x38`, the translation
  at `+0x4c`, `+0x50`), `+0x58` / `+0x5c` its width and height, `+0xa8` its flags. (code, `hos_wide_ui.c`)
- A pane's kind is bits 22 to 25 of `+0xa8` (in a `.buil` pane record, bits 7 to 10 of `+0x38`; the same numbers):
  0 null (`N_`, `RootPane`, `B_`), 1 picture (`P_`, and the `W_` window frames), 2 text (`T_`), 3 alignment (`A_`),
  4 scissor (`S_`), 5 capture (`C_`), 6 part (`Pa_`), 7 host (holds other layouts). (checked)
- `f_8045b1f0(layout, i)` gives pane i (`layout+0x100 + i * 0xb0`). (checked)
- A pane's `+0x78` is its alpha with its parents': 0 hidden, fading to 1 as the game shows it (seen in run
  hs-minimap-icons 20261114-105315). The matrix at `+0x28` is proven in run hs-minimap-icons 20261114-115734. Both in
  [overlay.md](overlay.md#players-on-the-map). (run)
- `main+0x152c890` works a pane's `+0x78` out: its own alpha (`+0x74`, with flag bit 3) x its parent's `+0x78` (not with
  flag bit 4, nor under a parent of kind 5). Only while dirty bit 5 (`+0x0`) is set and the pane is visible.
  `main+0x152d720` passes the bit to the children when the value changed. `main+0x152d600(pane)` is the game's own "work
  this pane's alpha and matrix out again" (dirty bits 5 and 6, as far as `+0x4` allows). `main+0x209690(pane)` gives
  its parent. (checked)
- A pane of ours shown just after a load stayed at the alpha the screen had while it faded in (map arrows at about 0.30,
  own alpha 1, parent 1). Why the parent's later changes did not reach it is not known. (run)
  `hookshot/src/coop_pane_alpha.h` has the game work such a pane out again.
- A matrix of all 0 is a pane the game has not shown since its screen came up. (notes)

### Finding a pane

- `f_8078e2b0(layout, name)` gives the pane, or 0. Longshot's `oot_menu.c` and co-op's map page use it. (run,
  [overlay.md](overlay.md))
- More lookups by name: `f_8045e140(layout, name)` (the title counts `Pa_Button_%02d` with it until 0) (notes),
  `f_8045e1e0(layout, name)` (the map set-up) (notes), `f_8045c4a0(name, layout)` (the tab strip counts its parts with
  it), `f_8045c3e0` (the pause menu's set-up finds its page parts with it) (checked). Animations by name:
  `f_8045c7a0(layout, name)`. (notes)
- A text pane also has a `@name` alias, and `f_8045b970` (set a pane's text, see [Text](#text)) matches the alias, or
  the pane's name when the alias is a bare `@`. (checked) `MessageInGame_00` has no pane named `T_Message_00`: its text
  pane is `T_MessageWhiteOut_00` with the alias `@T_Message_00`. So the text setter finds it by `T_Message_00`, but a
  lookup by pane name such as `f_8078e2b0` needs `T_MessageWhiteOut_00`. (inferred for `f_8078e2b0`)
- A pane's position: `f_8078fcb0(pane, 0, &x, &y)`. (code, `oot_menu.c`)

### Transforms, size, alpha

- `f_8154caa0` tests a pane's dirty bit 6 and falls into `f_8154cab0`, which makes the pane's global matrix from its own
  position, scale and rotation and its parent's matrix. `f_8154cab0` is an entry inside `f_8154caa0`, not a function
  start of its own. (code, `hos_wide_ui.c`, `oot_wide.py`)
- `f_8154ac30` gives a pane's size as drawn (s0, s1). (code, `hos_wide_ui.c`)
- `f_8154b220` (pane, s0 width, s1 height) sets a pane's size (`+0x58` / `+0x5c`, at least 0) and marks it dirty
  (`f_8154b260`, pane alone); the title uses it on its button texts (notes). It does not scale text. (checked) The
  bridge's call gives s0 but not s1, so our code writes the size and calls `f_8154b260` (`SetSize` in
  `coop_native_ui.cpp`).
- Moving and showing a pane, as the balloons do: `f_80229650(part+0x40)` gives a balloon's root pane; it is moved as
  `f_8022a3e0` does (x, y at `+0x6c`; `f_815457d0` and `f_8154d540` tell the layout) and shown with `f_8022aea0`. A
  part's in and out animations: `f_802f0f00`, `f_802f0fe0`. (notes, never run)
- Animations: `f_802eda70(animation, 0, speed)` plays one, `f_802f0f00` plays it at once, `f_802f0fe0` stops it (the
  tab strip uses all three); `f_802ee030` plays the pause menu's page transitions. (checked)

### Picture panes

- A picture pane's material is `*(f_8045b700(pane) + 32)`. `f_80e6b660(material, &slot, index)` puts a texture on it:
  it stores a texture descriptor slot at `*(material+48) + index * 0x50 + 72` and marks the material dirty
  (`f_8150a1d0`). (notes)
- The slot comes from a TexRef `{u16 w, u16 h, u32, i64 slot}`: from a texture object by `f_80e6b700`, or at a
  resource's `+56` by `f_80e6b650`. A texture gets its slot from `f_800634b0` (the graphics manager `**0x84cacc98`).
  (notes)
- The map screen loads its `P_Replace*` pictures this way (`f_80b4a840`). A texture of ours made by the CPU has no known
  creator yet. (notes)
- A picture pane's material object also has four float4 setters: `f_8151a210` (`+0x78`), `f_8151a270` (`+0x8c`),
  `f_8151a2d0` (`+0xa0`), `f_8151a330` (`+0xb4`). (checked) They may be the vertex colours. (inferred)

### The layout files

`tools/puppet_pack/title_menu.py` reads and writes a `.buil` layout: its docstring has the format (the pane and part
records, and how new parts go after the string pool so nothing moves).

## Buttons and focus

- A screen's button list: `+0x88` the head, `+0x90` the first, `+0x9c` an entry's offset from its node; `entry+0x18` the
  button. A button's `+0x38` is its state (non-zero: focused or shown), `+0x58` its boxes, `0xb0` apart: the first is
  its hit box (matrix `+0x28`, rectangle `+0x84` x, y, w, h about its origin). (code, `oot_menu.c`)
- The focus: `f_8088ffc0(screen, button, flag)`, as the game's screens call it (`f_80795090`). It finds the button's
  entry and hands it to the focus manager (`*(screen+0x20)+0x60`, through its vtable's `+0x30`) when that manager takes
  the player's input. (code, `oot_menu.c`)
- In detail: `*(screen+0x20)` is the UI manager (the same object as `**0x84c9e098`); `fm = *(mgr+0x60)`. The bit index
  comes from slot 7 of the table at `mgr+0x48` (`f_80890240`, always 0), so the call needs bit 0 of `fm+0x22`. It then
  finds the button's entry and calls slot 6 of `fm`'s vtable. What sets `fm+0x22` is not found. (checked)
- A button is made by `f_80df5410(*(screen+0x38) the UI controller, pane)`. Bit `0x4` of `button+0x40` is "enabled"; the
  title sets it from `f_837930f0(controller)`. (notes)
- A button's name: `*(button+0x18)` is its pane's name, `+0x20` its parent pane; `f_837a28f0` joins them into a path
  through `f_8045dc00` (names at `+0x40`, up at `+0x30`). This is the button object, not a Layout2 pane (whose `+0x18`
  is its layout); `oot_menu.c` reads `+0x18` as a name only on buttons. (notes; checked against `oot_menu.c`)

### What a press does

- What a press does is the Sequence graph's, not C++: the title's buttons lead where `NormalTitle.module.ainb` says.
  (notes)
- `SeqExecuteWaitScreenButtonInput` (vtable `0x84bcabc0`) enters in slot 29 `f_832e8ad0` and posts a request on the
  screen with `f_81006110`. The screen's update `f_802f1380` drains it; `f_83399160` reads the UI controller's decided
  button (`f_83793090`; the button's state `+0x38` is 4 or 5). (notes; the slots checked)
- A request: `+0x3c` its kind (2: stop an animation), `+0x28` an animation name or a pane path, `+0x30` a message ref,
  `+0x38` a frame (float). (notes) `f_81006110` takes `screen+0xb8`, the requests' owner; the list's atomic head is at
  `screen+0xe8`. (checked) The update `f_802f1380` (main+0x2d1380) calls each request's slot `+0x20` with
  x1 = `*(screen+0xf0)`, whose `+0x28` the requests use as the layout; `screen+0xd8`/`+0xe0` are the queue's count and
  slot array, not a layout (tracker row 193). (checked)
- `f_83791db0(button, 0)` decides a button without input. (notes) The game calls it from four places, among them the
  step (slot 96) of the save screen (`f_834251f0`, at `0x83425280`) and of the system window (`f_834258b0`, at
  `0x83425930`). (checked)

### The title's buttons

- `UITitleScreen` keeps `+0x2c8` its button count, `+0x2d0` its buttons, `+0x2e0` the focused one, `+0x1a8` 1 while it
  runs ([hookshot.md](hookshot.md#the-multiplayer-tab), "How it is found in the game"). (notes)
- `Title_00` has four button parts `Pa_Button_00..03`; the game shows three, by the frame of its `BtnNum` animation
  (4 tracks; frame N shows N rows). (notes)
- Its slots: on focus 46 `f_83426f40` (plays the focus sound, sets `+0x2e0`), active step 96 `f_83426d70` (each button's
  enabled bit; the active sound once), on decide 50 the base `f_8379bd50`, which does nothing. (checked)
- Co-op's patch 0004 calls the module from three places in it: its set-up (at `0x83426940`), its active step
  (`0x83426d70`) and its deleting destructor (`0x834267a0`) (`hookshot/src/hos_coop_api.h`). (notes)

### Who gets the pad

- Co-op's side: Longshot hands the pad to the module first (patch 0004), and keys and characters through its key hooks;
  while co-op's menu is open the game gets no presses ([hookshot.md](hookshot.md)). (notes)
- The pause menu reads its keys in its Sequence graph, not in the screen: the graph polls the controller user `UI`
  (`SeqQueryControllerGetMask` `0x84be4560`, `SeqQueryControllerTrigMaskChecker` `0x84be4a80`). The screen only moves
  its cursor and reports decided buttons, which the graph waits for (`SeqExecuteWaitScreenButtonInputIgnoreDecideAnim`
  `0x84bcad08` on `PlusMenu_00`). (checked)
- The graph turns a screen's buttons off while a sub-module runs: `SeqOneShotSetEnableScreenButtonHitTest`
  (`0x84bdb248`, slot 39 `f_80dc4920`) posts a request on the screen. Other input nodes: `SeqOneShotSetMoveCursorControllerMask`
  `0x84bdd8a0`, `SeqOneShotSetIsEnableMessageDialogCtrl` `0x84bdcb80`. (checked)
- The focus gate (bit 0 of `fm+0x22`, [above](#buttons-and-focus)), the screen's state bytes and the UI manager's byte
  array at `mgr+0x20` ([A screen's state](#a-screens-state)) and the row's `IsEnableControl` (`+0x36` of the row record)
  are the pieces. (checked)
- In the table, the menus (`PlusMenu_00`, `MapMenu_00`, `ImportantMenu_00`, `ChallengeMenu_00`) share one `SortKey`;
  the tab strip's is higher, the system window's higher still (with `IsPauseLower`), and the message dialog's highest.
  (checked) Inferred: input goes to the open screens with `IsEnableControl`, the front-most by `SortKey`.
- Two of those menu screens open at once at the same `SortKey`: co-op's `CoopMenu_00` (5000, opened from the Map's own
  state with `MapMenu_00` still open) was not seen at all, all black under the strip, rows and vignette too: the Map's
  full-screen `BG_00` (outside its In / Out animations) is inferred to draw over it. The game itself never has two
  pages open (each tab change closes the other's screen first, as Snail's page does). `CoopMenu_00` is at 5001.
  (LANE1 2026-11-22; the fix is to be checked in a run)
- The - menu pages' own backgrounds (checked in the 1.1.1 layouts): the Map's `BG_00` is an untextured black picture
  (3840 x 2160). Key Items (`ImportantMenu_01`), Threads of Time (`ChallengeMenu_01`) and the Map each have
  `P_NotOpen_00`, a full-screen picture of the texture `MenuOpenBg_00` (a brown glow), in Key Items under
  `N_IsOpen_01` (stored hidden; the `IsOpen` animation shows it on a page not open yet, with the message
  `Pa_Message_00`). Their content is drawn over that or over the 3D menu scene (Key Items' stones, the tapestry,
  Characters' Link and his backdrop model). `CoopMenu_00` stores `N_IsOpen_01` and `P_NotOpen_00` shown and
  `Pa_Message_00` hidden (row 339: 0.12.0's page was the Map's black `BG_00` alone). The + menu's pages draw
  `MenuBgA_00` (`P_MenuBg_00`) and the System page `SystemMenuBg_00` (`P_SystemBg_00`), all in the Common textures.
- Still open: what sets `fm+0x22`, and how the game picks the screen that reads the pad. A run would settle it: log
  `fm+0x22`, `mgr+0x20[0..count]` and each open screen's `+0x1a4..+0x1a8` while walking, in the pause menu pressing L
  and R, on the System page's Save (a system window), and in a message dialog.

## Text

- The texts are in one archive per language, `romfs/Mals/<language>.Product.110.sarc.zs`, 16 languages. A layout's
  texts are in `LayoutMsg/<layout>.msbt`. Every message file of 1.1.1 is UTF-8 with only the `LBL1` and `TXT2` sections
  (`tools/puppet_pack/msbt.py`). (checked)
- A message ref is 24 bytes. From a label: `f_80a86f70(ref)` sets it to `0, 0, -1`, then
  `f_80a8afe0(ref, "LayoutMsg/<layout>", label, 1)` points it at the label. (notes; co-op's title code calls both,
  `hookshot/src/coop_title.cpp`)
- Setting a pane's text: `f_80a87d30(layout, "Part/Pane", &ref, 1, 0)` for a path, `f_8045b970(layout, "Pane", &ref, 1,
  0)` for a pane of the layout itself (layout `*(screen+0x28)`). One note gives `f_80a87d30` three arguments; co-op's
  code passes five. (notes)
- A string of ours: the ref `{const char *utf8, u32 bytes, i64 -1}`. The text box keeps the pointer:
  `f_80459680(textbox, ptr, len, -1)` stores it at `+0xf0` and the length at `+0x124`. So the text must stay alive while
  it is shown: take it from the game's malloc, `f_814e6c90` (`main+0x14c6c90`). (notes, never run)
- Pane name strings in main: `T_Name_00` `0x83d141c6`, `T_Message_00` `0x83d4fef3`, `T_Text_00` `0x83de2306`. (checked)
  `f_8045b970` matches a text pane's `@` alias, so `T_Message_00` finds `MessageInGame_00`'s `T_MessageWhiteOut_00`
  ([Finding a pane](#finding-a-pane)). (checked)
- Tags in the text: byte `0x0E`, then u16 group, u16 type, u16 parameter size, the parameters. A colour is group 0 type 3
  with a u16 index; the game uses only 0 to 5 and `0xFFFF` (back to the default). A player's text must be cleaned of
  `0x0E` and control bytes before it is shown. (notes)
- Button letters: the game writes its pad's buttons as private-use letters of its font, no tag: `StaticMsg/GuideKeyIcon`
  A U+E040, B U+E041, X U+E042, Y U+E043, L U+E044, R U+E045, ZL U+E046, ZR U+E047, the + U+E04B, the - U+E04C, the
  cross U+E049. `MenuOverlay_00`'s `T_BtnL_00` / `T_BtnR_00` (the tab strip's L and R) are U+E044 / U+E045, the
  System page's controller picture (`PlusMenu_00` `Pa_BtnZL_00`, `Pa_BtnZR_00`) U+E046 / U+E047, `DoCommand_00`'s
  `T_ZL_00` U+E046. The letters draw only in an icon pane of their own whose font is the button-icon font
  `External_00` (Font2's `External_00.buif`: `PaGuideKey_00`'s `T_Icon_00`, `PaControllerKeyL_00` / `R_00`'s
  `T_IconL_00` / `T_IconR_00`, `T_BtnL_00`, every pane above): no text of the game's has one inside its words, and a
  words pane's font (`Normal`: CetraDisplayPro, RoNOWStd, OT-UDTypos) has none, so there they draw as empty boxes (row
  264, proof-01112-d). Longshot points these letters at the player's own controls (`host/prompts.c`). Co-op's - menu
  list shows its pages' ZL and ZR as its page's own controller picture's keys beside the heading
  (`coop_pause_tab_module.cpp` `MinusKeys`); the Title archive has no `External_00` pane (and a part from Common crashes
  the title's load, title-toggle-0119), so the title's hint names them in words. (checked: the USen message archive and
  every layout of Common and Title, 1.1.0)
- Labels the game uses: `Title_00` 0000 to 0002 (co-op adds 0100 to 0102); `SystemWindow_00` the dialog's text as
  `%04d` and its buttons as `10%02d`; `SystemOption_00` `<Key>_Title`, `<Key>_Caption`, `<Key>_00...`; the banner's
  texts in `SimpleInfo_00` by type. (notes)
- Dialogue text panes (Longshot `oot_text_size.c`): a `LetterAnimControl` (panes with letter animation), its step
  `f_80b1e140`; the control's `+0x28` is the game's pane wrapper: `+8` the Layout2 text box pane, `+0x28` / `+0x38` the
  text's 2D scale. (code)

### Text colour

- The text pane's own colour (16 player colours; the colour tag has only 6): `f_8152c740(textbox, const float
  rgba[4])` writes colour 0 at `textbox+0x1d4..+0x1e0`, `f_8152c810(textbox, rgba)` colour 1 at `+0x1e4..+0x1f0`. Both
  return at once when the colour is the same, and mark the pane dirty as the string setter does. Getters: `f_8152e200`,
  `f_8152e220` (return s0 to s3). (checked)
- The text box: `textbox = *(*(pane+8)+8)` for a pane of kind 2 (text); the pane from `f_8045b1f0(layout, i)` or by its
  name. It is the same object the string setter writes (`f_80459520` -> `f_80459680`: `+0xf0` the pointer, `+0x124`
  the length, `+0x180` dirty bits). (checked)
- Only the layout's animation applier calls the two setters (`f_81555e40` -> `f_8152c740`, `f_81555f00` ->
  `f_8152c810`, through the animation target switch `f_815509c0`). (checked)
- Inferred: the two colours are the top and the bottom of the text's gradient, so set both for one colour; the values
  are floats from 0 to 1. A run must check both.
- Still open: one run of our own string and of the colour setters.
- Who calls the set-string `f_80459680` (read from main 1.1.1, 2026-11-23; checked by disassembly, not yet seen in a
  run): `f_80459520` (main+0x439520, the set-message call that patch 0041 wraps; reached from `f_8045b970` and
  `f_83408970`), and three that skip it. Each takes the pane as x0 and its text box as `*(f_8045b6b0(pane)+8)`:
  `f_8078a460` (main+0x76a460; x1 the text, w2 the length, 16 bits), called only from `f_8078a390`, a
  `LetterAnimControl`'s vtable slot 7 (vtable `0x84c41470`), which then resets the control's letter counters;
  `f_8379a990` (main+0x377a990; x1 the same reference as `f_80459520`'s), called from `f_83795920`, which walks a
  layout's text panes and sets each one whose `@` alias matches; `f_8379aa60` (main+0x377aa60; x1 the text, w3 the
  length), from `f_83408970`. `f_81514740` jumps to the set-string with no pane (not followed). The message window's
  set-up `f_834091d0` uses only `f_8045b970`. Patch 0042 wraps the first two for the play-test bridge
  ([playtest.md](playtest.md#text-boxes)).
- A text set from our frame hook is not drawn in the next frame (read from main by disassembly, 2026-12-22; not yet
  shown by a run made for it). The set-string sets bit `0x20000` in the pane's dirty word. The draw (main+0x150bcc0)
  skips a text box with that bit. Only the layout's calculation builds the glyphs and clears it (main+0x150aec0, from
  0x15261e0; it skips hidden panes, but not panes at own alpha 0). Our hook runs after the calculation and before the
  draw, so a shown line whose text changes is blank for one frame. This holds for every text we set that way: the party
  lines (hearts and Bar), the chat log, the rogue HUD and its pick screen, menu rows. A line whose text stays the same
  is not touched. Setting the text on a hidden or unlit line and showing it after a calculation avoids it.
- `PaEnemyLocation_00`'s two text panes are not alike: their stored text styles differ (`T_Text_00` 0, `T_Text_01` 5,
  probably left and centred), and the layout has an animation, `Type`, that seems to choose between them. (read from
  the layout file) So one cannot stand in for the other.


## Frames for a text field

The game has no text-entry widget: no pane in the `Common` layouts (157) is named for input, and the game has no
keyboard of its own. These layouts of `Common` can frame one (pane names, kind 1 picture or 2 text; checked):

- `PaCommonBtnThin_00` (27 panes), the best fit: frames `W_Base_03`, `W_BaseGlow_02`, `W_BaseFlame_02` / `_03`,
  `W_Select_00`, the text `T_Btn_00` (under `N_Disable_00`), a disabled copy (under `N_Disable_01`, `T_Btn_01`), the hit
  box `B_Hit_00`, the cursor (`N_Cursor_00`, `P_CursorGlowAttention_00`, `N_DecideGrow_00`, `P_CursorGlowDecide_00`,
  `P_CursorEff_00`, `P_CursorLine_00`) and a badge (`N_New_00`, `T_New_00`). `SystemWindow_00`, `SystemSaveLoad_00`,
  `GameOver_00`, `AmiiboWindow_00`, `EnemyInfo_00` and `PaSystemMenu_00` use it as their buttons. A button whose
  `T_Btn_00` shows the typed text gets the game's focus and decide looks for free. (inferred)
- `PaOptionBtn_00` (25): frames `W_Base_05`, `W_Base_03`, `W_Base_01`, `W_BaseGlow_01`, `W_BaseFlame_02`, a label
  `T_Text_00` and a value `T_Text_01`, `P_CheckMark_00`, a cursor. A label and value row, for a line like "Room name";
  `SystemOption_00` uses it as `Pa_AmiiboBtn_00`. Its siblings: `PaOptionBtnL_00`, `PaOptionBtnLevel_00`.
- `PaMenuMessage_00` (4): `N_All_00`, `P_MessageBase_00`, `T_Message_00`: the simplest framed one-line box, with no
  cursor. `ChallengeMenu_01`, `ImportantMenu_01` and `MapMenu_00` use it as `Pa_Message_00`.
- `SystemWindow_00` (7): `N_In_00`, `T_Text_00`, `N_Button_00` and three `PaCommonBtnThin_00` buttons: a prompt around a
  field.
- `MessageDialog_00` (80; `MessageDialogScreen`, vtable `0x84c091f8`): frames `P_MessageBase_00..04`, `T_Message_00`, a
  name plate and five choices. Too heavy for a field.
- `PaCommonBtnThinAction_00` (17) is like `PaCommonBtnThin_00` with an icon, and no `Common` layout uses it.
- Small name plates: `MessageInGame_00` (`P_NameBase_00`, `T_Name_00`), `DemoNickname_00` (`T_Name_00`,
  `T_Nickname_00`), `PaShopBuyInfo_00` (`T_Name_00`).
- No caret pane exists. A `|` in the text, or the button's `P_CursorLine_00`, could be one. (inferred)

## Sounds

- The UI sounds are played by name: `f_80ac65d0` (`main+0xaa65d0`), x0 = `*(*(screen+0x198)+8)`, x1 = the name, x8 = a
  result buffer (point x8 at free stack). (notes, never heard in a run)
- Names: `mc_button_on` (focus moves), `mc_NormalDecide` and `mc_GameStartDecide` (decide: the save screen's on decide
  `f_83425320`, slot 50, plays one of them), `mc_OpenDetail` (open), `mc_ReturnFromDetail` (back), `mc_Title_Active`
  (the title's active step). (notes; the slot checked)
- A game button plays its own decide sound with its `Decide` animation, so a button of ours made from the game's button
  part gets it too. (notes)
- The tab strip's sounds: the pause menu's graph plays `mc_TabToRight` or `mc_TabToLeft` on `MenuOverlay_00` with
  `SeqOneShotStartSound` (vtable `0x84be15f8`), chosen by `SeqMenuTabChangeDirectionSelector` (`0x84bef960`, slot 39
  `f_83322e90`: ToRight, ToLeft, PlusMinusChange or NoChange). (checked)
- Each screen's sound user knows only its own names (row 424, the sound link file read 2026-12-11: its users are keyed
  by the CRC32 of `UI_` + the screen's RSDB `UIScreen` name; a name a user does not have is silent). `UI_Title_00`:
  `mc_button_on`, `button_decide`, `Pa_Button_00_decide`, `mc_Title_Active`. `UI_PlusMenu_00`: `button_on`,
  `button_decide`, `button_noeffect`, `Slide_L`, `Slide_R`. `UI_MenuOverlay_00`: `open`, `close_Direct`,
  `mc_TabToRight`, `mc_TabToLeft`. `UI_SystemOption_00`: `button_on`, `button_decide`, `close_Direct`,
  `button_noeffect`, `button_check`, `button_uncheck`. `UI_ImportantMenu_00`: `mc_CursorMove`, `mc_OpenDetail`,
  `mc_ReturnFromDetail`. `UI_MessageDialog_00`: `button_on`, `button_decide`, `button_decide_Cancel`, `close`.
  Co-op's `CoopMenu_00` has no user. So a refused press is `button_noeffect` (Options, the + pages); the title and
  the + pages have no back sound; co-op's acts map per screen in `CoopMenuNav::SoundOn`. (checked)
- Co-op's own lists use one cursor model, `hookshot/src/coop_menu_nav.h` (menu-polish-01113): a press moves at once, a
  held Up or Down again after 400 ms and then every 90 ms (the typing keys' timing), never round from the last line
  to the first while held (only a fresh press goes round, on a list that goes round), headings and notes are stepped
  over, and the move sound plays only when something moved. Its sound names (`kSoundMove` `button_on`,
  `kSoundDecide` `button_decide`, `kSoundBack` `mc_ReturnFromDetail`) are the ones every page of ours plays. The
  `button_cancel` our pages played for B until 0.11.12 is in no table of the game's: the sound link file
  (`SLink2/slink2.Product.111.bslnk.zs`) names `button_on`, `button_decide`, `button_decide_Cancel`, `mc_OpenDetail`,
  `mc_ReturnFromDetail` and `SE_Sys_Cancel00`, no `button_cancel` (checked 2026-11-24), so B was silent. (checked)

## The pause menu

### The pages

- `PlusMenu_00` (`UIPlusMenuScreen`, `Resident`, `IsEnableControl`; its layout in the `Common` archive) holds the four
  pages as parts `Pa_Collect_00`, `Pa_Equip_00`, `Pa_Item_00`, `Pa_System_00` under `N_MenuChange_01`, and the info and
  message boxes `T_Text_00`, `T_Text_01`. 40 panes. (checked)
- Its set-up, slot 93 `f_80f99400`, binds the four pages by name in four blocks of its code (the names: `Pa_Item_00`
  string `0x83cd6111`, `Pa_Equip_00` `0x83d46f80`, `Pa_Collect_00` `0x83d2da2e`, `Pa_System_00` `0x83d20bda`), finding
  each part with `f_8045c3e0`. `f_80f9b1d0` also reads `Pa_Collect_00`. (checked)
- The screen's fields from the set-up: the animations `+0x2b0` `CollectToEquip`, `+0x2b8` `EquipToItem`, `+0x2c0`
  `ItemToSystem`, `+0x2c8` `SystemToItem`, `+0x2d0` `ItemToEquip`, `+0x2d8` `EquipToCollect`, `+0x2e0` `ActorFade`,
  `+0x2e8` `IsDream`, `+0x2f0` `InAfter`, `+0x2f8` `IsAmiibo`, `+0x300` `ArrowState`; the page objects `+0x308` Items
  (`0x98` bytes), `+0x310` Equipment (`0x68`), `+0x318` Collection (`0x78`), `+0x320` System (`0x60`); `+0x328` /
  `+0x329` the `InAfter` state, `+0x32c` a direction, `+0x330` a button, `+0x338` / `+0x339` flags. (checked)
- Its slots of its own: 46 `f_802ed660` (the word at `0x84c0bc18`) handles a pane getting the focus: it matches the
  pane's name against `PaItemMenu_00`, `PaEquipmentMenu_00`, `PaCollectMenu_00`, `PaSystemMenu_00` and hands the pane
  to that page (`f_802ebd20` on the Items page: the info panel); Longshot's `oot_menu.c` hooks it (checked slot; code).
  50 `f_83416ee0` on decide; 96 `f_802f69b0` closes the three pages not shown (per-category tables `0x83f36c90`,
  `0x83f36cc0`, `0x83f36cf0`; `ArrowState` frames from `0x83f36d20`); 104 `f_80e7f5f0` clears `+0x32c` and `+0x338`;
  106 `f_80795ef0`, on a cursor move past the page's edge, keeps the button at `+0x330` and the direction at `+0x32c`.
  (checked) Its slots 47, 51, 57, 58, 98, 100 and 102 are its own too; their roles are not read.

### The page index and the menu manager

- The page is not a field of `UIPlusMenuScreen`: it lives in the menu manager, `*0x84e9cfa8` (code reaches it through
  the GOT entry `0x84c9e2a8`). Its fields: `+0x530` the current Plus-menu page, `+0x538` the requested one; `+0x52c` and
  `+0x534` the same pair for the Minus menu; `+0x53c` 1 while a Minus category is current; `+0x588` flag bits; `+0x4e8`
  and `+0x4f8` objects. (checked)
- Its functions: `f_8342b720(mgr, category)` sets the current one, `f_8342b780(mgr, is_minus)` gets it,
  `f_8342b7a0(mgr, category)` sets the requested one (categories 0, 3, 4, 5 go to `+0x538`, the others to `+0x534`:
  table `0x83f37530`), `f_8342b7d0(mgr, is_minus)` gets it, `f_8342b7f0` tells whether a Minus category is current,
  `f_8342b800(mgr, bit, on)` sets a flag. (checked)
- The categories (names at `0x83f32720`): 0 `CollectMenu`, 1 `ChallengeLog`, 2 `MapMenu`, 3 `EquipmentMenu`,
  4 `ItemMenu`, 5 `SystemMenu`, 6 `ImportantMenu`. The Plus menu's are {0, 3, 4, 5} (the mask `0x39` in many places),
  the Minus menu's {1, 2, 6}. Each category's tab position is in the table `0x83f2e5ac` (7 ints). Longshot's page
  numbers 0 to 3 (Collection, Equipment, Items, System) are categories 0, 3, 4, 5. (checked)

### The page step

- `SeqExecuteTransitionPlusMenu` (vtable `0x84bc8bb8`; its inputs `FromMenu` at node `+0x20` and `IsInputRight` at
  `+0x28`) steps the page. Its Enter, slot 29 `f_832e5400`, checks for `PlusMenu_00`, then steps along 0, 3, 4, 5: right
  from 0 to 3, 3 to 4, 4 to 5; left back. There is no wrap: left on Collection and right on System end the node with no
  change. It writes the new page to `mgr+0x538` and calls `f_83417190(plus_screen, from, to)`, which plays the matching
  transition animation (`f_802ee030`; for 3 to 4, `EquipToItem`). (checked)
- Its Update, slot 30 `f_802ecc10`, waits until the six transition animations are idle (or past frame 12), then copies
  `+0x538` to `+0x530` when it is a Plus page (and sets `*(mgr+0x4e8)+0x30c` to 3); any other value becomes the current
  Minus category (`+0x52c`, with `+0x53c` = 1). (checked)
- What triggers it is the graph `Sequence/PlusMenu.module.ainb`: it reads the keys of the controller user `UI`; B and
  Plus close the menu, Minus goes to the Minus menu, L and ZL run the step with `IsInputRight` 0, R and ZR with 1;
  `FromMenu` comes from `SeqQueryGetCurrentMinusMenuCategory`. Otherwise `SeqQueryGetButtonInputDirection` (vtable
  `0x84be5648`, slot 39 `f_83311580`) reads the screen's `+0x32c`: 1 steps left, 2 right, when the cursor is pushed past
  a page's edge. (checked)

### A page of ours

- A fifth page is expensive: the four pages are fixed in many places: the chain in `f_832e5400`; the `0x39` and `<= 5`
  checks in `f_802ecc10`, `f_8342b720`, `f_8342b7a0`, `f_802f69b0` and in the nodes
  `SeqOneShotSetCurrentMinusMenuCategory` (`0x84bda528`, slot 39 `f_83300b10`) and
  `SeqQueryGetCurrentMinusMenuCategory` (`0x84be5cd0`, slot 39 `f_83312250`); the tables
  `0x83f37530`, `0x83f36c90..0x83f36cf0` and `0x83f2e5ac`; only neighbour transition animations exist in `PlusMenu_00`;
  the tab strip fills tabs 0 to 3 with categories 0, 3, 4, 5; the graph's selectors on the category have cases 0, 3, 4,
  5 only. A new category 7 would be taken as a Minus category by `f_8342b7a0` and `f_8342b720`. (inferred, from those
  checked places)
- A sixth button on the System page is cheaper: `PaSystemMenu_00` has `Pa_Button_00..04`, each a `PaCommonBtnThin_00`,
  and the graph's selectors on a button's name send an unknown name to their default branch. A co-op page could open
  from that button, as a screen of our own. (inferred)
- System's five buttons are Save, Load, Options, Special Actions (its "New!" mark is `T_New_00`) and Title Screen, at
  x -1330, y 338, 150, -140, -328, -516 (a gap after Load). `Pa_Button_03` alone has no override lists and an empty
  properties list. A copy of it, `Pa_Button_05` at y -704, is a button the game's cursor reaches with Down from Title
  Screen (Longshot Settings, 2026-11-19). (checked)
- The pages screen's button list holds the buttons of every page made of `PaSystemMenu_00` (System's and our copies).
  As a page is swapped for another, the focus goes to the shown button of the same name; with none shown, to the
  nearest shown one. `f_8088ffc0(screen, button, 0)` on the pages screen moves the focus, but after it put the focus on
  System's `Pa_Button_05`, neither B nor + closed the menu. (checked)
- A text pane's drawn width is at +0x13c (its left at +0x134, -width/2 for centred text; +0x140 its height): the tabs'
  words were 294.7 (Collection), 312.9, 159.0, 201.2 and 325.3 (Multiplayer) at the strip's scale. The game's tabs
  keep a place written to their own x (+0x6c) in `N_MenuChange_00`. (checked)
- An A that reaches the game with its cursor on one of our System buttons (`Pa_Button_05`, `Pa_Button_06`) leaves the
  System page dead to A, B, + and L/R (only Up and Down still move). After our page hides, System's cursor takes a few
  reads to come back onto our Multiplayer button: a focus read in that time still names the page's row (the module's
  way back to the title pressed A then, in a session, and froze System; 2026-11-20). It now waits 450 ms and for
  Title Screen seen twice 150 ms apart. (run)
- Every page made of `PaSystemMenu_00` has the pack's list rows `Pa_List_00..07` (one layout: our Multiplayer page uses
  `00..06` for the game browser and the details, and `07` for Settings and look's seventh row). A list row is a part:
  moved as the pages' slide moves pages, its own x at +0x6c then `kPaneMoved` (main+0x152af50). (run)

### The menu's 3D model (the pouch actor)

- The pause menu draws a 3D model through its own camera (`3DUICamera`): Link on Equipment, the item picked on
  Collection and Items, none on System. The menu manager's object at `+0x4e8` keeps it. (checked)
- The graph `Sequence/PlusMenu.module.ainb` sets it at each page change with `SeqOneShotSetPouchActorDisplayType`
  (vtable `0x84bdf3c8`; slot 28 `f_80a011e0` binds `DisplayType`; slot 39 `f_80e01a90` runs
  `f_80e01af0(*(mgr+0x4e8), type)`). `f_80e01af0` keeps the type at `+0x228` and shows one slot actor with
  `f_80d2a3c0(object, on, slot)` (four slots; type 0 shows slot 0, Link; type 1 slot 1). Types seen in a run: 0
  Equipment, 1 Collection and Items, 4 System. (checked, run)
- The slots: `object + 0x28 + slot * 0x20`, each a link: `+0x10` its holder, `+0x18` the id; the holder's `+0x48` must
  equal the id, and `+0x40` is the actor (the same link shape as co-op's puppet handles). (checked)
- Asked for 0 on the System page (2026-11-20), Link stands on System as on Equipment, in the colours CoopLook's preview
  painted. The actor's place is `+0x31c` (with `+0x358`, the place asked of an actor with no physics body), its turn
  rows `+0x328` (and `+0x364`), as on any actor; written each update, they hold. On Equipment he stands about
  (0.08, -0.2, 0.02): x right, z toward the camera, which sits near his head's height. (run)
- The scene has a floor at his feet that hides what goes below it: lowered by 0.13 his soles went, and standing further
  back hides more of him (z -1.7: his boots; z -2.2: his legs to the knee). (run)
- Child Link stands higher on Equipment (y about 0.30, adult about -0.2) and the menu's camera is closer to him: the
  adult's place below is outside the picture. Settings and look tells them apart by that y (above 0.05: child) and
  stands child Link at (1.25, as he was, -0.35), set with a tester. (run)
- Settings and look (`coop_pause_tab_module.cpp`, `MenuModel`) asks for 0 while Customize Link shows, stands him at
  (2.30, as he was, -1.3), and puts his place, turn and System's type 4 back when it goes. Other ideas from these
  names, not followed: `ExecuteMenuActorRotate` (the Equipment page's own turn), `QueryGetMenuActorDisplayType`,
  `game__ui__MenuActorParam`, `ChangeToUIModelScene`. (notes)

### The tab strip

- The tab strip is another screen: `MenuOverlay_00` (`UIMenuOverlayScreen`, `Resident`). Its header `N_Header_00` /
  `P_MenuHeader_00` holds four tab parts `Pa_Category_00..03`, the L and R labels `T_BtnL_00`, `T_BtnR_00`, the control
  guide `Pa_Guide_00..04`, and the heart and magic gauges. `MenuBG_00` (no `Class`, `IsPauseLower`) is the background.
  (checked)
- The tabs count themselves: the set-up, slot 93 `f_83405cc0`, formats `Pa_Category_%02d` (string `0x83cefc97`) for 0,
  1, 2, ..., finds each in its layout with `f_8045c4a0(name, *(screen+0x28))` and stops at the first one missing. The
  count goes to `screen+0x328` and sizes the arrays it then allocates. (checked)
- So a `Pa_Category_04` part added to `MenuOverlay_00` at pack time is counted and gets a tab object, but the game never
  fills or highlights it (below): a fifth tab also needs a hook after `f_80a89220` that calls `f_80a8ab50` and
  `f_802ecf60` on tab 4. (inferred) Not tried yet.
- A tab object is `0x48` bytes, made in the set-up: `+0x18` / `+0x20` the part's layout, `+0x30` its animation `Type`,
  `+0x38` `CurrentIn`, `+0x40` `CurrentOut` (the names through the GOT entry `0x84cacc00` -> `0x83f35220`). The tabs are
  at `overlay+0x330`, their count at `+0x328`. A tab part's layout is `PaMenuCategory_00` (`N_All_00`, `N_BgIn_00`,
  `N_Bg_00`, `P_MinusMenuBg_00`, `P_PlusMenuBg_00`, `N_MenuChangeTextIn_00`, `N_Text_00`, `T_Text_00`, `T_Text_01`).
  (checked)

- Slot 3 of the - menu's strip (`Pa_Category_03`) can be visible and still draw nothing (Character Select's header, as
  downloaded 2026-11-21: Key Items, Threads of Time, Map in slots 0 to 2). Counting it put one empty tab between Map
  and ours (UI gate). The game's own code fills three - tabs; his fourth, Characters (his slot 0, the game's three
  after it), is filled by his code patch, which a game has only when it was built with it (patches 0034/0035; the
  game folder's `exefs_patches.txt` lists it). The 0.11.9 test kit's game was built without it (hs.py built pairs
  without their mods): his header showed, slot 3 empty, no Characters tab. A check of slot 3's drawn word width
  (`+0x13c`) still counted it there, so slot 3 now counts when it is visible and the game holds a mod's code:
  `GameTabsShown`, `ModCodeBuiltIn`. Not yet seen in a run with his code built in. (inferred, from the files and the
  owner's report)
- The - strip's row (ours after the game's) keeps the game's step between every two tabs, centred where the game's tabs
  were (`TabRowX`). It was packed by the words' drawn widths until 2026-12-23, but the game does not write `+0x13c` for
  the - menu's words: they read 0, or still the + menu's (295, 313, 159, 201), which put the lit Map's box over the end
  of Threads of Time. (the widths: from the logs and pictures of a run; the new row: seen by its author, DrHammer79, in a
  solo game with all 7 tabs, PR 504)

### The tab highlight

- The pause menu's graph runs `OpenAppMenuOverlay.module`, whose `SeqOneShotOpenAppMenuOverlay` (vtable `0x84bd46a8`;
  slot 28 `f_80ad2660` binds `Preset`, `IsTitle`, `IsFromSystemChild`) opens the strip in slot 39 `f_80a88810`. For
  presets 9, 12, 13, 14 it closes `MenuOverlay_00` and opens `SystemOverlay_00` (through `f_832f8820`, `f_83424890`);
  otherwise it finds `MenuOverlay_00` and calls `f_80a88a40(overlay, preset, from_system_child)`, then closes
  `SystemOverlay_00` with slot 6 (-4). (checked)
- `f_80a88a40` keeps the preset at `+0x354` and the category at `+0x358` (the only writer of `+0x358`): preset 4 gives
  3, 5 and 6 give 4, 7 gives 0, 8, 9 and 12 to 15 give 5, 0 and 1 give 1, 2, 3 and 16 to 19 give 2, 10 and 11 give 6.
  The pause menu's graph uses presets 7 (Collection), 4 (Equipment), 5 (Items), 8 (System). Then it fills the control
  guide (`f_80a897b0`: `Pa_Guide_%02d` counted by `f_80a88f60`, entries by `f_80a8acb0`) and the tabs (`f_80a89220`),
  sets the sound-link properties 7 and 8 (`f_80bcd4f0`, table `0x83f3669c`) and opens the strip with slot 5. (checked)
- `f_80a89220`: in the Plus menu tab i shows category [0, 3, 4, 5][i] through `f_80a8ab50(tab, category, enabled)`,
  which sets the part's `T_Text_00` from `LayoutMsg/MenuOverlay_00` with the category's name as the label (the label
  `Unopened`, string `0x83ce30d7`, when disabled); the tab of the category at `+0x358` is highlighted with
  `f_802ecf60(tab, on, instant)`. In the Minus menu the tabs are [6, 1, 2] and tab 3 is hidden (`f_802edef0`). `+0x350`
  is the mode (Plus or Minus); `+0x308` and `+0x310` the `MinusToPlus` and `PlusToMinus` animations. (checked)
- **A tab that reads `???` is the game's own masked tab, not lost text.** The third argument of `f_80a8ab50` is whether
  the page is open to the player; when it is 0 the tab shows `Unopened` (`???` in English; the label is in the stock
  `MenuOverlay_00`, a mod's merged copy and our pack keep it). In the Minus menu `FillTabs` decides it per tab: Key
  Items (category 6) is on only while one of the key items of `ItemDatabase::GetList(4)` passes the check
  `f_801a1160` (inferred: the item is owned); Threads of Time (category 1) is on only while the Bool
  `UI_IsFinishChallengeMenuOpenEvent` (`0x1450c74f`, read through `f_833a5f50`; [flags.md](flags.md), "Threads of
  Time") is set, which only the owl at the Hyrule Field entrance does (in a co-op session the flag is a shared story
  flag, so another player's owl, or a `setflag` on one game, opens the tab on every game). So a fresh save, or a test
  state set up with flags and warps, shows `Characters, ???, ???, Map, ...` on a build with Character Select's
  Characters tab, and `???, ???, Map` without it; stock is inferred to be the same (the code read is the lane
  build's). (checked in the disassembly of `FillTabs`, 2026-11-23, on the lane build; the Key Items check and the
  stock case are inferred) A test that needs the tabs named sets `setflag UI_IsFinishChallengeMenuOpenEvent 1` and
  gives key items first (docs/playtest-agents.md, "Things that trip a tester": the Zelda's Letter alone did not name the tab in a
  two-game run; five items together did).
- `f_802ecf60`: on, it stops `CurrentOut` (`f_802f0fe0`) and plays `CurrentIn` (`f_802eda70(anim, 0, 1.0)`, or
  `f_802f0f00` when instant); off, the reverse; nothing when the animation is already at its end. (checked)

### The Key Items open performance (an event's - menu)

- The Kokiri Emerald's event (`Dm_Kokiri_0130`, flow node `EventOpenPerformanceImportantMenu`) sets the GameData Bool
  `UI_IsImportantMenuOpenPerformance` (0xbb7b4967) and opens the - menu on Key Items itself (`Sequence/Event.module`,
  `SeqOneShotSetCurrentMinusMenuCategory`). The strip keeps the flag at `+0x35d` from its opening (`f_80a88a40`),
  and `!UI_IsOpenChallengeMenuOnce` at `+0x35e` (Threads of Time's own). (checked, main 1.1.1)
- The performance's step is the menu manager's pouch object (`+0x4e8`) `+0x314`: the stone flies onto the page and
  step 2 is set once it arrives (`f_8289f820`); at step 3 the strip's slot 96 (`f_83406560`) plays its animation
  `+0x2f0`, names tab object 0 Key Items (`f_80a8ab50(tab, 6, 1)`, `+0x35f` set) and sets 4 at its last frame; Key
  Items' screen (`f_833fdaa0`, from step 5) waits its own animation, shows `Pa_ABtn_00` and sets 6. (checked)
- `SeqQueryIsClosableMinusMenuByBbutton` (`f_8331b980`) on Key Items with the flag set: closable only when that step
  is 6 (else: when no item detail is open). `ImportantMenu.module` in the performance takes only that query's B or A,
  and its close goes back to the event (`TransitionCommand=Event`). So a step that never moves keeps the menu up for
  good: the Discord report on 0.14.0 co-op (fix-emerald-menu-stuck-0141; the strip still read Characters, ???, ???:
  the reveal at step 3 never ran). Threads of Time's (category 1) is `[manager + 0x4f8] + 0x10 == 0`. (checked)
- Co-op: "World runs in menus" keeps the game's pause under the + / - menu while an event opened it
  (`CoopPauseWorld::EventMenuNow`; only `kMenu`: the free ocarina's notes run under an event of their own and still
  let their holds go), and the pause tab logs each step and, after 10 s on one step below 6 with B or A pressed while
  an event runs, sets 6 (`PerformanceNext`; the event test keeps a `+0x35d` left over from an earlier opening from
  ever acting under a player's own - menu).

### The Map page

- An area's map shows only once `IsVisitLocation.<location>` is 1, else "Unavailable right now." (`MapMenu_00`
  `T_NoMap_00`; the menu state `UnopenMap`). The area's banner sets it ([flags.md](flags.md), "An area's visit", row 228).
  (romfs: UISystemActor's graph; the code's read of it is inferred)
- The Map page has no screen of its own: its pictures are kept by the HUD's `UIMapMenuScreen`. Its set-up, slot 93
  `f_833fed60` (checked), keeps 18 map panes from `+0x1470`: `P_ReplaceMap_00` `+0x1470`, `P_ReplaceMapAll_00`
  `+0x1478`, `P_ReplaceField_00` `+0x1490`, `P_ReplaceFieldMini_00` `+0x1498`, `P_ReplaceDungeon_00` `+0x14a8`,
  `P_ReplaceDungeonMini_00` `+0x14b0`; it finds them through a table of names at `0x83f36250` with `f_8045e1e0`. Five
  picture holders of `0x2e8` bytes start at `+0x3c8`. (notes)
- The HUD's own map copy: `+0x1368` the floor shown, `+0x1500` the floors, `+0x1538...` the map, compass and boss key;
  `f_83404200` refreshes it. (notes; a call from co-op's module refreshed it in a run)
- The map pictures' panes `N_PatternField_00` and `N_PatternDungeon_00`, the HUD's minimap panes, and which game menu
  is in front (Longshot's patch 0018, `hos_coop_menu_state`) are in [overlay.md](overlay.md#players-on-the-map), which
  says what ran. (notes)

## Dialogs, message window, banner, balloons

### The system window

- `UISystemWindowScreen` (`0x84c0fbf8`). On the title the screen is `TitleSystemWindow_00` (hash `0xe1932d84`), in play
  `SystemWindow_00` (`0x6d47deab`). The Sequence opens it with `SeqOneShotOpenSystemWindow` and a preset: `NewGame`,
  `ResetOption`, `BackToTitle`, `BackToTitleFromGameOver`, `NewGameMQ`, `ReleaseMQ` (a compiled enum near `0x83f0a9a0`,
  a table of label numbers just before it). (notes)
- `f_83425a00(screen, preset, is_title)` sets `T_Text_00` (label `%04d`) and the buttons (`f_83425bc0(screen, button,
  n)`: `Pa_Button_NN/T_Btn_00`, label `10%02d`; the `BtnNum` frame 1 or 2 through `f_802f2d90`; the focus through
  `f_8088ffc0`), then opens it. Nothing closes it unless a Sequence waits on it. (notes)

### The save screens

- `UISystemSaveLoadScreen` (`0x84c0f840`): its on decide, slot 50 `f_83425320`, plays a decide sound. (checked slot;
  notes) `UISystemLoadListScreen` (`0x84c0eba0`) is the save list.
- What the save list shows comes from the game's caption manager ([hookshot.md](hookshot.md#the-save-list)): the
  GOT entry `0x84ca1660`, read by `f_80f8da00` (the body of `SeqOneshotRequestLoadAndSerializeCaption`), which calls the
  re-read `f_80f8da40` (checked); the idle test `f_833cd380` and the list reset `f_80bcfd40`. (notes)

### The options

- `SystemOption_00` (`UISystemOptionScreen`, `0x84c0f108`): a slide list `N_SlideArea_00` made from the templates
  `Pa_ToggleBtn_00`, `Pa_SelectBtn_00`, `Pa_AmiiboBtn_00`, plus a caption bar and a scroll bar. Its keys are a compiled
  enum at `0x83f33790` (18 entries), not data; `f_832fedb0` names the `OcarinaKeyAssign` key. The code that builds the
  list from the enum is not found. (notes)

### The message window

- `MessageInGame_00` (`UIMessageInGameScreen`, `0x84c09678`) is the game's voice **subtitle** line (its voiced lines are
  `Voice/Resource/*_LayoutMsg-_MessageInGame_00--advise*.bwav`), not a framed window. Its layout's panes (checked):
  `N_Pos_00`, `N_InOut_00`, `N_Text_00`, `N_TextOut_00`, `T_MessageWhiteOut_00` (alias `@T_Message_00`), and a name
  plate `N_Name_00` (stored hidden) with `N_NameScale_00`, `P_NameBase_00`, `T_Name_00`. No frame pane. Its animations:
  `In`, `Out`, `RegionType`, `Type` (on `N_Name_00`), `RubyOff`. (checked)
- The game's call: `f_833d25c0(mgr = **0x84c9e908, &file, &label, &speaker, s0 = time)`. It locks `mgr+0x6218`, gets
  the screen with `f_833d2690(*0x84ea4518)`, has `f_834091d0` put the label's ref into `screen+0x2b0`, the speaker
  (a message label, looked up with `f_80a8a510`; "" when none) into `T_Name_00` and the time into `+0x408`, sets
  `+0x2d0` to 1 (`f_83409410`) unless the screen is shut with no open asked, and opens it with slot 5 `(screen, 1)`.
  Its callers are an actor's talk component (`f_82784d30`, `f_82784f10`), shown again each frame with the time left.
  (checked)
- Each frame its slot 96 `f_83409420` puts `+0x2b0` into `T_Message_00` (`f_83409510`) while `+0x2d0` is 1, then
  plays `Type` (`+0x400`, set up by slot 93 `f_80dd5240`) to its end (`f_802f0f00`) when the player's option
  `VoiceSubtitleSpeakerName` (hash `0x4ac6a8ab`, read through `f_809d3eb0` / `f_80199f70`) is on, else to its first
  frame (`f_802f0fe0`): the name plate only with that option. `+0x408` counts down by the slot 40 step; at 0, slot 6
  `(screen, -1)` closes it. (checked)
- Its slot 98 `f_83409590` (on open) puts the text and copies the option `VoiceSubtitle` (`0x393669ef`) into
  `+0x1a8`, which the shared screen code tests for an open screen (`f_802f64c0`, `f_802f0944`). (checked; that it
  hides the line with subtitles off is inferred)
- The option keys are the compiled enum at `0x83f3378c` (`VoiceSubtitleSpeakerName`, `ControllerRumble` `0xd9ec5222`,
  ...; murmur3 of the key names in `LayoutMsg/SystemOption_00`). `MessageDialog_00` (`0x83406e80`) reads the same two
  options for its own `Type`. (checked)
- Co-op does not use it: chat there was a bare subtitle with no name and depended on the player's subtitle options
  ([native-ui.md](native-ui.md#why-not-the-message-window-messageingame_00)).

### The banner

- `SimpleInfo_00` (`UISimpleInfoScreen`, `0x84c0d7c8`): panes `C_Capture_00`, `T_Text_00`, `N_Pos_00`, `N_In_00`, the
  frame `W_Bg_00` and `P_Capture_00`, all shown (checked). Its set-up, slot 93 `f_80de2490`, finds its `Type`
  animation (`+0x2b0`).
- The line is not drawn on the screen itself: `T_Text_00` (2100 at 0.8) is a child of the capture pane `C_Capture_00`
  (1700 x 90), and the picture `P_Capture_00` (1700 x 90, under `N_In_00` with the frame) shows that texture. A line
  wider than 1700 is cut at both ends however wide `T_Text_00` is (seen in the game 2026-12-23), so the pack stores both
  panes 2606 wide (`tools/puppet_pack/banner_wide.py`) and the module widens the line only when both have the room.
- `P_Capture_00`'s material has two masks, `SimpleInfoMask_00` and the same mirrored: a ramp from clear to full, 128
  units long, laid from the pane's middle at its own size, **not** stretched over the pane. Their texture matrices' x (in tiles
  of 128) moves them out: at 8 the line fades from 960 to 1088 from the middle, whatever the strip's width. (checked:
  the layout, the texture, and pictures at 2606 and 3480 with the same fade.) The `In` animation holds that x at 8, `Out`
  runs it from 7.5 to -0.5 while it closes `W_Bg_00` from 1880 to 480: the closing wipe. The pack stores 11 in the
  material and in `In` (fade from 1344), and leaves `Out`.
- `f_83419b10(screen, type, &str, flag)` shows one: `Type` to its end for type `0x1d`, else to its first frame; the
  text from `LayoutMsg/SimpleInfo_00` by type into `T_Text_00` (`f_80a87d30`); then slot 5 with mode 2 (flag bit 0
  set) or 3. Its slots 96 and 98 do nothing. (checked) Co-op's text: `Type` to its first frame, `T_Text_00` through
  `f_8045b970`, then slot 5 mode 2 ([native-ui.md](native-ui.md)); co-op closes its own text with slot 6. Its AI node:
  `OneShotRequestOpenSimpleInfo` `0x84a48310`. (checked)

### The balloons

- `BalloonMessage_00` (`UIBalloonMessageScreen`, `0x84c042e8`): 16 parts `Pa_BalloonMessage_%02d`, made by
  `f_807906c0`, each with `T_Text_00` and `N_Position_00`. Its step `f_8022b900` places each over its actor with
  `f_80235ec0(out xy, &world xyz, &depth)` (true when on screen), the game's camera being `*(*0x84ea1cf0+0x28)`.
  (notes)
- Each part is a layout with its own open state (`part+0x3a`: 0 closed, 2 open, 3 closing; its in and out
  animations at `part+0x8` / `+0x10`). The step opens a closed part with `f_80020d00(part, 0, 0, 1, part+0x30 != 0)`
  and closes one with `f_80220320(part, 0, 0, 1)`; it shows or hides the part's root pane itself only when the part
  has no animations. A part whose root pane is only shown stays closed and is not seen (row 300, 0.12.0). The step
  also shows the screen's own root pane (`f_80229650(layout+0x40)`, layout at `screen+0x28`) only while one of its
  NPC balloons is in front of the camera, and leaves it as it was with none. (checked: disassembly of `f_8022b900`)
- A balloon is not centred on its point. It starts about 20 units right of it and grows to the right with its text, 31
  to 157 units above it: `N_Position_00` (-10, 78) > `N_Loop_00` (7, 16) > `W_CommonBase_00`, anchored left and middle,
  256 x 176 with an empty rim round the 210 x 126 that shows; the text is 54 units an em. (checked: the layout, and
  pictures of a 16-letter name). The tags' rules (`TagReach`, `Avoid`) keep all of that on the picture and off the co-op
  panels, the minimap, the banner and the game's own HUD pieces while they show (`CoopMapPage::GameHudBoxes`: the item
  box, the sub item buttons, hearts, magic, d-pad, Stone of Agony, rupees and the counter under them, the horse's
  carrots, the mini-game timer). Not kept out of: the button prompts, which move. (ours)
- Our name tags take parts from 15 down (`hookshot/src/coop_native_tags.h` `PlanParts`, at most 15: part 0 stays the
  game's). The code mods' labels (mod API version 5, [mods.md](mods.md) "Text over the world") share the same parts
  through the same one `Balloons::Step`: after the tags, on the parts left, at most 8, the nearest first, with the
  tags' own checks (off the picture, a co-op HUD panel) and the tags' own take, name, open, close and give-back. 15
  tags in view leave no part for a label. (ours)
- Still to find: the part's own fields (entries `0x88` apart from `+0xc60` / `+0xe60`, an actor handle at `+0x10` /
  `+0x18`), or the request path of the AI node `OneShotRequestBalloonMessage` (`0x84a45f98`, checked). (notes)

### The message log and others

- `MessageLog_01` (`UIMessageLogScreen01`, `0x84c09a10`): `N_LogList_00`, `PaMessageLogText_00`,
  `PaMessageLogCharacter_00`, `PaMessageLogChoiceList_00`; `Event.module.ainb` opens it. Its entry list is not found.
  (notes)
- `DemoNickname_00` is the big name card; `PickUpWin_00` a small notice. `PaActorName_00` is the pause menu's item info,
  not a label for the world. (notes)
- `MessageDialog_00` (`MessageDialogScreen`, vtable `0x84c091f8`, factory `0x84c095d8`, name function `f_834090e0`) is
  the message dialog with choices ([Frames for a text field](#frames-for-a-text-field)). (checked)

## The names file

[tools/game_scan/game_names.tsv](../tools/game_scan/game_names.tsv) names the game's functions, vtables, globals and
strings, so the raw `f_...` addresses in code and docs have a name and nobody maps the same function twice. One line
per address, tab-separated, sorted by address, each address once:

| Column | What |
|---|---|
| `address` | `0x8` and 7 lowercase hex digits, inside main on 1.1.1 |
| `name` | our name: `Class::Method` when a vtable or a name function gives the class, else a short description |
| `kind` | `function` (in text), `vtable` (ro or data), `global` (ro, data or bss), `string` (ro) |
| `status` | `checked`, `code`, `notes` or `run`, as in [Addresses and conventions](#addresses-and-conventions); an inferred meaning is said in the note |
| `note` | what it is, and its source |

The file is beside the study tools so a change to it runs its test in CI (the Build workflow skips changes under
`docs/`). `tools/game_scan/tests/test_game_names.py` checks the format: the header, the addresses, the order, each kind
in its segment, names and notes not empty. Add a line for each function you map, with its status as it is.

## What is open

1. Which existing screen class is the best host for an interactive page of ours, opened from a sixth button on the
   System page.
2. The load, close and unload by name behind the screen nodes' own slots.
3. A fifth tab and page in the pause menu: a hook after `f_80a89220` for the tab, and the many fixed places for the page
   (see [A page of ours](#a-page-of-ours)).
4. One run of our own string in a pane and of the text colour setters (whether the two colours are a gradient, and the
   range of the values).
5. A cancel, close or error sound name; hearing the sounds in a run.
6. How the game picks the screen that reads the pad: what sets `fm+0x22`, which bit of a table entry is
   `IsEnableControl`, and the run described in [Who gets the pad](#who-gets-the-pad).
7. A text field: building one from `PaCommonBtnThin_00` at pack time, and a caret.
8. Smaller ones: the meaning of each screen state in a run, the message window timer's unit, the balloon part's fields,
   `MessageLog_01`'s entry list, the options list's builder, the packed track target of the title's `BtnNum`, the
   picture float4 setters, and for picture panes a CPU-written texture and a host pane's draw order.
