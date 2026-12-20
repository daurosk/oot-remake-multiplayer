#!/usr/bin/env bash
# builder-local.sh (row bs-7, design-build-seconds-0144 3.7): the Squadala builder (.github/workflows/squadala-builder.yml,
# job build) run on this PC in WSL, with every download, the cargo target folders, the packager, the stock tree and the
# third-party objects KEPT between runs, so a run whose patch train changed recompiles only what the change touches.
# Same steps, same scripts, same order as the workflow's build job; the GitHub workflow stays the second source and the
# check that a clean machine gives working files (undo: do not use this script; nothing else reads its folders unless
# row bs-8's store is told to).
#
#   tools/dev/builder-local.sh [--platform windows-x64|linux-x64|both] [--version V] [--release-url URL]
#                              [--root DIR] [--out DIR] [--dirty] [--force] [--jobs N]
#                              [--inputs TAR --commit SHA] [--print-inputs] [--key] [--prior N]
#
# --root    the warm folders (default ~/sqb-local, WSL's own disk: /mnt/c is many times slower for cargo)
#           <root>/longshot.git        Longshot's source, fetched once (blob:none), shared by both platforms
#           <root>/<platform>/         the workflow's $W: rust, tools-cache, rust-work, rust-game-work, bin, bases,
#                                      stock.pack, stock-tree, tools, tpo, tpo-work, longshot (the patched tree)
# --out     the store (default: <repo>/../store, i.e. OOT REMAKE\store); the set goes to
#           <out>/squadala-builder/<key16>/<platform>/ (files + one-platform squadala-builders.json, as the build
#           job's artifact), <out>/squadala-builder/<key16>/squadala-builders.json (both platforms merged, as the
#           manifest job) and BUILD-INFO.json (key, inputs, version, per-step seconds). A complete <key16> is a hit:
#           nothing is built (--force builds again).
# --dirty   build the working tree's inputs as git would commit them (git stash create: tracked + staged files);
#           default: the committed HEAD. Either way the key is made from the bytes built, so it names what was built.
# --prior   deltas also from the last N published Squadala programs (the workflow's SQ_PRIOR_RELEASES, row bs-14;
#           default 2, 0 = none). The programs are kept in <root>/<platform>/prior (downloaded once); before a
#           download, a file of the same name in the bs-8 store (<out>/builders/*/*/) or in the folders of
#           SQB_PRIOR_SEED (':'-separated) is copied in (prior checks its SHA-256 either way; a copy, not a link, so
#           builder-local.ps1's decode check reads it from Windows).
# --key     print "<key16> <key> <set folder>" and stop (what a reader of the store looks up; nothing is built)
# --inputs  a tar of the files --print-inputs names (builder-local.ps1 makes it with Windows git: WSL's git reads a
#           repo on /mnt/c in minutes); --commit names the commit it came from.
# key       SHA-256 over "<path> <SHA-256 of its bytes>" of every file of the train: hookshot/PIN-v4, hookshot/patches-v4/**,
#           tools/squadala_ui_mod.py, mods/squadala-ui/**, tools/release/squadala_builder.py, the workflow and this
#           script (the program's inputs + the recipe, as bs-6's train), plus the Longshot version text.
# The Longshot version text compiled into the program is <PIN tag>-squadala-<key12> (row bs-6: not the Squadala
# version, so one train = one set of bytes); --version only names the files and the list, as on GitHub.
set -euo pipefail

say() { printf '%s builder-local: %s\n' "$(date -u +%H:%M:%S)" "$*" >&2; }
die() { say "FAIL: $*"; exit 1; }

