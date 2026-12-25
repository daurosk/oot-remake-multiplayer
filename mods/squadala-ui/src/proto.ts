// The Squadala window's protocol, the mod's side ("squadala-ui" version 1; the module's side is
// hookshot/src/coop_ui_ipc_codec.h). One frame = u32 little-endian length N + N bytes of UTF-8 JSON, N <= 60000.
// The game has no TextEncoder or TextDecoder: UTF-8 is made and read here.

export const VERSION = 1;
export const MAX_FRAME = 60000;

/** A row as the module says it (hos_coop_menu.h HosCoopMenuRow) */
export interface Row {
  name: string; value: string; kind: number; on: number; left: number; right: number; fixed: number;
  /** design-menu-ux 3.4.1 (G6): the row's colour (coop_menu_tint.h): 0 or missing the window's, 1-16 a player's
   *  (the page's tint_rgb), 17 dim, 18 gold */
  tint?: number;
}
/** hos_coop_menu.h's row kinds */
export const ACTION = 0, CHOICE = 1, TOGGLE = 2, HEADING = 3, NOTE = 4;

/** A tab's page (hos_coop_menu.h HosCoopMenuPage) */
export interface Page {
  tab: number; rev: number; rows: Row[]; selected: number; typing: number;
  help_title: string; help: string; hint: string; gold: string; change: string; confirm: string; back: string;
  /** G6: 1 = open at the rows' end and follow it while rows come, unless the player scrolled away (the chat) */
  end?: number;
  /** G6: tint 1..16's colours, "#rrggbb", sent when a row has a player's tint */
  tint_rgb?: string[];
  /** G6: rows the module left out at the front (the page's 50000-byte budget); the row numbers here are already the
   *  window's own (the module adds cut back) */
  cut?: number;
  /** The typing row's whole text, for its text field (the row's value is the native list's drawing of it: a long
   *  text's end with "..." before it, and a "_" cursor). Absent from an older module: the value less its "_". */
  field?: string;
}

/** The typing row's text field's text: the module's `field` (the whole text), else the row's value less the "_"
 *  cursor the native list draws (owner-rando-settings-string-too-long-0152: a field filled from the drawn value sent
 *  "...<the end>_" back as the text, so a long settings string never reached the game whole) */
export function fieldText(page: Page, row: Row): string {
  if (typeof page.field === "string") return page.field;
  return row.value.endsWith("_") ? row.value.slice(0, -1) : row.value;
}

/** The typing row's hint while its field is empty: what the row draws (a password's stars, the end of a text too long
 *  for a field), less the cursor. What is typed replaces it; Enter alone keeps it. */
export function fieldHint(row: Row): string {
  return row.value.endsWith("_") ? row.value.slice(0, -1) : row.value;
}

/** coop_menu_tint.h's numbers */
export const TINT_DIM = 17, TINT_GOLD = 18;
/** kGold's colour (coop_menu_tint.h kGoldRgb) and kDim's alpha (kDimAlpha 150/255) */
export const GOLD = "#ffce52", DIM_OPACITY = 150 / 255;

/** A row's tint as a text style: a colour, a fade, or nothing (the window's own colour) */
export function tintLook(row: Row, page: Page): { color?: string; opacity?: number } | null {
  const t = row.tint ?? 0;
  if (t >= 1 && t <= 16) {
    const c = page.tint_rgb?.[t - 1];
    return c && /^#[0-9a-f]{6}$/i.test(c) ? { color: c } : null;
  }
  if (t === TINT_GOLD) return { color: GOLD };
  if (t === TINT_DIM) return { opacity: DIM_OPACITY };
  return null;
}

/** A tab's picture (hos_coop_menu_picture.h, row 0019): `live` 1 = the game shows through (the camera turns around
 *  Link beside the window), else its shapes, each [0xRRGGBBAA, outline, x0, y0, x1, y1, ...] over a unit square (y down) */
export interface Picture {
  tab: number; rev: number; live: number; shapes: number[][];
}

/** The report's small picture beside a tab's page (design-ingame-bug-report-0153): w * h * 3 bytes of RGB in base64; w 0:
 *  none (the page went, or its Picture row is Off) */
export interface Preview {
  tab: number; w: number; h: number; rgb: string;
}

