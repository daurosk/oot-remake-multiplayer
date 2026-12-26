# The randomizer in co-op: step by step

For 0.11.2 and later. OOTRR comes with the kit: 0.6.0 in 0.11.2, 0.6.1 in 0.11.3, 0.6.2 in 0.11.4, 0.7.3 in 0.11.5 to 0.11.7, 0.8.0 in 0.11.8, 0.8.1 in 0.11.9, 0.8.2 in 0.11.11, 0.9.0 in 0.13.0, 0.9.1 in 0.14.0. The full reference is [mods.md](mods.md#the-randomizer); this page is only the steps.

The randomizer is **off** until the host turns it on. Each game builds the seed by itself in the background, so every player (the host too) needs **one restart** after their build. Nobody has to download or install anything: do not put OOTRR into `mods` by hand.

## Before you start

- **Everyone on the same kit.** All players update to the same release (Update.bat). Another kit has another OOTRR, and the same seed is then another world (other items in chests). Since 0.11.2 the chat says so: "... has the randomizer seed X built unlike the host's ...".
- **Start the game fresh.** Every player closes the game fully and starts it again with `Start Squadala.bat`. Nobody keeps an old save loaded.

## Host

1. Open the game's **−** menu (or press **F1**; on the title screen **−**) and go right to the **Mods** tab, after **Multiplayer** and **Lobby**. Press **Settings** on the **OoT Remake Randomizer** row.
2. Turn **Randomizer** on. The row that shows "on" in the mod list is only the mod itself; the **Randomizer** switch inside Settings is what turns the randomizer on.
3. Choose the world:
   - **Seed**: leave it empty for a new one, or type a seed word to play a seed again.
   - **Settings**: one of the presets the kit's OOTRR builds (the row lists only those; the game tries each once per OOTRR):
     - **Default**: chests and the story and NPC rewards are shuffled; keys stay in their own dungeon.
     - **Keysanity**: every dungeon key (small keys, boss keys, Ganon's boss key) can be anywhere in the world; you start with the maps and compasses.
     - **Open areas** (`open`, from 0.11.12): Kokiri Forest, the Kakariko gate, Zora's Fountain, the Door of Time and Gerudo Fortress are open from the start, Ganon's trials are skipped and boss keys are removed. Small keys stay in their dungeons. Zelda's escape is not required (OOTRR's `door_of_time_escape` "moat"): the Ocarina of Time lies in the castle moat in Hyrule Field from the start, so the two ocarina checks (**HF Ocarina of Time Item** and **Song from Ocarina of Time**) need no Spiritual Stones, only a child with an ocarina.
     - **Open areas, fast fortress** (`open_fast`, from 0.11.12): the same, but Gerudo Fortress is "fast" (one carpenter to free) instead of open. Until 0.12.0 its Door of Time was closed (OOTRR's "vanilla": Dodongo's Cavern and Jabu-Jabu's Belly cleared); from 0.12.0 it is open as in Open areas.
     - **Full shuffle (all open)** (`full_open`, from 0.13.0): every shuffle the kit's OOTRR builds (chests, pots, crates, grass, rocks, freestanding items, songs, dungeon rewards, Gold Skulltula tokens, shops, cows, beehives, merchants, frogs, ocarinas, the Kokiri Sword; small keys anywhere), with every area open as in Open areas. Silver Rupee shuffle stays off (see Settings string below). From 0.13.0 (OOTRR 0.9.0) the ten adult trade items are shuffled too, from the Pocket Cucco to the Claim Check: trade them in any order; one is out at a time (press A on the trade slot in the menu to switch).
     - **Shuffled dungeons (hard)** (`dungeons_hard`, from 0.15.0; a player's suggested list, row 498): the eleven dungeon doors lead to other dungeons (OOTRR's `shuffle_entrances` "dungeons": coupled, so a dungeon's way out, its blue warp too, returns you to the door you came in by; Ganon's Castle, the boss rooms and the warp songs stay as they are; **experimental in OOTRR**, which calls it untested in the game, and not yet played in co-op). Every pot, crate, small rock and grass tuft can hold an item (one you don't pick up is gone for good). Kokiri Forest, the Kakariko gate, King Zora (the way to Zora's Fountain) and the Door of Time are open; everything else (Gerudo Fortress, Ganon's trials, boss keys, the bridge, small keys in their dungeons) is OOTRR's default. Enemies and bosses have **1.25x life and deal 1.25x damage** (OOTRR's Difficulty settings, in the seed's files, the same for every player), **on top of the co-op Difficulty**: two players on Automatic face about 190% life (150% x 1.25) and 130% damage (105% x 1.25), bosses 200% life (160% x 1.25); alone it is exactly 1.25x. The number of enemies is left to the co-op Difficulty (OOTRR can only add 1.5x or more). Not in it because OOTRR 0.9.1 cannot do them yet: Ganon's Castle in the dungeon shuffle, tree-sanity, overworld entrances, boss room shuffle, boss souls and Ganondorf's soul, swim and jump shuffle, and Zora's Domain's waterfall open (only King Zora is); they are added when an OOTRR release has them.
     - OOTRR's own **easy**, **open_world** and **full_shuffle** presets were not offered up to 0.12.x: OOTRR 0.8.x could not build them (they ask for settings its build could not apply). OOTRR 0.9.0 (0.13.0) makes every one of its presets again, so the row offers **Easy**, **Open world**, **Full shuffle** and OOTRR's new **Races (pre-release ruleset)** when the game's one try per OOTRR makes them. A race seed with no spoiler log (OOTRR's "Generate a race seed") is not made by the kit: Races is only that preset's settings, and every player still gets the spoiler log.
   - Or **Settings string**: copy a string from OOTRR's page (it starts with `OOTRR1-`), select the **Settings string** row, and press **Left** or **Right** on a pad (the hint at the bottom says **Paste**) or click the sides of the row. The row takes the whole clipboard at once (line breaks and spaces at the ends are dropped; a string longer than the row takes is refused, never cut). On a keyboard you can also press Enter on the row and **Ctrl+V** (or Shift+Insert) while typing. A long string shows its start and its end (`OOTRR1-EYAQ...HIHE`); while typing it shows the end and a line under it counts the characters, so you can check it. It replaces Settings.
     - **Silver Rupee shuffle** (`shuffle_silver_rupees`) must be **off** in the string: the kit's OOTRR (0.8.2, 0.9.0 in 0.13.0 and 0.9.1 in 0.14.0, which have the same check) makes such a seed but cannot build it ("Silver Rupee not found in the scenes"). From 0.13.0 the game stops before the build and says so in the Mods tab and the chat: turn Silver Rupee shuffle off in **Customize settings** (or on OOTRR's page and paste the new string), or pick a preset.
     - **Triforce Hunt** (in OOTRR after 0.9.1) needs **Also requires beating Ganon** on in co-op: without it the last piece ends the game for one player only, so the Mods tab refuses it while you are connected. Alone you can play either.
   - Or **Customize settings** (from 0.14.3, under Settings): every setting of OOTRR's own page, on the same pages (Logic / Goal, World, Dungeons, Shuffle, Experimental, Starting inventory, Excluded locations, Time savers, Tweaks, Hints, Difficulty, Cosmetics, Debug), with the page's own words, choices, ranges and help, in English in every language. The game reads them from the kit's OOTRR (`ootrr settings-dump`), so a later OOTRR brings its own pages; nothing is listed by us.
     - The first page lists the pages ("World  3 changed"), then **Apply**, **Reset all to Default** and **Start from preset** (OOTRR's presets and the kit's own; one this OOTRR cannot build is skipped and named in the help). **Left / Right** is the only way a value changes (a switch flips both ways, a choice or number steps; only the choices OOTRR's page can build are offered). **A** opens a page, or a setting's whole help when the help box cuts it. A setting OOTRR has not made yet, or that needs another (Skip Zelda Meeting needs Kokiri Forest Open), is a grey line with why.
     - **Apply** asks the kit's OOTRR for the settings string (its own encoder, no network) and sets it as the Settings string: one change, one seed, shared with the guests as before. Settings that are exactly a preset the row offers set that preset instead (its own seed folder). Nothing changed: nothing is written and nothing is built (a pasted string is never rewritten). OOTRR's refusal ("setting enemy_health: 9999 is outside 50..=500") and a string longer than the row takes are said on the page; nothing is written. What the page has to say stands over the help in the help box until the next press. Joining or leaving a co-op game with the pages open counts at once: a guest's pages open anew with the host's settings, and changes not applied are dropped.
     - **B** goes back a page; on the first page with changes it asks first (Stay, Apply, Drop the changes). Leaving the tab or closing the menu drops what was not applied.
     - **Starting items**, **Starting songs** and **Character hints** are a page of switches; **Excluded locations** has a search (A: type part of a name; up to 60 matches, A adds one; A on an excluded one takes it off; at most 500).
     - The **Settings** row reads **Custom** while a string is set; Left / Right shows the saved preset again and A on it goes back to it.
     - **Copy settings string** (last on the first page) puts the settings on show on the clipboard as OOTRR's string, to paste on OOTRR's website or send to a friend: the string in use as it is, or OOTRR's for changes not yet applied. It writes nothing.
     - As a guest the pages show the host's settings, read only (Copy settings string too). Custom settings are OOTRR's: some are untested in co-op.
     - The Multiplayer tab's **Host a game** page has a **Randomizer settings** row: it opens the Mods tab on the randomizer's page (L / R to it).
     - A guest joining from the title whose seed is not the host's sees the host's settings in words on the question ("Custom (3 changed)" or the preset's name); off the title a **View settings** row lists each setting the host changed.
4. The chat says "Randomizer on: keep the game open until this chat says the seed is ready ...". **Keep the game open** for about a minute.
5. The chat says "Randomizer seed X is ready: RESET the game now (Mods tab: Reset game, or Gameplay: Restart) and start a NEW save". Press **Reset game** twice (the last row of the Mods tab) or the Gameplay tab's Restart: the game closes, Start Squadala runs by itself (it builds what changed) and the game comes back at the title. Closing the game and starting Start Squadala yourself does the same.
6. Host the session (Multiplayer tab), then start a **New Game**. An old save plays on, but its chests are not this seed's.

## Each guest

1. Start the game fresh and **join from the title screen** (or the Multiplayer or Lobby tab). Do not load a save yet.
2. A game on another seed than the host's is not let in (protocol 19, [seed-gate.md](seed-gate.md)). The Join page says so instead: "HOST is playing a randomizer. You'll need to build the seed to join. ... Is this okay?". Choose **Yes**: your game takes the host's seed and settings as its own and builds the seed (about a minute; stay on the page). Your other seeds are switched off; they stay in `mods`.
3. The page says "The randomizer seed has been built. Squadala will now close." Choose **Okay**: the game closes.
4. Start it again with **Start Squadala** and choose **Join HOST again** on the Join page. Wait for "Success, load any save.", then load any save: you play the host's file.

A guest already on the host's seed (built before, the same kit) gets in at once. Guests can join one after another, each building once. A host on the base game turns a guest's randomizer off the same way ("You'll need to turn yours off to join").

## Sharing the seed: spoiler log and settings string

From 0.11.4, every built seed folder has two text files for sharing, on the host's PC and on each guest's (every player builds the same seed, so the files are the same):

- `mods\randomizer-<seed>\settings.txt`: the seed's settings string (`OOTRR1-...`), the one OOTRR's page and the randomizer Discord use. With the seed word, anyone on the same OOTRR can make the same world. It is the string even when you picked a preset (**default**, **keysanity**, **Open areas**, **Open areas, fast fortress**). The seed's folder name carries the preset (`randomizer-<seed>-keysanity`; `randomizer-<seed>-open-<hash>` and `randomizer-<seed>-open_fast-<hash>` from 0.12.0, the hash of the preset's settings string, so a preset changed in a later release is another folder; none for default, `-s<hash>` for a Settings string), so the same seed word with other settings is another folder and another world.
- `mods\randomizer-<seed>\spoiler.txt`: OOTRR's own spoiler log, in OOTRR's format: what is in each chest and check, and the spheres (since OOTRR 0.6.2, in 0.11.4, the Bow, Bomb Bag, Slingshot, Magic Meter and Ocarina are "Progressive ...", with their tiers at the top). **spoiler.txt spoils the item locations**, so open it only when you want to know, and share it after the run.

`mods` is the game's mods folder, the same one the size-table and last-build lines name (from 0.14.0: `%LOCALAPPDATA%\Squadala\profile\mods`; 0.13 kits: `hookshot\game\bin\mods` in the kit). A copy of the spoiler log also stays in `mods\oot-remake-randomizer\randomizer-<seed>.spoiler.txt`, next to the seed file. Both files stay when the kit builds the seed again for the co-op puppets. A seed built with 0.11.3 or older gets them at its next start: the game makes the same seed again in the background (about a minute, no restart needed, your save stays).

## Sharing a seed you built yourself

From 0.11.8, a seed made outside the kit (OOTRR built from source, or OOTRR's own page) plays in co-op when every player has the same folder:

1. Build the seed for Hookshot into a folder named `randomizer-<seed>` (`ootrr build ... randomizer-<seed> --host hookshot`).
2. Zip that folder and send it to every player. Each one unzips it into their own `mods` folder, with the same name, unchanged.
3. The host leaves the **Randomizer** switch off and hosts. Everyone starts the game from the kit (its start fits the seed for the co-op puppets).
4. Guests join from the title as usual, then everyone starts a new save.

A guest with the same folder (the same files) gets in. A guest without it, or with a different copy, is not let in (protocol 19): its Join page says "HOST is playing a hand-made seed. Ask the host for its seed folder, put it in your mods folder, then restart." Delete your copy, copy the host's whole folder in again (unchanged) and restart. Details: `docs/mods.md`, "Sharing a seed you built yourself".

## What the chat lines mean

| Line | Meaning | What to do |
|---|---|---|
| Randomizer on: keep the game open until this chat says the seed is ready ... | The build has started. | Wait. A restart now stops the build. |
| Randomizer seed X is ready: RESET the game now (Mods tab: Reset game, or Gameplay: Restart) and start a NEW save ... | Built. This run still plays the base game. | Reset the game. Host: New Game. Guest: rejoin and load. It repeats every 3 minutes and at each join until you do. |
| Randomizer off: restart the game to play without it | The host turned it off. | Restart. |
| Randomizer: NO SEED - you play the BASE GAME, not the host's seed X ... | Your game could not build it. | Start the game from the kit again (it fetches OOTRR again). If it still fails, the host picks other Settings, or send `mods\oot-remake-randomizer\last-build.txt` with a report. |
| [randomizer] I play without the host's seed: ... | Seen by the host: that guest's build failed, with the reason. | That guest follows the line above. |
| Mods: player N runs WITHOUT the randomizer seed X | That player plays the base game (not built yet, or not restarted). | Wait for their restart. "... runs the host's randomizer seed now" means they are in. |
| Mods: player N has the randomizer seed X built unlike the host's ... | That player is on another kit (another OOTRR), so they play another world. | That player updates to the host's kit. |
| Randomizer seed X was made again for the co-op puppets: RESTART ... | A kit update changed the co-op puppets' files. | Restart. Your save stays. |
| Randomizer: the host plays the seed randomizer-X, and yours is the same: it stays on | You have the host's hand-put seed folder (above). | Nothing; "... RESTART" in the same line: restart, it was off in your Mods list. |
| Randomizer: the host plays the seed randomizer-X, which you don't have / and yours is not the same as the host's ... | You play the base game's chests in the host's world. | Delete your `randomizer-X` folder (if you have one), copy the host's whole folder into your `mods`, then restart. |
| [randomizer] I play without your seed randomizer-X: ... | Seen by the host: that guest lacks your hand-put seed, or has another copy. | Send that player the folder. |
| "name" is a mod with its own size table (e.g. a randomizer seed from OOTRR's site) ... | A seed was made on OOTRR's site and put into `mods` by hand. Only you have it, and other players can't be shown. | Make the seed in the Mods tab instead, or turn that mod off. |

## Common mistakes (from player reports)

- **The randomizer was never switched on.** In the logs of reports #96 and #97 the **Randomizer** switch was off in every session. The chests were vanilla because no seed was played. Turn it on inside **Settings**, not just the mod's row.
- **Guests loading old saves.** A guest who joined with an older save loaded brought that save's items into the host's new file (fixed in 0.11.3). On 0.11.2 or older: guests close the game, start it fresh, join from the title, and load only after "Success, load any save.". Deleting your save folder does not help, because the items came from another player's running game.
- **Not restarting, or restarting too early.** The seed plays only after the restart that follows "is ready". A restart before that line stops the build; it starts again at the next start.
- **No new save.** The host starts a New Game after the restart.
- **Different kits.** A guest on another release (for example 0.11.1 with OOTRR 0.5.0 next to a 0.11.2 host) builds another world from the same seed word.
- **After a kit update that brings another OOTRR** (0.11.1 to 0.11.2, 0.11.2 to 0.11.3, 0.11.3 to 0.11.4, 0.11.4 to 0.11.5): the new OOTRR cannot use the old seeds, so the kit removes them (a seed copied from another PC, without its seed file here, is kept and the start says so: ask the host for the seed made with the new OOTRR). Each game builds the seed again at its next start, then needs one more restart, and the host needs a New Game.
- **Ruto's Letter on a seed with Zora's Fountain open.** In a co-op session the letter turns into an empty bottle as soon as you find it: King Zora has already moved, so the letter has no use. Playing alone, you keep the letter as before.
- **Gold pots, crates, rocks and grass gave their item to each player (0.13.0 and 0.13.1, row 471).** A gold spot's item now goes to the first player who takes it, and the spot is a plain pot for everyone after. On 0.13.0 / 0.13.1: one player takes each gold spot's item, the others leave their copy.
- **A gold pot's item left behind was gone for good while another player stayed in the area (0.13.0 and 0.13.1, row 484).** Fixed: co-op never deletes a gold pot, crate, rock, grass tuft or beehive. On 0.13.0 / 0.13.1: take the item before you leave, or come back after everyone has left that area.
- **Gold pots, crates, rocks, grass and beehives are shared (from 0.15.0).** One carried by a player is carried for everyone; one broken by a player is broken for everyone, its item showing in every game, and it stays broken (item still lying there) for anyone who comes into the area later, until everyone has left it, as a plain pot. Its item is still given once for the group (row 471). Before 0.15.0 each game kept its own (row 484).
- **Even a randomized seed leaves many spots vanilla.** OOTRR does not shuffle everything yet, so some vanilla chests are normal.
