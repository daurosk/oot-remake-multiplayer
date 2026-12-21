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
- A player who left a run (**Leave run**, or a lost connection) and picks **Rejoin run** comes back with a fresh kit and
  their own picks, and picks only for the levels reached since (the newest 5 at most). Closing the game loses the kept
  picks: they then get the picks of the party's newest 5 levels.

## The end

- The result shows the wave, the time and the kills, and says when it is a new record. **Again** starts another run
  from the same story save.
- Then everyone goes back to the story file they left: the same save, the same place, the same items as before the run.

## Turning it off

Set `LICHII_COOP_TRIAL=0` before starting the game: the Trial of Courage rows are gone, Start is refused, and your game
never follows a host's run.
