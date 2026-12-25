"""Unit tests for the problem-report intake's checks (no discord.py, no aiohttp, no network)."""

import datetime as dt
import io
import json
import random
import struct
import sys
import tempfile
import unittest
import zipfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import intake_core as intake  # noqa: E402
import report_core as core  # noqa: E402

WHEN = dt.datetime(2026, 11, 21, 18, 5, 9, tzinfo=dt.timezone.utc)
INSTALL = "0123456789abcdef0123456789abcdef"
RID = "fedcba9876543210fedcba9876543210"
REPORT = ("Squadala! problem report: 2 new problem(s) from 1 session(s)\r\n"
          "Kit: kit: Squadala-v0.11.9-windows (release v0.11.9)\r\n"
          "Addresses, names, codes and passwords are masked (as collect-logs masks them).\r\n\r\n"
          "3x [hos Presentation Thread] coop: boss: could not move into the boss room, giving up\r\n"
          "1x [hos Net] coop: net: <name> timed out | `ping` [x](http://evil)\r\n")


def make_zip(files, method=zipfile.ZIP_DEFLATED):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", method) as z:
        for name, text in files.items():
            z.writestr(name, text if isinstance(text, bytes) else text.encode("utf-8"))
    return buf.getvalue()


FIXTURES = Path(__file__).resolve().parents[3] / "tests" / "fixtures" / "player-report"
PLAYER = (FIXTURES / "upload-v1.txt").read_text(encoding="utf-8").replace("\n", "\r\n")
PICTURE = (FIXTURES / "request-v1" / "picture.png").read_bytes()
PLAYER_ID = "5f0c2a7be19d4c3f8a61d2e4b7093c15"


def png(w, h, chunks=None, ihdr=(8, 2, 0, 0, 0), pixels=None):
    """A PNG of w x h; chunks replaces the list between IHDR and IEND."""
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    if chunks is None:
        chunks = [(b"IDAT", zlib.compress(bytes(h * (1 + 3 * w)) if pixels is None else pixels, 0))]
    return (intake.PNG_SIGNATURE + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, *ihdr))
            + b"".join(chunk(k, c) for k, c in chunks) + chunk(b"IEND", b""))


def player_zip(rid=PLAYER_ID, picture=PICTURE, text=PLAYER, **more):
    files = {"problem-report.txt": text.replace(PLAYER_ID, rid)}
    if picture is not None:
        files["picture.png"] = picture
    return make_zip({**files, **more})


class HealthCheck(unittest.TestCase):
    def test_watchdog_empty_post_is_a_check(self):
        self.assertTrue(intake.is_health_check("0", None, None))
        self.assertTrue(intake.is_health_check(None, "", " "))

    def test_a_kit_upload_is_never_a_check(self):
        self.assertFalse(intake.is_health_check("100", INSTALL, RID))
        self.assertFalse(intake.is_health_check("0", INSTALL, RID))   # (an empty body with ids: a broken kit, logged)
        self.assertFalse(intake.is_health_check("100", None, None))   # (a body: someone sent something)


class Headers(unittest.TestCase):
    def ok(self, **kw):
        args = dict(method="POST", path=intake.PATH, content_type="application/zip", content_length="100",
                    install=INSTALL, report_id=RID)
        args.update(kw)
        return intake.check_headers(**args)

    def status(self, **kw):
        with self.assertRaises(intake.Refused) as c:
            self.ok(**kw)
        return c.exception.status

    def test_good(self):
        self.assertEqual(self.ok(install=INSTALL.upper(), content_type="application/zip; charset=x"), (INSTALL, RID))

    def test_refusals(self):
        self.assertEqual(self.status(path="/"), 404)
        self.assertEqual(self.status(path="/v1/problem-report/../x"), 404)
        self.assertEqual(self.status(method="GET"), 405)
        self.assertEqual(self.status(content_type="text/plain"), 415)
        self.assertEqual(self.status(content_type=None), 415)
        self.assertEqual(self.status(content_length=None), 411)
        self.assertEqual(self.status(content_length="x"), 400)
        self.assertEqual(self.status(content_length="0"), 400)
        self.assertEqual(self.status(content_length=str(intake.MAX_PLAYER_UPLOAD_BYTES + 1)), 413)
        self.assertEqual(self.status(install="not-hex"), 400)
        self.assertEqual(self.status(install=INSTALL + "0"), 400)
        self.assertEqual(self.status(report_id=""), 400)