INPUTS="" COMMIT="" PRINT_INPUTS=0 KEY_ONLY=0 PLATFORM=both VERSION="" RELEASE_URL="" ROOT="${SQB_LOCAL_ROOT:-$HOME/sqb-local}" OUT="" DIRTY=0 FORCE=0 JOBS="" PRIOR="${SQ_PRIOR_RELEASES:-2}"
while [ $# -gt 0 ]; do
  case "$1" in
    --platform) PLATFORM="$2"; shift 2;;
    --version) VERSION="$2"; shift 2;;
    --release-url) RELEASE_URL="$2"; shift 2;;
    --root) ROOT="$2"; shift 2;;
    --out) OUT="$2"; shift 2;;
    --dirty) DIRTY=1; shift;;
    --inputs) INPUTS="$2"; shift 2;;
    --commit) COMMIT="$2"; shift 2;;
    --force) FORCE=1; shift;;
    --jobs) JOBS="$2"; shift 2;;
    --prior) PRIOR="$2"; shift 2;;
    --print-inputs) PRINT_INPUTS=1; shift;;
    --key) KEY_ONLY=1; shift;;
    -h|--help) sed -n '2,32p' "$0"; exit 0;;
    *) die "unknown argument $1";;
  esac
done
case "$PLATFORM" in both) PLATS="windows-x64 linux-x64";; windows-x64|linux-x64) PLATS="$PLATFORM";; *) die "--platform $PLATFORM";; esac

REPO=$(cd "$(dirname "$0")/../.." && pwd)
[ -f "$REPO/hookshot/PIN-v4" ] || die "$REPO has no hookshot/PIN-v4"
OUT="${OUT:-$(cd "$REPO/.." && pwd)/store}"
TRAIN_PATHS=(hookshot/PIN-v4 hookshot/patches-v4 tools/squadala_ui_mod.py mods/squadala-ui tools/release/squadala_builder.py
             .github/workflows/squadala-builder.yml tools/dev/builder-local.sh)
# Everything the build job reads from the repo (the train + the scripts its steps call).
EXPORT_PATHS=("${TRAIN_PATHS[@]}" tools/release tools/hookshot/zs_shared_test.py tools/hookshot/host_compile_check_v4.py)
[ "$PRINT_INPUTS" = 1 ] && { printf '%s\n' "${EXPORT_PATHS[@]}"; exit 0; }

# The inputs: a tar of the repo's files (--inputs, what builder-local.ps1 hands over: Windows git reads the repo in a
# second, WSL's git over /mnt/c needs minutes), else git here: HEAD, or with --dirty the working tree as git would
# commit it ('git stash create': tracked files and staged new ones, line endings as git stores them).
if [ -z "$INPUTS" ]; then
  GIT=git
  if [ -f "$REPO/.git" ] && ! (cd "$REPO" && git rev-parse HEAD) >/dev/null 2>&1; then
    # (a worktree made on the Windows side names a Windows gitdir: the same through wslpath)
    gd=$(sed -n 's/^gitdir: //p' "$REPO/.git" | tr -d '\r')
    export GIT_DIR GIT_WORK_TREE; GIT_DIR=$(wslpath -u "$gd"); GIT_WORK_TREE="$REPO"
  fi
  g() { (cd "$REPO" && "$GIT" "$@"); }
  COMMIT=$(g rev-parse HEAD) || die "git cannot read $REPO"
  TREEISH=HEAD
  if [ "$DIRTY" = 1 ]; then st=$(g stash create); [ -n "$st" ] && TREEISH=$st; fi
  mkdir -p "$ROOT"; INPUTS="$ROOT/inputs.tar"
  g archive --format=tar "$TREEISH" -- "${EXPORT_PATHS[@]}" > "$INPUTS"
  unset GIT_DIR GIT_WORK_TREE
fi
[ -n "$COMMIT" ] || COMMIT=unknown
mkdir -p "$ROOT"
SRC="$ROOT/repo-$$"
rm -rf "${SRC:?}"; mkdir -p "$SRC"
tar -xf "$INPUTS" -C "$SRC" || die "cannot unpack $INPUTS"
[ -f "$SRC/hookshot/PIN-v4" ] || die "the inputs have no hookshot/PIN-v4"

