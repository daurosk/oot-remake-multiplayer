// The Squadala window (design-longshot4-ui section 2.1): co-op's tabs as the module says them, in a window at the
// screen's top left. The mod is a renderer with no co-op logic: it connects to the module's endpoint
// (proto.ts endpoints), draws each `page`, and sends the player's presses back as `input` (hos_coop_menu_input).
//
// Selection (open point 2): the module owns `selected`; the engine owns the focus. Each row is one focus stop with a
// focusKey of its own; the row the focus reaches says `input select` to the module, and the page's selected row has
// autoFocus, so the page wins when the two disagree. HEADING and NOTE rows are text, never focused.
// CHOICE and TOGGLE rows (open point 1): the kit's Choice over three options, the value in the middle (proto.ts
// choiceStep): Left and Right are the module's Left and Right.
// Back: the engine closes a focused window on Esc and B. The mod then sends `input back`; when the module took it
// (a page to go back to, a field's typing to end), the window opens again on the page it now shows; when not, it
// stays closed and the tab is hidden, as Back with nowhere to go closed Hookshot's menu.
// Picture (row 0019): a tab's flat picture is a Canvas square over the help card; a live one draws nothing there: the
// window tells the module the game's picture right of it (`rect`), and the module turns the camera around Link there.
// Wants (rows 0037, 0072): `longshot` opens Longshot's Insert menu (settingsHost.open); `restart` asks once more in the
// window, then the module restarts through the kit (`how` kit) or Longshot's builder restarts the game (`how` longshot,
// modsHost.restartToApply).
import ipc from "longshot/ipc";
import settingsHost from "longshot/settings-host";
import modsHost from "longshot/mods-host";
import { every } from "longshot/time";
import { frame as gameFrame } from "longshot/game";
import gfx from "longshot/gfx";
import { info as logInfo } from "longshot/log";
import { action } from "longshot/input";
import { ButtonPrompt, Canvas, Icon, Pressable, Scroll, Text, Window, mount, screen, styles } from "longshot/ui";
import type { Mounted, UiNode } from "longshot/ui";
import { Choice, Column, Row as KitRow, Tabs, TextInput } from "longshot/ui/kit";
import {
  CAPS, CHOICE, DIM_OPACITY, Frames, HEADING, NOTE, TOGGLE, VERSION, choiceStep, endpoints, frame, liveRect, rgba,
  fieldHint, fieldText, previewStrips, shapePoints, tintLook,
} from "./proto.ts";
import { handle } from "./mods.ts";
import type { FromModule, InputEv, Page, Picture, Preview, Row, Strip } from "./proto.ts";

const MOD_VERSION = "0.1.0";
const RETRY_SECONDS = 2;
// Rounds of endpoints with no module answering before the window stops saying "Connecting" and says co-op is not in this
// game (fix-linux-no-mp-menu-fr-0141): the bridge loads the module at the game's first frame and its endpoint is up
// within seconds, so 10 rounds (about 20 s) counted from the first game frame with none is a game with no module (the
// builder or Longshot started on its own, or the module did not load). Rounds before the first game frame (a slow
// first start: ROM load, shader builds) never count: longshot/time is wall time and runs while loading.
const NO_MODULE_ROUNDS = 10;
const NO_MODULE_NOTE = "Co-op is not running in this game. Start it with the Squadala kit.";
const PICTURE_SIZE = 320;   // (virtual px: the flat picture's square over the help card)
const CELL = 3;             // (virtual px a cell of the report's small picture: 96 cells, 288 px)
const UNDER = 2 * CELL;     // (virtual px a strip of it reaches under the next ones: a real pixel or more down to 320 px wide)
const PREVIEW_ROOM = 480;   // (virtual px: a body shorter than this has no room for it)
const CHROME = 8;           // (virtual px the window's border adds round its body)
// fix-owner-rando-menu-cut-off-0152: a page taller than the screen ran off its bottom (the randomizer's settings: the
// rows below Shops never showed, nothing scrolled to them). A window is as tall as its body and the engine only
// clamps its top to the screen (crates/ui core.rs), so the body is held
// to the screen's height: the window's edge room, its title bar (crates/ui layout.rs TITLE_BAR) and its border taken
// off, and the page's rows scroll in what is left (PageView), the selected row kept in view.
const EDGE = 24;            // (the window's room to the screen's edges)
const WIDTH = 720;
const TITLE_BAR = 54;
const LONG_VALUE = 24;      // (characters: a choice's value longer than this is drawn in the small text, to be read whole)
const ROOM_LEAST = 320;     // (virtual px: a body never held smaller than this, whatever the screen says)

