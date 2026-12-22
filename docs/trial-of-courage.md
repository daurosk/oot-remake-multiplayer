# Trial of Courage (in Squadala!, new in 0.15.0)

Waves of enemies in an arena, alone or with the players in your game. Your story save is not changed: the run is played
from its own run file with a starter kit, and at the end you go back to your story where you pressed Start.

Status (2026-12-17): on by default from 0.15.0. Each step is covered by unit tests; a whole run has not yet been seen
in a game from start to end. A report with your log helps (Report a problem).

## Starting a run

- **Alone:** the title's first page has a **Trial of Courage** row (no Host or Join needed). In a game: the - menu,
  Game rules > Game modes > Trial of Courage.
- **With others:** the host opens the same page. Everyone in the game who has not left the run goes with them. Every
  player needs 0.15.0 or newer: with an older game in, Start is grey and its help names who needs the update.
- **Arena:** a sealed room the game itself uses for fights, or a circle in Hyrule Field at dusk (only a story file
  that has reached the field). The host (or you, alone) picks it before Start; during a run it is fixed.
- **Start run:** close the menu. Your game saves first, then goes to the title screen and loads the run file. If the
  game could not save (for example its autosave is off), there is no run and your story goes on: the chat says why.
  In an enemy form, Start run ends the form first: you go in as Link.
- Only one game mode at a time: Start is grey with Race mode or Heroes vs Villains on, and its help says why.

## The run

- A short countdown, then waves. The screen shows the wave, the time, the kills and the party's level bar.
- Some enemies are elites: more life, harder hits, more experience. An elite shows it with the enemy's own effect:
  a Torch Slug's eyes glow red, a Gibdo's or ReDead's eyes light up. Only these kinds can be elites.
- A level up opens a pick screen with cards; enemies cannot hurt you while it is open.
- Every 10th wave is a boss wave.
- A player who falls can be revived by the others. When nobody in the arena is standing, the run is over.
- **End run** (on the Trial of Courage page) gives up at any time.

## Players coming and going

- The arena counts its players at the start of each wave. That count sizes the wave (how many enemies, how many
  bosses) and the experience the next level needs. A level already under way keeps the need it began with.
- A player who picks **Leave run**, or whose game or connection drops, is out of the run at once: nobody waits for
  them and they do not count as standing. Their enemies of this wave are handed over as usual; the next wave is planned
  for the players still there, so it is smaller and the level bar fills faster.
- A player who falls and is not revived watches a standing player (A shows the next one) and is back up beside one
  at the next wave's start, with 3 hearts. A boss wave lasts until its boss is down, at most 3 minutes.
- A friend who joins the game while a run is on is not pulled into it: a banner says which wave it is at, at most three
  times, and their story goes on. **Join run** (Game rules > Game modes > Trial of Courage) saves, goes to the title
  screen and brings them to the arena with a starter kit. They cannot be hurt until the next wave starts; from then
  on they are in the run, with the picks of the party's newest 5 levels. That wave was sized without them; the one after
  counts them. Again takes everyone in the game along, as Start run does.
- A player who left (**Leave run**, or a lost connection) can pick **Rejoin run** on the Trial of Courage page. They
  come in at the next wave too, with a fresh kit and their own picks, and pick only for the levels reached since (the
  newest 5 at most). Closing the game loses the kept picks: they then get the picks of the party's newest 5 levels.
- When the host's game closes and the session names a new host, that player's game carries the run on: same wave,
  same clock.
- When the host is gone and nobody carries the run on (after 10 seconds without the host), or your own connection is
  lost, the run ends with its result. 20 seconds later, or at once with **Back**, you are back in your story file.
- **Start hosting** cannot be picked during a run.
- Records count the most players the run had: a run of 4 that ends with 1 is a 4-player record.
- Split-screen seats count as players in the arena with their PC.
- Solo: nothing here changes a solo run.

## The end

- The result shows the wave, the time and the kills, and says when it is a new record. **Again** starts another run
  from the same story save.
- Then everyone goes back to the story file they left: the same save, the same place, the same items as before the run.

## Turning it off

Set `LICHII_COOP_TRIAL=0` before starting the game: the Trial of Courage rows are gone, Start is refused, and your game
never follows a host's run.
