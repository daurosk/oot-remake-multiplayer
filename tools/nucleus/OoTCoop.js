// SPDX-License-Identifier: GPL-3.0-or-later
// Nucleus Co-op handler for OoT Co-op on Longshot: 2 to 4 players on one PC, split-screen, one click.
// How to install it and what it does: tools/nucleus/README.md and docs/play-lan.md, "Split-screen with Nucleus Co-op".
//
// Each player's game runs from its own Nucleus instance folder (links to the game's big files, its own small ones).
// Player 1 starts the kit's co-op server and plays on it; players 2 to 4 join it on this PC. The server is the kit's
// own start-server.cmd, as Host.bat starts it: every address of this PC, the kit's port and join password, a join code
// (or the kit's room name) on the Squadala relay, built in, and an invite code in the server's window, one copied to
// the clipboard, that friends on other PCs type under Join. The option "This PC" can choose "Join a game on this
// network" instead: no server, and each game joins the first game hosted on this network it finds (coop.ini
// join_lan). Every game reads its own controller itself
// (LICHII_COOP_PAD, patch 0015), also behind the other windows, so no Nucleus input hooks are used (Nucleus only
// lists the pads).
// Written for Nucleus's script engine (Jint) in plain ES3 style, so tools/nucleus/test_handler.js runs it under
// Windows' own cscript too.

Game.GameName = "OoT Co-op (Longshot)";
Game.GUID = "OoTCoopLongshot";
Game.ExecutableName = "longshot.exe";
Game.MaxPlayers = 4;
Game.MaxPlayersOneMonitor = 4;
Game.Description = "Split-screen OoT Co-op on Longshot, for 0.13 kits only (0.14 and later: the kit's own " +
    "Start Squadala Local Co-op.bat). Add the longshot.exe of a 0.13 kit's co-op game (the kit's " +
    "hookshot\\game folder). Player 1 hosts on this PC, the others join. Each game needs about 10 GB of RAM. " +
    "Friends on other PCs can join too, with the room name or join code on the Squadala relay, or the invite " +
    "code, that the server window shows and copies. This PC: Join a game on this network when another PC hosts.";

// The option on Nucleus's setup screen. Anything but COOP_JOIN (no choice made yet, an older Nucleus, the "Online"
// key of an older handler) hosts on this PC.
var COOP_HOST = "Host on this PC";
var COOP_JOIN = "Join a game on this network";
var COOP_REMOTE = "Join a game on another PC";
Game.AddOption("This PC",
               "Host on this PC: player 1 starts the server, as Host.bat does, and friends on other PCs can join " +
               "with its invite code. Join a game on this network: no server here; each game joins the first game " +
               "hosted on this network (or the host named by join_lan_host in coop-options.ini), no password needed. " +
               "Join a game on another PC: no server here; the host's invite code or 'address:port password' line " +
               "(first line of nucleus-players\\join.txt, else the clipboard); every game connects DIRECTLY to the " +
               "host's address (router forward, VPN or same network).",
               "ThisPC", [COOP_HOST, COOP_JOIN, COOP_REMOTE], COOP_HOST);

// The files: the game's big read-only files are linked, its folders too; what a game writes is its own.
Game.SymlinkGame = true;
Game.SymlinkExe = true;          // 450 MB: linked, the exe's folder is still the instance's
Game.SymlinkFolders = true;      // romfs (the game's files) and mods as links, not copies
Game.KeepSymLinkOnExit = true;   // instance folders stay: the next start makes no links (no admin prompt) and keeps
                                 // each game's settings and caches
// user (the saves): never linked or copied by Nucleus; Game.Play links it (player 1 to the game's own saves, the
// others to nucleus-players\playerN). nucleus-players: this handler's folder beside the game. logs: each game's own
// (the game makes it at its start), else every game writes the same longshot_log.txt and co-op logs.
Game.DirExclusions = ["user", "nucleus-players", "logs"];
// Written by Game.Play for each game.
// design-perma-ban-0144: player-id.txt, coop-host-key.txt, coop-banlist.txt, coop-known.txt: each game its own (never one
// player id for every local player).
Game.FileSymlinkExclusions = ["coop.ini", "coop-options.ini", "coop-player.ini", "coop-kit.txt", "player-key.txt", "longshot_log.txt",
    "longshot_log.1.txt", "hookshot_log.txt", "longshot_load_start.txt", "longshot_damaged_files.txt",
    "player-id.txt", "coop-host-key.txt", "coop-banlist.txt", "coop-known.txt"];
// Small files a game writes in place: a copy each. (The big caches stay links: the game saves one through a .tmp
// moved over it, which puts the game's own file in its instance folder and leaves the original as it is.)
Game.FileSymlinkCopyInstead = ["longshot_options.ini", "language.txt", "longshot_pipeline_states.bin",
    "longshot_compute_variants.bin", "longshot_computes.bin", "longshot_module_ids.bin", "mkw_vk_pipelines.stamp",
    "longshot_prepared.bin", "longshot_pipelines.bin.built"];

// Input: each game picks its own controller (LICHII_COOP_PAD) and reads it in the background; no hook DLLs.
// XInputEnabled only makes Nucleus list the Xbox-style pads in its setup screen (DevicesFunctions.GamepadTimer_Tick
// lists none without it) and give each player its pad (Context.GamepadId, XInput slot + 1). Nucleus injects or copies
// input DLLs only for CustomDllEnabled, XInputPlusDll, UseX360ce and ProtoInput, all off here.
Game.SupportsKeyboard = true;
Game.Hook.CustomDllEnabled = false;
Game.Hook.XInputEnabled = true;
Game.Hook.XInputReroute = false;
Game.Hook.DInputEnabled = false;   // DirectInput pads would get Nucleus's DirectInput order, not the game's
Game.Hook.ForceFocus = false;

// Windows: Nucleus places, sizes and unborders them.
Game.SetWindowHook = false;
Game.KeepAspectRatio = false;
Game.PauseBetweenStarts = 15;         // seconds (Nucleus sleeps TimeSpan.FromSeconds): player 1 first, it hosts
                                      // (the first player in hosts, docs/protocol.md)
Game.PauseBetweenProcessGrab = 5;     // seconds
Game.KillProcessesOnClose = ["coop_server"];   // the session's server (and any other coop_server.exe on this PC)

// The session's settings (also in nucleus-players\session.txt, for a start that runs the script anew per player).
var COOP_KIT_PORT = 27510;   // the kit's coop.ini port, else this one (Host.bat's)
var coopSession = null;
var coopHostBlocked = false;  // host mode: player 1 found a server already running, no game of this session starts
var coopJoinFailed = false;   // join mode: player 1 found no usable host code, the later players start nothing either

function coopPath(a, b) {
    return System.IO.Path.Combine(a, b);
}
function coopRead(p) {
    return System.IO.File.Exists(p) ? String(System.IO.File.ReadAllText(p)) : "";
}
function coopWrite(p, text) {
    System.IO.File.WriteAllText(p, text);
}
function coopTrim(s) {
    return String(s).replace(/^\s+|\s+$/g, "");
}

