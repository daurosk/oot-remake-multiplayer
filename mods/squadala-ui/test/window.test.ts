// The Squadala window's tests, run with `Longshot.exe mod test` in game/mods/squadala of a v4 tree (tools/
// squadala_ui_mod.py puts it there). game.ipc puts a fake module at the window's endpoint that speaks the module's side
// of "squadala-ui" v1 (hookshot/src/coop_ui_ipc_codec.h): hello_r, a page, input_r, want.
import type { FakeGame, Tests } from "longshot/testing";
import { DIM_OPACITY, Frames, GOLD, base64, fieldHint, fieldText, frame, previewStrips, tintLook } from "../src/proto.ts";
import { SET_MAX, handle } from "../src/mods.ts";
import type { Host, HostRow } from "../src/mods.ts";

type Msg = Record<string, unknown> & { t: string };

const PAGE = {
  t: "page", tab: 0, rev: 1, selected: 0, typing: 0,
  rows: [
    { name: "Host a game", value: "", kind: 0, on: 0, left: 0, right: 1, fixed: 0 },
    { name: "Players", value: "4", kind: 1, on: 0, left: 1, right: 1, fixed: 0 },
    { name: "Co-op", value: "", kind: 3, on: 0, left: 0, right: 0, fixed: 0 },
    { name: "Your name", value: "dauro", kind: 0, on: 0, left: 0, right: 0, fixed: 0 },
  ],
  help_title: "Host a game", help: "Others join with your code.", hint: "", gold: "", change: "Change",
  confirm: "OK", back: "Back",
};

/** The fake module: every message the mod sent, and send() to answer */
interface Fake {
  got: Msg[];
  send(m: object): void;
  backTaken: number;
}

/** The mod connected to a fake module on Windows' pipe (the first endpoint it tries); hello answered */
async function connected(game: FakeGame): Promise<Fake> {
  game.ipc.platform = "windows";
  await game.frames(1);
  const pipe = game.ipc.attempts.map((a) => a.endpoint).find((e) => e.startsWith("pipe:"));
  if (!pipe) throw new Error("the mod asked for no pipe");
  const fake: Fake = { got: [], send: () => {}, backTaken: 1 };
  game.ipc.listen(pipe, (conn) => {
    const f = new Frames();
    fake.send = (m) => conn.send(frame(m)!);
    conn.on("data", (bytes: Uint8Array) => {
      for (const m of f.push(bytes) as Msg[]) {
        fake.got.push(m);
        if (m.t === "hello") fake.send({ t: "hello_r", v: 1, module: "test", tabs: ["Multiplayer", "Mods"], title: "Squadala" });
        if (m.t === "show" && m.tab === 0) fake.send(PAGE);
        if (m.t === "input") fake.send({ t: "input_r", seq: m.seq, taken: m.ev === "back" ? fake.backTaken : 1 });
      }
    });
  });
  await game.frames(10, { dt: 1 });   // (the round of endpoints ends, then the retry, every 2 s, reaches it)
  if (!fake.got.some((m) => m.t === "hello"))
    throw new Error(`no hello: ${JSON.stringify(game.ipc.attempts)} ${game.ipc.connections(pipe).length}`);
  return fake;
}

/** The module wants the window open on tab 0, and the page is drawn */
async function opened(game: FakeGame, fake: Fake): Promise<void> {
  fake.send({ t: "want", what: "open", tab: 0 });
  await game.frames(4);
}

/** The canvas's drawing at `scale` real px a virtual px from (ox, oy), as the game's painter does it (Longshot's gpu/vk
 *  vk_ui.cpp, vk_paint.cpp; mod test's own renderer blends otherwise): a pixel's fringe round each shape, in which a
 *  mesh (a rect) fades to transparent black and an image keeps its colour; sRGB values, blended with straight alpha.
 *  The darkest and lightest grey inside a w x h virtual px picture, a pixel and a half from its edge */
function painted(cmds: Drawn[], w: number, h: number, scale: number, ox: number, oy: number, ground: number): [number, number] {
  const W = Math.ceil(w * scale + ox) + 1, H = Math.ceil(h * scale + oy) + 1;
  const px = new Float64Array(W * H).fill(ground);
  const srgb = (v: number) => 255 * (v <= 0.0031308 ? v * 12.92 : 1.055 * v ** (1 / 2.4) - 0.055);
  for (const c of cmds) {
    const mesh = c.op === "rect", grey = srgb((mesh ? c.fill! : c.tint!)[0]);
    const x0 = c.x * scale + ox, y0 = c.y * scale + oy, x1 = x0 + c.w * scale, y1 = y0 + c.h * scale;
    for (let y = Math.max(0, Math.floor(y0 - 1)); y < Math.min(H, y1 + 1); y++)
      for (let x = Math.max(0, Math.floor(x0 - 1)); x < Math.min(W, x1 + 1); x++) {
        const a = Math.min(1, 0.5 + Math.min(x + 0.5 - x0, x1 - x - 0.5, y + 0.5 - y0, y1 - y - 0.5));
        if (a > 0) px[y * W + x] = (mesh ? grey * a : grey) * a + px[y * W + x] * (1 - a);
      }
  }
  let lo = 255, hi = 0;
  for (let y = Math.ceil(oy + 1.5); y + 1 <= oy + h * scale - 1.5; y++)
    for (let x = Math.ceil(ox + 1.5); x + 1 <= ox + w * scale - 1.5; x++)
      lo = Math.min(lo, px[y * W + x]), hi = Math.max(hi, px[y * W + x]);
  return [lo, hi];
}
interface Drawn { op: string; x: number; y: number; w: number; h: number; src?: string; fill?: number[]; tint?: number[] }