class Zip(unittest.TestCase):
    def refused(self, data):
        with self.assertRaises(intake.Refused) as c:
            intake.check_zip(data)
        return c.exception.reason

    def test_good_zip(self):
        files = intake.check_zip(make_zip({"crash-record-1.txt": "crash\n", "problem-report.txt": REPORT}))
        self.assertEqual(list(files), ["problem-report.txt", "crash-record-1.txt"])
        self.assertIn("giving up", files["problem-report.txt"])

    def test_stored_and_bom(self):
        files = intake.check_zip(make_zip({"problem-report.txt": b"\xef\xbb\xbf" + REPORT.encode()}, zipfile.ZIP_STORED))
        self.assertTrue(files["problem-report.txt"].startswith("Squadala!"))

    def test_not_a_zip(self):
        self.assertIn("not a real zip", self.refused(b"hello"))
        self.assertIn("readable", self.refused(b"PK\x03\x04garbage"))
        self.assertIn("empty", self.refused(b""))

    def test_only_kit_names(self):
        for name in ("../problem-report.txt", "x/problem-report.txt", "crash-record-4.txt", "evil.exe",
                     "Problem-Report.txt"):
            self.assertIn("unexpected", self.refused(make_zip({"problem-report.txt": REPORT, name: "x"})), name)
        self.assertIn("no problem-report.txt", self.refused(make_zip({"crash-record-1.txt": "x"})))
        self.assertIn("files", self.refused(make_zip({"problem-report.txt": REPORT, "crash-record-1.txt": "a",
                                                      "crash-record-2.txt": "b", "crash-record-3.txt": "c",
                                                      "crash-record-1.txt ": "d"})))

    def test_not_ours(self):
        self.assertIn("not a Squadala", self.refused(make_zip({"problem-report.txt": "hello"})))

    def test_zip_bomb(self):
        bomb = make_zip({"problem-report.txt": REPORT, "crash-record-1.txt": "A" * (intake.MAX_ENTRY_BYTES * 3)})
        self.assertLess(len(bomb), intake.MAX_UPLOAD_BYTES)
        self.assertIn("too", self.refused(bomb))
        ratio = make_zip({"problem-report.txt": REPORT, "crash-record-1.txt": "A" * 100000})
        self.assertIn("ratio", self.refused(ratio))

    def test_lying_header(self):
        # The headers say the 300 KB entry holds 10 bytes: never more than that is taken, and the CRC then fails.
        data = make_zip({"problem-report.txt": REPORT, "crash-record-1.txt": bytes(300000)})
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            real = z.getinfo("crash-record-1.txt").file_size
        lied = data.replace(real.to_bytes(4, "little"), (10).to_bytes(4, "little"))
        self.assertNotEqual(lied, data)
        self.assertIn("damaged", self.refused(lied))

    def test_binary_and_bad_utf8(self):
        self.assertIn("plain text", self.refused(make_zip({"problem-report.txt": REPORT + "\x00"})))
        self.assertIn("UTF-8", self.refused(make_zip({"problem-report.txt": REPORT.encode() + b"\xff\xfe"})))

    def test_version_and_lines(self):
        self.assertEqual(intake.report_version(REPORT), "v0.11.9")
        self.assertEqual(intake.report_version("Kit: kit: oot-coop-20261121"), "oot-coop-20261121")
        self.assertIsNone(intake.report_version("no kit line"))
        # 0.14.2: the module's release wins over the kit's version at send; 'Kit at send:' is read too
        new = ("Squadala! problem report: 1\r\nKit at send: kit: Squadala-v0.14.1 (release v0.14.1)\r\n\r\n"
               "Session 1: module v0.14.0 (protocol 21)\r\nSession 2: module version not in the log\r\n"
               "Session 3: module v0.14.0 (protocol 21)\r\n\r\n1x coop: lost\r\n")
        self.assertEqual(intake.report_version(new), "v0.14.0")
        self.assertEqual(intake.module_versions(new), ["v0.14.0"])
        self.assertEqual(intake.module_versions("Session 1: module v0.14.3 (protocol 26)\nSession 2: module v0.14.2-524-g3c128043a (protocol 26)"), ["v0.14.3", "v0.14.2-524-g3c128043a"])
        self.assertEqual(intake.report_version(new.replace("module v0.14.0 (protocol 21)\r\nSession 2", "module v0.13.6 (protocol 20)\r\nSession 2", 1)), "v0.13.6+v0.14.0")
        self.assertEqual(intake.report_version("Squadala! problem report: 1\r\nKit at send: kit: Squadala-v0.14.1 (release v0.14.1)\r\n\r\nSession 1: module version not in the log\r\n"), "v0.14.1")
        lines, count = intake.problem_lines(REPORT)
        self.assertEqual(count, 2)
        self.assertTrue(lines[0].startswith("3x "))


def take(lim, install, address, player=False):
    """Both steps of one upload's rate check, as bot.py's handler takes them."""
    taken = lim.begin(install, address)
    lim.count(taken, install, player)
    return taken


class Rates(unittest.TestCase):
    def test_per_install_and_release(self):
        now = [0.0]
        lim = intake.Limits(clock=lambda: now[0])
        for i in range(intake.INSTALL_LIMIT):
            take(lim, INSTALL, f"addr{i}")
        with self.assertRaises(intake.Refused) as c:
            take(lim, INSTALL, "addr-x")
        self.assertEqual(c.exception.status, 429)
        self.assertGreater(c.exception.retry_after, 0)
        # The refusal took nothing: another install from the same address still passes.
        take(lim, RID, "addr-x")
        now[0] += intake.INSTALL_WINDOW + 1
        taken = take(lim, INSTALL, "addr-y")
        intake.Limits.release(taken)
        take(lim, INSTALL, "addr-y")

    def test_per_address(self):
        lim = intake.Limits(clock=lambda: 0.0)
        for i in range(intake.ADDRESS_LIMIT):
            take(lim, f"{i:032x}", "one-address")
        with self.assertRaises(intake.Refused):
            take(lim, "f" * 32, "one-address")

    def test_per_day(self):
        now = [0.0]
        lim = intake.Limits(clock=lambda: now[0])
        for i in range(intake.INSTALL_DAY_LIMIT):
            take(lim, INSTALL, f"a{i}")
            now[0] += intake.INSTALL_WINDOW  # an hour apart: the hourly limit never bites
        with self.assertRaises(intake.Refused):
            take(lim, INSTALL, "a-x")


    def test_player_reports_have_their_own(self):
        now = [0.0]
        lim = intake.Limits(clock=lambda: now[0])
        for i in range(intake.INSTALL_LIMIT):
            take(lim, INSTALL, None)
        for i in range(intake.PLAYER_LIMIT):         # the automatic ones used none of these
            take(lim, INSTALL, None, player=True)
        with self.assertRaises(intake.Refused) as c:
            lim.begin(INSTALL, None)                 # nothing left of either kind: refused before the body
        self.assertEqual(c.exception.status, 429)
        now[0] += intake.PLAYER_WINDOW + 1
        for i in range(intake.PLAYER_DAY_LIMIT - intake.PLAYER_LIMIT):
            take(lim, INSTALL, None, player=True)
            now[0] += intake.PLAYER_WINDOW
        with self.assertRaises(intake.Refused):
            take(lim, INSTALL, None, player=True)
        take(lim, INSTALL, None)

    def test_made_up_installs_are_not_kept(self):
        lim = intake.Limits(clock=lambda: 0.0)
        for i in range(intake.ADDRESS_LIMIT):
            take(lim, INSTALL if i < 3 else f"{i:032x}", "a")
        kept = [len(l._hits) for l in lim.install + lim.player]
        for i in range(100):
            with self.assertRaises(intake.Refused):
                lim.begin(f"{i + 1000:032x}", "a")
        self.assertEqual([len(l._hits) for l in lim.install + lim.player], kept)

    def test_a_refused_count_gives_the_sender_slots_back(self):
        lim = intake.Limits(clock=lambda: 0.0)
        for i in range(intake.PLAYER_LIMIT):
            take(lim, INSTALL, "a", player=True)
        for i in range(intake.GLOBAL_LIMIT):
            taken = lim.begin(INSTALL, "a")
            with self.assertRaises(intake.Refused):
                lim.count(taken, INSTALL, True)
            self.assertEqual(taken, [])
        take(lim, RID, "a")