// The kit this game was built in: coop-kit.txt beside the game, else the nearest folder above it that has
// server\coop_server.exe (a kit's game is <kit>\hookshot\game). "" when none.
function coopFindKit(gameDir) {
    var named = coopTrim(coopRead(coopPath(gameDir, "coop-kit.txt")).split(/\r?\n/)[0]);
    if (named !== "" && System.IO.File.Exists(coopPath(coopPath(named, "server"), "coop_server.exe"))) {
        return named;
    }
    var d = gameDir;
    for (var i = 0; i < 6 && d; i++) {
        if (System.IO.File.Exists(coopPath(coopPath(d, "server"), "coop_server.exe"))) {
            return d;
        }
        var up = System.IO.Path.GetDirectoryName(d);
        if (!up || String(up) === String(d)) {
            break;
        }
        d = String(up);
    }
    return "";
}

// The value of `key` in an ini text ("key = value", any case; '#' and ';' lines skipped; the last one wins), ""
// when none.
function coopGetKey(text, key) {
    var lines = String(text).split(/\r?\n/), value = "";
    for (var i = 0; i < lines.length; i++) {
        var t = coopTrim(lines[i]), eq = t.indexOf("=");
        if (eq > 0 && t.charAt(0) !== "#" && t.charAt(0) !== ";" &&
            coopTrim(t.substring(0, eq)).toLowerCase() === key.toLowerCase()) {
            value = coopTrim(t.substring(eq + 1));
        }
    }
    return value;
}

// True when Nucleus's setup screen has "Join a game on this network" chosen.
function coopWantsJoin() {
    try {
        var o = Context.Options;
        return !!o && String(o["ThisPC"]) === COOP_JOIN;
    } catch (e) {
        return false;   // no such option (an older Nucleus): host
    }
}

// What coop.ini's join_lan says in join mode: join_lan_host from the options (a host's player name), else "first".
function coopJoinLan(options) {
    var host = coopCleanName(coopGetKey(options, "join_lan_host"));
    return host === "" ? "first" : host;
}

// The room name a made join password is kept with, in lower case; "" none is kept (kit-paths.ps1 Get-KitPasswordRoom).
function coopPasswordRoom(options) {
    var on = /^(on|yes|1|true)$/i, room = coopGetKey(options, "relay_room");
    return on.test(coopGetKey(options, "public_game")) || on.test(coopGetKey(options, "friends_only")) ||
        !/^[A-Za-z0-9_-]{3,24}$/.test(room) ? "" : room.toLowerCase();
}

// Player 1's server: the kit's start-server.cmd in a window of its own, as Host.bat starts it (scripts\start-server.ps1:
// coop_server on every address of this PC, the router forward, the invite code shown and copied, a log in the kit's
// logs folder). Returns the session { password, server, port } the players on this PC use.
function coopStartOnline(kit) {
    var options = coopRead(coopPath(kit, "coop-options.ini"));
    var port = parseInt(coopGetKey(coopRead(coopPath(kit, "coop.ini")), "port"), 10);
    if (!(port >= 1 && port <= 65535)) {
        port = COOP_KIT_PORT;
    }
    // The kit's join password (server_password), else a new one for this session, handed over as Host.bat does
    // (OOT_COOP_SESSION_PASSWORD: never on a command line; the server puts it in the invite code).
    var password = coopGetKey(options, "server_password");
    var made = password === "";
    if (made) {
        // (with a room name: the one kept for it, else a new one kept, as Host.bat does: kit-paths.ps1)
        var room = coopPasswordRoom(options);
        password = room !== "" && coopGetKey(options, "kept_password_room").toLowerCase() === room ?
            coopGetKey(options, "kept_password") : "";
        if (!/^\S{6,128}$/.test(password) || password.indexOf("squadala-public-game:") === 0) {
            password = coopNewKey();
            if (room !== "") {
                coopWrite(coopPath(kit, "coop-options.ini"), coopSetKey(coopSetKey(options, "kept_password", password),
                                                                        "kept_password_room", room) + "\r\n");
            }
        }
    }
    // server_bind: the server listens on that address only, so the players on this PC go there too (and come from
    // it). server_allow: this PC's address the players come from (127.0.0.1, or the bound one) is added, else its own
    // players would be refused.
    var bind = coopGetKey(options, "server_bind");
    var allow = coopGetKey(options, "server_allow").replace(/\s/g, "");
    var args = String(port);
    if (/^\d{1,3}(\.\d{1,3}){3}$/.test(bind)) {
        args += " -Bind " + bind;
    } else {
        bind = "";
    }
    if (/^[0-9.\/,]+$/.test(allow)) {
        args += " -Allow " + allow + ",127.0.0.1" + (bind !== "" ? "," + bind : "");
    }
    // A window of its own that closes with the server: start runs cmd /c (a .cmd started by itself would be cmd /k,
    // whose window stays open after Nucleus closes coop_server). The inner cmd /c drops the outer pair of quotes.
    var cmd = String(System.Environment.GetEnvironmentVariable("ComSpec") || "C:\\Windows\\System32\\cmd.exe");
    try {
        if (made) {
            System.Environment.SetEnvironmentVariable("OOT_COOP_SESSION_PASSWORD", password);
        }
        Context.StartProcess(cmd, "/c start \"Squadala server\" /d \"" + kit + "\" \"" + cmd + "\" /c \"\"" +
                             coopPath(kit, "start-server.cmd") + "\" " + args + "\"", false);
    } finally {
        if (made) {
            System.Environment.SetEnvironmentVariable("OOT_COOP_SESSION_PASSWORD", null);
        }
    }
    return { password: password, server: bind !== "" ? bind : "127.0.0.1", port: port, pads: 0 };
}

// ---- Join a game on another PC ----
// The invite code's letters and bytes are those of tools/release/kit/scripts/invite.ps1 (ConvertFrom-InviteCode, from
// server/nat_codes.cpp): kind 0x11/0x12, the host's IPv4 address and port, the join password, a 4-byte SHA-256
// checksum. SHA-256 is written out here (plain ES3), so the same code runs in Jint and in cscript.
var COOP_LETTERS = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
var COOP_K = [0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1,
    0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d,
    0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
    0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3,
    0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb,
    0xbef9a3f7, 0xc67178f2];
