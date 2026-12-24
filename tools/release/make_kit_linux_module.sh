#!/usr/bin/env bash
# tools/release/make_kit_linux_module.sh: the Linux module and server of a candidate, built in WSL from the same sources
# as CI's linux-longshot job (row bs-9), so tools/dev/kit.ps1 need not wait for the hookshot-linux-<code tree> artifact.
# Runs as root inside the WSL distro tools/dev/kit.ps1 makes (squadala-kit: Ubuntu 22.04 like CI's ubuntu-22.04 runner,
# glibc 2.35, g++-12). Never in the CI runners' distro.
#
#   make_kit_linux_module.sh setup
#       the compilers and tools CI's job installs (g++-12, zip) + ninja, rsync, CMake 3.31 from pip (22.04's own is too old)
#   make_kit_linux_module.sh build <src.tar> <out dir> [NAME=<dep source dir> ...]
#       src.tar: git archive of the candidate. NAME=dir: FETCHCONTENT_SOURCE_DIR_<NAME> (ENET, FMT, MONOCYPHER, DOCTEST),
#       the pinned sources the Windows build used (copied into the distro: reading headers over /mnt is slow).
#       CI's flags (Release, gcc-12/g++-12, COOP_BUILD_HOOKSHOT=ON, COOP_BUILD_TESTS=OFF, static libstdc++/libgcc); one
#       kept build folder, and the sources are synced by content (rsync -c), so a new candidate recompiles only what changed.
#       Then CI's checks: the module loads as the game loads it (tests/hookshot/load_module.c), no system C++ runtime,
#       nothing newer than glibc 2.35. Out: hookshot_coop.so, coop_server, squadala-steam-link (the Steam link), SHA256SUMS (as the
#       artifact), TOOLCHAIN.txt.
set -euo pipefail
die() { echo "make_kit_linux_module: $*" >&2; exit 1; }
cmd=${1:-}; shift || true
work=/root/squadala-kit
case $cmd in
setup)
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -q
    apt-get install -y -q --no-install-recommends g++-12 gcc-12 make ninja-build zip unzip file binutils rsync curl ca-certificates python3-pip
    pip3 install -q --root-user-action=ignore 'cmake==3.31.6' 2>/dev/null || pip3 install -q 'cmake==3.31.6'
    ldd --version | head -n1 | grep -q ' 2\.35$' || die "this distro's glibc is not 2.35 (CI's ubuntu-22.04)"
    mkdir -p "$work" && echo 1 > "$work/READY"
    echo "make_kit_linux_module: setup done ($(g++-12 --version | head -n1); $(cmake --version | head -n1))"
    ;;