/** What the module sends */
export type FromModule =
  | { t: "hello_r"; v: number; module: string; tabs: string[]; title: string }
  | { t: "tabs"; tabs: string[] }
  | ({ t: "page" } & Page)
  | ({ t: "picture" } & Picture)
  | ({ t: "preview" } & Preview)
  | { t: "want"; what: "open" | "close" | "longshot" | "restart"; tab?: number; text?: string; how?: "kit" | "longshot" }
  | { t: "input_r"; seq: number; taken: number }
  | { t: "pong"; n: number }
  | { t: "mods_set"; seq: number; mods?: { id: string; on: boolean }[]; original?: "on"; own?: string[] }
  | { t: "mods_move"; seq: number; id: string; to: string };

/** What this window can do beyond v1, said in hello (`caps`): "mods" = it edits the mods list (src/mods.ts) */
export const CAPS = ["mods"];

/** hos_coop_menu_input's events, as words */
export type InputEv = "up" | "down" | "left" | "right" | "confirm" | "back" | "select" | "click";

/** A text as UTF-8 bytes (lone surrogates as U+FFFD) */
export function utf8(s: string): Uint8Array {
  const out: number[] = [];
  for (let i = 0; i < s.length; i++) {
    let c = s.charCodeAt(i);
    if (c >= 0xd800 && c < 0xdc00 && i + 1 < s.length) {
      const d = s.charCodeAt(i + 1);
      if (d >= 0xdc00 && d < 0xe000) {
        c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00);
        i++;
      }
    }
    if (c >= 0xd800 && c < 0xe000) c = 0xfffd;
    if (c < 0x80) out.push(c);
    else if (c < 0x800) out.push(0xc0 | (c >> 6), 0x80 | (c & 63));
    else if (c < 0x10000) out.push(0xe0 | (c >> 12), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
    else out.push(0xf0 | (c >> 18), 0x80 | ((c >> 12) & 63), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
  }
  return Uint8Array.from(out);
}

/** UTF-8 bytes as a text (a broken sequence as U+FFFD) */
export function text(b: Uint8Array): string {
  let s = "";
  for (let i = 0; i < b.length;) {
    const x = b[i];
    const n = x < 0x80 ? 1 : (x & 0xe0) === 0xc0 ? 2 : (x & 0xf0) === 0xe0 ? 3 : (x & 0xf8) === 0xf0 ? 4 : 0;
    if (n === 0 || i + n > b.length) {
      s += "�";
      i++;
      continue;
    }
    let c = n === 1 ? x : x & (0xff >> (n + 1));
    let ok = true;
    for (let k = 1; k < n; k++) {
      if ((b[i + k] & 0xc0) !== 0x80) ok = false;
      c = (c << 6) | (b[i + k] & 63);
    }
    const min = n === 2 ? 0x80 : n === 3 ? 0x800 : n === 4 ? 0x10000 : 0;
    if (!ok || c < min || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) {   // (overlong, surrogate, past U+10FFFF)
      s += "�";
      i++;
      continue;
    }
    s += String.fromCodePoint(c);
    i += n;
  }
  return s;
}

/** One message as its frame; null when it is over MAX_FRAME */
export function frame(msg: object): Uint8Array | null {
  const body = utf8(JSON.stringify(msg));
  if (body.length > MAX_FRAME) return null;
  const f = new Uint8Array(4 + body.length);
  const n = body.length;
  f[0] = n & 0xff;
  f[1] = (n >> 8) & 0xff;
  f[2] = (n >> 16) & 0xff;
  f[3] = (n >>> 24) & 0xff;
  f.set(body, 4);
  return f;
}

/** Gathers the bytes as they come; gives whole messages. `broken` once a frame is over MAX_FRAME or not JSON. */
export class Frames {
  private buf = new Uint8Array(0);
  broken = false;
  push(bytes: Uint8Array): object[] {
    const all = new Uint8Array(this.buf.length + bytes.length);
    all.set(this.buf);
    all.set(bytes, this.buf.length);
    const out: object[] = [];
    let at = 0;
    while (!this.broken && all.length - at >= 4) {
      const n = (all[at] | (all[at + 1] << 8) | (all[at + 2] << 16)) + all[at + 3] * 0x1000000;
      if (n > MAX_FRAME) {
        this.broken = true;
        break;
      }
      if (all.length - at - 4 < n) break;
      try {
        const v = JSON.parse(text(all.subarray(at + 4, at + 4 + n)));
        if (v !== null && typeof v === "object" && !Array.isArray(v)) out.push(v);
        else this.broken = true;
      } catch {
        this.broken = true;
      }
      at += 4 + n;
    }
    this.buf = all.slice(at);
    return out;
  }
}

/** The endpoints for a game process, in the order they are tried (pipe on Windows; the unix folders elsewhere) */
export function endpoints(pid: number): string[] {
  const name = `squadala-ui-${Math.floor(pid / 65536) % 65536}-${pid % 65536}`;
  return [`pipe:${name}`, `unix:$XDG_RUNTIME_DIR/${name}`, `unix:$TMPDIR/${name}`, `unix:/tmp/${name}`];
}

/** A CHOICE row as a ChoiceBase of three options, the value in the middle (design-longshot4-ui open point 1 (a)):
 *  Left and Right step it to 0 or 2 (round at the ends), which is the module's Left or Right; the value snaps back to
 *  the middle when the page comes back. */
export function choiceStep(index: number): "left" | "right" | null {
  return index < 1 ? "left" : index > 1 ? "right" : null;
}

/** A shape's colour as the Canvas takes it: 0xRRGGBBAA as "#rrggbbaa" */
export function rgba(c: number): string {
  return `#${((c >>> 0) + 0x100000000).toString(16).slice(1)}`;
}

/** A shape's points in a square of `size` px: [[x, y], ...]; null when it has fewer than 3 (or a point is no number) */
export function shapePoints(shape: number[], size: number): number[][] | null {
  const n = Math.floor((shape.length - 2) / 2);
  if (n < 3) return null;
  const pts: number[][] = [];
  for (let i = 0; i < n; i++) {
    const x = shape[2 + 2 * i], y = shape[3 + 2 * i];
    if (!Number.isFinite(x) || !Number.isFinite(y)) return null;
    pts.push([x * size, y * size]);
  }
  return pts;
}

/** The live picture's place (`rect`, row 0019): the game's picture right of the window at the start edge,
 *  `windowWidth` virtual px wide, on a screen `screenWidth` x `screenHeight` px with `scale` px a virtual px. Fractions
 *  of the picture (y down) and its width over its height; null before the screen is known. */
export function liveRect(windowWidth: number, screen: { width: number; height: number; scale: number } | null):
  { x0: number; y0: number; x1: number; y1: number; aspect: number } | null {
  if (!screen || screen.width <= 0 || screen.height <= 0 || screen.scale <= 0 || !(windowWidth > 0)) return null;
  const x0 = Math.min(0.9, (windowWidth * screen.scale) / screen.width);
  return { x0: Math.round(x0 * 10000) / 10000, y0: 0, x1: 1, y1: 1, aspect: screen.width / screen.height };
}

/** Base64 as bytes; null when it is not base64 (the script has no atob to count on) */
export function base64(s: string): Uint8Array | null {
  const letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  const body = s.replace(/=+$/, "");
  if (s.length % 4 !== 0 || body.length % 4 === 1) return null;
  const out = new Uint8Array(Math.floor((body.length * 3) / 4));
  let bits = 0, held = 0, at = 0;
  for (let i = 0; i < body.length; i++) {
    const v = letters.indexOf(body[i]);
    if (v < 0) return null;
    held = ((held << 6) | v) & 0xffffff;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out[at++] = (held >> bits) & 0xff;
    }
  }
  return out;
}