const s = styles({
  // fix-bugreport-page-look-0152: a Window draws no fill of its own (only its title bar), so the game showed through the
  // rows; and with no padding given the engine puts 24 px round the body (crates/ui layout.rs WINDOW_PAD), which pushed a
  // body as wide as the window past its right edge, where it was cut. The body's own padding is the one margin.
  window: { background: "$surface", padding: 0 },
  body: { flexDirection: "column", gap: 12, padding: 16, size: { width: WIDTH } },
  // (the tabs and the page shrink into the body's room; only the rows' Scroll gives way, never the help or prompts)
  fill: { flexDirection: "column", flexShrink: 1, minSize: { height: 0 } },
  // (4 px all round inside the Scroll, taken back outside it: it cut the right side off the chosen row's gold frame)
  rows: { flexDirection: "column", gap: 4, flexShrink: 1, minSize: { height: 0 }, padding: 4, margin: -4 },
  keep: { flexShrink: 0 },
  // (every row as high as the kit's controls, its text 8 px in from either side, headings and notes too)
  row: { flexDirection: "row", alignItems: "center", justifyContent: "spaceBetween", gap: 16,
    padding: { left: 8, right: 8 }, minSize: { height: "$row" } },
  name: { flexGrow: 1, flexShrink: 1, minSize: { width: 0 } },
  // (the controls stand in columns: a choice's and a text field's arrows and edges under each other, wide enough for the
  //  settings' longest values; an On/Off needs less, which leaves its name the room)
  control: { flexShrink: 0, size: { width: 412 } },
  toggle: { flexShrink: 0, size: { width: 200 } },
  longValue: { fontSize: "$text.small" },
  // (an action's value ends where a choice's right arrow starts; the arrow of a row that opens a page is under those)
  valueName: { flexShrink: 0, maxSize: { width: "55%" } },
  value: { color: "$muted", flexGrow: 1, flexShrink: 1, minSize: { width: 0 }, textAlign: "end" },
  end: { flexShrink: 0, size: { width: "$row" }, margin: { left: -16 }, alignItems: "center", justifyContent: "center" },
  endMark: { color: "$sand", fontSize: "$icon" },
  fixed: { opacity: 0.5 },
  heading: { color: "$accent", fontWeight: "bold" },
  inset: { padding: { left: 8, right: 8 } },
  part: { margin: { top: 12 } },   // (a heading below other rows: room above it)
  note: { color: "$muted" },
  noteRow: { color: "$ink" },   // (a page's own line, such as who hosts: read, not stepped over)
  // G6: a HEADING with a value (the chat's name row: the name in its colour, the time right, dim)
  headingRow: { flexDirection: "row", alignItems: "center", justifyContent: "spaceBetween", gap: 16 },
  time: { opacity: DIM_OPACITY },
  // G6: an `end` page's rows (the chat): they scroll in this room, kept at the newest while the player is there
  log: { maxSize: { height: 560 }, flexDirection: "column", gap: 4 },
  help: { flexDirection: "column", gap: 6, padding: 12, border: 2, borderColor: "$border", borderRadius: "$radius" },
  helpTitle: { fontWeight: "bold" },
  gold: { color: "#e8c050" },
  prompts: { flexDirection: "row", gap: 16, alignItems: "center" },
  picture: { size: { width: PICTURE_SIZE, height: PICTURE_SIZE }, alignSelf: "center" },
  question: { flexDirection: "column", gap: 12, padding: 12 },
});