function coopRotr(x, n) {
    return ((x >>> n) | (x << (32 - n))) >>> 0;
}
// SHA-256 of an array of byte values: an array of 32 byte values.
function coopSha256(bytes) {
    var h = [0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19];
    var m = bytes.slice(0), bits = bytes.length * 8, i, j;
    m.push(0x80);
    while (m.length % 64 !== 56) {
        m.push(0);
    }
    for (i = 7; i >= 0; i--) {
        m.push(i >= 4 ? 0 : (bits >>> (i * 8)) & 255);
    }
    for (var off = 0; off < m.length; off += 64) {
        var w = [];
        for (j = 0; j < 16; j++) {
            w[j] = ((m[off + j * 4] << 24) | (m[off + j * 4 + 1] << 16) | (m[off + j * 4 + 2] << 8) |
                    m[off + j * 4 + 3]) >>> 0;
        }
        for (j = 16; j < 64; j++) {
            var s0 = coopRotr(w[j - 15], 7) ^ coopRotr(w[j - 15], 18) ^ (w[j - 15] >>> 3);
            var s1 = coopRotr(w[j - 2], 17) ^ coopRotr(w[j - 2], 19) ^ (w[j - 2] >>> 10);
            w[j] = (w[j - 16] + s0 + w[j - 7] + s1) >>> 0;
        }
        var a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (j = 0; j < 64; j++) {
            var t1 = (hh + (coopRotr(e, 6) ^ coopRotr(e, 11) ^ coopRotr(e, 25)) + ((e & f) ^ (~e & g)) + COOP_K[j] +
                      w[j]) >>> 0;
            var t2 = ((coopRotr(a, 2) ^ coopRotr(a, 13) ^ coopRotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c))) >>> 0;
            hh = g; g = f; f = e; e = (d + t1) >>> 0; d = c; c = b; b = a; a = (t1 + t2) >>> 0;
        }
        h[0] = (h[0] + a) >>> 0; h[1] = (h[1] + b) >>> 0; h[2] = (h[2] + c) >>> 0; h[3] = (h[3] + d) >>> 0;
        h[4] = (h[4] + e) >>> 0; h[5] = (h[5] + f) >>> 0; h[6] = (h[6] + g) >>> 0; h[7] = (h[7] + hh) >>> 0;
    }
    var out = [];
    for (i = 0; i < 8; i++) {
        out.push((h[i] >>> 24) & 255, (h[i] >>> 16) & 255, (h[i] >>> 8) & 255, h[i] & 255);
    }
    return out;
}

function coopPublicIp(ip) {
    var a = ip[0], b = ip[1];
    if (a === 0 || a === 10 || a === 127 || a >= 224) return false;
    if (a === 100 && (b & 0xC0) === 64) return false;
    if (a === 169 && b === 254) return false;
    if (a === 172 && (b & 0xF0) === 16) return false;
    if (a === 192 && b === 168) return false;
    if (a === 192 && b === 0 && ip[2] === 0) return false;
    if (a === 198 && (b & 0xFE) === 18) return false;
    return true;
}

