#!/usr/bin/env python3
"""patches-v4 0036 (row 379; v3 0061 on v4, design-v3-to-v4-test-move-0145 P1-A): a GPU write whose write-back is left
out (over RX_VK_WB_MAX_KB) is still written back to guest memory where it lies over a texture the GPU drew, on both write
histories (GpuWriteHistory and v4's default B-tree). Run on Longshot 4's source with patches-v4 applied
(tools/ci/longshot_v4_tree.sh):
    python -I -B drawn_parts_v4_test.py <patched source> [--cxx g++]
  1. drawn_writeback/drawn_parts_cases.cpp (ours, adapted from Longshot's tests/, GPL-3.0 as this repo): record() reports
     the parts of a write over live images the GPU drew, and only those; built on gpu/vk/gpu_write_history.h and again
     with -DDRAWN_HISTORY_BTREE on tex_btree_get_fast.h.
  2. The source order no cut-out can see: texture_gpu_wrote hands its drawn list to both histories; gpu_buffer_bind fills
     it first and writes the drawn parts back inside the leave-out branch, after the kept ranges; the log counts them.
(v4's gpu_buffer_bind calls v4-only helpers, so v3's direct-write cut-out is not built here; 2 holds the order.)
Exit status 0 when all hold.
"""
import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent / "drawn_writeback"


def block(source, signature):
    start = source.index(signature)
    at = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[at] == "{") - (source[at] == "}")
        at += 1
    return source[start:at]


def check_source(src):
    tex = (src / "gpu/vk/vk_texture.cpp").read_text(encoding="utf-8")
    wrote = block(tex, "void texture_gpu_wrote(uint64_t gpu, uint64_t size, std::vector<std::pair<uint64_t, uint64_t>>* drawn) {")
    if "gpu_wrote.record(lo, hi, rec_value, 0, drawn, frame_no);" not in wrote:
        return "texture_gpu_wrote does not pass its drawn list and the present to GpuWriteHistory::record"
    for need, why in (("gpu_wrote.drew(tex->id, tex->gpu, end, rec_value, 0, frame_no);", "drew() is not given the present"),
                      ("gpu_wrote.written_parts(", "the texture check does not ask for the parts written over a drawn image"),
                      ("gpu_wrote.uploaded_parts(", "an upload does not drop the parts it took"),
                      ("tl_drawn_exact = drawn_partial;", "the upload of a drawn image's parts is not exact"),
                      ("drawn_parts::blocks(*dirty, src_off, row_bytes, nrows,", "the CPU route does not copy only the written GOB blocks"),
                      ("tex->gpu_written = drawn_partial && was_drawn;", "a partial upload drops the image's drawn state"),
                      ("gpu_wrote_btree.record(lo, hi, rec_value, 0, mode == 1 ? drawn : nullptr, frame_no);",
                       "texture_gpu_wrote does not pass its drawn list to the B-tree history in mode 1"),
                      ("gpu_wrote_btree.drew(tex->id, tex->gpu, end, rec_value, 0, frame_no);", "the B-tree's drew() is not given the present"),
                      ("gpu_wrote_btree.written_parts(", "the texture check does not ask the B-tree for the parts"),
                      ("gpu_wrote_btree.uploaded_parts(", "an upload does not drop the parts it took from the B-tree")):
        if need not in tex:
            return why
    mem = (src / "gpu/vk/vk_memory.cpp").read_text(encoding="utf-8")
    bind = block(mem, "BufferRef gpu_buffer_bind(")
    fill = "if (written) texture_gpu_wrote(gpu, size, &drawn);"
    if fill not in bind or bind.index("drawn.clear();") > bind.index(fill):
        return "gpu_buffer_bind does not clear and fill its drawn list first (texture_gpu_wrote(gpu, size, &drawn))"
    m = re.search(r"if \(!wb_leave_out\(wlo, whi, keep\)\)[^\n]*\n\s*else \{", bind)
    if not m:
        return "gpu_buffer_bind has no leave-out branch (wb_leave_out(wlo, whi, keep) ... else {)"
    branch = block(bind[m.end() - 6:], "else {")
    keep_at = branch.find("for (const auto& [klo, khi] : keep)")
    drawn_at = branch.find("for (const auto& [dlo, dhi] : drawn)")
    if keep_at < 0 or drawn_at < keep_at:
        return "the leave-out branch does not write back the drawn parts after the kept ranges"
    if "writebacks.push_back({p, glo - p->lo, ghi - p->lo, true});" not in branch:
        return "the leave-out branch's drawn loop queues no write-back marked drawn (WriteBack.drawn, the device-lost line)"
    if "write-backs left out (600 submits)" not in mem or "written back all the same over textures the GPU drew" not in mem:
        return "the write-backs left out line does not count the drawn parts"
    return ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("source", type=Path)
    ap.add_argument("--cxx", default="g++")
    a = ap.parse_args()
    src = a.source.resolve()
    cxx = shutil.which(a.cxx)
    if not cxx:
        sys.exit("FAIL: C++ compiler not found: %s" % a.cxx)
    hist = src / "gpu/vk/gpu_write_history.h"
    bt = src / "gpu/vk/tex_btree_get_fast.h"
    if not hist.is_file() or "std::vector<std::pair<uint64_t, uint64_t>>* drawn" not in hist.read_text(encoding="utf-8"):
        sys.exit("FAIL: GpuWriteHistory::record takes no drawn list (patches-v4 0036 not applied)")
    if not bt.is_file() or "written_parts(" not in bt.read_text(encoding="utf-8"):
        sys.exit("FAIL: the B-tree history has no drawn parts (patches-v4 0036 not applied)")
    why = check_source(src)
    if why:
        sys.exit("FAIL source: " + why)
    print("PASS source order")
    flags = ["-std=c++20", "-O0", "-Wall", "-Wextra", "-Werror", "-I" + str(src / "gpu/vk")]
    with tempfile.TemporaryDirectory(prefix="drawn-parts-v4-") as t:
        for name, extra in (("GpuWriteHistory", []), ("GpuWriteHistoryBTree", ["-DDRAWN_HISTORY_BTREE"])):
            exe = Path(t) / name
            r = subprocess.run([cxx, *flags, *extra, str(HERE / "drawn_parts_cases.cpp"), "-o", str(exe)],
                               capture_output=True, text=True, timeout=300)
            if r.returncode:
                sys.exit("FAIL: drawn_parts_cases.cpp does not compile on %s:\n%s" % (name, (r.stdout + r.stderr)[-3000:]))
            r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
            print("%s: %s" % (name, ((r.stdout + r.stderr).strip().splitlines() or ["(no output)"])[-1]))
            if r.returncode:
                sys.exit("FAIL: drawn parts on %s:\n%s" % (name, (r.stdout + r.stderr)[-3000:]))
    print("drawn_parts_v4_test: ok (source order; drawn parts on both write histories)")


if __name__ == "__main__":
    main()