// ---- the link ----

interface State {
  connected: boolean;
  mismatch: boolean;
  tabs: string[];
  tab: number;
  pages: Map<number, Page>;
  pictures: Map<number, Picture>;
  /** The report's small picture (design-ingame-bug-report-0153), its tab and its strips */
  preview: { tab: number; w: number; h: number; strips: Strip[] } | null;
  /** The module's restart question (`want restart`), while the window asks it */
  question: { text: string; how: "kit" | "longshot" } | null;
}
const state: State = {
  connected: false, mismatch: false, tabs: [], tab: 0, pages: new Map(), pictures: new Map(), preview: null, question: null,
};

let conn: ReturnType<typeof ipc.connect> | null = null;
let tried = 0;          // the endpoint tried now (endpoints()'s index)
let waiting = false;    // between two rounds of endpoints
let emptyRounds = 0;    // rounds since the last answer in which no endpoint answered (NO_MODULE_ROUNDS)
let gameRunning = false; // the game has had its first frame (the bridge loads the module there): rounds count from then
const firstFrame = gameFrame.on(() => { gameRunning = true; firstFrame.off(); });
let seq = 0;
const backs = new Map<number, number>();   // a Back's seq: its tab

function send(msg: object): void {
  const f = frame(msg);
  if (f && conn && !conn.send(f)) dropped();
}

function connectNext(): void {
  const list = endpoints(ipc.pid);
  if (tried >= list.length) {   // (none answered: again in a while; the module may not be up yet)
    tried = 0;
    waiting = true;
    if (gameRunning && ++emptyRounds === NO_MODULE_ROUNDS) {   // (once: the log line a player's log answers "was co-op in this game?" with)
      logInfo(`squadala: no co-op module answered at ${list.join(", ")} for ${NO_MODULE_ROUNDS * RETRY_SECONDS} s: ` +
        "this game has no co-op (started without the kit, or the module did not load)");
      render();
    }
    return;
  }
  const c = ipc.connect(list[tried]);
  conn = c;
  const frames = new Frames();
  c.closed.on(() => {
    if (conn !== c) return;
    if (state.connected) {
      dropped();
    } else {
      conn = null;
      tried++;
      connectNext();
    }
  });
  c.data.on((bytes) => {
    if (conn !== c) return;
    for (const m of frames.push(bytes)) receive(m as FromModule);
    if (frames.broken) {
      c.close();
      dropped();
    }
  });
  send({ t: "hello", v: VERSION, mod: MOD_VERSION, lang: "", pid: ipc.pid, caps: CAPS });
  rectSent = "";
  if (win?.isOpen) {   // (a reconnect: the window still open)
    send({ t: "show", tab: state.tab });
    sendRect();
  }
}

function dropped(): void {
  const c = conn;
  conn = null;
  if (c) {
    try { c.close(); } catch { /* (already released) */ }
  }
  state.connected = false;
  tried = 0;
  waiting = true;
  render();
}

every(RETRY_SECONDS, () => {
  if (waiting && conn === null) {
    waiting = false;
    connectNext();
  }
});