/** The mod's window (it gives no title: the engine names it by the mod) */
const squadala = (game: FakeGame) => game.ui.windows()[0];

const inputs = (fake: Fake, ev?: string) => fake.got.filter((m) => m.t === "input" && (!ev || m.ev === ev));

export default {
  // design-menu-ux G6: a row's tint as the window draws it (coop_menu_tint.h numbers; the page's tint_rgb)
  "G6 tint: a player's colour from tint_rgb, gold, dim; 0, unknown or a bad colour is the window's own": async (_game, assert) => {
    const rgb = Array.from({ length: 16 }, (_, i) => (i === 2 ? "#40c0ff" : "#000000"));
    const page = { ...PAGE, tint_rgb: rgb };
    const r = PAGE.rows[0];
    assert.deepEqual(tintLook({ ...r, tint: 3 }, page), { color: "#40c0ff" });
    assert.deepEqual(tintLook({ ...r, tint: 18 }, page), { color: GOLD });
    assert.deepEqual(tintLook({ ...r, tint: 17 }, page), { opacity: DIM_OPACITY });
    assert.equal(tintLook(r, page), null);                              // (no tint: an older module)
    assert.equal(tintLook({ ...r, tint: 0 }, page), null);
    assert.equal(tintLook({ ...r, tint: 3 }, PAGE), null);              // (no tint_rgb: no colour)
    assert.equal(tintLook({ ...r, tint: 99 }, page), null);
    assert.equal(tintLook({ ...r, tint: 3 }, { ...page, tint_rgb: ["red"] }), null);
  },

  "G6 end: the chat page's rows scroll, following the end; a name row shows its time": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    const rgb = Array.from({ length: 16 }, () => "#ff8040");
    fake.send({
      ...PAGE, rev: 2, end: 1, tint_rgb: rgb, selected: 3,
      rows: [
        { name: "Saria", value: "12:03", kind: 3, on: 0, left: 0, right: 0, fixed: 0, tint: 2 },
        { name: "hi there", value: "", kind: 4, on: 0, left: 0, right: 0, fixed: 0 },
        { name: "New", value: "", kind: 4, on: 0, left: 0, right: 0, fixed: 0, tint: 18 },
        { name: "Say something", value: "", kind: 0, on: 0, left: 0, right: 0, fixed: 0 },
        { name: "Quick message", value: "Hi!", kind: 1, on: 0, left: 0, right: 1, fixed: 0 },
      ],
    });
    await game.frames(4);
    const scroll = game.ui.query({ kind: "Scroll" });
    assert.ok(scroll, "the rows are in a Scroll that follows the end");
    assert.ok(game.ui.query("12:03", { within: scroll! }), "the name row's time");
    assert.ok(game.ui.query("Saria", { within: scroll! }));
    assert.ok(game.ui.query("hi there", { within: scroll! }));
    fake.send({ ...PAGE, rev: 3 });   // (a page without end: its rows scroll too, but do not follow the end)
    await game.frames(4);
    const rows = game.ui.findAll({ kind: "Scroll" });
    assert.equal(rows.length, 1, "no end: one Scroll for the rows");
    assert.ok(game.ui.query("Host a game", { within: rows[0] }), "the rows are in it");
  },

  // fix-owner-rando-menu-cut-off-0152: the randomizer's settings ran off the screen's bottom (Shops and below)
  "a page taller than the screen scrolls: the window stays on the screen, the selected row in view, help and prompts shown": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    const rows: Record<string, unknown>[] = [];
    for (let i = 0; i < 36; i++) {
      rows.push(i % 6 === 0
        ? { name: `Part ${i}`, value: "", kind: 3, on: 0, left: 0, right: 0, fixed: 0 }
        : i % 6 === 3
          ? { name: `Number of things ${i}: 6 (set by Part ${i - 3})`, value: "", kind: 4, on: 0, left: 0, right: 0, fixed: 0 }
          : { name: `Setting number ${i} with a long name`, value: "Off", kind: 1, on: 0, left: 1, right: 1, fixed: 0 });
    }
    const last = rows.length - 1;
    const long = { ...PAGE, rev: 2, rows, selected: 1, help_title: "Setting", help: "A help text. ".repeat(20) };
    fake.send(long);
    await game.frames(6);
    const screenH = 1080;
    const body = game.ui.find({ kind: "Scroll" });
    const box = game.ui.layout(body);
    assert.ok(box.y + box.height <= screenH, `the rows' box ends on the screen: ${JSON.stringify(box)}`);
    for (const t of ["Back", /^A help text\./]) {   // (the prompts' last word and the help)
      const n = game.ui.query(t);
      assert.ok(n, `${t} drawn: ${game.ui.text().slice(-300)}`);
      const b = game.ui.layout(n!);
      assert.ok(b.y >= 0 && b.y + b.height <= screenH, `${t} on the screen: ${JSON.stringify(b)}`);
    }
    fake.send({ ...long, rev: 3, selected: last });   // (the module moved the cursor to the last row)
    await game.frames(30);
    // (layout() is the row's place in the rows, unscrolled: less the Scroll's offset, where it shows)
    const lb = game.ui.layout(game.ui.find(`Setting number ${last} with a long name`));
    const sb = game.ui.layout(body);
    const off = game.ui.scroll(body).offset;
    const y = lb.y - off;
    assert.ok(off > 0 && y >= sb.y - 1 && y + lb.height <= sb.y + sb.height + 1 && y + lb.height <= screenH,
      `the last row in view: row ${JSON.stringify(lb)} offset ${off} rows ${JSON.stringify(sb)}`);
    fake.send({ ...PAGE, rev: 4 });   // (a short page: the window as small as its rows, nothing scrolled)
    await game.frames(6);
    const sb2 = game.ui.layout(game.ui.find({ kind: "Scroll" }));
    const hb = game.ui.layout(game.ui.find("Your name"));
    assert.ok(hb.y + hb.height <= sb2.y + sb2.height + 1, `a short page's rows all shown: ${JSON.stringify(hb)} ${JSON.stringify(sb2)}`);
    // (review: a flat picture on a long page keeps its square; only the rows' Scroll gives way)
    fake.send({ t: "picture", tab: 0, rev: 1, live: 0, shapes: [[0xff0000ff, 0, 0, 0, 1, 0, 1, 1]] });
    fake.send({ ...long, rev: 5 });
    await game.frames(6);
    const pic = game.ui.layout(game.ui.find({ kind: "Canvas" }));
    assert.ok(Math.abs(pic.height - 320) < 1 && pic.y + pic.height <= screenH, `the picture whole on a long page: ${JSON.stringify(pic)}`);
  },

  // party-hud-readable: the hearts showed through the rows, the rows ran past the window's right edge, and
  // "Auto-rejoin" wrapped into two lines
  "the window has a ground of its own, its rows end inside it, and a short name beside a choice stays on one line": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    fake.send({ ...PAGE, rev: 2, rows: [
      { name: "Host: Saria", value: "", kind: 4, on: 0, left: 0, right: 0, fixed: 0 },
      { name: "Resync from host", value: "Resync", kind: 0, on: 0, left: 0, right: 0, fixed: 0 },
      { name: "Auto-rejoin", value: "Off", kind: 2, on: 0, left: 1, right: 1, fixed: 0 },
    ] });
    await game.frames(6);
    const window = game.ui.find({ kind: "Window" });
    const w = game.ui.layout(window);
    const ends = (what: string, b: { x: number; width: number }) =>
      assert.ok(b.x >= w.x && b.x + b.width <= w.x + w.width, `${what} inside the window: ${JSON.stringify(b)} ${JSON.stringify(w)}`);
    ends("the value", game.ui.layout(game.ui.find("Resync")));
    ends("the rows", game.ui.layout(game.ui.find({ kind: "Scroll" })));
    const one = game.ui.layout(game.ui.find("Resync from host")).height;
    assert.equal(game.ui.layout(game.ui.find("Auto-rejoin")).height, one, "Auto-rejoin on one line");
    const ground = game.ui.look(window).background;
    assert.ok(ground[3] > 0.9, `the window's ground, nearly solid: ${JSON.stringify(ground)}`);
  },

  // hud-fit: the chosen row's frame had no right side
  "the window keeps its top on a long page and stays on the screen, and a row's frame has room on every side": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    const place = () => game.ui.layout(game.ui.find({ kind: "Window" }));
    const short = place();
    assert.ok(short.x === 24 && Math.abs(short.y - 24) < 1, `at the top: ${JSON.stringify(short)}`);
    const rows = Array.from({ length: 36 }, (_, i) => ({ name: `Setting ${i}`, value: "Off", kind: 1, on: 0, left: 1, right: 1, fixed: 0 }));
    fake.send({ ...PAGE, rev: 2, rows, help: "A help text. ".repeat(20) });
    await game.frames(6);
    const long = place();
    assert.ok(long.y === short.y && long.y + long.height <= 1080, `a long page: the same top, on the screen: ${JSON.stringify(long)}`);
    fake.send({ ...PAGE, rev: 3 });
    await game.frames(6);
    const box = game.ui.layout(game.ui.find({ kind: "Scroll" }));
    const row = game.ui.layout(game.ui.find({ kind: "Pressable", label: "Host a game" }));
    assert.ok(row.x - box.x >= 4 && box.x + box.width - row.x - row.width >= 4 && row.y - box.y >= 4,
      `room for the frame: row ${JSON.stringify(row)} in ${JSON.stringify(box)}`);
    // (the player's own place for it is kept when a page is drawn again)
    game.ui.move(squadala(game)!, 100, 20);
    await game.frames(2);
    fake.send({ ...PAGE, rev: 4, selected: 1 });
    await game.frames(4);
    assert.ok(Math.abs(squadala(game)!.x - 124) < 1, `dragged: it stays there: ${JSON.stringify(squadala(game))}`);
  },

  "the title is said once, and the rows stand in columns: texts, controls and values under each other, none cut": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    assert.equal(squadala(game)!.title ?? "", "", "no title of its own after the mod's name");
    const row = (name: string, value: string, kind: number, right = 0) =>
      ({ name, value, kind, on: 0, left: 0, right, fixed: 0 });
    fake.send({ ...PAGE, rev: 2, selected: 1, rows: [
      row("Host: Saria", "", 4), row("Resync from host", "Resync", 0), row("Unstuck", "Go", 0), row("Game rules", "", 0, 1),
      row("Players", "2 of 4", 0, 1), row("Rules", "", 3),
      row("Goal", "Dungeons", 1, 1), row("Return with Navi", "Dungeons and overworld", 1, 1),
      row("Bunny Hood effect", "Faster running and longer jumps", 1, 1),
      row("Starting item", "Echo Gem (Stone of Agony)", 1, 1),
      row("Night Gold Skulltulas expect Sun's Song", "", 2, 1), row("PvP", "", 2, 1),
    ] });
    await game.frames(6);
    const at = (t: string) => game.ui.layout(game.ui.find(t));
    const end = (b: { x: number; width: number }) => Math.round(b.x + b.width);
    const left = Math.round(at("Host: Saria").x);
    assert.ok(Math.abs(at("Rules").x - left) < 1, "a heading starts where a note does");
    assert.equal(end(at("Go")), end(at("Resync")), "values end together");
    assert.equal(end(at("2 of 4")), end(at("Resync")), "with or without an arrow after them");
    const choice = (label: string) => game.ui.layout(game.ui.find({ kind: "Choice", label }));
    const goal = choice("Goal");
    for (const label of ["Return with Navi", "Bunny Hood effect"]) {
      assert.equal(Math.round(choice(label).x), Math.round(goal.x), `${label}: its arrows under the others`);
      assert.equal(end(choice(label)), end(goal));
    }
    assert.equal(Math.round(choice("PvP").x), Math.round(choice("Night Gold Skulltulas expect Sun's Song").x));
    const long = game.ui.look(game.ui.find("Faster running and longer jumps")).fontSize;
    assert.ok(long < game.ui.look(game.ui.find("Dungeons and overworld")).fontSize, "a long value in the small text");
    assert.equal(game.ui.look(game.ui.find("Echo Gem (Stone of Agony)")).fontSize, long, "25 characters: small too");
  },

  // fix-bugreport-page-look-0152: the game showed through the rows, the right side was cut, "Squadala: Squadala"
  "the window has a back, one title, and the same margin left and right": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    const w = game.ui.windows()[0];
    const win = game.ui.find({ kind: "Window" });
    const back = game.ui.look(win).background as number[];
    assert.deepEqual(back, game.ui.color("$surface"), "the theme's own surface");
    assert.ok(back[3] > 0.95, `no game through it: ${back}`);
    assert.ok(!w.title, `no title of ours: the engine writes the mod's name, and "name: title" with one: ${w.title}`);
    assert.equal(w.y, 24, "at the top, over the game's hearts");
    const h0 = w.height;
    const rows = game.ui.layout(game.ui.find({ kind: "Scroll" }));
    const left = rows.x - w.x, right = w.x + w.width - (rows.x + rows.width);
    assert.ok(right >= 12 && Math.abs(left - right) < 1, `margins ${left} and ${right}`);   // (16, less the frame's 4 px inside the Scroll)
    fake.send({ ...PAGE, rev: 2, rows: PAGE.rows.slice(0, 1) });   // (a shorter page: the window does not move)
    await game.frames(4);
    const w2 = game.ui.windows()[0];
    assert.ok(w2.height < h0 && w2.y === 24, `${w2.height} of ${h0}, at ${w2.y}`);
  },

  // design-ingame-bug-report-0153
  "the report key takes a picture, tells the module, and closes the window it opened": async (game, assert) => {
    const fake = await connected(game);
    game.input.tapKey("F7");
    await game.frames(6);
    const said = fake.got.filter((m) => m.t === "report");
    assert.equal(said.length, 1, "one report frame");
    assert.ok(said[0].picture === null || /report\.png$/.test(String(said[0].picture)), `its picture: ${said[0].picture}`);
    await opened(game, fake);   // (the module opens the window on the page)
    assert.ok(game.ui.text().includes("Host a game"), "the page shows");
    fake.backTaken = 0;         // (the module: opened by its key, Back closes)
    game.input.tapKey("F7");
    await game.frames(6);
    assert.equal(fake.got.filter((m) => m.t === "report").length, 1, "no second picture while the window has the focus");
    assert.equal(inputs(fake, "back").length, 1, "the key closes the window: the module's Back");
    assert.ok(!game.ui.text().includes("Host a game"), "closed");
    await opened(game, fake);   // (opened another way: Open Squadala's key closes it again)
    game.input.tapKey("F5");
    await game.frames(6);
    assert.equal(inputs(fake, "back").length, 2, "F5 closes it");
  },

  "the report key opens the page again after the module closed it": async (game, assert) => {
    const fake = await connected(game);
    const reports = () => fake.got.filter((m) => m.t === "report").length;
    game.input.tapKey("F7");
    await game.frames(6);
    await opened(game, fake);
    fake.send({ t: "want", what: "close" });   // (the key again with the window out of the focus, or the page's Cancel)
    await game.frames(4);
    assert.equal(fake.got.filter((m) => m.t === "hide").length, 1, "the module hears that the page is gone");
    game.input.tapKey("F7");
    await game.frames(6);
    assert.equal(reports(), 2, "the next press is a new report");
    await opened(game, fake);
    assert.ok(game.ui.text().includes("Host a game"), "the page shows again");
  },

  "the report key with no module: no picture, nothing sent": async (game, assert) => {
    game.ipc.platform = "windows";
    game.input.tapKey("F7");
    await game.frames(6);
    assert.ok(!game.ui.text().includes("Connecting"), "no window");
  },

  "the report's small picture is drawn over the help card, and goes": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    assert.equal(game.ui.findAll({ kind: "Canvas" }).length, 0, "none yet");
    const w = 96, h = 54;
    fake.send({ t: "preview", tab: 0, w, h, rgb: "AAAA".repeat(w * h) });
    await game.frames(4);
    const box = game.ui.layout(game.ui.find({ kind: "Canvas" }));
    assert.ok(Math.abs(box.width - 288) < 1 && Math.abs(box.height - 162) < 1, `its size: ${JSON.stringify(box)}`);
    fake.send({ t: "preview", tab: 0, w: 0, h: 0, rgb: "" });
    await game.frames(4);
    assert.equal(game.ui.findAll({ kind: "Canvas" }).length, 0, "gone");
  },

  // fix-report-picture-grid-0152: a grid of dark lines over the picture, at a game window 944 px wide the most
  "the report's small picture has no grid of lines at any window size": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    // (a chequerboard of two greys, 150 and 170: every cell a strip of its own, so a seam round each)
    const w = 16, h = 9;
    let rgb = "";
    for (let i = 0; i < w * h; i++) rgb += (i % w + Math.floor(i / w)) % 2 ? "lpaW" : "qqqq";
    fake.send({ t: "preview", tab: 0, w, h, rgb });
    await game.frames(4);
    const cmds = game.ui.canvas(game.ui.find({ kind: "Canvas" })) as unknown as Drawn[];
    assert.equal(cmds.length, w * h, "a strip a cell");
    // (the game's picture: windows, handheld and docked, wide and narrow ones)
    for (const [sw, sh] of [[640, 360], [944, 531], [1000, 700], [1024, 768], [1280, 720], [1280, 800], [1366, 768], [1777, 999],
      [1920, 1080], [2560, 1080], [2560, 1440], [3440, 1440], [3840, 2160]]) {
      const scale = Math.min(sw / 1920, sh / 1080);
      for (const at of [0, 0.2, 0.5, 0.8]) {   // (where between two pixels the picture starts)
        const [lo, hi] = painted(cmds, w * 3, h * 3, scale, at, 1 - at, 35);
        assert.ok(lo > 149 && hi < 171, `${sw}x${sh} from ${at}: greys ${lo.toFixed(1)} to ${hi.toFixed(1)}, sent 150 and 170`);
      }
    }
  },

  "preview: base64 read, close neighbours one strip, a broken one none": async (_game, assert) => {
    assert.deepEqual([...base64("TWFu")!], [77, 97, 110]);
    assert.deepEqual([...base64("TWE=")!], [77, 97]);
    assert.equal(base64("TW!u"), null);
    assert.equal(base64("TWF"), null);
    // 3 x 1: black, nearly black, white
    assert.deepEqual(previewStrips({ tab: 0, w: 3, h: 1, rgb: "AAAAAQEB////" }),
      [{ x: 0, y: 0, n: 2, color: "#000000" }, { x: 2, y: 0, n: 1, color: "#ffffff" }]);
    assert.deepEqual(previewStrips({ tab: 0, w: 4, h: 1, rgb: "AAAAAQEB////" }), []);
    assert.deepEqual(previewStrips({ tab: 0, w: 0, h: 0, rgb: "" }), []);
    assert.deepEqual(previewStrips(null), []);
  },

  "is a system mod: ipc, its window and its key granted": async (game, assert) => {
    assert.equal(game.system, true);
    assert.ok(game.granted.has("ipc") && game.granted.has("ui.window"));
  },

  "no module answering: the window says co-op is not running in this game, then connects when one comes": async (game, assert) => {
    game.ipc.platform = "windows";
    game.input.tapKey("F5");
    await game.frames(2);
    assert.ok(game.ui.text().includes("Connecting to co-op..."), "connecting at first");
    await game.frames(80, { dt: 1 });   // (10 rounds of endpoints, one every 2 s or more)
    const t = game.ui.text();
    assert.ok(t.includes("Co-op is not running in this game") && t.includes("Squadala kit"), `the plain note: ${t}`);
    assert.ok(!t.includes("Connecting to co-op..."), "no endless connecting");
    assert.equal(game.logs.filter((l) => l.text.includes("no co-op module answered")).length, 1, "one log line, once");
    const pipe = game.ipc.attempts.map((a) => a.endpoint).find((e) => e.startsWith("pipe:"))!;
    game.ipc.listen(pipe, (conn) => {
      const f = new Frames();
      conn.on("data", (bytes: Uint8Array) => {
        for (const m of f.push(bytes) as Msg[]) {
          if (m.t === "hello") conn.send(frame({ t: "hello_r", v: 1, module: "test", tabs: ["Multiplayer", "Mods"], title: "Squadala" })!);
          if (m.t === "show" && m.tab === 0) conn.send(frame(PAGE)!);
        }
      });
    });
    await game.frames(10, { dt: 1 });
    assert.ok(!game.ui.text().includes("Co-op is not running"), "a module that comes late still connects");
  },

  "connects to the module's endpoint and says hello, version 1; no window until one is wanted": async (game, assert) => {
    const fake = await connected(game);
    const hello = fake.got.find((m) => m.t === "hello")!;
    assert.equal(hello.v, 1);
    assert.equal(typeof hello.pid, "number");
    assert.equal(game.ui.windows().length, 0);
  },

  "want open: the window shows the tabs, the page's rows, its help and prompts; show is sent": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    const w = squadala(game);
    assert.ok(w && w.open && w.focused);
    assert.ok(fake.got.some((m) => m.t === "show" && m.tab === 0));
    const t = game.ui.text();
    assert.ok(game.ui.find({ kind: "Tabs" }), "the tabs (their titles the engine's)");
    for (const s of ["Host a game", "Players", "Co-op", "Your name", "dauro",
      "Others join with your code.", "Change", "OK", "Back"])
      assert.ok(t.includes(s), `shows ${s}`);
  },

  "each press is sent: Down selects the next row, Right steps a choice, A does an action": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    game.ui.nav("confirm");
    await game.frames(2);
    assert.ok(inputs(fake, "confirm").length >= 1, "A on Host a game: confirm");
    game.ui.nav("down");
    await game.frames(2);
    assert.ok(inputs(fake, "select").some((m) => m.arg === 1), "the focus on Players: select 1");
    game.ui.nav("right");
    await game.frames(2);
    assert.equal(inputs(fake, "right").length, 1);
    game.ui.nav("left");
    await game.frames(2);
    assert.equal(inputs(fake, "left").length, 1);
    game.ui.nav("down");
    await game.frames(2);
    assert.ok(inputs(fake, "select").some((m) => m.arg === 3), "the heading is passed: select 3");
  },

  "a typed row is a text field: its text goes to the module whole": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    fake.send({ ...PAGE, rev: 2, selected: 3, typing: 1 });
    await game.frames(3);
    const field = game.ui.find({ kind: "TextInput" });
    assert.ok(field, "a text field");
    game.ui.change(field!, "Zelda");
    await game.frames(2);
    const sent = fake.got.filter((m) => m.t === "text");
    assert.ok(sent.length >= 1);
    assert.equal(sent[sent.length - 1].value, "Zelda");
    assert.equal(sent[sent.length - 1].row, 3);
  },

  "a typed row's field holds the module's whole text, never the drawn end or the cursor": (_game, assert) => {
    const row = { ...PAGE.rows[3], value: "...QQQQ_" };
    const page = { ...PAGE, selected: 3, typing: 1 };
    assert.equal(fieldText({ ...page, field: "OOTRR1-AB_" }, row), "OOTRR1-AB_");
    assert.equal(fieldText({ ...page, field: "" }, row), "");
    assert.equal(fieldText(page, row), "...QQQQ");   // (an older module)
    assert.equal(fieldHint(row), "...QQQQ");
  },

  "Back with nowhere to go closes the window and hides the tab; Back taken keeps it": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    fake.backTaken = 1;
    game.ui.nav("back");
    await game.frames(4);
    assert.equal(inputs(fake, "back").length, 1);
    assert.ok(squadala(game)?.open, "taken: open again");
    fake.backTaken = 0;
    game.ui.nav("back");
    await game.frames(4);
    assert.equal(inputs(fake, "back").length, 2);
    assert.ok(!squadala(game)?.open, "not taken: closed");
    assert.ok(fake.got.some((m) => m.t === "hide" && m.tab === 0));
  },

  "a pad reaches every row: no control missed": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    const r = game.ui.reachable({ surface: "window" });
    assert.equal(r.missed.length, 0, JSON.stringify(r.missed));
  },

  "invalid UTF-8 in a frame is U+FFFD, never a broken link": async (_game, assert) => {
    const body = [0x7b, 0x22, 0x74, 0x22, 0x3a, 0x22, 0xf7, 0xbf, 0xbf, 0xbf, 0xed, 0xa0, 0x80, 0x80, 0x22, 0x7d];
    const f = new Frames();
    const got = f.push(Uint8Array.from([body.length, 0, 0, 0, ...body])) as Msg[];
    assert.equal(f.broken, false);
    assert.equal(got.length, 1);
    assert.ok(/^�+$/.test(got[0].t));
  },

  "want close closes it with no Back": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    fake.send({ t: "want", what: "close" });
    await game.frames(3);
    assert.ok(!squadala(game)?.open);
    assert.equal(inputs(fake, "back").length, 0);
    assert.deepEqual(fake.got.filter((m) => m.t === "hide").map((m) => m.tab), [0], "the module hears that its page is gone");
    await opened(game, fake);
    assert.ok(game.ui.text().includes("Host a game"), "it opens again");
    assert.equal(fake.got.filter((m) => m.t === "show").length, 2, "and says so");
  },

  "want close with no window open says nothing: F1's - menu page keeps its note and its typing": async (game, assert) => {
    const fake = await connected(game);
    fake.send({ t: "want", what: "close" });
    await game.frames(3);
    assert.equal(fake.got.filter((m) => m.t === "hide").length, 0, "never opened");
    await opened(game, fake);
    fake.send({ t: "want", what: "close" });
    fake.send({ t: "want", what: "close" });
    await game.frames(3);
    assert.equal(fake.got.filter((m) => m.t === "hide").length, 1, "closed once, said once");
  },

  // ---- the Mods page's edits through mods-host (src/mods.ts, design-longshot4-p4 2.9 P-A) ----

  "hello says caps mods: this window edits the mods list": async (game, assert) => {
    const fake = await connected(game);
    const hello = fake.got.find((m) => m.t === "hello")!;
    assert.ok(Array.isArray(hello.caps) && (hello.caps as string[]).includes("mods"));
    assert.ok(game.granted.has("mods.host"));
  },

  "mods_set one row goes to setMods as is: refused and unknown_mod come back as the why": async (_game, assert) => {
    const host = fakeHost([row("a/req", true, true), row("a/b", true)]);
    let r = await handle(host, { t: "mods_set", seq: 4, mods: [{ id: "a/b", on: false }] });
    assert.deepEqual([r.seq, r.ok, r.skipped.length], [4, true, 0]);
    assert.deepEqual(host.calls, [[{ id: "a/b", on: false }]]);
    r = await handle(host, { t: "mods_set", seq: 5, mods: [{ id: "a/req", on: false }] });
    assert.deepEqual([r.ok, r.why], [false, "refused"]);
    r = await handle(host, { t: "mods_set", seq: 6, mods: [{ id: "a/gone", on: true }] });
    assert.deepEqual([r.ok, r.why], [false, "unknown_mod"]);
  },

  "Original game on: a required row that is on is left on and named in skipped, no refused": async (_game, assert) => {
    const host = fakeHost([row("system/menu", true, false, true), row("a/req", true, true), row("a/seed", true),
      row("local/coop-puppet", true), row("a/off", false)]);
    const r = await handle(host, { t: "mods_set", seq: 1, original: "on", own: ["local/coop-puppet"] });
    assert.deepEqual([r.ok, r.why, r.skipped], [true, "", ["a/req"]]);
    assert.deepEqual(host.calls, [[{ id: "a/seed", on: false }]]);
  },

  "Original game off: a saved id no longer installed is in skipped, the rest switched on": async (_game, assert) => {
    const host = fakeHost([row("a/seed", false), row("a/chars", false)]);
    const r = await handle(host, { t: "mods_set", seq: 2,
      mods: [{ id: "a/seed", on: true }, { id: "a/gone", on: true }, { id: "a/chars", on: true }] });
    assert.deepEqual([r.ok, r.skipped], [true, ["a/gone"]]);
    assert.deepEqual(host.calls, [[{ id: "a/seed", on: true }, { id: "a/chars", on: true }]]);
  },

  "a 300-entry list goes in two setMods calls, 256 then 44, in order": async (_game, assert) => {
    const rows: HostRow[] = [];
    for (let i = 0; i < 300; i++) rows.push(row(`m/${i}`, true));
    const host = fakeHost(rows);
    const r = await handle(host, { t: "mods_set", seq: 3, original: "on", own: [] });
    assert.ok(r.ok);
    assert.deepEqual(host.calls.map((c) => c.length), [SET_MAX, 44]);
    assert.equal(host.calls[1][0].id, "m/256");
  },

  "mods_move is moveTo with the mod whose place; a bad request and a safe start answer ok false": async (_game, assert) => {
    const host = fakeHost([row("a/x", true), row("a/y", true)]);
    let r = await handle(host, { t: "mods_move", seq: 7, id: "a/x", to: "a/y" });
    assert.ok(r.ok);
    assert.deepEqual(host.edits, [["moveTo", { id: "a/x", to: "a/y" }]]);
    r = await handle(host, { t: "mods_set", seq: 8, original: "on", own: [], mods: [] });
    assert.deepEqual([r.ok, r.why], [false, "bad request"]);
    host.channel = false;
    r = await handle(host, { t: "mods_set", seq: 9, mods: [{ id: "a/x", on: false }] });
    assert.deepEqual([r.ok, r.why], [false, "Started without mods (safe start)"]);
  },

  // ---- group G2: the picture, its live place, the wants (rows 0019, 0037, 0039, 0072) ----

  "a flat picture is drawn in a square, in order; its colours and outlines as the module says": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    fake.send({ t: "picture", tab: 0, rev: 1, live: 0, shapes: [
      [0x204080ff, 0, 0, 0, 1, 0, 1, 1, 0, 1],
      [0xffffff80, 1, 0.25, 0.25, 0.75, 0.25, 0.5, 0.75],
      [0x11223344, 0, 0.5, 0.5, 0.6, 0.6],   // (two points: left out)
    ] });
    await game.frames(3);
    const paths = (game.ui.canvas() as { op: string; fill?: unknown; stroke?: unknown; points?: number[][] }[])
      .filter((c) => c.op === "path");
    assert.equal(paths.length, 2, JSON.stringify(paths));
    assert.ok(paths[0].fill != null && paths[0].stroke == null, `the first filled: ${JSON.stringify(paths[0])}`);
    assert.ok(paths[1].stroke != null && paths[1].fill == null, `the second an outline: ${JSON.stringify(paths[1])}`);
    assert.deepEqual(paths[0].points![2], [320, 320], "the unit square is the 320 px picture");
  },

  "a live picture draws no square, and the window tells the module the game's picture right of it": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    await game.frames(3);
    const rects = () => fake.got.filter((m) => m.t === "rect");
    const last = () => rects()[rects().length - 1];
    assert.ok(rects().length >= 1, "a rect once the window is laid out");
    const r = last();
    assert.equal(r.open, true);
    assert.equal(r.tab, 0);
    assert.ok((r.x0 as number) > 0 && (r.x0 as number) <= 0.9, `x0 ${r.x0}: the window's right edge`);
    assert.equal(r.x1, 1);
    assert.equal(r.y0, 0);
    assert.equal(r.y1, 1);
    assert.ok((r.aspect as number) > 0.5 && (r.aspect as number) < 4, `aspect ${r.aspect}`);
    fake.send({ t: "picture", tab: 0, rev: 1, live: 0, shapes: [[0xff0000ff, 0, 0, 0, 1, 0, 1, 1]] });
    await game.frames(2);
    assert.equal(game.ui.findAll({ kind: "Canvas" }).length, 1, "flat: the square");
    fake.send({ t: "picture", tab: 0, rev: 2, live: 1, shapes: [] });
    await game.frames(2);
    assert.equal(game.ui.findAll({ kind: "Canvas" }).length, 0, "live: no square (the game shows beside the window)");
    const n = rects().length;
    await game.frames(40, { dt: 0.05 });
    assert.equal(rects().length, n, "the same place is not sent again");
    fake.send({ t: "want", what: "close" });
    await game.frames(3);
    assert.equal(last().open, false, "closed: the place is gone");
  },

  "want longshot opens Longshot's own menu and leaves the window as it is": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    fake.send({ t: "want", what: "longshot" });
    await game.frames(3);
    assert.ok(squadala(game)?.open, "the window stays");
    assert.equal(inputs(fake).length, 0, "no press of the module's");
  },

  "want restart asks once more; Restart now answers yes, through the kit": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    fake.send({ t: "want", what: "restart", how: "kit", text: "Restart the game now?" });
    await game.frames(3);
    const t = game.ui.text();
    assert.ok(t.includes("Restart the game now?") && t.includes("Restart now") && t.includes("Not now"));
    game.ui.nav("confirm");   // (Restart now has the focus)
    await game.frames(3);
    const answers = fake.got.filter((m) => m.t === "restart");
    assert.equal(answers.length, 1);
    assert.equal(answers[0].answer, "yes");
    assert.ok(!game.modsTab.edits().includes("restartToApply"), "the kit's restart is the module's");
    assert.ok(game.ui.text().includes("Host a game"), "the page again");
  },

  "a game the kit did not start: yes restarts through Longshot's builder; B is not now": async (game, assert) => {
    const fake = await connected(game);
    await opened(game, fake);
    fake.send({ t: "want", what: "restart", how: "longshot", text: "Restart the game now?" });
    await game.frames(3);
    game.ui.nav("back");
    await game.frames(4);
    let answers = fake.got.filter((m) => m.t === "restart");
    assert.equal(answers.length, 1);
    assert.equal(answers[0].answer, "no");
    assert.equal(inputs(fake, "back").length, 0, "B on the question is not the module's Back");
    assert.ok(squadala(game)?.open, "the window stays, on its page");
    fake.send({ t: "want", what: "restart", how: "longshot", text: "Restart the game now?" });
    await game.frames(3);
    game.ui.press("Restart now");
    await game.frames(3);
    answers = fake.got.filter((m) => m.t === "restart");
    assert.equal(answers[answers.length - 1].answer, "yes");
    assert.ok(game.modsTab.edits().includes("restartToApply"), JSON.stringify(game.modsTab.edits()));
  },
} satisfies Tests;

function row(id: string, enabled: boolean, required = false, system = false): HostRow {
  return { id, enabled, required, system };
}

/** mods-host as setMods behaves (reference.md: all-or-nothing, refused / unknown_mod), every call recorded */
function fakeHost(rows: HostRow[]): Host & { calls: { id: string; on: boolean }[][]; edits: [string, object][];
  channel: boolean } {
  const h = {
    calls: [] as { id: string; on: boolean }[][],
    edits: [] as [string, object][],
    channel: true,
    tab: () => ({ mods: rows }),
    state: () => ({ channel: h.channel, why: h.channel ? "" : "Started without mods (safe start)" }),
    setMods: (mods: { id: string; on: boolean }[]) => {
      for (const m of mods) {
        const r = rows.find((x) => x.id === m.id);
        if (!r) return Promise.reject({ code: "unknown_mod", message: "No mod" });
        if (!m.on && r.required) return Promise.reject({ code: "refused", message: "cannot" });
      }
      h.calls.push(mods);
      return Promise.resolve(true);
    },
    edit: (op: string, args: object) => {
      h.edits.push([op, args]);
      return Promise.resolve(true);
    },
  };
  return h;
}
