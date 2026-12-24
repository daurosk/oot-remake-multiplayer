# A player's report, format 1 (golden files)

The fixed formats between the module, the kit and the report bot (docs/problem-reports.md, "A report from the game").
Written with the kit; the module's and the bot's tests read the same files. Made-up names and log lines only.

- `request-v1/report.json` + `picture.png`: what the module writes, as `<bug-reports>/coop-player/<id>/` (`<id>` is the
  report's `id`). Compare the JSON by its values, not its spacing. `picture.png`: 8-bit RGB, chunks IHDR, IDAT, IEND only,
  stored deflate, at most 640x360 and 800 KB. Any row filter (0 to 4) is right: a filtered row makes a smaller zip.
- `request-v1/game-log.txt`: the running game's log, with the module's marker line `coop: player report <id> sent to the kit`.
- `upload-v1.txt`: the `problem-report.txt` the kit makes of it (user `testuser`, PC `testpc-01`). The kit writes CRLF line ends;
  here they are LF. Fields that share a line are six spaces apart.
- `request-window-v1.json` + `upload-window-v1.txt`: a report from the kit's own form ("Report a problem" in Squadala.exe, the Linux menu
  entry). `"from":"window"`: no game made it, so there is no marker line (the end of the newest game log is taken; here
  `request-v1/game-log.txt`) and what only a game knows is `?`.

Forms the golden file does not show:

- `Picture: yes` | `no` | `no (too large)` (the zip would pass 512 KB, so the kit left the picture out) | `no (not taken)`
  (the file broke a rule above).
- `Said: (nothing typed)`. More than one `Said: ` line when the words are longer than 194 characters.
- `Log: not found` in place of the `Log: the last N lines ...` line and its lines.
- `Session: solo, 1 players, slot 1, seed no`. `Kit at send: ` and `Module: ` are `?` when unknown.
- `About: <32 hex>`: the report of another player this one belongs to (phase 2), else `-`.
- `result.txt`, written by the kit in the request's folder, one line: `sent <number>` (`sent` alone when the bot named none) |
  `kept offline` | `kept dev` | `limit` | `held <why>`. A `kept` line is replaced when the report goes out later.