function receive(m: FromModule): void {
  switch (m.t) {
    case "hello_r":
      state.connected = true;
      emptyRounds = 0;
      state.mismatch = m.v !== VERSION;
      state.tabs = m.tabs;
      break;
    case "tabs":
      state.tabs = m.tabs;
      if (state.tab >= m.tabs.length) state.tab = 0;
      break;
    case "page":
      state.pages.set(m.tab, m);
      break;
    case "picture":
      state.pictures.set(m.tab, m);
      break;
    case "preview":
      state.preview = previewOf(m);
      break;
    case "input_r": {
      const tab = backs.get(m.seq);
      if (tab !== undefined) {
        backs.delete(m.seq);
        if (m.taken) openWindow(tab, true);   // (somewhere to go back to: the window stays)
        else {
          closeKey = "open";
          send({ t: "hide", tab });
        }
      }
      break;
    }
    case "want":
      if (m.what === "open" && m.tab !== undefined) openWindow(m.tab, true);
      else if (m.what === "close") closeWindow();
      else if (m.what === "longshot") openLongshot();
      else if (m.what === "restart") {
        state.question = { text: m.text || "Restart the game now?", how: m.how === "kit" ? "kit" : "longshot" };
        openWindow(state.tab, true);
      }
      break;
    case "mods_set":
    case "mods_move":
      // (the Mods page's edits through mods-host, src/mods.ts; the answer whenever it settles, never dropped)
      void handle(modsHost, m as unknown as Record<string, unknown>).then((r) => send(r));
      return;
    default:
      break;
  }
  render();
}

function previewOf(p: Preview): State["preview"] {
  const strips = previewStrips(p);   // (once a picture, not once a render)
  return strips.length > 0 ? { tab: p.tab, w: p.w, h: p.h, strips } : null;
}

function press(ev: InputEv, arg = 0, arg2 = 0): number {
  const n = ++seq;
  send({ t: "input", seq: n, tab: state.tab, ev, arg, arg2 });
  return n;
}

// ---- the wants ----

/** Longshot's own Insert menu (row 0037: the pause tab's Longshot Settings), as its key opens it */
function openLongshot(): void {
  try {
    settingsHost.open();
  } catch (e) {
    logInfo(`squadala: Longshot's menu did not open: ${e}`);
  }
}

/** The restart question answered (row 0072): yes restarts through the kit (the module) or Longshot's builder */
function answer(yes: boolean): void {
  const q = state.question;
  state.question = null;
  if (!q) return;
  send({ t: "restart", answer: yes ? "yes" : "no" });
  if (yes && q.how === "longshot") {
    modsHost.restartToApply().catch((e: unknown) => logInfo(`squadala: the restart was not taken: ${e}`));
  }
  render();
}

// ---- the live picture's place (row 0019) ----

let bodyWidth = 0;    // (the window's body, virtual px, as laid out)
let roomSeen = 0;     // (the body's room the window was last drawn with: bodyRoom())

/** The body's room on this screen, virtual px: the screen's height (1080, more on a picture narrower than 16:9) less
 *  the window's edge room above and below, its title bar and its border */
export function bodyRoom(sc: { width: number; height: number; scale: number } | null): number {
  const h = sc && sc.height > 0 && sc.scale > 0 ? sc.height / sc.scale : 1080;
  return Math.max(ROOM_LEAST, Math.floor(h - 2 * EDGE - TITLE_BAR - CHROME));
}
let rectSent = "";    // (the last `rect`, to send only a change)

function sendRect(): void {
  const open = !!win?.isOpen && state.connected;
  const r = open ? liveRect(EDGE + bodyWidth, screen()) : null;
  const msg = r ? { t: "rect", tab: state.tab, ...r, open: true }
    : { t: "rect", tab: state.tab, x0: 0, y0: 0, x1: 0, y1: 0, aspect: 0, open: false };
  const key = JSON.stringify(msg);
  if (key === rectSent) return;
  rectSent = key;
  send(msg);
}

every(1, () => {   // (no event says the game's window changed size: read it again)
  if (!win?.isOpen) return;
  sendRect();
  if (bodyRoom(screen()) !== roomSeen) render();   // (a window made smaller: the page's rows scroll in less)
});

// ---- the window ----

let win: Mounted | null = null;
let version = 0;
let closing = false;   // (the mod closes it itself: no Back)
let closeKey: "open" | "report" = "open";   // (the key that closes the window: the one that opened it)
let shooting = false;  // (a picture is on its way: the report key does nothing until it is there)