// { ok: true, server, port, password } or { ok: false, error } for an invite code (ConvertFrom-InviteCode's rules).
function coopParseInvite(text) {
    var wrong = "a letter of the invite code is wrong or missing; ask the host to copy it again";
    var letters = String(text).replace(/[\s\-\.'"]/g, "").toUpperCase();
    if (!/^[A-HJ-NP-Z2-9]+$/.test(letters) || letters.length < 30) {
        return { ok: false, error: "this is not an invite code (letters A-Z and 2-9 in groups of five; paste all of it)" };
    }
    var n = Math.floor(letters.length * 5 / 8);
    if (Math.floor((n * 8 + 4) / 5) !== letters.length) {
        return { ok: false, error: wrong };
    }
    var bits = [], i, j, v;
    for (i = 0; i < letters.length; i++) {
        v = COOP_LETTERS.indexOf(letters.charAt(i));
        for (j = 4; j >= 0; j--) {
            bits.push((v >> j) & 1);
        }
    }
    for (i = n * 8; i < bits.length; i++) {
        if (bits[i]) return { ok: false, error: wrong };
    }
    var bytes = [];
    for (i = 0; i < n; i++) {
        v = 0;
        for (j = 0; j < 8; j++) {
            v = (v << 1) | bits[i * 8 + j];
        }
        bytes.push(v);
    }
    if (n < 12) return { ok: false, error: wrong };
    var body = n - 4;
    if ((bytes[0] >> 4) === 2) {
        return { ok: false, error: "this is an ANSWER code: it goes into the host's server window, not here" };
    }
    var digest = coopSha256(bytes.slice(0, body));
    for (i = 0; i < 4; i++) {
        if (digest[i] !== bytes[body + i]) return { ok: false, error: wrong };
    }
    var kind = bytes[0];
    if (kind !== 0x11 && kind !== 0x12) {
        return { ok: false, error: "the invite code is from a newer co-op version; everyone runs Update.bat" };
    }
    var bad = "the invite code does not make sense; ask the host for a new one";
    var ip = [bytes[1], bytes[2], bytes[3], bytes[4]], port = bytes[5] * 256 + bytes[6], password = "";
    if (kind === 0x11) {
        if (body !== 20 || (bytes[19] & 0x0F)) return { ok: false, error: bad };
        for (var k = 0; k < 20; k++) {
            v = 0;
            for (j = 0; j < 5; j++) {
                v = (v << 1) | bits[56 + k * 5 + j];
            }
            password += COOP_LETTERS.charAt(v);
        }
    } else {
        var len = bytes[7];
        if (body !== 8 + len || len < 1) return { ok: false, error: bad };
        for (i = 0; i < len; i++) {
            password += String.fromCharCode(bytes[8 + i]);   // the server's own passwords are ASCII
        }
    }
    if (port < 1 || /\s/.test(password)) return { ok: false, error: bad };
    if (!coopPublicIp(ip)) {
        return { ok: false, error: "the address in the invite code is not an internet address; ask the host for a new one" };
    }
    return { ok: true, server: ip.join("."), port: port, password: password };
}

// What the player gave: an invite code, or the Same network / VPN line "address:port password". { ok, server, port,
// password } or { ok: false, error }.
function coopParseJoin(text) {
    var t = coopTrim(String(text || "").split(/\r?\n/)[0]);
    if (t === "") {
        return { ok: false, error: "no invite code: put the host's invite code (or its line 'address:port password') " +
                 "as the first line of nucleus-players\\join.txt beside the game, or copy it, then press Play again" };
    }
    var m = /^(\d{1,3}(?:\.\d{1,3}){3})(?::(\d{1,5}))?\s+(\S+)$/.exec(t);
    if (m) {
        var port = m[2] ? parseInt(m[2], 10) : COOP_KIT_PORT, parts = m[1].split("."), okIp = true;
        for (var i = 0; i < 4; i++) {
            okIp = okIp && parseInt(parts[i], 10) <= 255;
        }
        if (!okIp || port < 1 || port > 65535) {
            return { ok: false, error: "'" + m[1] + (m[2] ? ":" + m[2] : "") + "' is not an address" };
        }
        return { ok: true, server: m[1], port: port, password: m[3] };
    }
    return coopParseInvite(t);
}

// True when Nucleus's setup screen has "Join a game on another PC" chosen.
function coopWantsRemote() {
    try {
        var o = Context.Options;
        return !!o && String(o["ThisPC"]) === COOP_REMOTE;
    } catch (e) {
        return false;
    }
}

// The host's code: the first line of nucleus-players\join.txt, else the clipboard.
function coopJoinText(mine) {
    var f = coopRead(coopPath(mine, "join.txt"));
    if (coopTrim(f.split(/\r?\n/)[0]) !== "") {
        return f;
    }
    try {
        return String(System.Windows.Forms.Clipboard.GetText() || "");
    } catch (e) {
        return "";
    }
}

// This game's coop.ini with no server, port or password (a bad or missing host code): if Nucleus goes on anyway, the
// game starts solo, not at the host of the last session. The player's own lines stay (the name typed in the game and the
// look, as a normal start keeps them): only the host's lines go.
function coopNoHost(inst) {
    var path = coopPath(inst, "coop.ini"), before = coopRead(path);
    var own = coopKeepKeys(before, function (k) { return k === "name" || k === "color" || k.indexOf("look_") === 0; });
    coopWrite(path, "# Join a game on another PC: no usable host code, so no server line (Nucleus handler).\r\n" +
                    (own !== "" ? own + "\r\n" : ""));
}

// A player name the game takes: up to 16 characters, no control characters ("" when none is left).
function coopCleanName(nick) {
    var n = coopTrim(String(nick || "").replace(/[\x00-\x1f\x7f]/g, ""));
    if (n.length > 16) {
        n = coopTrim(n.substring(0, 16));
    }
    return n;
}
function coopName(nick, player) {
    var n = coopCleanName(nick);
    return n === "" ? "Player " + player : n;
}

// `text` without the lines whose key (before "=") is one of `keys`, any case, spaces around it skipped.
function coopDropKeys(text, keys) {
    var lines = String(text).split(/\r?\n/), out = [];
    for (var i = 0; i < lines.length; i++) {
        var t = coopTrim(lines[i]), eq = t.indexOf("="), drop = false;
        if (eq > 0 && t.charAt(0) !== "#" && t.charAt(0) !== ";") {
            var k = coopTrim(t.substring(0, eq)).toLowerCase();
            for (var j = 0; j < keys.length; j++) {
                drop = drop || k === keys[j].toLowerCase();
            }
        }
        if (!drop) {
            out.push(lines[i]);
        }
    }
    while (out.length && coopTrim(out[out.length - 1]) === "") {
        out.pop();
    }
    return out.join("\r\n");
}

// `text`'s lines whose key passes `keep` (the key in lower case), comments and other lines left out.
function coopKeepKeys(text, keep) {
    var lines = String(text).split(/\r?\n/), out = [];
    for (var i = 0; i < lines.length; i++) {
        var t = coopTrim(lines[i]), eq = t.indexOf("=");
        if (eq > 0 && t.charAt(0) !== "#" && t.charAt(0) !== ";" && keep(coopTrim(t.substring(0, eq)).toLowerCase())) {
            out.push(t);
        }
    }
    return out.join("\r\n");
}

// What this handler wrote before (its first line says so), without that first line; "" for any other text.
// (coop.ini's first line: the module knows a Nucleus game by its start, CoopLook::NucleusWrote; keep the start.)
var COOP_WRITTEN = "# Written by the Nucleus Co-op handler (tools/nucleus/OoTCoop.js) at each start.";
function coopOwnWritten(text) {
    var t = String(text);
    if (t.indexOf(COOP_WRITTEN) !== 0) {
        return "";
    }
    return coopTrim(t.substring(COOP_WRITTEN.length).replace(/^\r?\n/, ""));
}

// coop-player.ini (a game's own lines over the kit's coop-options.ini; the module's CoopTitleMenu::PlayerKey).
var COOP_PLAYER_HEAD = "# This player's own co-op settings (controller, keyboard, look) on a PC where several games share one kit.\r\n" +
    "# Everything else is in the kit's coop-options.ini. Written by the game.\r\n";
function coopPlayerKey(k) {   // (k lower case, as coopKeepKeys passes it)
    return k === "lichii_coop_pad" || k === "lichii_coop_keyboard" || k === "lichii_coop_aim_stick" || k === "color" ||
        k.indexOf("look_") === 0;
}

// `text` with key=value set (the line replaced, else added).
function coopSetKey(text, key, value) {
    var t = coopDropKeys(text, [key]);
    return (t === "" ? "" : t + "\r\n") + key + "=" + value;
}

// FileAttributes.ReparsePoint (1024). Jint hands a CLR enum over as a number or as a wrapper; both are taken.
function coopIsLink(p) {
    var a = new System.IO.DirectoryInfo(p).Attributes;
    if (typeof a === "number") {
        return (a & 1024) !== 0;
    }
    var n = Number(a);
    if (!isNaN(n)) {
        return (n & 1024) !== 0;
    }
    return String(a.ToString ? a.ToString() : a).indexOf("ReparsePoint") >= 0;
}

// <link> made a junction to <target> (no admin needed). A real folder there is kept beside it, renamed.
function coopLinkFolder(link, target) {
    if (System.IO.Directory.Exists(link)) {
        if (coopIsLink(link)) {
            return true;
        }
        System.IO.Directory.Move(link, link + ".nucleus-" + new Date().getTime());
    }
    var cmd = System.Environment.GetEnvironmentVariable("ComSpec") || "C:\\Windows\\System32\\cmd.exe";
    Context.StartProcess(String(cmd), "/c mklink /J \"" + link + "\" \"" + target + "\"", false);
    for (var i = 0; i < 100 && !System.IO.Directory.Exists(link); i++) {
        System.Threading.Thread.Sleep(100);
    }
    return System.IO.Directory.Exists(link);
}

// 32 hex digits (a player key, a join password).
function coopNewKey() {
    return String(System.Guid.NewGuid().ToString("N"));
}

// How many coop_server.exe run on this PC now (0 when it cannot be told). A CLR array may come over with Length or
// length.
function coopServersRunning() {
    try {
        var ps = System.Diagnostics.Process.GetProcessesByName("coop_server");
        var n = ps.Length !== undefined ? ps.Length : ps.length;
        return Number(n) || 0;
    } catch (e) {
        return 0;
    }
}

// Row 508 F7: what the player reads when Windows refuses one of THIS script's own steps (a file or a junction in the
// instance folder, the instance's game exe). Nucleus's own links of the game (Game.SymlinkGame/SymlinkExe/
// SymlinkFolders) are made BEFORE Game.Play runs: Nucleus starts its utils\StartGame.exe as administrator for them
// (StartGameUtil.SymlinkGame, Process.Start with "runas", not caught), on a first start and whenever an instance
// folder is missing or empty. An antivirus that blocks StartGame.exe (it also injects DLLs, so antiviruses flag it)
// makes that Process.Start throw Win32Exception "Access is denied" even for an administrator: Nucleus's own "failed
// setting up the handler" message, which this text cannot replace (the README says the same steps for it). Game.Play's
// first log line ("Game.Play reached") tells the two apart in Nucleus's app.log (Context.Log goes to Nucleus's LogManager:
// %APPDATA%\Nucleus Coop\app.log, not debug-log.txt; collect-logs.cmd zips it as nucleus\app.log).
var coopDeniedText = "Windows refused a link or the game's start (Access is denied). Nucleus needs one of these: " +
    "1. your antivirus may block Nucleus's helper utils\\StartGame.exe (it makes the links): restore it from the " +
    "antivirus's quarantine (Windows Security > Protection history) and add the Nucleus folder and the kit folder " +
    "to its exclusions, 2. run NucleusCoop.exe as administrator, 3. Windows Security > Ransomware protection: allow " +
    "NucleusCoop.exe and longshot.exe, or turn Controlled folder access off, 4. keep the kit and Nucleus on the same " +
    "NTFS drive, 5. delete C:\\NucleusApp\\content\\OoTCoopLongshot and press Play again. Or use the kit's own " +
    "Local co-op instead: Start Squadala Local Co-op.bat (no Nucleus needed).";

// Row 508 F7: before any link or start, this player's instance folder takes a file and a junction, and its game exe
// is there. '' when all is well, else what failed (for Nucleus's log).
function coopPreflight(inst, game, exe) {
    var probe = coopPath(inst, "coop-write-test.tmp");
    try {
        System.IO.File.WriteAllText(probe, "x");
        System.IO.File.Delete(probe);
    } catch (e) {
        return "a file in " + inst + ": " + e;
    }
    var link = coopPath(inst, "coop-link-test");
    try {
        if (System.IO.Directory.Exists(link)) {
            System.IO.Directory.Delete(link, false);
        }
        if (!coopLinkFolder(link, game)) {
            return "a junction in " + inst + " (mklink /J made none)";
        }
        System.IO.Directory.Delete(link, false);
    } catch (e) {
        return "a junction in " + inst + ": " + e;
    }
    if (!System.IO.File.Exists(exe)) {
        return "the game exe " + exe + " is not there (Nucleus did not link it, or it was taken away)";
    }
    return "";
}

// A message for the player: a message box when the script may show one, and Nucleus's log either way.
function coopTell(text) {
    Context.Log("OoT Co-op: " + text);
    try {
        System.Windows.Forms.MessageBox.Show(text, "Squadala!");
    } catch (e) {
        // no Windows Forms in this script engine: the log only
    }
}

// Nucleus links the game's files into an instance folder only when it makes the folder, and the folders are kept
// (Game.KeepSymLinkOnExit). What a later build adds or replaces would be missing or old there. So at every start the
// instance takes the game folder as it is now:
// - a folder the instance lacks is linked in as a junction (always the game's current one): ngx, texts, prompts, ...;
// - a file the instance lacks, or holds as its own copy with other bytes, is copied in (Nucleus's own links already
//   show the current file);
// - a file the handler copied that the game folder no longer has is removed (listed in coop-linked.txt).
// Each player's own files and folders are never touched: what the game writes beside its exe (settings, the player
// key, the co-op options and saves list, caches, logs) and the folders Game.DirExclusions names.
// One rule for "a game writes it", with Nucleus's own lists above (Game.DirExclusions, Game.FileSymlinkExclusions,
// Game.FileSymlinkCopyInstead) and the kit's local co-op (local-coop.ps1): the logs, and every cache .bin a game
// writes (in place, or through a .tmp moved over Nucleus's link: the instance's own file then). Only image.bin and the
// shipped pipeline states are the build's own .bin files (as tools/autotest/lanes.py SHARED_FILE).
var COOP_OWN_DIRS = /^(user|nucleus-players|logs|cache|modcache|gold-race|bug-reports|local-players|playtest)$/i;
var COOP_OWN_FILES = /^(.*\.ini|player-key\.txt|language\.txt|coop-linked\.txt|coop-(?!built-from\.txt$).*\.txt|(longshot|hookshot)_log.*\.txt|control\.json|.*\.warming|.*\.tmp|(?!image\.bin$)(?!.*_shipped\.bin$).*\.bin)$/i;
function coopListed(list, name) {
    var n = String(name).toLowerCase(), i;
    for (i = 0; list && i < list.length; i++) {
        if (String(list[i]).toLowerCase() === n) {
            return true;
        }
    }
    return false;
}
function coopOwnDir(name) {
    return COOP_OWN_DIRS.test(name) || coopListed(Game.DirExclusions, name);
}
function coopOwnFile(name) {
    return COOP_OWN_FILES.test(name) || coopListed(Game.FileSymlinkExclusions, name) ||
           coopListed(Game.FileSymlinkCopyInstead, name);
}
function coopSameFile(a, b) {
    try {
        var fa = new System.IO.FileInfo(a), fb = new System.IO.FileInfo(b);
        return Number(fa.Length) === Number(fb.Length) &&
               String(fa.LastWriteTimeUtc) === String(fb.LastWriteTimeUtc);
    } catch (e) {
        return false;
    }
}
function coopFileIsLink(p) {
    try {
        var a = new System.IO.FileInfo(p).Attributes, n = Number(a);
        if (!isNaN(n)) {
            return (n & 1024) !== 0;
        }
        return String(a.ToString ? a.ToString() : a).indexOf("ReparsePoint") >= 0;
    } catch (e) {
        return false;
    }
}
function coopLinkMissing(game, inst) {
    var i, n, name, from, to;
    var dirs = System.IO.Directory.GetDirectories(game);
    n = dirs.Length !== undefined ? dirs.Length : dirs.length;
    for (i = 0; i < n; i++) {
        from = String(dirs[i]);
        name = String(System.IO.Path.GetFileName(from));
        to = coopPath(inst, name);
        if (!coopOwnDir(name) && !System.IO.Directory.Exists(to) && !System.IO.File.Exists(to)) {
            coopLinkFolder(to, from);
            Context.Log("OoT Co-op: linked the game's " + name + " folder into " + inst);
        }
    }
    var files = System.IO.Directory.GetFiles(game);
    n = files.Length !== undefined ? files.Length : files.length;
    var markFile = coopPath(inst, "coop-linked.txt");
    var marked = coopRead(markFile).replace(/\r/g, "").split("\n"), now = {}, list = "";
    for (i = 0; i < n; i++) {
        from = String(files[i]);
        name = String(System.IO.Path.GetFileName(from));
        to = coopPath(inst, name);
        if (coopOwnFile(name)) {
            continue;
        }
        now[name.toLowerCase()] = true;
        if (System.IO.File.Exists(to) && (coopFileIsLink(to) || coopSameFile(from, to))) {
            continue;   // Nucleus's link (the current file), or a copy that is current
        }
        try {
            System.IO.File.Copy(from, to, true);
            Context.Log("OoT Co-op: copied the game's " + name + " into " + inst);
            list += name + "\r\n";
        } catch (e) {
            Context.Log("OoT Co-op: could not copy " + name + " into " + inst + " (in use?): " + e);
        }
    }
    for (i = 0; i < marked.length; i++) {
        name = coopTrim(marked[i]);
        if (name === "" || coopOwnFile(name)) {
            continue;
        }
        if (now[name.toLowerCase()]) {
            if (list.indexOf(name + "\r\n") < 0) {
                list += name + "\r\n";
            }
        } else if (System.IO.File.Exists(coopPath(inst, name)) && !coopFileIsLink(coopPath(inst, name))) {
            System.IO.File.Delete(coopPath(inst, name));
            Context.Log("OoT Co-op: removed " + name + " from " + inst + " (no longer in the game folder)");
        }
    }
    coopWrite(markFile, list);
}

// Notes this player's instance folder in nucleus-players\instances.txt beside the game ("<player>=<folder>", one line
// per player, the newest start wins), so collect-logs.cmd finds every game's log (the instances are in
// Nucleus's own folder, not in the kit).
function coopNoteInstance(mine, player, inst) {
    var path = coopPath(mine, "instances.txt"), lines = coopRead(path).split(/\r?\n/), out = [];
    for (var i = 0; i < lines.length; i++) {
        if (coopTrim(lines[i]) !== "" && lines[i].indexOf(player + "=") !== 0) {
            out.push(lines[i]);
        }
    }
    out.push(player + "=" + inst);
    coopWrite(path, out.join("\r\n") + "\r\n");
}

// fix-nucleus-0144: a game of Squadala 0.14 or later (Longshot 4) cannot run under Nucleus. Its folder is
// <Squadala home>\longshot-<tag>: Longshot.exe there is the builder, which starts builds\<name>\longshot-game.exe
// itself (in a job object), so Nucleus would follow the builder (Process.HasExited: Access is denied) and not the game.
// And each local player must be a Longshot profile of its own (its own squadala\coop.ini and settings, one builder
// per profile, a profile lock against a second one): the instance folders and files below are never read there. The
// kit's own Start Squadala Local Co-op.bat does all of that. So a 0.14 game folder is told so and nothing starts.
// A 0.14 game folder: builds\ (the builder's game folders), squadala\coop-kit.txt (the module home) or the game
// program itself (longshot-game.exe). A 0.13 kit's hookshot\game has none of them.
function coopV4Game(game) {
    return System.IO.Directory.Exists(coopPath(game, "builds")) ||
           System.IO.File.Exists(coopPath(coopPath(game, "squadala"), "coop-kit.txt")) ||
           System.IO.File.Exists(coopPath(game, "longshot-game.exe"));
}
// The kit a 0.14 game names (its squadala\coop-kit.txt, else the one of the version folder two above a builds\<name>
// folder), "" when none.
function coopV4Kit(game) {
    var homes = [coopPath(game, "squadala")], up = System.IO.Path.GetDirectoryName(game);
    up = up ? System.IO.Path.GetDirectoryName(up) : null;
    if (up) {
        homes.push(coopPath(String(up), "squadala"));
    }
    for (var i = 0; i < homes.length; i++) {
        var named = coopTrim(coopRead(coopPath(homes[i], "coop-kit.txt")).split(/\r?\n/)[0]);
        if (named !== "" && System.IO.Directory.Exists(named)) {
            return named;
        }
    }
    return "";
}
var COOP_LOCAL_BAT = "Start Squadala Local Co-op.bat";
function coopV4Text(game) {
    var kit = coopV4Kit(game), bat = "", tops = kit !== "" ? [kit, String(System.IO.Path.GetDirectoryName(kit) || "")] : [];
    for (var i = 0; i < tops.length && bat === ""; i++) {
        if (tops[i] !== "" && System.IO.File.Exists(coopPath(tops[i], COOP_LOCAL_BAT))) {
            bat = coopPath(tops[i], COOP_LOCAL_BAT);
        }
    }
    return "This is a Squadala 0.14 (or later) game (" + game + "). Nucleus Co-op works only with 0.13 kits: on " +
        "0.14 the game is started by Longshot.exe and each player needs a Longshot profile of their own, which " +
        "Nucleus cannot do. Nothing is started. For split-screen on this PC, close Nucleus and start " +
        (bat !== "" ? bat : "the kit's " + COOP_LOCAL_BAT + " (in the kit folder, beside Start Squadala.bat)") +
        ": it starts 2 to 4 games, one controller each, and places the windows.";
}

// fix-nucleus-0144: Nucleus links the game into an instance folder only when it makes the folder, and the folders
// are kept (Game.KeepSymLinkOnExit). After a new kit, or the game picked again in another folder, every link there
// (longshot.exe too) still names the OLD game folder: each player would start an old game (that cannot join this
// kit's) or a half game whose files are gone. Nucleus's links cannot be made again here (they need its admin
// helper), so such an instance stops the start with what to delete. '' when every link shows the game's own file:
// a file link opens (the old target is not gone) with the game's size, a folder link opens with the game folder's
// number of files. (Own files and the handler's own copies and junctions are coopLinkMissing's.)
function coopLinkedLength(p) {
    var s = System.IO.File.OpenRead(p);
    try {
        return Number(s.Length);
    } finally {
        s.Close();
    }
}
function coopCount(list) {
    return list.Length !== undefined ? Number(list.Length) : list.length;
}
function coopStaleInstance(game, inst) {
    var i, n, name, from, to, had;
    var files = System.IO.Directory.GetFiles(game);
    n = coopCount(files);
    for (i = 0; i < n; i++) {
        from = String(files[i]);
        name = String(System.IO.Path.GetFileName(from));
        to = coopPath(inst, name);
        if (coopOwnFile(name) || !System.IO.File.Exists(to) || !coopFileIsLink(to)) {
            continue;
        }
        try {
            had = coopLinkedLength(to);
        } catch (e) {
            return name + " links to a file that is gone (" + e + ")";
        }
        if (had !== coopLinkedLength(from)) {
            return name + " links to another file (" + had + " bytes, the game's has " + coopLinkedLength(from) + ")";
        }
    }
    var dirs = System.IO.Directory.GetDirectories(game);
    n = coopCount(dirs);
    for (i = 0; i < n; i++) {
        from = String(dirs[i]);
        name = String(System.IO.Path.GetFileName(from));
        to = coopPath(inst, name);
        if (coopOwnDir(name) || !System.IO.Directory.Exists(to) || !coopIsLink(to)) {
            continue;
        }
        try {
            had = coopCount(System.IO.Directory.GetFiles(to));
        } catch (e) {
            return "the " + name + " folder links to a folder that is gone (" + e + ")";
        }
        if (had !== coopCount(System.IO.Directory.GetFiles(from))) {
            return "the " + name + " folder links to another folder (" + had + " files, the game's has " +
                   coopCount(System.IO.Directory.GetFiles(from)) + ")";
        }
    }
    return "";
}
function coopStaleText(inst, why) {
    var content = String(System.IO.Path.GetDirectoryName(inst) || inst);
    return "Nucleus's files for this game are from an earlier kit or game folder (" + inst + ": " + why + "). " +
        "Nothing is started. End this session in Nucleus, delete the folder " + content + " (it holds only links " +
        "and copies: the saves stay in the game folder and its nucleus-players folder) and press Play again: " +
        "Nucleus makes it again from this game.";
}
var coopRefusedTold = false;   // the 0.14 / stale-instance message: once per session, not once per player
function coopRefuse(text) {
    if (!coopRefusedTold) {
        coopRefusedTold = true;
        coopTell(text);
    } else {
        Context.Log("OoT Co-op: " + text);
    }
    throw new Error(text);
}

Game.Play = function () {
    var player = Context.PlayerID + 1;                  // 1 to 4
    var game = String(Context.RootInstallFolder);       // the game folder Nucleus was given
    var inst = String(System.IO.Path.GetDirectoryName(Context.ExePath));   // this player's instance folder
    // (row 508: Nucleus's own link step is done when this runs; no such line in Nucleus's app.log = it failed before)
    Context.Log("OoT Co-op: player " + player + ": Game.Play reached (Nucleus's links of the game are made): " + inst);
    // Row 508 F7: a refusal in this script's own steps (N1: Windows Security, N5: a compatibility mark) is said in
    // plain steps, not as a bare Win32Exception.
    if (coopV4Game(game)) {
        coopRefuse(coopV4Text(game));
    }
    var refused = coopPreflight(inst, game, String(Context.ExePath));
    if (refused !== "") {
        Context.Log("OoT Co-op: preflight failed: " + refused);
        coopTell(coopDeniedText);
        throw new Error(coopDeniedText);
    }
    var stale = coopStaleInstance(game, inst);
    if (stale !== "") {
        coopRefuse(coopStaleText(inst, stale));
    }
    coopRefusedTold = false;
    var mine = coopPath(game, "nucleus-players");
    System.IO.Directory.CreateDirectory(mine);
    var sessionFile = coopPath(mine, "session.txt");
    coopNoteInstance(mine, player, inst);
    var kit = coopFindKit(game);
    try {
        coopLinkMissing(game, inst);
    } catch (e) {
        Context.Log("OoT Co-op: could not link the game's newer files into " + inst + ": " + e);
    }

    var kitOptions = coopRead(kit !== "" ? coopPath(kit, "coop-options.ini") : coopPath(game, "coop-options.ini"));
    var join = coopWantsJoin(), remote = coopWantsRemote();
    // No server here when joining: nothing to close at the end (Nucleus would kill every coop_server otherwise, also a
    // Host.bat of this PC). Hosting: the session's server.
    Game.KillProcessesOnClose = join || remote ? [] : ["coop_server"];

    // The session: player 1 makes it and starts the server; the others take it.
    // session.txt: the join password, the server's address, its port (a line each).
    // Join a game on this network: no server and no session.txt (so no later start takes a stale server); each game
    // finds the host itself (coop.ini join_lan).
    if (remote && player === 1) {
        // Join a game on another PC: player 1 reads the host's code; the others take it from session.txt below.
        var joined = coopParseJoin(coopJoinText(mine));
        if (!joined.ok) {
            // Nothing is started: no session.txt (an old one must not feed the other players), the player is told, and
            // the script stops here (this game's start is abandoned; its coop.ini has no host line).
            coopJoinFailed = true;
            if (System.IO.File.Exists(sessionFile)) {
                System.IO.File.Delete(sessionFile);
            }
            coopTell("Join a game on another PC: " + joined.error + ". Nothing is started.");
            coopNoHost(inst);
            throw new Error("Join a game on another PC: " + joined.error);
        }
        coopJoinFailed = false;
        coopSession = { password: joined.password, server: joined.server, port: joined.port, pads: 0 };
        Context.Log("OoT Co-op: joining the host at " + joined.server + ":" + joined.port + " (no server started here)");
        coopWrite(sessionFile, coopSession.password + "\r\n" + coopSession.server + "\r\n" + coopSession.port + "\r\n");
    } else if (remote && coopJoinFailed) {
        coopNoHost(inst);
        throw new Error("Join a game on another PC: no usable host code (see player 1's message)");
    } else if (join) {
        if (player === 1 || coopSession === null || coopSession.lan === undefined) {
            coopSession = { lan: coopJoinLan(kitOptions), pads: 0 };
        }
        if (player === 1) {
            if (System.IO.File.Exists(sessionFile)) {
                System.IO.File.Delete(sessionFile);
            }
            Context.Log("OoT Co-op: join a game on this network (join_lan = " + coopSession.lan + "): no server started");
        }
    } else if (!join && !remote && player !== 1 && coopHostBlocked) {
        throw new Error("Host on this PC: a co-op server was already running (see player 1's message)");
    } else if (player === 1) {
        var running = kit !== "" ? coopServersRunning() : 0;
        coopHostBlocked = false;
        if (running > 0) {
            // Another server (Host.bat, start-server.cmd, an earlier session not ended) is running. Its session may
            // have another player as host (the one left when this PC's player 1 went): a game of this session
            // joining it would be a guest there and load that host's save, not player 1's. So no game starts. The
            // server is not closed here (a friend may be playing on it).
            coopHostBlocked = true;
            coopTell("A co-op server (coop_server.exe) is already running on this PC, so nothing is started: " +
                     "this PC's games would join that session as guests, not host it. Close that server's " +
                     "window (Squadala server), end this session in Nucleus and press Play again.");
            throw new Error("Host on this PC: a co-op server is already running on this PC");
        } else if (kit !== "" && System.IO.File.Exists(coopPath(kit, "start-server.cmd"))) {
            coopSession = coopStartOnline(kit);
            Context.Log("OoT Co-op: the server window shows the relay's join code or room, and the invite code (one copied)");
        } else {
            // No kit (or one without start-server.cmd): no server; the games look for one at 127.0.0.1.
            coopSession = { password: coopNewKey(), server: "127.0.0.1", port: COOP_KIT_PORT, pads: 0 };
            Context.Log("OoT Co-op: " + (kit === "" ? "no kit above " + game + " (server\\coop_server.exe)"
                                                   : "no start-server.cmd in " + kit) + ": no server started");
        }
        coopWrite(sessionFile, coopSession.password + "\r\n" + coopSession.server + "\r\n" + coopSession.port + "\r\n");
    } else if (coopSession === null || coopSession.lan !== undefined) {
        var saved = coopRead(sessionFile).split(/\r?\n/);
        var savedServer = coopTrim(saved.length > 1 ? saved[1] : ""), savedPort = parseInt(saved[2], 10);
        coopSession = { password: coopTrim(saved[0]),
                        server: /^\d{1,3}(\.\d{1,3}){3}$/.test(savedServer) ? savedServer : "127.0.0.1",
                        port: savedPort >= 1 && savedPort <= 65535 ? savedPort : COOP_KIT_PORT, pads: 0 };
    }

    // The saves: player 1's own (the game's user folder), the others' their own folder beside the game. A guest
    // plays from its co-op save folder, filled with the host's save when it joins.
    var saves = player === 1 ? coopPath(game, "user") : coopPath(coopPath(mine, "player" + player), "user");
    System.IO.Directory.CreateDirectory(saves);
    if (!coopLinkFolder(coopPath(inst, "user"), saves)) {
        Context.Log("OoT Co-op: player " + player + ": could not link " + inst + "\\user to " + saves);
    }

    // The logs: this game's own. An instance folder made by an older handler kept a link to the game's logs folder:
    // the link goes (a non-recursive delete of a link removes the link only), the game makes its own at its start.
    var logs = coopPath(inst, "logs");
    if (System.IO.Directory.Exists(logs) && coopIsLink(logs)) {
        System.IO.Directory.Delete(logs, false);
    }

    // The player's key (the Lobby's mutes and bans follow it): player 1's own, the others' kept with their saves.
    var keyFile = player === 1 ? coopPath(game, "player-key.txt")
                               : coopPath(coopPath(mine, "player" + player), "player-key.txt");
    if (coopTrim(coopRead(keyFile)) === "") {
        coopWrite(keyFile, coopNewKey() + "\r\n");
    }
    coopWrite(coopPath(inst, "player-key.txt"), coopRead(keyFile));

    // What the player set in this game last time stays: the name typed in the game, and the look and settings the game
    // saved (coop.ini's name and look, coop-options.ini). Before, each start wrote both anew and the name went back to
    // Nucleus's nickname and the look to the kit's (a tester, 2026-11-20).
    var before = coopRead(coopPath(inst, "coop.ini"));
    var ownName = coopCleanName(coopGetKey(before, "name"));
    var ownLook = coopKeepKeys(before, function (k) { return k === "color" || k.indexOf("look_") === 0; });

    // coop.ini: the server on this PC, the session's join password, the player's name. Join mode: join_lan instead of
    // the server, port and password.
    var name = "name = " + (ownName !== "" ? ownName : coopName(Context.Nickname, player)) + "\r\n";
    coopWrite(coopPath(inst, "coop.ini"),
              COOP_WRITTEN + "\r\n" +
              (coopSession.lan !== undefined ? "join_lan = " + coopSession.lan + "\r\n" + name
                  : "server = " + coopSession.server + "\r\nport = " + coopSession.port + "\r\n" + name +
                    "password = " + coopSession.password + "\r\n") +
              (ownLook !== "" ? ownLook + "\r\n" : ""));

    // The settings. With a kit: the kit's own coop-options.ini, read by every game (coop-kit.txt names the kit), and this
    // game's coop-player.ini with only the player's own lines (the controller, the keyboard, the look: the module's
    // CoopTitleMenu::PlayerKey; it reads the kit's file with these over it and saves each line back where it belongs). So
    // a setting changed in the kit, or a new one a newer kit brings, reaches every split-screen game. Before (0.11.8 to
    // 0.11.12) each instance had a full copy of its own that went stale: its player lines are taken over once, then the
    // copy goes. No kit: the game's switches copied beside longshot.exe, as before.
    var oldCopy = coopPath(inst, "coop-options.ini"), playerFile = coopPath(inst, "coop-player.ini");
    var options;
    if (kit !== "") {
        var own = coopRead(playerFile);
        if (own === "") {
            var was = coopOwnWritten(coopRead(oldCopy));
            own = COOP_PLAYER_HEAD + coopKeepKeys(was !== "" ? was : (player === 1 ? kitOptions : ""), coopPlayerKey);
        }
        if (System.IO.File.Exists(oldCopy) && coopOwnWritten(coopRead(oldCopy)) !== "") {
            System.IO.File.Delete(oldCopy);   // (the handler's own old copy only)
        }
        options = own;
        coopWrite(coopPath(inst, "coop-kit.txt"), kit + "\r\n");
    } else {
        var ownOptions = coopOwnWritten(coopRead(oldCopy));
        options = ownOptions !== "" ? ownOptions : coopDropKeys(kitOptions, player === 1 ? [] : ["color"]);
        if (System.IO.File.Exists(playerFile)) {
            // (a kit start made it; with no kit the game reads the copy beside it alone, so its look goes in there)
            var lines = coopKeepKeys(coopRead(playerFile), coopPlayerKey).split(/\r?\n/);
            for (var li = 0; li < lines.length; li++) {
                var eq = lines[li].indexOf("=");
                if (eq > 0 && coopGetKey(options, coopTrim(lines[li].substring(0, eq))) === "") {
                    options = coopTrim(options) + "\r\n" + lines[li];
                }
            }
            System.IO.File.Delete(playerFile);
        }
    }
    options = coopTrim(coopDropKeys(options, ["LICHII_COOP_PAD", "LICHII_COOP_KEYBOARD"]));
    if (Context.IsKeyboardPlayer) {
        options = coopSetKey(options, "LICHII_COOP_PAD", "none");
        options = coopSetKey(options, "LICHII_COOP_KEYBOARD", "focus");
    } else {
        // Nucleus's number for the pad (XInput's slot + 1), else the controller players in order.
        coopSession.pads++;
        var pad = Context.GamepadId > 0 ? Context.GamepadId : coopSession.pads;
        options = coopSetKey(options, "LICHII_COOP_PAD", String(pad));
        options = coopSetKey(options, "LICHII_COOP_KEYBOARD", "off");
    }
    if (kit !== "") {
        coopWrite(playerFile, options + "\r\n");
    } else {
        coopWrite(oldCopy, COOP_WRITTEN + "\r\n" + options + "\r\n");
    }

    // Longshot's own options: in a window (Nucleus places it), no Discord status from every copy. A controller
    // player's camera is its pad's: Mouse camera "As the stick" (0), not Native (1), whose last mouse angles would be
    // put back over the right stick each frame (patch 0015 keeps a game with no mouse out of it as well). A keyboard
    // player keeps its own choice. The frame cap: the player's own (uncapped, as up to 0.11.12) unless coop-options.ini
    // local_fps = 30 or 60 gives every split-screen game the same steady one, as the kit's own local co-op
    // (scripts\local-coop.ps1): on a weak PC two to four games want more than it gives, and Windows hands the window in
    // front the bigger share, so the others get uneven leftovers and look choppy (row 83 / #245). Longshot's own cap
    // row, frame_rate_cap: -1 its 30 FPS cap, 0 the console's 60.
    var lsOptions = coopPath(inst, "longshot_options.ini");
    if (System.IO.File.Exists(lsOptions)) {
        var o = coopSetKey(coopRead(lsOptions), "fullscreen", "0");
        o = coopSetKey(o, "discord_status", "0");
        var localFps = coopGetKey(kitOptions, "local_fps");
        if (localFps === "30" || localFps === "60") {
            o = coopSetKey(o, "frame_rate_cap", localFps === "60" ? "0" : "-1");
        }
        if (!Context.IsKeyboardPlayer) {
            o = coopSetKey(o, "mouse_camera", "0");
        }
        coopWrite(lsOptions, o + "\r\n");
    }
};