build)
    [[ -f $work/READY ]] || die "not set up (make_kit_linux_module.sh setup)"
    tarf=${1:?src.tar}; out=${2:?out dir}; shift 2
    [[ -f $tarf ]] || die "no source tar at $tarf"
    T=$(date +%s.%N) times=''
    mark() { local n; n=$(date +%s.%N); times+=" $1=$(awk -v a="$T" -v b="$n" 'BEGIN { printf "%.1f", b - a }')s"; T=$n; }
    deps=()
    for d in "$@"; do
        n=${d%%=*} p=${d#*=}
        [[ $n =~ ^[A-Z]+$ && -d $p ]] || die "bad dependency source '$d'"
        # (a folder named for its pinned commit, <name>-<12 hex>, synced before is the same source: no read over /mnt)
        if ! [[ $p =~ -[0-9a-f]{12}$ && -d $work/deps/$n && $(cat "$work/deps/$n.from" 2>/dev/null) == "$p" ]]; then
            rm -f "$work/deps/$n.from"
            mkdir -p "$work/deps/$n" && rsync -a -c --delete --exclude .git "$p/" "$work/deps/$n/"
            printf '%s\n' "$p" > "$work/deps/$n.from"
        fi
        deps+=("-DFETCHCONTENT_SOURCE_DIR_$n=$work/deps/$n")
    done
    mark deps
    rm -rf "$work/new" && mkdir -p "$work/new" "$work/src"
    cp -- "$tarf" "$work/src.tar"   # (one read over /mnt; extracting there reads it in small pieces)
    tar -xf "$work/src.tar" -C "$work/new" && rm -f "$work/src.tar"
    rsync -a -c --delete "$work/new/" "$work/src/"   # (unchanged files keep their time: ninja rebuilds only what changed)
    rm -rf "$work/new"
    mark sources
    flags=(-DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-12 -DCMAKE_CXX_COMPILER=g++-12 -DCOOP_BUILD_HOOKSHOT=ON
           -DCOOP_BUILD_TESTS=OFF "-DCMAKE_EXE_LINKER_FLAGS=-static-libstdc++ -static-libgcc" "${deps[@]}")
    cmake -S "$work/src" -B "$work/build" -G Ninja "${flags[@]}" > "$work/configure.log" 2>&1 || { tail -n 20 "$work/configure.log" >&2; die 'cmake configure failed'; }
    mark configure
    cmake --build "$work/build" --target hookshot_coop coop_server squadala-steam-link --parallel "$(nproc)" > "$work/build.log" 2>&1 ||
        { grep -m 20 -E 'error|Error' "$work/build.log" >&2 || tail -n 20 "$work/build.log" >&2; die 'build failed'; }
    steps=$(grep -c '^\[' "$work/build.log" || true)
    mark build
    module=$work/build/hookshot/hookshot_coop.so server=$work/build/server/coop_server
    steam_link=$work/build/steam_link/squadala-steam-link   # (the Steam link: design-steam-relay-0144 phase 3)
    [[ -f $module && -x $server ]] || die 'the build made no hookshot/hookshot_coop.so or server/coop_server'
    [[ -x $steam_link ]] || die 'the build made no steam_link/squadala-steam-link'
    # CI's checks (build.yml linux-longshot, "The module loads as the game loads it")
    gcc-12 -O2 -o "$work/load_module" "$work/src/tests/hookshot/load_module.c" -ldl
    "$work/load_module" "$module" >/dev/null || die 'the module does not load as the game loads it (load_module.c)'
    # (hookshot/exports.map: only the entry points are exported, so none of the module's C++ library calls can be bound
    # to another library's copy on a player's PC)
    leaked=$(nm -D --defined-only "$module" | awk '{ print $NF }' | grep -v -E '^hos_coop_' | head -n 5 || true)
    [[ -z $leaked ]] || die "the module exports more than its entry points (hookshot/exports.map): $(echo $leaked)"
    # (hookshot/src/coop_no_exit_destructors.cpp: no static destructor of the module is registered with glibc)
    if nm -D "$module" | grep -w '__cxa_atexit' >/dev/null; then die "the module registers static destructors (coop_no_exit_destructors.cpp)"; fi
    for f in "$module" "$server" "$steam_link"; do
        if objdump -p "$f" | grep -qE 'NEEDED.*(libstdc\+\+|libgcc_s)'; then die "$f needs the system's C++ runtime"; fi
        newest=$(objdump -T "$f" | grep -oE 'GLIBC_[0-9.]+' | sort -t. -k1,1 -k2,2n -u | tail -n1)
        [[ $(printf '%s\nGLIBC_2.35\n' "$newest" | sort -V | tail -n1) == GLIBC_2.35 ]] || die "$f needs $newest (CI allows up to GLIBC_2.35)"
    done
    mark checks
    mkdir -p "$out"
    install -m 755 "$module" "$server" "$steam_link" "$out/"
    (cd "$out" && sha256sum hookshot_coop.so coop_server squadala-steam-link > SHA256SUMS)
    { echo "built: $(date -u +%FT%TZ) in WSL ($(. /etc/os-release && echo "$PRETTY_NAME"), $(ldd --version | head -n1))"
      echo "compiler: $(g++-12 --version | head -n1)"; echo "cmake: $(cmake --version | head -n1)"
      echo "ninja steps: $steps"; } > "$out/TOOLCHAIN.txt"
    mark copy_out
    echo "make_kit_linux_module: built ($steps ninja steps; steps:$times), checks ok"
    ;;
*) die "usage: make_kit_linux_module.sh setup | build <src.tar> <out dir> [NAME=dir ...]" ;;
esac