function openWindow(tab: number, focus: boolean): void {
  if (tab < 0 || (state.tabs.length > 0 && tab >= state.tabs.length)) return;
  const changed = tab !== state.tab || !win?.isOpen;
  state.tab = tab;
  if (!win) win = mount(<Squadala v={++version} />, { open: true, focus });
  else if (!win.isOpen) win.open();
  if (changed) send({ t: "show", tab });
  render();
  sendRect();
}

/** Closed by its key or by the module. The module hears `hide` both times: its page shows until then, so a page it had
 *  closed itself still counted as open, and the report key only closed it again. With no window open, nothing: F1 in play
 *  asks for the close too, and a `hide` then would clear the note and the typing of the - menu's page it opened */
function closeWindow(): void {
  closeKey = "open";
  if (!win) return;
  closing = true;
  win.unmount();
  win = null;
  closing = false;
  send({ t: "hide", tab: state.tab });
  sendRect();
}

/** The engine closed it (Esc, B, its close box, the Open Squadala key): the module's Back */
function onClosed(): void {
  if (closing) return;
  win?.unmount();
  win = null;
  sendRect();
  if (state.question) {   // (B or Esc on the question: not now, and the page stays)
    answer(false);
    openWindow(state.tab, true);
    return;
  }
  if (!state.connected) {
    closeKey = "open";
    return;
  }
  const n = press("back");
  backs.set(n, state.tab);
}

action("open").pressed.on(() => {
  if (win?.isOpen) closeWindow();
  else openWindow(state.tab, true);
});

// design-ingame-bug-report-0153: the picture is of the next frame, without the mods' windows, so it is taken before the
// module opens the page (`want open`). Pressed again while the window has the focus, the window's own closeOn closes it (the
// module's Back: the page keeps what was typed); while it has not, the module closes it. With no module there is nobody to
// report to: no picture.
action("report").pressed.on(() => {
  if (!state.connected || state.mismatch || shooting) return;
  shooting = true;
  const say = (picture: string | null) => {
    shooting = false;
    if (!state.connected) return;
    closeKey = "report";
    send({ t: "report", picture });
  };
  try {
    gfx.screenshot({ name: "report" }).then(say, (e: unknown) => {
      logInfo(`squadala: no picture for the report: ${e}`);
      say(null);
    });
  } catch (e) {
    logInfo(`squadala: no picture for the report: ${e}`);
    say(null);
  }
});

function render(): void {
  if (win) win.update(<Squadala v={++version} />);   // (a new prop: the same props would not render again)
}

function Squadala(_: { v: number }): UiNode {
  return (
    // (no title: the engine writes the mod's own name, "Squadala", and "Squadala: " before a title. At the top, not
    // docked in the middle: there the game's hearts stood half over the title bar, and each page moved the window)
    <Window x={EDGE} y={EDGE} width={WIDTH} style={s.window} closeOn={closeKey} onClose={onClosed}>
      <Column style={[s.body, { maxSize: { height: (roomSeen = bodyRoom(screen())) } }]} onLayout={(size) => {
        if (size.width !== bodyWidth) {
          bodyWidth = size.width;
          sendRect();
        }
      }}>
        {!state.connected
          ? <Text style={s.note}>{emptyRounds >= NO_MODULE_ROUNDS ? NO_MODULE_NOTE : "Connecting to co-op..."}</Text>
          : state.mismatch ? <Text style={s.note}>Squadala needs its matching game build.</Text>
          : state.question ? <QuestionView text={state.question.text} />
          : <Tabs style={s.fill} titles={state.tabs} selected={state.tab} onChange={(i) => openWindow(i, false)}>
              {state.tabs.map((_, i) => (i === state.tab
                ? <PageView key={i} page={state.pages.get(i)} picture={state.pictures.get(i)}
                    preview={state.preview} /> : <Column key={i} />))}
            </Tabs>}
      </Column>
    </Window>
  );
}