/** A strip of the preview: `n` cells from (x, y) in one colour */
export interface Strip { x: number; y: number; n: number; color: string }

/** The preview as strips of cells: neighbours in a row whose colours are close share one, so the Canvas draws far fewer
 *  shapes than w * h. [] for a preview that is none (or not whole). */
export function previewStrips(p: Preview | null | undefined): Strip[] {
  if (!p || !(p.w > 0 && p.w <= 96) || !(p.h > 0 && p.h <= 54)) return [];
  const px = base64(p.rgb);
  if (!px || px.length !== p.w * p.h * 3) return [];
  const out: Strip[] = [];
  const hex = (v: number) => (v < 16 ? "0" : "") + v.toString(16);
  for (let y = 0; y < p.h; y++) {
    let start = 0;
    const at = (x: number) => (y * p.w + x) * 3;
    const close = (a: number, b: number) =>
      Math.abs(px[a] - px[b]) <= 6 && Math.abs(px[a + 1] - px[b + 1]) <= 6 && Math.abs(px[a + 2] - px[b + 2]) <= 6;
    for (let x = 1; x <= p.w; x++) {
      if (x < p.w && close(at(start), at(x))) continue;
      const a = at(start);
      out.push({ x: start, y, n: x - start, color: `#${hex(px[a])}${hex(px[a + 1])}${hex(px[a + 2])}` });
      start = x;
    }
  }
  return out;
}
