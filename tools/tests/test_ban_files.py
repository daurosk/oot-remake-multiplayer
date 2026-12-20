"""design-perma-ban-0144: the ban files go with the player and never into a report.

player-id.txt (the player's id secret), coop-host-key.txt (the host's private key), coop-banlist.txt and coop-known.txt
are the player's own files: they are carried to a new Longshot version (longshot-install.ps1/.sh), kept as the player's
in a 0.13 folder (kit-paths.ps1) and each local co-op game has its own (OoTCoop.js). collect-logs copies named files
only: none of these (nor player-key.txt) may be named there, so a log bundle never holds a key, an id or the list."""
import os
import re
import unittest

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
FILES = ("player-id.txt", "coop-host-key.txt", "coop-banlist.txt", "coop-known.txt")
KIT = os.path.join(ROOT, "tools", "release", "kit")


def read(*parts):
    with open(os.path.join(ROOT, *parts), encoding="utf-8") as f:
        return f.read()


class BanFiles(unittest.TestCase):
    def test_carried_and_kept_apart(self):
        ps1 = read("tools", "release", "kit", "scripts", "longshot-install.ps1")
        ps1_list = re.search(r"\$script:SquadalaPlayerFiles = @\(([^)]*)\)", ps1, re.S).group(1)
        sh = read("tools", "release", "kit", "linux-longshot", "scripts", "longshot-install.sh")
        sh_list = re.search(r"SQUADALA_PLAYER_FILES='([^']*)'", sh).group(1).split()
        v3 = re.search(r"\$script:KitV3PlayerFiles = @\(([^)]*)\)", read("tools", "release", "kit", "scripts", "kit-paths.ps1"), re.S).group(1)
        js = re.search(r"Game\.FileSymlinkExclusions = \[([^\]]*)\]", read("tools", "nucleus", "OoTCoop.js"), re.S).group(1)
        for name in FILES:
            self.assertIn("'%s'" % name, ps1_list, name)
            self.assertIn(name, sh_list, name)
            self.assertIn("'%s'" % name, v3, name)
            self.assertIn('"%s"' % name, js, name)

    def test_never_in_a_log_bundle(self):
        found = []
        for top, _dirs, files in os.walk(KIT):
            for f in files:
                if f.startswith("collect-logs"):
                    text = read(os.path.relpath(os.path.join(top, f), ROOT))
                    for name in FILES + ("player-key.txt",):
                        if name in text:
                            found.append((f, name))
        self.assertEqual(found, [])
        self.assertTrue(any(f.startswith("collect-logs") for _t, _d, fs in os.walk(KIT) for f in fs))


if __name__ == "__main__":
    unittest.main()