# The key: SHA-256 over "<path> <SHA-256 of its bytes>" of every train file (the program's inputs + the recipe, as row
# bs-6's train) and the Longshot pin. Content only, so the same files give the same key from any checkout.
KEYSRC=$(cd "$SRC" && find "${TRAIN_PATHS[@]}" -type f 2>/dev/null | LC_ALL=C sort | xargs -r -d '\n' sha256sum | awk '{print $2" "$1}')
[ -n "$KEYSRC" ] || die "no train files in the inputs"
LSTAG=$(sed -n 's/^tag=//p' "$SRC/hookshot/PIN-v4")
LS_COMMIT=$(sed -n 's/^commit=//p' "$SRC/hookshot/PIN-v4")
LS_REPO=$(sed -n 's/^repo=//p' "$SRC/hookshot/PIN-v4")
KEY=$(printf '%s\nlongshot %s %s\n' "$KEYSRC" "$LSTAG" "$LS_COMMIT" | sha256sum | cut -c1-64)
KEY16=${KEY::16}
LONGSHOT_VERSION="$LSTAG-squadala-${KEY::12}"
VERSION="${VERSION:-dev-${COMMIT::8}}"
case "$VERSION" in *[!A-Za-z0-9._-]*|"") die "version '$VERSION' is not [A-Za-z0-9._-]";; esac
RELEASE_URL="${RELEASE_URL:-https://github.com/${SQB_GH_REPO:-daurosk/oot-remake-multiplayer}/releases/download/builders-$VERSION}"
SET="$OUT/squadala-builder/$KEY16"
if [ "$KEY_ONLY" = 1 ]; then rm -rf "${SRC:?}"; echo "$KEY16 $KEY $SET"; exit 0; fi
if [ "$FORCE" = 0 ] && [ -f "$SET/BUILD-INFO.json" ]; then
  have=1; for p in $PLATS; do [ -f "$SET/$p/squadala-builders.json" ] || have=0; done
  if [ "$have" = 1 ]; then rm -rf "${SRC:?}"; say "hit: $SET (key $KEY16; nothing built)"; echo "$SET"; exit 0; fi
fi
say "key $KEY16, Longshot $LONGSHOT_VERSION, files named for $VERSION, platforms: $PLATS"

# Longshot's source, fetched once (the workflow fetches it every run at a forge download speed).
MIRROR="$ROOT/longshot.git"
unset GIT_DIR GIT_WORK_TREE  # (from here on git is Longshot's: the repo's inputs are exported)
if [ ! -d "$MIRROR" ]; then git init -q --bare "$MIRROR"; git -C "$MIRROR" remote add origin "$LS_REPO.git"; fi
if ! git -C "$MIRROR" cat-file -e "$LS_COMMIT^{tree}" 2>/dev/null || ! git -C "$MIRROR" ls-tree -r "$LS_COMMIT" >/dev/null 2>&1; then
  # (whole blobs, one commit deep: each run's stage tree is unpacked from it without a network)
  say "fetching Longshot $LS_COMMIT"
  git -C "$MIRROR" fetch -q --depth 1 origin "$LS_COMMIT"
fi

T0=$(date +%s)
step() {  # step <platform> <name> <command...>: timed, logged to <W>/steps.tsv
  local p="$1" n="$2"; shift 2
  local s; s=$(date +%s.%N)
  say "[$p] $n"
  "$@" > >(sed "s/^/[$p] /" >&2) 2>&1 || die "[$p] $n failed"
  awk -v n="$n" -v s="$s" -v e="$(date +%s.%N)" 'BEGIN{printf "%s\t%.1f\n", n, e-s}' >> "$WS/steps.tsv"
}

