"""Tests for hookshot/patches-v4 0061 (row bs-16, design-build-seconds-0144 3.14): the renderer's version line is its
own sources' alone, so an update that changes only the host keeps longshot_vk's bytes and the shaders prepared from it.

The shader preparation is keyed by longshot_vk.dll's SHA-1 (build-driver shaders.rs key_files); gpu/vk/vk_version.cpp
was compiled with the whole tree's fingerprint (host/, gpu/, builder/crates/), so every host-side patch change prepared
all the shaders again (98-249 s on the rc first starts). Checked on the patch's text: vk_version.cpp gets the
renderer's own define, host/version.c keeps the whole line, the renderer's fingerprint covers gpu/ alone, and the Rust
test that proves it (build-compile tests/version.rs) is in the patch. The fingerprint itself is re-made here in Python
on a scratch tree (same rule as generated/version.rs: names, NUL, LF-normalised bytes, NUL; sha1; 8 hex).

    python tools/hookshot/tests/test_renderer_version_v4.py
"""
import hashlib
import os
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0061-coop-v4-renderer-version-own-sources.patch")
EXTS = {"c", "cc", "cpp", "h", "hpp", "inc", "inl", "def", "py", "glsl", "comp", "vert", "frag", "spv", "rs", "toml"}


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def added(part):
    return [line[1:] for line in part.split("\n") if line.startswith("+") and not line.startswith("+++")]


def fingerprint(root, tops):
    """generated/version.rs fingerprint_of, for the test's own tree"""
    h = hashlib.sha1()
    for top in tops:
        base = os.path.join(root, *top.split("/"))
        rels = []
        for d, _, files in os.walk(base):
            for f in files:
                rels.append(os.path.relpath(os.path.join(d, f), base).replace(os.sep, "/"))
        for rel in sorted(rels):
            if rel.rsplit(".", 1)[-1] not in EXTS or "." not in rel:
                continue
            with open(os.path.join(base, rel), "rb") as fh:
                data = fh.read().replace(b"\r\n", b"\n")
            h.update(("%s/%s" % (top, rel)).encode() + b"\0" + data + b"\0")
    return h.hexdigest()[:8]


class RendererVersion(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()

    def test_the_renderer_file_gets_its_own_line(self):
        plan = "\n".join(added(file_part(self.text, "builder/crates/build-compile/src/plan.rs")))
        self.assertIn('"vk_version.cpp" => f.push(i.renderer_version.clone()),', plan)
        self.assertIn("pub renderer_version: String,", plan)
        lib = "\n".join(added(file_part(self.text, "builder/crates/build-compile/src/lib.rs")))
        self.assertIn("describe_renderer(", lib)
        self.assertIn("renderer_version, shader_stamp, vk_pgo }", lib)

    def test_the_host_keeps_the_whole_line(self):
        # (version.c's define is not touched: the game's log, the control bridge and the crash record keep it)
        plan = file_part(self.text, "builder/crates/build-compile/src/plan.rs")
        self.assertNotIn('name == "version.c"', "\n".join(l for l in plan.split("\n") if l[:1] in "+-"))

    def test_the_renderer_fingerprint_is_gpu_alone(self):
        ver = "\n".join(added(file_part(self.text, "builder/crates/build-compile/src/generated/version.rs")))
        self.assertIn('const RENDERER_SOURCES: [&str; 1] = ["gpu"];', ver)
        self.assertIn("fingerprint_of(root, &RENDERER_SOURCES)", ver)
        self.assertIn('"{} (renderer {})"', ver)
        rust = "\n".join(added(file_part(self.text, "builder/crates/build-compile/tests/version.rs")))
        self.assertIn("fn the_renderer_fingerprint_is_its_own_sources_alone()", rust)

    def test_a_host_change_keeps_the_renderer_fingerprint(self):
        with tempfile.TemporaryDirectory() as d:
            def put(rel, text):
                p = os.path.join(d, *rel.split("/"))
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, "w", encoding="utf-8", newline="") as f:
                    f.write(text)
            for rel in ("host/a.c", "gpu/vk/b.cpp", "builder/crates/x/src/lib.rs"):
                put(rel, "one\n")
            whole, own = fingerprint(d, ["host", "gpu", "builder/crates"]), fingerprint(d, ["gpu"])
            put("host/a.c", "a host change\n")
            self.assertNotEqual(fingerprint(d, ["host", "gpu", "builder/crates"]), whole)
            self.assertEqual(fingerprint(d, ["gpu"]), own)
            put("gpu/vk/b.cpp", "a renderer change\r\n")
            self.assertNotEqual(fingerprint(d, ["gpu"]), own)


if __name__ == "__main__":
    unittest.main()