/** The module's restart question (row 0072): Restart now (focused: the player asked twice already) or Not now */
function QuestionView({ text }: { text: string }): UiNode {
  return (
    <Column style={s.question}>
      <Text style={s.helpTitle}>{text}</Text>
      <Pressable style={s.row} focusKey="restart:yes" autoFocus label="Restart now" onPress={() => answer(true)}>
        <Text style={s.name}>Restart now</Text>
      </Pressable>
      <Pressable style={s.row} focusKey="restart:no" label="Not now" onPress={() => answer(false)}>
        <Text style={s.name}>Not now</Text>
      </Pressable>
    </Column>
  );
}

/** A tab's flat picture (row 0019): its shapes in a square, drawn in order; a live one shows the game beside the
 *  window instead, so nothing is drawn here */
function PictureView({ picture }: { picture: Picture | undefined }): UiNode {
  if (!picture || picture.live || picture.shapes.length === 0) return null;
  return (
    <Canvas style={[s.picture, s.keep]} onDraw={(d) => {
      for (const shape of picture.shapes) {
        const points = shapePoints(shape, PICTURE_SIZE);
        if (!points) continue;
        const color = rgba(shape[0]);
        if (shape[1]) d.path({ points, closed: true, stroke: color, lineWidth: 2 });
        else d.path({ points, closed: true, fill: color });
      }
    }} />
  );
}

/** The report's small picture over the help card: the frame that will be sent, so the player sees what is on it */
function PreviewView({ tab, preview: p }: { tab: number; preview: State["preview"] }): UiNode {
  if (!p || p.tab !== tab || bodyRoom(screen()) < PREVIEW_ROOM) return null;
  return (
    <Canvas style={[s.keep, { size: { width: p.w * CELL, height: p.h * CELL }, alignSelf: "center" }]} onDraw={(d) => {
      // (a strip is a white image in its colour, not a rect: the game fades a rect's smoothed edge to black, a dark line
      // at every seam whatever lies under it; an image's edge keeps its colour. Each reaches under the next ones, drawn
      // after it, so no seam shows the window. The canvas cuts what passes its box)
      for (const c of p.strips)
        d.image("images/white.png", { x: c.x * CELL, y: c.y * CELL, w: c.n * CELL + UNDER, h: CELL + UNDER, fit: "fill", tint: c.color });
    }} />
  );
}

function PageView({ page, picture, preview }:
  { page: Page | undefined; picture: Picture | undefined; preview: State["preview"] }): UiNode {
  if (!page) return <Text style={s.note}>...</Text>;
  return (
    <Column style={[s.fill, { gap: 4 }]}>
      {page.end ? (   // (G6: the chat opens at its newest rows and follows them; the window owns the scroll, 3.3)
        <Scroll style={[s.log, s.rows]} follow="end" selected={page.selected >= 0 ? page.selected : undefined}
          page={`end:${page.tab}`}>
          {page.rows.map((r, i) => <RowView key={`${page.tab}:${i}`} row={r} index={i} page={page} />)}
        </Scroll>
      ) : (   // (fix-owner-rando-menu-cut-off-0152: every page's rows scroll in the room the window has, the selected one in view)
        <Scroll style={s.rows} selected={page.selected >= 0 ? page.selected : undefined} page={`rows:${page.tab}`}>
          {page.rows.map((r, i) => <RowView key={`${page.tab}:${i}`} row={r} index={i} page={page} />)}
        </Scroll>
      )}
      <PictureView picture={picture} />
      <PreviewView tab={page.tab} preview={preview} />
      {(page.help_title || page.help || page.hint || page.gold) ? (
        <Column style={[s.help, s.keep]}>
          {page.help_title ? <Text style={s.helpTitle}>{page.help_title}</Text> : null}
          {page.help ? <Text>{page.help}</Text> : null}
          {page.hint ? <Text style={s.note}>{page.hint}</Text> : null}
          {page.gold ? <Text style={s.gold}>{page.gold}</Text> : null}
        </Column>
      ) : null}
      <KitRow style={[s.prompts, s.keep]}>
        {page.change ? <KitRow style={{ gap: 6 }}><ButtonPrompt action="leftright" /><Text>{page.change}</Text></KitRow> : null}
        {page.confirm ? <KitRow style={{ gap: 6 }}><ButtonPrompt action="confirm" /><Text>{page.confirm}</Text></KitRow> : null}
        {page.back ? <KitRow style={{ gap: 6 }}><ButtonPrompt action="back" /><Text>{page.back}</Text></KitRow> : null}
      </KitRow>
    </Column>
  );
}