class Address(unittest.TestCase):
    def test_sender(self):
        self.assertEqual(intake.sender_address("CF-Connecting-IP", {"CF-Connecting-IP": "203.0.113.9"}, "127.0.0.1"),
                         "203.0.113.9")
        self.assertEqual(intake.sender_address("X-Forwarded-For", {"X-Forwarded-For": "198.51.100.1, 10.0.0.1"}, "::1"),
                         "198.51.100.1")
        self.assertIsNone(intake.sender_address("CF-Connecting-IP", {}, "127.0.0.1"))
        self.assertIsNone(intake.sender_address("", {}, "127.0.0.1"))
        self.assertEqual(intake.sender_address("", {}, "198.51.100.7"), "198.51.100.7")

    def test_no_address_skips_that_limit(self):
        lim = intake.Limits(clock=lambda: 0.0)
        for i in range(intake.ADDRESS_LIMIT + 5):
            take(lim, f"{i:032x}", None)


class Config(unittest.TestCase):
    def test_off_and_defaults(self):
        self.assertIsNone(intake.load_intake_config(None))
        self.assertIsNone(intake.load_intake_config({"enabled": False, "port": 1}))
        self.assertEqual(intake.load_intake_config({"port": 9000}),
                         {"host": "127.0.0.1", "port": 9000, "address_header": ""})
        self.assertEqual(intake.load_intake_config({"address_header": "CF-Connecting-IP"})["address_header"],
                         "CF-Connecting-IP")

    def test_bad(self):
        for raw in ("x", {"port": "x"}, {"port": 70000}, {"address_header": "a b"}):
            with self.assertRaises(core.ConfigError):
                intake.load_intake_config(raw)

    def test_load_config_passes_intake_through(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "secrets" / "discord-bot.json"
            p.parent.mkdir()
            p.write_text(json.dumps({"token": "x" * 30, "dev_channel_id": "123", "intake": {"port": 8787}}))
            cfg = core.load_config(p)
            self.assertEqual(cfg["intake_raw"], {"port": 8787})


class Save(unittest.TestCase):
    def setUp(self):
        self._td = tempfile.TemporaryDirectory()
        self.dir = Path(self._td.name)
        self.tracker = self.dir / "player-reports.md"
        self.tracker.write_text("# t\n\n| # | a | b | c | d | e | f | g |\n|---|---|---|---|---|---|---|---|\n"
                                "| 209 | x | y | z | r | NEW (bot) | - | - |\n", encoding="utf-8")

    def tearDown(self):
        self._td.cleanup()

    def test_filed_as_new_auto_quoted(self):
        data = make_zip({"problem-report.txt": REPORT, "crash-record-1.txt": "Exception 0xc0000005\n"})
        files = intake.check_zip(data)
        number, folder = intake.save_upload(self.dir / "player-logs", self.tracker, WHEN, INSTALL, RID, data, files)
        self.assertEqual(number, 210)
        self.assertEqual(folder.name, "auto-01234567-20261121-180509")
        self.assertEqual((folder / "problem-report.zip").read_bytes(), data)
        row = self.tracker.read_text(encoding="utf-8").splitlines()[-1]
        self.assertTrue(row.startswith("| 210 | 11-21 18:05 UTC (kit auto-send) | auto-01234567 | v0.11.9 | "))
        self.assertIn("| NEW (auto) |", row)
        self.assertIn(core.UNTRUSTED_LABEL + ": `", row)
        self.assertIn("1 crash record(s)", row)
        self.assertEqual(row.count("|"), 9)          # the player's | became /
        self.assertNotIn("`ping`", row)              # backticks cannot close the code span
        desc = (folder / "description.txt").read_text(encoding="utf-8")
        self.assertIn("Report #210", desc)
        self.assertIn(f"{core.UNTRUSTED_LABEL} (crash-record-1.txt):\n```text\nException", desc)
        self.assertEqual(desc.count("```"), 4)

    def test_dev_post(self):
        text = intake.dev_post_text(intake.check_zip(make_zip({"problem-report.txt": REPORT})))
        self.assertNotIn("`", text)
        self.assertIn("giving up", text)

    def test_seen_ids(self):
        p = self.dir / "player-logs" / "auto-intake.json"
        seen = intake.SeenIds(p)
        self.assertNotIn(RID, seen)
        seen.add(RID)
        self.assertIn(RID, intake.SeenIds(p))
        p.write_text("not json")
        self.assertNotIn(RID, intake.SeenIds(p))


RID2 = "00112233445566778899aabbccddeeff"
NOTE_ID = "aaaabbbbccccddddeeeeffff00001111"
OTHER_INSTALL = "ffffffffffffffffffffffffffffffff"
TRACKER_HEAD = ("# t\n\n| # | a | b | c | d | e | f | g |\n|---|---|---|---|---|---|---|---|\n"
                "| 209 | x | y | z | r | NEW (bot) | - | - |\n")


def note_zip(target, *lines):
    text = (f"Squadala! problem report: player note for report {target}\r\n"
            "Kit: kit: Squadala-v0.14.1-windows (release v0.14.1)\r\n"
            "Addresses, names, codes and passwords are masked (as collect-logs masks them).\r\n\r\n")
    text += "".join(f"Note: {l}\r\n" for l in lines)
    return make_zip({"problem-report.txt": text})


class Notes(unittest.TestCase):
    """Player notes (design-auto-report-description-0141 section 4.4): a 2nd upload that joins its report's row."""

    def setUp(self):
        self._td = tempfile.TemporaryDirectory()
        self.dir = Path(self._td.name)
        self.logs = self.dir / "player-logs"
        self.tracker = self.dir / "player-reports.md"
        self.tracker.write_bytes(b"\xef\xbb\xbf" + TRACKER_HEAD.encode())
        self.seen = intake.SeenIds(self.logs / "auto-intake.json")

    def tearDown(self):
        self._td.cleanup()

    def file(self, data, rid, install=INSTALL, seen=None):
        return intake.file_upload(self.logs, self.tracker, seen or self.seen, WHEN, install, rid, data,
                                  intake.check_zip(data))

    def report(self):
        got = self.file(make_zip({"problem-report.txt": REPORT, "crash-record-1.txt": "Exception\n"}), RID)
        self.assertEqual((got["kind"], got["number"]), ("report", 210))
        return got

    def rows(self):
        return [l for l in self.tracker.read_text(encoding="utf-8-sig").splitlines() if l.startswith("| 2")]

    def test_parse_note(self):
        target, note = intake.parse_note(intake.check_zip(note_zip(RID, "It froze when", "  my friend joined.")))
        self.assertEqual((target, note), (RID, "It froze when my friend joined."))
        self.assertIsNone(intake.parse_note(intake.check_zip(make_zip({"problem-report.txt": REPORT}))))
        # The header must be the first line, exactly; a note beside crash records is not a note.
        bad = make_zip({"problem-report.txt": "Squadala! problem report: player note for report xyz\nNote: a\n"})
        self.assertIsNone(intake.parse_note(intake.check_zip(bad)))
        both = make_zip({"problem-report.txt": f"Squadala! problem report: player note for report {RID}\nNote: a\n",
                         "crash-record-1.txt": "x"})
        self.assertIsNone(intake.parse_note(intake.check_zip(both)))
        self.assertEqual(intake.parse_note(intake.check_zip(note_zip(RID)))[1], "(empty note)")

    def test_note_joins_its_row_and_description(self):
        rep = self.report()
        got = self.file(note_zip(RID, "Crashed opening the door."), NOTE_ID)
        self.assertEqual((got["kind"], got["number"]), ("joined", 210))
        rows = self.rows()
        self.assertEqual(len(rows), 2)                       # no new row
        self.assertTrue(rows[1].endswith(" Player note (untrusted): `Crashed opening the door.` | NEW (auto) | - | - |"),
                        rows[1])
        self.assertIn("(logs: player-logs/auto-01234567-20261121-180509)", rows[1])
        self.assertEqual(rows[1].count("|"), 9)
        desc = (rep["folder"] / "description.txt").read_text(encoding="utf-8")
        self.assertIn(f"{core.UNTRUSTED_LABEL} (player note):\n```text\nCrashed opening the door.\n```", desc)
        self.assertIn(f"(upload id {NOTE_ID})", desc)
        self.assertEqual(len([d for d in self.logs.glob("auto-*") if d.is_dir()]), 1)   # no folder for the note
        self.assertTrue(self.tracker.read_bytes().startswith(b"\xef\xbb\xbf"))
        # The ids survive a restart: a resend of the note is a duplicate.
        again = intake.SeenIds(self.logs / "auto-intake.json")
        self.assertEqual(self.file(note_zip(RID, "x"), NOTE_ID, seen=again)["kind"], "duplicate")

    def test_second_note_is_duplicate(self):
        self.report()
        self.assertEqual(self.file(note_zip(RID, "first"), NOTE_ID)["kind"], "joined")
        got = self.file(note_zip(RID, "second"), RID2)
        self.assertEqual(got["kind"], "duplicate")
        self.assertNotIn("second", self.tracker.read_text(encoding="utf-8-sig"))
        self.assertIn(RID2, intake.SeenIds(self.logs / "auto-intake.json"))

    def test_unknown_id_is_a_new_row(self):
        got = self.file(note_zip(RID, "It broke."), NOTE_ID)
        self.assertEqual((got["kind"], got["number"]), ("note-row", 210))
        row = self.rows()[-1]
        self.assertTrue(row.startswith("| 210 | 11-21 18:05 UTC (kit auto-send) | auto-01234567 | v0.14.1 | "
                                       "Player note for a report the bot does not have. "
                                       f"{core.UNTRUSTED_LABEL}: `It broke.`"), row)
        self.assertIn("(logs: player-logs/auto-01234567-20261121-180509)", row)
        # Its report arriving late still makes its own row; a 2nd note for it is a duplicate.
        self.assertEqual(self.file(make_zip({"problem-report.txt": REPORT}), RID)["number"], 211)
        self.assertEqual(self.file(note_zip(RID, "again"), RID2)["kind"], "duplicate")

    def test_other_install_is_a_new_row(self):
        self.report()
        got = self.file(note_zip(RID, "not mine"), NOTE_ID, install=OTHER_INSTALL)
        self.assertEqual((got["kind"], got["number"]), ("note-row", 211))
        self.assertNotIn("Player note (untrusted)", self.rows()[1])
        self.assertIn("auto-ffffffff", self.rows()[2])

    def test_moved_row_is_a_new_row_naming_it(self):
        self.report()
        text = self.tracker.read_text(encoding="utf-8-sig").replace("| 210 |", "| moved |")
        self.tracker.write_text(text, encoding="utf-8")
        got = self.file(note_zip(RID, "hi"), NOTE_ID)
        self.assertEqual((got["kind"], got["number"]), ("note-row", 210))
        self.assertIn("Player note for auto report #210 (its row was not found)", self.rows()[-1])

    def test_note_lines_are_not_problem_lines(self):
        self.report()
        self.file(note_zip(RID, "3x crash", "12x [hos Net] coop: boom"), NOTE_ID)
        row = self.rows()[1]
        self.assertIn("(2 problem line(s), 1 crash record(s))", row)
        self.assertIn("Player note (untrusted): `3x crash 12x [hos Net] coop: boom`", row)
        files = intake.check_zip(note_zip(RID, "3x crash"))
        self.assertEqual(intake.problem_lines(files["problem-report.txt"]), ([], 0))
        self.assertEqual(intake.dev_post_text(files), "(no problem lines)")

    def test_backticks_pipes_newlines(self):
        self.report()
        self.file(note_zip(RID, "a `code` | b", "```", "[x](http://evil)"), NOTE_ID)
        row = self.rows()[1]
        self.assertEqual(row.count("|"), 9)
        self.assertEqual(row.count("`"), 4)                    # the report's span + the note's span, nothing else
        self.assertIn("`a 'code' / b ''' [x](http://evil)`", row)
        desc = (self.logs / "auto-01234567-20261121-180509" / "description.txt").read_text(encoding="utf-8")
        self.assertEqual(desc.count("```"), 6)                 # 2 blocks of the report + the note's
        # A raw newline inside a Note: line cannot happen (lines are split), but a CR alone or tab is folded.
        self.assertEqual(intake.parse_note({"problem-report.txt": f"Squadala! problem report: player note for report {RID}\n"
                                                                  "Note: a\tb\x0bc\n"})[1], "a b c")

    def test_cap_500_and_cell_300(self):
        self.report()
        long = ("word " * 300).strip()
        note = intake.parse_note(intake.check_zip(note_zip(RID, long)))[1]
        self.assertLessEqual(len(note), intake.NOTE_LIMIT)
        self.assertTrue(note.endswith("..."))
        self.file(note_zip(RID, long), NOTE_ID)
        cell = self.rows()[1].split("Player note (untrusted): `")[1].split("`")[0]
        self.assertLessEqual(len(cell), intake.NOTE_CELL_LIMIT)
        desc = (self.logs / "auto-01234567-20261121-180509" / "description.txt").read_text(encoding="utf-8")
        self.assertIn(note, desc)

    def test_report_rows_unchanged(self):
        """An upload without a note header makes exactly the row it made before notes existed."""
        for files in ({"problem-report.txt": REPORT, "crash-record-1.txt": "Exception\n"},
                      {"problem-report.txt": REPORT.replace("2 new problem(s)", "player note for report " + RID)}):
            data = make_zip(files)
            when = WHEN
            want = intake.format_row(210, when, INSTALL, "v0.11.9", intake.check_zip(data),
                                     "player-logs/auto-01234567-20261121-180509")
            with tempfile.TemporaryDirectory() as td:
                tracker = Path(td) / "t.md"
                tracker.write_text(TRACKER_HEAD, encoding="utf-8")
                seen = intake.SeenIds(Path(td) / "player-logs" / "auto-intake.json")
                got = intake.file_upload(Path(td) / "player-logs", tracker, seen, when, INSTALL, RID, data,
                                         intake.check_zip(data))
                self.assertEqual(got["kind"], "report")
                self.assertEqual(tracker.read_text(encoding="utf-8"), TRACKER_HEAD + want + "\n")
        self.assertIn("| 210 | 11-21 18:05 UTC (kit auto-send) | auto-01234567 | v0.11.9 | Auto problem report "
                      "(2 problem line(s), 1 crash record(s)). ", intake.format_row(
                          210, WHEN, INSTALL, "v0.11.9",
                          intake.check_zip(make_zip({"problem-report.txt": REPORT, "crash-record-1.txt": "x"})), "r"))

    def test_seen_ids_old_file_and_caps(self):
        p = self.logs / "auto-intake.json"
        p.parent.mkdir(parents=True)
        p.write_text(json.dumps({"seen": [RID]}))
        old = intake.SeenIds(p)
        self.assertIn(RID, old)
        self.assertIsNone(old.row(RID))                        # an old id: a note for it makes a new row
        p.write_text(json.dumps({"seen": [RID], "rows": {RID: [5, "../../etc", "01234567"],
                                                         RID2: [6, "auto-01234567-20261121-180509", "01234567"]}}))
        self.assertIsNone(intake.SeenIds(p).row(RID))          # not a folder save_upload makes
        self.assertIsNone(intake.SeenIds(p).row(RID2))         # not in "seen"
        seen = intake.SeenIds(p)
        old_cap = intake.SEEN_KEPT
        intake.SEEN_KEPT = 3
        try:
            for i in range(5):
                seen.add(f"{i:032x}", i, f"auto-01234567-20261121-18050{i}", INSTALL, note_for=f"{i + 100:032x}")
        finally:
            intake.SEEN_KEPT = old_cap
        raw = json.loads(p.read_text())
        self.assertEqual(len(raw["seen"]), 3)
        self.assertEqual(sorted(raw["rows"]), sorted(raw["seen"]))
        self.assertEqual(len(raw["noted"]), 3)
        self.assertEqual(intake.SeenIds(p).row(f"{4:032x}"), (4, "auto-01234567-20261121-180504", "01234567"))


class PlayerZip(unittest.TestCase):
    def refused(self, data):
        with self.assertRaises(intake.Refused) as c:
            intake.check_zip(data)
        return c.exception.reason

    def test_golden(self):
        files = intake.check_zip(player_zip())
        self.assertEqual(list(files), ["problem-report.txt", "picture.png"])
        self.assertEqual(files["picture.png"], PICTURE)
        p = intake.parse_player(files)
        self.assertEqual((p["id"], p["kind"], p["scene"], p["version"]), (PLAYER_ID, "door", "Deku Tree", "0.15.3"))
        self.assertTrue(p["said"].startswith("I was in the boss hall with <name>."))
        self.assertEqual(p["session"], "guest, 2 players, slot 1, seed no")
        self.assertEqual(list(intake.check_zip(player_zip(picture=None))), ["problem-report.txt"])

    def test_picture_only_with_the_player_header(self):
        self.assertIn("unexpected", self.refused(make_zip({"problem-report.txt": REPORT, "picture.png": PICTURE})))
        self.assertIn("unexpected", self.refused(player_zip(**{"crash-record-1.txt": "x"})))

    def test_big_and_dark_pictures_pass(self):
        noise = random.Random(1).randbytes(360 * 1921)
        rows = b"".join(b"\0" + noise[i * 1921 + 1:(i + 1) * 1921] for i in range(360))
        for picture in (png(640, 360), png(640, 360, pixels=rows)):   # (all black: 1000x smaller; noise: not at all)
            data = player_zip(picture=picture)
            self.assertLessEqual(len(data), intake.MAX_PLAYER_UPLOAD_BYTES)
            self.assertIn("picture.png", intake.check_zip(data))

    def test_a_repeated_log_line_passes(self):
        intake.check_zip(player_zip(text=PLAYER + "[hos host] coop: the same line\r\n" * 2500))

    def test_bad_pictures(self):
        good = zlib.compress(bytes(2 * 7), 0)
        for why, data in {
                "not a PNG": b"GIF89a" + PICTURE, "size": png(641, 1), "format": png(2, 2, ihdr=(8, 6, 0, 0, 0)),
                "chunks": png(2, 2, [(b"tEXt", b"a"), (b"IDAT", good)]), "cut off": PICTURE[:-3],
                "damaged": PICTURE[:-20] + bytes([PICTURE[-20] ^ 1]) + PICTURE[-19:]}.items():
            self.assertIn(why, self.refused(player_zip(picture=data)), why)
        self.assertIn("size", self.refused(player_zip(picture=png(1, 361))))
        self.assertIn("chunks", self.refused(player_zip(picture=png(2, 2, []))))              # no IDAT
        self.assertIn("damaged", self.refused(player_zip(picture=png(2, 2, pixels=bytes(15)))))  # a byte too many
        self.assertIn("damaged", self.refused(player_zip(picture=png(2, 2, pixels=bytes(13)))))
        self.assertIn("damaged", self.refused(player_zip(picture=png(2, 2, [(b"IDAT", good + b"hidden")]))))
        self.assertIn("damaged", self.refused(player_zip(picture=png(2, 2, pixels=bytes(790 * 1024)))))
        self.assertIn("too big", self.refused(player_zip(picture=png(2, 2, pixels=bytes(801 * 1024)))))
        self.assertIn("bad picture", self.refused(player_zip(picture=PICTURE + b"more")))

    def test_other_uploads_keep_256_kb(self):
        big = make_zip({"problem-report.txt": REPORT, **{f"crash-record-{i}.txt": "x" * 100000 for i in (1, 2, 3)}},
                       zipfile.ZIP_STORED)
        self.assertLess(len(big), intake.MAX_PLAYER_UPLOAD_BYTES)
        with self.assertRaises(intake.Refused) as c:
            intake.check_zip(big)
        self.assertEqual(c.exception.status, 413)

    def test_fields_from_a_stranger(self):
        head = f"Squadala! problem report: player report {PLAYER_ID}\n"
        p = intake.parse_player({"problem-report.txt": head})
        self.assertEqual((p["kind"], p["said"], p["version"], p["scene"]), ("other", "(nothing typed)", None, "-"))
        p = intake.parse_player({"problem-report.txt": head + "Kind: <b>x\nSaid: a\nKind: boss\nSaid: b\nLog: 1\nSaid: c\n"})
        self.assertEqual((p["kind"], p["said"]), ("other", "a b"))
        p = intake.parse_player({"problem-report.txt": head + "Kit at send: kit: x (release v0.15.3)      Module: ?\n"})
        self.assertEqual(p["version"], "v0.15.3")
        self.assertIsNone(intake.parse_player({"problem-report.txt": REPORT}))
        self.assertIsNone(intake.parse_player({"problem-report.txt": REPORT + head}))   # only the first line counts


class PlayerReports(unittest.TestCase):
    def setUp(self):
        self._td = tempfile.TemporaryDirectory()
        self.dir = Path(self._td.name)
        self.logs = self.dir / "player-logs"
        self.tracker = self.dir / "player-reports.md"
        self.tracker.write_text(TRACKER_HEAD, encoding="utf-8")
        self.seen = intake.SeenIds(self.logs / "auto-intake.json")

    def tearDown(self):
        self._td.cleanup()

    def file(self, data, rid, minutes=0, install=INSTALL):
        return intake.file_upload(self.logs, self.tracker, self.seen, WHEN + dt.timedelta(minutes=minutes), install, rid,
                                  data, intake.check_zip(data))

    def rows(self):
        return [l for l in self.tracker.read_text(encoding="utf-8").splitlines() if core._ROW_RE.match(l)]

    def test_filed_first_with_the_picture_beside(self):
        auto = make_zip({"problem-report.txt": REPORT})
        self.file(auto, RID)
        got = self.file(player_zip(), PLAYER_ID, 1)
        self.file(auto, "a" * 32, 2)
        self.assertEqual((got["kind"], got["number"]), ("player", 211))
        rows = self.rows()
        self.assertTrue(rows[0].startswith("| 211 |"))
        self.assertIn("| NEW (player) |", rows[0])
        self.assertIn("Player report from the game (door). " + core.UNTRUSTED_LABEL + ": `I was in the boss hall", rows[0])
        self.assertIn("`Deku Tree, room 3, at 120 -40 2210", rows[0])
        self.assertIn(f"(picture: picture.png) (logs: player-logs/{got['folder'].name})", rows[0])
        self.assertEqual(rows[0].count("|"), 9)
        self.assertTrue(rows[-1].startswith("| 212 |"))          # the automatic ones still go to the end
        self.assertEqual((got["folder"] / "picture.png").read_bytes(), PICTURE)
        desc = (got["folder"] / "description.txt").read_text(encoding="utf-8")
        self.assertIn("Report #211", desc)
        self.assertIn("picture.png: 218 bytes, saved beside", desc)
        self.assertEqual(self.file(player_zip(), PLAYER_ID, 3)["kind"], "duplicate")

    def test_another_players_report_joins_the_one_it_names(self):
        first = self.file(player_zip(), PLAYER_ID)
        self.seen = intake.SeenIds(self.seen.path)                # (a bot restart between them)
        beside = PLAYER.replace("About: -", "About: " + PLAYER_ID)
        self.assertNotEqual(beside, PLAYER)
        # player_zip would put the new id in About too, so the header alone is changed here
        def upload(rid, text, kind="boss"):
            text = text.replace("player report " + PLAYER_ID, "player report " + rid).replace("Kind: door", "Kind: " + kind)
            return make_zip({"problem-report.txt": text, "picture.png": PICTURE})
        other = "9" * 32
        got = self.file(upload("b" * 32, beside), "b" * 32, 60, install=other)   # (another kind, an hour later)
        self.assertEqual((got["kind"], got["number"], got["folder"]), ("player-joined", first["number"], first["folder"]))
        self.assertEqual(len(self.rows()), 2)
        self.assertIn(f"+1 from another player (auto-{intake.install_tag(other)}) at ", self.rows()[0])
        self.assertIn("(picture: picture-2.png)", self.rows()[0])
        self.assertEqual(self.rows()[0].count("|"), 9)
        self.assertIn("One more from another player in that game", (first["folder"] / "description.txt").read_text(encoding="utf-8"))
        # one that names the second's id is in the same row too
        third = self.file(upload("c" * 32, PLAYER.replace("About: -", "About: " + "b" * 32)), "c" * 32, 61, install="8" * 32)
        self.assertEqual(third["number"], first["number"])
        # a report the bot does not have, or no id at all: a row of its own
        for rid, about in (("d" * 32, "e" * 32), ("f" * 32, "../x")):
            new = self.file(upload(rid, PLAYER.replace("About: -", "About: " + about)), rid, 62, install=rid)
            self.assertEqual(new["kind"], "player")

    def test_same_place_and_kind_joins(self):
        first = self.file(player_zip(), PLAYER_ID)
        self.seen = intake.SeenIds(self.seen.path)                # (a bot restart between them)
        again = self.file(player_zip("b" * 32, text=PLAYER.replace("I was in", "Again | `in`")), "b" * 32, 10)
        self.assertEqual((again["kind"], again["number"], again["folder"]), ("player-joined", first["number"], first["folder"]))
        self.assertEqual(len(self.rows()), 2)
        self.assertIn("+1 at 11-21 18:15 UTC. " + core.UNTRUSTED_LABEL + ": `Again / 'in' the boss hall", self.rows()[0])
        self.assertIn("(picture: picture-2.png)", self.rows()[0])
        self.assertEqual(self.rows()[0].count("|"), 9)
        self.assertEqual(sorted(p.name for p in first["folder"].iterdir()),
                         ["description.txt", "picture-2.png", "picture.png", "problem-report-2.zip", "problem-report.zip"])
        self.assertIn("(report id " + "b" * 32, (first["folder"] / "description.txt").read_text(encoding="utf-8"))
        self.assertEqual(self.seen.row("b" * 32)[0], first["number"])

    def test_what_does_not_join(self):
        self.file(player_zip(), PLAYER_ID)
        for i, (data, minutes, install) in enumerate([
                (PLAYER.replace("Kind: door", "Kind: enemy"), 1, INSTALL),
                (PLAYER.replace("Where: Deku Tree", "Where: Kokiri Forest"), 2, INSTALL),
                (PLAYER, 3, RID),
                (PLAYER, 31, INSTALL)]):
            rid = f"{i + 1:032x}"
            self.assertEqual(self.file(player_zip(rid, text=data), rid, minutes, install)["kind"], "player", i)

    def test_a_moved_row_gets_a_new_one(self):
        first = self.file(player_zip(), PLAYER_ID)
        self.tracker.write_text(TRACKER_HEAD, encoding="utf-8")
        got = self.file(player_zip("b" * 32), "b" * 32, 1)
        self.assertEqual(got["kind"], "player")
        self.assertEqual(sorted(p.name for p in first["folder"].iterdir()),
                         ["description.txt", "picture.png", "problem-report.zip"])

    def test_wrong_id_and_post(self):
        with self.assertRaises(intake.Refused):
            self.file(player_zip(), RID)
        text = intake.player_post_text(intake.check_zip(player_zip(text=PLAYER.replace("I was", "```I was"))))
        self.assertNotIn("`", text)
        self.assertTrue(text.startswith("Kind: door\nWhere: Deku Tree"))


try:
    import aiohttp  # noqa: F401
    import discord  # noqa: F401
    HAVE_BOT_LIBS = True
except ImportError:
    HAVE_BOT_LIBS = False


@unittest.skipUnless(HAVE_BOT_LIBS, "aiohttp + discord.py not installed (the bot's own venv has them)")
class HandlerOnLoopback(unittest.IsolatedAsyncioTestCase):
    """bot.py's handle_intake on a real 127.0.0.1 port: report, then its note joins it and gives its rate slots back."""

    async def asyncSetUp(self):
        import asyncio
        import types
        from aiohttp import web
        import bot
        self._td = tempfile.TemporaryDirectory()
        d = Path(self._td.name)
        (d / "player-reports.md").write_text(TRACKER_HEAD, encoding="utf-8")
        self.posts = []
        fake = types.SimpleNamespace(
            intake_cfg={"address_header": ""}, intake_limits=intake.Limits(), lock=asyncio.Lock(),
            intake_seen=intake.SeenIds(d / "player-logs" / "auto-intake.json"), logs_dir=d / "player-logs",
            tracker=d / "player-reports.md")

        async def post_auto(number, *a):
            self.posts.append(("report", number))

        async def post_note(title, *a):
            self.posts.append(("note", title))

        async def post_player(title, *a):
            self.posts.append(("player", title))
        fake.post_auto_to_dev, fake.post_note_to_dev, fake.post_player_to_dev = post_auto, post_note, post_player
        self.fake, self.dir = fake, d
        app = web.Application(client_max_size=intake.MAX_PLAYER_UPLOAD_BYTES + 1024)

        async def handler(req):
            return await bot.ReportBot.handle_intake(fake, req)
        app.router.add_route("*", "/{tail:.*}", handler)
        self.runner = web.AppRunner(app, access_log=None)
        await self.runner.setup()
        site = web.TCPSite(self.runner, "127.0.0.1", 0)
        await site.start()
        self.url = f"http://127.0.0.1:{site._server.sockets[0].getsockname()[1]}{intake.PATH}"

    async def asyncTearDown(self):
        await self.runner.cleanup()
        self._td.cleanup()

    async def send(self, session, data, rid):
        async with session.post(self.url, data=data, headers={
                "Content-Type": "application/zip", "X-Squadala-Install": INSTALL, "X-Squadala-Report": rid}) as r:
            return r.status, await r.json()

    async def test_report_then_note(self):
        import aiohttp
        async with aiohttp.ClientSession() as s:
            self.assertEqual(await self.send(s, make_zip({"problem-report.txt": REPORT}), RID), (200, {"ok": True, "report": 210}))
            # 3 more notes than the hourly limit would allow if joined notes were counted.
            self.assertEqual(await self.send(s, note_zip(RID, "it froze"), NOTE_ID), (200, {"ok": True, "report": 210}))
            for i in range(intake.INSTALL_LIMIT + 2):
                status, body = await self.send(s, note_zip(RID, "again"), f"{i:032x}")
                self.assertEqual((status, body.get("duplicate")), (200, True))
            for i in range(intake.INSTALL_LIMIT - 1):
                status, _ = await self.send(s, make_zip({"problem-report.txt": REPORT}), f"{i + 50:032x}")
                self.assertEqual(status, 200)
            status, body = await self.send(s, make_zip({"problem-report.txt": REPORT}), f"{99:032x}")
            self.assertEqual(status, 429)                      # the 4/h limit still holds for reports
        self.assertEqual(self.posts[:2], [("report", 210), ("note", "Player note for auto report #210")])
        rows = [l for l in self.fake.tracker.read_text(encoding="utf-8").splitlines() if l.startswith("| 2")]
        self.assertIn("Player note (untrusted): `it froze`", rows[1])
        self.assertEqual(len(rows), 1 + intake.INSTALL_LIMIT)

    async def test_player_reports(self):
        import aiohttp
        async with aiohttp.ClientSession() as s:
            auto = make_zip({"problem-report.txt": REPORT})
            for i in range(intake.INSTALL_LIMIT):
                self.assertEqual((await self.send(s, auto, f"{i:032x}"))[0], 200)
            self.assertEqual((await self.send(s, auto, "e" * 32))[0], 429)
            first = 210 + intake.INSTALL_LIMIT
            noise = random.Random(1).randbytes(360 * 1920)
            big = png(640, 360, pixels=b"".join(b"\0" + noise[i * 1920:(i + 1) * 1920] for i in range(360)))
            self.assertEqual(await self.send(s, player_zip(picture=big), PLAYER_ID), (200, {"ok": True, "report": first}))
            self.assertEqual(await self.send(s, player_zip("b" * 32), "b" * 32), (200, {"ok": True, "report": first}))
            self.assertEqual((await self.send(s, player_zip("c" * 32, picture=b"x"), "c" * 32))[0], 422)   # (slot given back)
            self.assertEqual((await self.send(s, player_zip("c" * 32), "c" * 32))[0], 200)
            status, body = await self.send(s, player_zip("d" * 32), "d" * 32)
            self.assertEqual(status, 429)
            self.assertGreater(body["retry_after"], 0)
        self.assertEqual(self.posts[-3:], [("player", f"Player report #{first}")] + [("player", f"Player report #{first} (+1)")] * 2)

    async def test_the_dev_post_holds_no_picture(self):
        import types
        import bot
        sent = []

        class Channel:
            async def send(self, **kw):
                sent.append(kw)
        fake = types.SimpleNamespace(cfg={"dev_channel_id": 1}, get_channel=lambda _id: Channel())
        await bot.ReportBot.post_player_to_dev(fake, "Player report #1", WHEN, INSTALL, intake.check_zip(player_zip()), "player-logs/x")
        self.assertEqual([f.filename for f in sent[0]["files"]], ["problem-report.txt"])
        self.assertNotIn(b"PNG", sent[0]["files"][0].fp.read())
        self.assertIn("Said: I was in the boss hall", sent[0]["embed"].description)


if __name__ == "__main__":
    unittest.main()