build_one() {
  local PLATFORM="$1"
  local W="$ROOT/$PLATFORM"
  # (the variables the workflow puts in GITHUB_ENV reach every later step there: Longshot's scripts read them, e.g.
  # the packager's compile takes its compiler from LONGSHOT_MINGW and its version text from LONGSHOT_VERSION)
  export PLATFORM W SQ_VERSION="$VERSION" SQ_RELEASE_URL="$RELEASE_URL" LONGSHOT_VERSION LS_COMMIT
  WS="$W/run-$KEY16"; rm -rf "${WS:?}"; mkdir -p "$WS" "$W/bin" "$W/out-$KEY16"
  local O="$W/out-$KEY16"; rm -rf "${O:?}"; mkdir -p "$O"
  export PATH="$W/bin:$PATH"
  cd "$SRC"
  local pinhash; pinhash=$(sha256sum hookshot/PIN-v4 | cut -c1-16)

  # zstd from source (PIN-v4 zstd-pack), once per PIN
  if [ ! -x "$W/bin/zstd" ] || [ "$(cat "$W/bin/zstd.pin" 2>/dev/null)" != "$pinhash" ]; then
    step "$PLATFORM" zstd bash -c '
      set -eu; W="$1"; P="$2"
      line=$(sed -n "s/^zstd-pack-$P=//p" hookshot/PIN-v4)
      read -r url _ sha <<< "${line:-$(sed -n "s/^zstd-pack=//p" hookshot/PIN-v4)}"
      curl -sSLf -o "$W/zstd.tar.gz" "$url"
      echo "$sha  $W/zstd.tar.gz" | sha256sum -c -
      rm -rf "${W:?}"/zstd-*/; tar -xzf "$W/zstd.tar.gz" -C "$W"
      make -s -C "$W"/zstd-*/programs -j"$(nproc)" zstd
      cp "$W"/zstd-*/programs/zstd "$W/bin/zstd"' _ "$W" "$PLATFORM"
    echo "$pinhash" > "$W/bin/zstd.pin"
  fi

  # The stock release (PIN-v4's bases) and its pack: fetch-base keeps a file whose SHA-256 matches
  step "$PLATFORM" bases python3 -I tools/release/squadala_builder.py fetch-base --pin hookshot/PIN-v4 --platform "$PLATFORM" --out "$W/bases" --all
  local first; first=$(python3 -I tools/release/squadala_builder.py bases --pin hookshot/PIN-v4 --platform "$PLATFORM" | head -1 | cut -d' ' -f4)
  local STOCK="$W/bases/$first"; export STOCK
  if [ ! -f "$W/stock.pack" ] || [ "$(cat "$W/stock.pin" 2>/dev/null)" != "$pinhash" ]; then
    step "$PLATFORM" stock-pack bash -c 'set -eu
      python3 -I tools/release/squadala_builder.py pack "$1" --out "$2/stock.pack"
      python3 -I tools/release/squadala_builder.py check-zstd "$2/stock.pack"' _ "$STOCK" "$W"
    rm -rf "${W:?}/stock-tree"; echo "$pinhash" > "$W/stock.pin"
  fi

  # Longshot's source with patches-v4: made in a fresh stage tree, then copied into the kept tree by CONTENT
  # (rsync -c without -t): a file whose bytes did not change keeps its old mtime, so cargo rebuilds only what the
  # changed patches touch. (The workflow's tree is new every run, so it rebuilds all of Longshot's own crates.)
  local STAGE="$W/stage"
  # (fixed commit dates: the stage commits, and so .git, are the same for the same inputs)
  export GIT_AUTHOR_DATE="2000-01-01T00:00:00Z" GIT_COMMITTER_DATE="2000-01-01T00:00:00Z"
  step "$PLATFORM" source bash -c 'set -eu
    W="$1" MIRROR="$2" C="$3" SRC="$4" STAGE="$5"
    rm -rf "${STAGE:?}"; mkdir -p "$STAGE"
    git -C "$MIRROR" archive "$C" | tar -xf - -C "$STAGE"
    cd "$STAGE"; git init -q; git add -A; git -c user.name=squadala-local -c user.email=local@invalid commit -q -m "Longshot $C"
    for p in "$SRC"/hookshot/patches-v4/*.patch; do git apply --index --whitespace=nowarn "$p"; done
    python3 -I "$SRC/tools/squadala_ui_mod.py" "$STAGE"
    python3 -I "$SRC/tools/squadala_ui_mod.py" "$STAGE" --check
    git add -A game/mods/squadala
    test -n "$(git ls-files game/mods/squadala/mod.toml)"
    git -c user.name=squadala-local -c user.email=local@invalid commit -q -m "patches-v4 + game/mods/squadala"
    if [ -d "$W/stock-tree" ]; then python3 -I "$SRC/tools/release/squadala_builder.py" shaders --from "$W/stock-tree" --to "$STAGE"; fi
    mkdir -p "$W/longshot"
    rsync -rlpc --delete --filter="P __pycache__/" --itemize-changes "$STAGE/" "$W/longshot/" > "$W/rsync.txt"
    echo "into the kept tree: $(grep -c "^>f" "$W/rsync.txt") files written, $(grep -c "^\*deleting" "$W/rsync.txt") deleted"
    grep -E "^(>f|\*deleting)" "$W/rsync.txt" | grep -v " \.git/" | head -20' \
    _ "$W" "$MIRROR" "$LS_COMMIT" "$SRC" "$STAGE"

  step "$PLATFORM" zs-shared-test python3 -I -B tools/hookshot/zs_shared_test.py "$W/longshot" --cc gcc

  # The compilers first (cheap, kept), then the game's Rust in the background: it has its own target folder
  # (rust-game-work), so it builds beside the packager -> program chain, which shares one (rust-work) and stays serial.
  # Same commands as the workflow's steps; only the order differs (outputs are the same files).
  # (fix-builder-program-system-mods-0144: the stock tree's compiled shaders must be in the tree before the program and the
  # game's Rust start, as in the workflow: api/build.rs leaves the system mods crt, colour-vision and colour-adjust out of the
  # program's manifest table when their effects are missing, and the game build stops. The stage tree already has them when
  # stock-tree is kept from an earlier run of this PIN; on its first run they are copied in right after the packager.)
  local LONGSHOT_MINGW="" LONGSHOT_LLVM="" LONGSHOT_SYSROOT="" PROGRAM
  if [ "$PLATFORM" = windows-x64 ]; then
    step "$PLATFORM" llvm-mingw bash -c 'cd "$1/longshot" && python3 -I scripts/longshot_builder.py llvm-mingw "$1/mingw" | tail -1 > "$1/mingw.path"' _ "$W"
    LONGSHOT_MINGW=$(cat "$W/mingw.path")
    PROGRAM="$W/bin/longshot-builder.exe"; export LONGSHOT_MINGW PROGRAM
  else
    step "$PLATFORM" link-tools bash -c 'cd "$1/longshot" && python3 -I scripts/longshot_builder.py link-tools "$1/linktools" > "$1/linktools.txt"' _ "$W"
    LONGSHOT_LLVM=$(sed -n 's/^llvm=//p' "$W/linktools.txt"); LONGSHOT_SYSROOT=$(sed -n 's/^sysroot=//p' "$W/linktools.txt")
    PROGRAM="$W/bin/longshot-builder"; export LONGSHOT_LLVM LONGSHOT_SYSROOT PROGRAM
  fi
  local game_rust=""
  start_game_rust() {
    if [ "$PLATFORM" = windows-x64 ]; then
      step "$PLATFORM" game-rust bash -c 'cd "$1/longshot" && python3 -I scripts/longshot_builder.py game-rust --target windows --llvm-mingw "$2" --cache "$1/rust" --out "$1/rs" --symbols "$3" ${4:+--jobs "$4"}' _ "$W" "$LONGSHOT_MINGW" "$O/liblongshot_rs.a.debug" "$JOBS" &
    else
      step "$PLATFORM" game-rust bash -c 'cd "$1/longshot" && python3 -I scripts/longshot_builder.py game-rust --target linux --cache "$1/rust" --out "$1/rs" --symbols "$2" ${3:+--jobs "$3"}' _ "$W" "$O/liblongshot_rs.a.debug" "$JOBS" &
    fi
    game_rust=$!
  }
  local fresh_tree=0
  if [ -d "$W/stock-tree" ]; then start_game_rust; else fresh_tree=1; fi

  # longshot-packager: kept per train key (the workflow's sqb-packager cache)
  if [ ! -x "$W/bin/longshot-packager" ] || [ "$(cat "$W/bin/longshot-packager.key" 2>/dev/null)" != "$KEY" ]; then
    step "$PLATFORM" packager bash -c 'cd "$1/longshot" && python3 -I scripts/longshot_builder.py packager --cache "$1/rust" --out "$1/bin/longshot-packager" ${2:+--jobs "$2"}' _ "$W" "$JOBS"
    echo "$KEY" > "$W/bin/longshot-packager.key"
  fi

  # The stock tree (kept per PIN, so the shaders copied from it keep their mtimes) and the compiled shaders: the workflow's
  # "The stock tree and the compiled shaders", right after the packager
  if [ "$fresh_tree" = 1 ]; then
    step "$PLATFORM" stock-tree "$W/bin/longshot-packager" release unpack "$W/stock.pack" "$W/stock-tree"
    step "$PLATFORM" shaders python3 -I tools/release/squadala_builder.py shaders --from "$W/stock-tree" --to "$W/longshot"
    start_game_rust
  fi

  # (LONGSHOT_REQUIRE_SHADERS=1 and no "left out of the table" line: the workflow's program steps)
  if [ "$PLATFORM" = windows-x64 ]; then
    step "$PLATFORM" program env LONGSHOT_REQUIRE_SHADERS=1 bash -c 'set -euo pipefail; cd "$1/longshot"
      python3 -I scripts/longshot_builder.py build --target windows --llvm-mingw "$2" --cache "$1/rust" --out "$3" --symbols "$4" ${5:+--jobs "$5"} 2>&1 | tee "$1/program-build.log"
      if grep -q "left out of the table" "$1/program-build.log"; then echo "a system mod was left out of the program'"'"'s manifest table"; exit 1; fi
      python3 -I scripts/longshot_builder.py check "$3" --target windows' _ "$W" "$LONGSHOT_MINGW" "$PROGRAM" "$O/longshot-builder.exe.debug" "$JOBS"
  else
    step "$PLATFORM" program env LONGSHOT_REQUIRE_SHADERS=1 bash -c 'set -euo pipefail; cd "$1/longshot"
      python3 -I scripts/longshot_builder.py build --target linux --linker "$2/bin/clang" --sysroot "$3" --cache "$1/rust" --out "$4" --symbols "$5" ${6:+--jobs "$6"} 2>&1 | tee "$1/program-build.log"
      if grep -q "left out of the table" "$1/program-build.log"; then echo "a system mod was left out of the program'"'"'s manifest table"; exit 1; fi
      python3 -I scripts/longshot_builder.py check "$4" --target linux' _ "$W" "$LONGSHOT_LLVM" "$LONGSHOT_SYSROOT" "$PROGRAM" "$O/longshot-builder.debug" "$JOBS"
  fi

  # The tools
  local compiler only
  if [ "$PLATFORM" = windows-x64 ]; then compiler=llvm-mingw; only="llvm-mingw ffmpeg sdl headers"
  else compiler=llvm; only="llvm sysroot ffmpeg sdl headers"; fi
  step "$PLATFORM" tools "$W/bin/longshot-packager" tools install "$W/tools" --lock "$W/longshot/tools.lock" --system "$PLATFORM" --cache "$W/tools-cache" --only $only
  local TOOLS; TOOLS=$(dirname "$(find "$W/tools" -maxdepth 3 -type d -name "$compiler" | head -1)"); export TOOLS
  # (the workflow's "The patched host and renderer compile (syntax only)": fix-v420-game-build-nvn-native-0144)
  local hcc
  if [ "$PLATFORM" = windows-x64 ]; then hcc=(--target windows --cc "$LONGSHOT_MINGW/bin/clang" --cxx "$LONGSHOT_MINGW/bin/clang++")
  else hcc=(--target linux --cc "$LONGSHOT_LLVM/bin/clang" --sysroot "$LONGSHOT_SYSROOT"); fi   # (no clang++ in tools.lock's llvm: the script takes clang --driver-mode=g++)
  step "$PLATFORM" host-compile-check python3 -I -B tools/hookshot/host_compile_check_v4.py "$W/longshot" "${hcc[@]}" \
    --include "$TOOLS/ffmpeg/include" --headers "$TOOLS/headers" --patches hookshot/patches-v4

  step "$PLATFORM" third-party-objects env LONGSHOT_HEADERS="$TOOLS/headers" LONGSHOT_FFMPEG="$TOOLS/ffmpeg" \
    LONGSHOT_THIRD_PARTY_OBJECTS="$W/stock-tree/third_party_objects" RX_TARGET="$([ "$PLATFORM" = windows-x64 ] && echo windows || true)" \
    "$W/bin/longshot-packager" compile --work "$W/tpo-work" --third-party-objects "$W/tpo" --root "$W/longshot"

  wait "$game_rust" || die "[$PLATFORM] game-rust failed"

  local full; full=$(python3 -I -c "import sys; sys.path.insert(0, 'tools/release'); import squadala_builder as s; print(s.full_name('$VERSION', '$PLATFORM'))")
  step "$PLATFORM" pack bash -c 'set -eu
    "$1/bin/longshot-packager" release sources --out "$1/squadala.pack" --version "$2" --root "$1/longshot" --third-party-objects "$1/tpo" \
      --add "longshot-rs/prebuilt/$3/liblongshot_rs.a=$1/rs/liblongshot_rs.a" --tools "$4" --reuse "$1/stock.pack" > "$1/sources.log"
    tail -3 "$1/sources.log"
    "$1/bin/longshot-packager" release attach "$5" "$1/squadala.pack" --out "$6"' _ "$W" "$LONGSHOT_VERSION" "$PLATFORM" "$TOOLS" "$PROGRAM" "$O/$full"
  export FULL="$O/$full"

  step "$PLATFORM" deltas-manifest bash -c 'set -eu
    W="$1" P="$2" V="$3" O="$4" FULL="$5" URL="$6" PRIOR="$7" OUT="$8" TRAIN="$9"
    # (one delta per base, side by side: each is one single-threaded zstd -19 of several minutes; same command as CI)
    pids=""
    while read -r p tag sha file; do
      python3 -I tools/release/squadala_builder.py delta --base "$W/bases/$file" --full "$FULL" --out "$O/squadala-builder-$V-$P-from-$tag.zst" &
      pids="$pids $!"
    done < <(python3 -I tools/release/squadala_builder.py bases --pin hookshot/PIN-v4 --platform "$P")
    # (row bs-14: one delta per earlier Squadala program too, as the workflow; a prior that fails is skipped there too)
    mkdir -p "$W/prior" && : > "$W/prior/prior.txt"
    if [ "$PRIOR" -gt 0 ]; then
      for f in "$OUT"/builders/*/*/squadala-builder-*-"$P"* $(for d in ${SQB_PRIOR_SEED//:/ }; do echo "$d"/squadala-builder-*-"$P"*; done); do
        case "$f" in *.zst|*"*"*) continue;; esac
        [ -f "$f" ] && [ ! -e "$W/prior/$(basename "$f")" ] && cp "$f" "$W/prior/$(basename "$f")" || true
      done
      python3 -I tools/release/squadala_builder.py prior --repo "${SQB_GH_REPO:-daurosk/oot-remake-multiplayer}" --platform "$P" \
        --last "$PRIOR" --not-version "$V" --out "$W/prior" || { echo "prior failed: no deltas from earlier Squadala programs"; : > "$W/prior/prior.txt"; }
    fi
    full_sha=$(sha256sum "$FULL" | cut -d" " -f1)
    while read -r p tag sha file; do
      [ "$sha" != "$full_sha" ] || { echo "$tag: the same program, no delta"; continue; }
      python3 -I tools/release/squadala_builder.py delta --base "$W/prior/$file" --full "$FULL" --out "$O/squadala-builder-$V-$P-from-$tag.zst" < /dev/null &
      pids="$pids $!"
    done < "$W/prior/prior.txt"
    for pid in $pids; do wait "$pid"; done
    python3 -I tools/release/squadala_builder.py manifest --pin hookshot/PIN-v4 --version "$V" --platform "$P" --full "$FULL" \
      --deltas "$O" --release-url "$URL" --out "$O/squadala-builders.json" --squadala-ui "$(python3 -I tools/squadala_ui_mod.py --stamp)" \
      --train "$TRAIN" --extra-bases "$W/prior/prior.txt"' \
    _ "$W" "$PLATFORM" "$VERSION" "$O" "$O/$full" "$RELEASE_URL" "$PRIOR" "$OUT" "$KEY"

  if [ "$PLATFORM" = linux-x64 ]; then
    step "$PLATFORM" kit-fetch-check bash -c 'set -eu
      W="$1" O="$2" STOCK="$3"
      . tools/release/kit/linux-longshot/scripts/lib.sh
      . tools/release/kit/linux-longshot/scripts/longshot-install.sh
      sed "s|\"url\": \"[^\"]*\"|\"url\": \"$O/\"|" "$O/squadala-builders.json" > "$W/local-builders.json"
      base_sha=$(sha256sum "$STOCK" | cut -d" " -f1)
      rm -rf "${W:?}/kit-made"
      OOT_COOP_FETCH_LOCAL=1 squadala_fetch_builder "$W/local-builders.json" "$W/kit-made" "$STOCK" "$base_sha"
      echo "made $SQUADALA_PROGRAM by $SQUADALA_VIA"; [ "$SQUADALA_VIA" = delta ]
      while read -r p tag sha file; do
        grep -q "\"$sha\"" "$W/local-builders.json" || { echo "$tag: no delta listed"; continue; }
        rm -rf "$W/kit-prior" && mkdir -p "$W/kit-prior" && cp "$W/prior/$file" "$W/kit-prior/Longshot"
        OOT_COOP_FETCH_LOCAL=1 squadala_fetch_builder "$W/local-builders.json" "$W/kit-prior" < /dev/null
        echo "$tag: made $SQUADALA_PROGRAM by $SQUADALA_VIA"; [ "$SQUADALA_VIA" = delta ]
      done < "$W/prior/prior.txt"' _ "$W" "$O" "$STOCK"
  fi

  # Into the store (the build job's artifact: the files and the one-platform list; symbols beside them)
  mkdir -p "$SET/$PLATFORM"
  rm -f "${SET:?}/${PLATFORM:?}"/*
  cp "$O"/squadala-builder-* "$O/squadala-builders.json" "$SET/$PLATFORM/"
  mkdir -p "$SET/symbols"; cp "$O"/*.debug "$SET/symbols/" 2>/dev/null || true
  cp "$WS/steps.tsv" "$SET/$PLATFORM.steps.tsv"
  rm -rf "${O:?}" "${STAGE:?}"
  say "[$PLATFORM] done: $SET/$PLATFORM"
}

pids=()
for p in $PLATS; do (build_one "$p") & pids+=($!); done
fail=0; for pid in "${pids[@]}"; do wait "$pid" || fail=1; done
[ "$fail" = 0 ] || die "a platform failed (its log lines above)"

# One list with both platforms (the workflow's manifest job), when both are in the set
cd "$SRC"
python3 -I - "$SET" "$KEY" "$KEY16" "$COMMIT" "$VERSION" "$LONGSHOT_VERSION" "$DIRTY" "$(( $(date +%s) - T0 ))" "$PLATS" <<'EOF'
import json, os, sys, glob
set_, key, key16, commit, version, lsv, dirty, secs, plats = sys.argv[1:10]
lists = [json.load(open(p, encoding="utf-8")) for p in sorted(glob.glob(os.path.join(set_, "*", "squadala-builders.json")))]
if len(lists) == 2:
    m, other = lists
    for k in ("v", "version", "url", "longshot", "decode", "squadala_ui", "train", "built_as"):
        assert m.get(k) == other.get(k), "the two lists differ in " + k
    assert m.get("squadala_ui"), "no squadala_ui stamp"
    assert m.get("train") == key, "the list's train is not this set's key (row bs-6)"
    m["platforms"].update(other["platforms"])
    assert sorted(m["platforms"]) == ["linux-x64", "windows-x64"]
    with open(os.path.join(set_, "squadala-builders.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(m, f, indent=1, sort_keys=True); f.write("\n")
steps = {}
for p in plats.split():
    t = os.path.join(set_, p + ".steps.tsv")
    if os.path.isfile(t):
        steps[p] = [[n, float(s)] for n, s in (l.rstrip("\n").split("\t") for l in open(t, encoding="utf-8") if l.strip())]
info = {"key": key, "key16": key16, "commit": commit, "dirty": dirty == "1", "version": version, "built_as": version,
        "longshot_version": lsv, "made_by": "tools/dev/builder-local.sh", "seconds": int(secs), "steps": steps}
with open(os.path.join(set_, "BUILD-INFO.json"), "w", encoding="utf-8", newline="\n") as f:
    json.dump(info, f, indent=1, sort_keys=True); f.write("\n")
EOF
rm -rf "${SRC:?}"
say "set $SET ready in $(( $(date +%s) - T0 )) s"
echo "$SET"