function RowView({ row, index, page }: { row: Row; index: number; page: Page }): UiNode {
  const tint = tintLook(row, page);   // (G6: a player's colour, gold, or dim; null: the window's own)
  if (row.kind === HEADING) {
    // (design-menu-ux 3.4.2: a HEADING may carry a value, drawn right and dim: the chat's time)
    const part = index > 0 && !page.end ? s.part : null;
    if (!row.value) return <Text style={[s.heading, s.inset, part, tint]}>{row.name}</Text>;
    return (
      <KitRow style={[s.headingRow, s.inset, part]}>
        <Text style={[s.heading, tint]}>{row.name}</Text><Text style={s.time}>{row.value}</Text>
      </KitRow>
    );
  }
  if (row.kind === NOTE) {
    // (on an `end` page a NOTE is a message's text: the window's own text colour, as the native list draws it white;
    // elsewhere a page's note, in the theme's text colour)
    const base = page.end ? null : s.noteRow;
    return <Text style={[s.inset, base, tint]}>{row.name}</Text>;
  }
  const key = `row:${page.tab}:${index}`;
  const selected = page.selected === index;
  const focus = () => {
    if (page.selected !== index) press("select", index);
  };
  const look = row.fixed ? [s.row, s.fixed] : s.row;
  if (page.typing && selected) {   // (the module's field: a real text field, IME and paste the engine's)
    return (
      <KitRow style={look}>
        <Text style={s.name}>{row.name}</Text>
        <TextInput style={s.control} value={fieldText(page, row)} placeholder={fieldHint(row)} label={row.name} focusKey={key} autoFocus
          onChange={(v) => send({ t: "text", seq: ++seq, tab: page.tab, row: index, value: v })}
          onSubmit={() => press("confirm")} />
      </KitRow>
    );
  }
  if (row.kind === CHOICE || row.kind === TOGGLE) {
    const value = row.kind === TOGGLE ? (row.on ? "On" : "Off") : row.value;
    return (
      <KitRow style={look}>
        <Text style={s.name}>{row.name}</Text>
        <Choice style={[row.kind === TOGGLE ? s.toggle : s.control, value.length > LONG_VALUE ? s.longValue : null]}
          options={[`‹ ${value}`, value, `${value} ›`]} value={1} label={row.name} focusKey={key}
          autoFocus={selected} onFocus={focus}
          onChange={(i) => {
            const step = choiceStep(i);
            if (step) press(step);
            else press("confirm");
          }} />
      </KitRow>
    );
  }
  // ACTION (and any kind a newer module adds): Confirm does it; a value with `right` shows a chevron (row 0031)
  return (
    <Pressable style={look} focusKey={key} autoFocus={selected} label={row.name} onFocus={focus}
      onPress={() => {
        if (page.selected !== index) press("select", index);
        press("confirm");
      }}>
      <Text style={[row.value ? s.valueName : s.name, tint]}>{row.name}</Text>
      {row.value ? <Text style={s.value}>{row.value}</Text> : null}
      {row.value || row.right
        ? <Column style={s.end}>{row.right ? <Icon name="chevron-right" style={s.endMark} /> : null}</Column> : null}
    </Pressable>
  );
}

// An edit made anywhere (v4's own Mods tab too): the module reads profile.json again.
modsHost.profileChanged.on(() => send({ t: "mods_changed" }));

connectNext();
