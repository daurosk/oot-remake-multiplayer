# Squadala on the player's Longshot 4, Linux and Steam Deck (design-longshot4-install, phase I3; the twin of the Windows
# kit's scripts/longshot-install.ps1 and longshot-delta.ps1). Sourced, not run, after lib.sh and longshot-find.sh.
#
# Squadala is a version folder of its own, <Squadala home>/longshot-<version>/ with OUR Longshot program, its own profile
# (<home>/profile, seeded once from the player's) and the co-op module in <version>/squadala/. It builds with
# LONGSHOT_CACHE = the player's own builder cache. Nothing under a Longshot folder is ever written.
# The program comes from the release: scripts/squadala-builders.json lists a full file and, per Longshot release, a zstd
# delta from it. A kit without that file starts the game as before (start.sh).
# shellcheck shell=bash

SQUADALA_FREE_KB=$((4 * 1024 * 1024))   # program, game and pack: said before anything is written

# squadala_builders FILE: succeeds when FILE is a list this kit reads and it has a Linux program.
squadala_builders() {
    local m
    m=$(json_flat "$1") || return 1
    [[ $(json_flat_get "$m" v) == 1 && -n $(json_flat_get "$m" platforms/linux-x64/full/sha256) ]]
}

squadala_size() {   # BYTES
    if (($1 >= 1048576)); then printf '%s MB\n' $((($1 + 1048575) / 1048576))
    else printf '%s KB\n' $((($1 + 1023) / 1024)); fi
}

# The kit's own zstd (the system's may be older than 1.4.5, which has no --patch-from), else the system's.
squadala_zstd() {
    local own=$KIT/scripts/zstd
    if [[ -f $own ]]; then
        [[ -x $own ]] || chmod +x "$own" 2>/dev/null   # (an unzip that dropped the bit)
        [[ -x $own ]] && { printf '%s\n' "$own"; return 0; }
    fi
    command -v zstd 2>/dev/null
}

# squadala_fetch_builder LIST OUTDIR [BASE BASE_SHA256]: OUTDIR/<program> as the list's full file: left when it is that
# already, else made from the player's program BASE with the delta (BASE is only read), else the whole file downloaded.
# The program before is kept as <program>.previous until a game is built with the new one. Sets SQUADALA_VIA (present,
# delta, full), SQUADALA_SHA and SQUADALA_PROGRAM. Fails (said) when not even the full file could be had; nothing old
# is replaced before the new program is whole and checked.
squadala_fetch_builder() {
    local m out=$2 base=${3-} base_sha=${4-} program url full_name full_sha full_size d dname dsha dsize dbase
    local stage made why= said= zstd arg i
    local -a decode=()
    m=$(json_flat "$1") || { say "$1 cannot be read."; return 1; }
    program=$(json_flat_get "$m" platforms/linux-x64/program)
    url=$(json_flat_get "$m" url)
    full_name=$(json_flat_get "$m" platforms/linux-x64/full/name)
    full_sha=$(json_flat_get "$m" platforms/linux-x64/full/sha256)
    full_size=$(json_flat_get "$m" platforms/linux-x64/full/size)
    [[ -n $program && $program != */* && -n $full_name && $full_name != */* && $full_sha =~ ^[0-9a-f]{64}$ && $full_size =~ ^[0-9]+$ ]] ||
        { say "$1 is not a squadala-builders.json this kit reads."; return 1; }
    SQUADALA_PROGRAM=$out/$program SQUADALA_SHA=$full_sha SQUADALA_VIA=present
    if [[ -f $SQUADALA_PROGRAM && $(sha256_of "$SQUADALA_PROGRAM") == "$full_sha" ]]; then
        chmod +x "$SQUADALA_PROGRAM"
        return 0
    fi
    stage=$out/.squadala-fetch
    rm -rf "$stage" && mkdir -p "$stage" || { say "Cannot write in $out."; return 1; }
    made=$stage/$full_name
    SQUADALA_VIA=
    base_sha=${base_sha,,}
    if [[ -n $base_sha ]]; then
        d=platforms/linux-x64/deltas/$base_sha
        dname=$(json_flat_get "$m" "$d/name")
        dsha=$(json_flat_get "$m" "$d/sha256")
        dsize=$(json_flat_get "$m" "$d/size")
        dbase=$(json_flat_get "$m" "$d/base")
        for i in 0 1 2 3; do
            arg=$(json_flat_get "$m" "decode/$i")
            [[ -n $arg ]] && decode+=("$arg")
        done
        zstd=$(squadala_zstd) || zstd=
        if [[ -z $dname || $dname == */* ]]; then
            said=1
            say "Your Longshot is not a version Squadala $(json_flat_get "$m" version) is made from, so it downloads its own copy ($(squadala_size "$full_size")). Your Longshot stays as it is."
        elif [[ -n $zstd && -f $base ]]; then
            if [[ $(sha256_of "$base") != "$base_sha" ]]; then
                why="your Longshot's program is not the $dbase release file (changed since it was installed)"
            else
                say "Downloading the Squadala builder: $(squadala_size "$dsize") (made from your Longshot $dbase; the whole file would be $(squadala_size "$full_size"))."
                if ! fetch_verified "$stage/$dname" "$dsha" "$url$dname"; then
                    why=$KIT_FETCH_WHY
                elif ! "$zstd" "${decode[@]}" -q -f --patch-from="$base" "$stage/$dname" -o "$made" 2>"$stage/zstd.txt"; then
                    why="zstd could not apply it ($(tr '\r\n' '  ' <"$stage/zstd.txt"))"
                elif [[ $(sha256_of "$made") != "$full_sha" ]]; then
                    why='the result is not the released file (SHA-256 differs)'
                else
                    SQUADALA_VIA=delta
                fi
            fi
            if [[ -z $SQUADALA_VIA ]]; then
                said=1
                say "The small download did not work ($why); downloading the whole file instead."
                rm -f "$made"
            fi
        fi
    fi
    if [[ -z $SQUADALA_VIA ]]; then
        [[ -n $said ]] || say "Downloading the Squadala builder: $(squadala_size "$full_size")."
        if ! fetch_verified "$made" "$full_sha" "$url$full_name"; then
            say "The Squadala builder could not be downloaded: $KIT_FETCH_WHY. Start Squadala again to retry."
            rm -rf "$stage"
            return 1
        fi
        SQUADALA_VIA=full
    fi
    # (a .previous already there is the last program a game was built with: kept)
    [[ -f $SQUADALA_PROGRAM && ! -f $SQUADALA_PROGRAM.previous ]] && mv -f "$SQUADALA_PROGRAM" "$SQUADALA_PROGRAM.previous"
    chmod +x "$made" && mv -f "$made" "$SQUADALA_PROGRAM" || { say "Cannot write $SQUADALA_PROGRAM."; rm -rf "$stage"; return 1; }
    rm -rf "$stage"
}

# squadala_install_module KIT VERSIONDIR: the co-op module's one home on v4, <version>/squadala/: hookshot_coop.so and
# any library beside it, the window icon, coop.ini and coop-options.ini (when there is none), coop-kit.txt (the kit's
# data folder).
squadala_install_module() {
    local kit=$1 to=$2/squadala so
    [[ -f $kit/data/longshot/hookshot_coop.so ]] || { say "No data/longshot/hookshot_coop.so in this kit: co-op cannot be put in."; return 1; }
    mkdir -p "$to" || return 1
    for so in "$kit"/data/longshot/*.so; do
        cp -f -- "$so" "$to/${so##*/}.new" && mv -f -- "$to/${so##*/}.new" "$to/${so##*/}" || return 1
    done
    if [[ -f $kit/data/squadala-icon.png ]]; then cp -f -- "$kit/data/squadala-icon.png" "$to/squadala-icon.png" || return 1; fi
    if [[ ! -f $to/coop.ini && -f $kit/scripts/coop.ini.template ]]; then
        sed -e 's/^\(server\|name\|password\) = @[A-Z]*@\r\?$/# \1 =/' -e 's/@PORT@/27510/' \
            "$kit/scripts/coop.ini.template" >"$to/coop.ini" || return 1
    fi
    if [[ ! -f $to/coop-options.ini && -f $kit/data/coop-options.ini ]]; then
        cp -- "$kit/data/coop-options.ini" "$to/coop-options.ini" || return 1
    fi
    printf '%s\n' "$kit/data" >"$to/coop-kit.txt"
}

# squadala_copy_v3_saves GAMEDIR TOSAVEDIR: the save slots of this kit's 0.13 game (user/save/<account>/slot_*,
# account.sav, option.sav; the co-op guest folders <account>-coop are left). Fails when it has none.
squadala_copy_v3_saves() {
    local from=$1/user/save to=$2 a f found=1
    for a in "$from"/*/; do
        a=${a%/}
        [[ -d $a && $a != *-coop ]] && compgen -G "$a/slot_*" >/dev/null || continue
        mkdir -p "$to/${a##*/}" || return 1
        for f in "$a"/slot_* "$a/account.sav" "$a/option.sav"; do
            [[ -e $f ]] && { cp -a -- "$f" "$to/${a##*/}/" || return 1; }
        done
        found=0
    done
    return "$found"
}

# squadala_new_profile DIR FROM GAME UPSCALERS V3GAME: Squadala's profile, made once from the player's profile FROM
# ('' : a fresh one): profile.json, then saves/, settings/ and longshot_env.txt copied once; never mods/ or trust.json.
# The 0.13 kit game's saves come first; a saves/ already there is the player's and is left. An existing profile.json is
# left as it is. Sets SQUADALA_SAVES_FROM (v3, longshot, kept or ''). Returns 0 when made now, 2 when it was there.
squadala_new_profile() {
    local dir=$1 from=${2-} game=${3-} upscalers=${4-} v3=${5-} theirs= language= ups= u i sub json
    SQUADALA_SAVES_FROM=
    [[ -f $dir/profile.json ]] && return 2
    mkdir -p "$dir" || return 1
    if [[ -n $from ]] && theirs=$(json_flat "$from/profile.json"); then
        language=$(json_flat_get "$theirs" language)
        for ((i = 0; i < 16; i++)); do
            u=$(json_flat_get "$theirs" "upscalers/$i")
            [[ -n $u ]] || break
            ups+=${ups:+,}$u
        done
    fi
    [[ -n $ups ]] || ups=$upscalers
    json="{\"v\": 1, \"name\": \"Squadala\""
    [[ -n $game ]] && json+=", \"game\": \"$(json_esc "$game")\""
    [[ -n $ups ]] && json+=", \"upscalers\": [\"$(json_esc "$ups" | sed 's/,/", "/g')\"]"
    [[ -n $language ]] && json+=", \"language\": \"$(json_esc "$language")\""
    [[ -n $from ]] && json+=", \"copy_of\": \"$(json_esc "${from##*/}")\""
    json+='}'
    if [[ -d $dir/saves ]]; then
        SQUADALA_SAVES_FROM=kept
    elif [[ -n $v3 ]] && squadala_copy_v3_saves "$v3" "$dir/saves/save"; then
        SQUADALA_SAVES_FROM=v3
    fi
    if [[ -n $from ]]; then
        for sub in saves settings; do
            [[ $sub == saves && -n $SQUADALA_SAVES_FROM ]] && continue
            [[ -d $from/$sub ]] || continue
            rm -rf "$dir/$sub.new"
            cp -R -- "$from/$sub" "$dir/$sub.new" || return 1
            rm -rf "${dir:?}/$sub" && mv "$dir/$sub.new" "$dir/$sub" || return 1
            [[ $sub == saves ]] && SQUADALA_SAVES_FROM=longshot
        done
        if [[ -f $from/longshot_env.txt ]]; then cp -- "$from/longshot_env.txt" "$dir/longshot_env.txt" || return 1; fi
    fi
    # (written last: a profile.json means the copy is whole; a start cut off before it copies again)
    printf '%s\n' "$json" >"$dir/profile.json.new" && mv -f "$dir/profile.json.new" "$dir/profile.json"
}

# squadala_profile_game DIR: the game file the Squadala profile DIR names (profile.json "game"; a relative one is the
# profile's, as the builder reads it). Fails when it names none.
squadala_profile_game() {
    local g
    g=$(json_str "$1/profile.json" game) && [[ -n $g ]] || return 1
    [[ $g == /* ]] || g=$1/$g
    printf '%s\n' "$g"
}

# squadala_set_profile_game DIR GAME: profile.json's "game" (the first, as json_str reads it) set to GAME, or put first in
# the object when it has none; every other byte kept. Written as Longshot's editors do: under DIR/.longshot-edit.lock
# (flock, waited for up to 2 s, when flock is there), the new text to profile.json.bak first, then profile.json
# rewritten in place, the .bak removed.
squadala_set_profile_game() {
    local file=$1/profile.json text next v re='"game"[[:space:]]*:[[:space:]]*"([^"\\]|\\.)*"'
    [[ -f $file ]] || return 0
    v="\"game\": \"$(json_esc "$2")\""
    (
        if command -v flock >/dev/null 2>&1; then
            exec 9>"$1/.longshot-edit.lock" || exit 1
            flock -w 2 9 || exit 1
        fi
        text=$(cat -- "$file"; printf x) || exit 1
        text=${text%x}
        if [[ $text =~ $re ]]; then
            next=${text%%"${BASH_REMATCH[0]}"*}$v${text#*"${BASH_REMATCH[0]}"}
        elif [[ $text == *'{'* ]]; then
            local rest=${text#*'{'} sep=', '
            [[ $rest =~ ^[[:space:]]*\} ]] && sep=
            next=${text%%'{'*}'{'$v$sep$rest
        else
            exit 1
        fi
        printf '%s' "$next" >"$file.bak" && printf '%s' "$next" >"$file" && rm -f -- "$file.bak"
    )
}

# squadala_write_install HOME KEY VALUE...: install.json, what was found and made; written beside, then moved over.
squadala_write_install() {
    local to=$1/install.json sep=
    shift
    {
        printf '{'
        while (($# >= 2)); do
            printf '%s\n  "%s": "%s"' "$sep" "$1" "$(json_esc "$2")"
            sep=,
            shift 2
        done
        printf '\n}\n'
    } >"$to.new" && mv -f "$to.new" "$to"
}

squadala_build_words() {   # BUILT(0|1) CACHE
    if (($1)); then say 'Checking the game (seconds; longer if something changed).'
    elif [[ -n $(ls -A "$2/work" 2>/dev/null) ]]; then say 'Building the game from the files your PC already built: about 3 minutes.'
    else say 'Building the game for the first time on this PC: about 10 minutes.'; fi
}

# squadala_run PROGRAM CACHE WHAT ARGS...: our program with LONGSHOT_CACHE = CACHE, a line every 10 s while it runs.
# Returns its exit code. (9>&-: it gets no copy of the start lock.)
squadala_run() {
    local program=$1 cache=$2 what=$3 pid s=0 code=0
    shift 3
    (cd "${program%/*}" && LONGSHOT_CACHE=$cache exec "$program" "$@") </dev/null 9>&- &
    pid=$!
    while kill -0 "$pid" 2>/dev/null; do
        sleep 1
        s=$((s + 1))
        ((s % 10 == 0)) && kill -0 "$pid" 2>/dev/null && printf '  %s... %d:%02d so far\n' "$what" $((s / 60)) $((s % 60))
    done
    wait "$pid" || code=$?
    return "$code"
}

# squadala_approve_kit_code PROGRAM PROFILE CACHE (fix-native-tabs-cs, owner 0.14.0-rc1: "Make sure it handles it for
# people who download our kit so they don't have to do that"): Longshot 4.1 builds a mod's ExeFS code only once the
# player accepted it, a mod of the emulators' layout too ("not applied: it waits for the player to accept it"), so a
# Character Select copy the kit put in had no code in the game and its NPC picks said Snail's mod was missing. The kit
# accepts the code of ITS OWN copies (mods/coop-puppet and a folder with the kit's coop-charsel.txt; a copy put in by
# hand is the player's to accept in the Mods tab) as longshot-install.ps1 Approve-SquadalaKitModCode does: `mod installed`
# gives each row's trust.asks and its code hash (sha256), `mod allow ID --yes --sha256 HASH` keeps that yes (no window,
# bound to the code as it is now). Before the build, so this build has the code. Never stops the start.
squadala_approve_kit_code() {
    local program=$1 profile=$2 cache=$3 d f py out pick id sha folders=() code
    for d in "$profile"/mods/*/; do
        d=${d%/}; f=${d##*/}
        [[ $f == coop-puppet || -f $d/coop-charsel.txt ]] || continue
        compgen -G "$d/exefs/*" >/dev/null || continue
        folders+=("$f")
    done
    ((${#folders[@]})) || return 0
    py=$(command -v python3 || command -v python || true)
    if [[ -z $py ]]; then
        say "  The code patches of the kit's mods were not checked (no python3 on this PC); if the Mods tab says one waits, accept it there."
        return 0
    fi
    out=$( (cd "${program%/*}" && LONGSHOT_CACHE=$cache "$program" mod --profile "$profile" --output json installed) </dev/null 2>/dev/null 9>&-) || out=
    pick=$(printf '%s' "$out" | "$py" -I -B -c '
import json, sys
rows = None
for line in sys.stdin.read().splitlines():
    line = line.strip()
    if line.startswith("{"):
        try:
            j = json.loads(line)
        except ValueError:
            continue
        mods = (j.get("result") or {}).get("mods") if isinstance(j, dict) else None
        if isinstance(mods, list):
            rows = mods
if rows is None:
    sys.exit(3)
for f in sys.argv[1:]:
    for r in rows:
        if isinstance(r, dict) and (r.get("id") == "local/" + f or r.get("path") == "mods/" + f):
            if (r.get("trust") or {}).get("asks") is True:
                print("%s\t%s\t%s" % (f, r.get("id"), r.get("sha256") or ""))
            break
' "${folders[@]}") || {
        say "  The code patches of the kit's mods could not be checked (Squadala's program gave no list of mods); if the Mods tab says one waits, accept it there."
        return 0
    }
    while IFS=$'\t' read -r f id sha; do
        [[ -n $f ]] || continue
        sha=${sha%$'\r'}
        [[ $f == coop-puppet ]] && f='co-op pack'
        if [[ -z $sha ]]; then
            say "  $f: its code patch waits to be accepted and Longshot gave no hash of it: accept it in the Mods tab."
            continue
        fi
        code=0
        (cd "${program%/*}" && LONGSHOT_CACHE=$cache exec "$program" mod --profile "$profile" --output json allow "$id" --yes --sha256 "$sha") </dev/null >/dev/null 2>&1 9>&- || code=$?
        if ((code == 0)); then say "  $f: its code patch accepted (the kit installed it), so it is in this build"
        else say "  $f: its code patch was not accepted (exit $code). Accept it in the Mods tab."; fi
    done <<<"$pick"
    return 0
}

# squadala_install KIT [--game FILE] [--repair]: find, say, install, build. Leaves SQUADALA_PROGRAM, SQUADALA_PROFILE
# and SQUADALA_CACHE for the start. Fails (said) when the game is not ready.
squadala_install() {
    local kit=$1 repair=0 game_arg= sq list bases was_from= none= asked= found line how base= facts= theirs tag version_dir
    local base_exe= base_sha= base_tag= base_profile= base_upscalers= base_game= cache= profile game= stored= v3= built=0 code=0
    local kit_release module_sha was_release was_module was_sha info build_dir record free
    shift
    while (($#)); do
        case $1 in
            --repair) repair=1 ;;
            --game) game_arg=${2-}; shift ;;
        esac
        shift
    done
    list=$kit/scripts/squadala-builders.json
    squadala_builders "$list" || { say "$list is not a list of Squadala programs for Linux."; return 1; }
    sq=$(squadala_home)
    was_from=$(squadala_install_get longshot_from) || was_from=
    none=$(squadala_install_get longshot_none) || none=
    bases=$(longshot_bases "$list")
    found=$(longshot_find "$was_from")
    if [[ -z $found && $none != yes ]] && kit_tty; then
        read -r -p "Where is your Longshot? Type its folder (the one with Longshot, or your launcher's folder). (Enter = I don't have it) " asked || asked=
        asked=${asked#[\"\']}; asked=${asked%[\"\']}
        asked=${asked/#\~\//$HOME/}
        if [[ -n $asked ]]; then
            found=$(longshot_find_in "$asked" | sed $'s/^/asked\t/')
            [[ -n $found ]] || say "No Longshot in $asked. Squadala goes on with its own copy."
        fi
    fi
    line=$(printf '%s\n' "$found" | longshot_select "$bases") || line=
    if [[ -n $line ]]; then
        how=${line%%$'\t'*} base=${line#*$'\t'}
        facts=$(mktemp) || return 1
        longshot_read "$base" "$how" >"$facts" || { rm -f "$facts"; say "No Longshot program in $base."; return 1; }
        base_exe=$(pin_get "$facts" exe) base_sha=$(pin_get "$facts" sha256) base_tag=$(pin_get "$facts" tag)
        base_profile=$(pin_get "$facts" profile) base_upscalers=$(pin_get "$facts" upscalers)
        base_game=$(pin_get "$facts" game) cache=$(pin_get "$facts" cache)
        rm -f "$facts"
    fi
    tag=$(json_flat_get "$(json_flat "$list")" longshot/tag)
    tag=${tag#v}
    [[ $tag =~ ^[0-9][0-9A-Za-z.+-]*$ ]] || { say "$list names no Longshot version."; return 1; }
    if [[ -n $base ]] && longshot_known "$base" "$bases"; then
        say "Found your Longshot ${base_tag#v}. Squadala will be added next to it. Your Longshot is not changed."
    elif [[ -n $base ]]; then
        theirs=${base_tag#v}
        say "Your Longshot is ${theirs:-of an unknown version}. Squadala is made for Longshot $tag, so it uses its own copy. Your Longshot stays as it is."
    else
        say 'No Longshot found: Squadala brings what it needs.'
    fi
    mkdir -p "$sq" || { say "Cannot make $sq."; return 1; }
    free=$(df -Pk "$sq" 2>/dev/null | awk 'NR == 2 { print $4 }')
    if [[ $free =~ ^[0-9]+$ ]] && ((free < ${OOT_COOP_TEST_FREE_KB:-$SQUADALA_FREE_KB})); then
        say "Squadala needs about 4 GB free in $sq (it has $((free / 1048576)) GB). Free some space, then start Squadala again."
        return 1
    fi

    version_dir=$sq/longshot-$tag
    kit_release=$(KIT=$kit kit_version) || kit_release=
    module_sha=$(sha256_of "$kit/data/longshot/hookshot_coop.so" 2>/dev/null) || module_sha=
    was_release=$(squadala_install_get kit_version) || was_release=
    was_module=$(squadala_install_get module_sha256) || was_module=
    was_sha=$(squadala_install_get program_sha256) || was_sha=
    squadala_fetch_builder "$list" "$version_dir" "$base_exe" "$base_sha" || return 1
    if [[ -n $was_sha && $was_sha != "$SQUADALA_SHA" ]]; then
        say "Updating Squadala (${was_release:-an older version} -> ${kit_release:-a test build}): its game program changed, so the changed parts of the game are built again (about 3 minutes). Your saves are kept."
    elif [[ -n $was_sha && ($was_module != "$module_sha" || $was_release != "$kit_release") ]]; then
        say "Updating Squadala (${was_release:-an older version} -> ${kit_release:-a test build}): co-op files only, seconds. Your saves are kept."
    fi
    squadala_install_module "$kit" "$version_dir" || return 1

    profile=$(squadala_profile_dir)
    game=$game_arg
    # (every stored path is checked before it is used: the profile's game file that is gone (moved, renamed, its drive not
    # mounted, a reinstall after an uninstall that kept the profile) is said and the next source is asked; the answer is
    # stored in the profile below, so a dead path is never taken again; Resolve-SquadalaGame on Windows)
    stored=$(squadala_profile_game "$profile") || stored=
    if [[ -z $game && -n $stored ]]; then
        if [[ -f $stored ]]; then game=$stored
        else say "Your game file is not at $stored any more (moved, renamed, or its drive is not mounted)."; fi
    fi
    [[ -z $game && -n $base_game && -f $base_game ]] && game=$base_game
    if [[ -z $game && -f $kit/data/game-files.txt ]]; then
        IFS= read -r game <"$kit/data/game-files.txt" || true
        game=${game%$'\r'}
        [[ $game == *.nup && -f $game ]] || game=
    fi
    if [[ -z $game ]] && kit_tty; then
        read -r -p 'Drag your game file (the .nup) into this window, then press Enter: ' game || game=
        game=${game#[\"\']}; game=${game%[\"\' ]}; game=${game%[\"\']}
    fi
    if [[ -z $game || ! -f $game ]]; then
        say 'Squadala needs your game file (the .nup) to build the game: start it from a terminal and drag the file in, or start with --game <your .nup>.'
        return 1
    fi
    game=$(cd "$(dirname "$game")" && pwd)/${game##*/}
    v3=
    [[ -d $kit/data/game/user/save ]] && v3=$kit/data/game
    code=0
    squadala_new_profile "$profile" "$base_profile" "$game" "$base_upscalers" "$v3" || code=$?
    if ((code == 0)); then
        case $SQUADALA_SAVES_FROM in
            v3) say "Your saves from this kit's 0.13 game were copied once into Squadala. That game folder is left as it is." ;;
            kept) say 'Your Squadala saves kept from before are used again.' ;;
            longshot) say "Your Longshot saves were copied once (from $base_profile). Squadala keeps its own from now on." ;;
        esac
        [[ -n $base_profile ]] && say "Your Longshot settings were copied once (from $base_profile)."
    elif ((code != 2)); then
        say "Squadala's profile could not be made in $profile."
        return 1
    fi
    if ((code == 2)) && [[ $stored != "$game" ]]; then
        squadala_set_profile_game "$profile" "$game" ||
            say "The game file's new place could not be stored in Squadala's profile (the next start asks again)."
    fi
    [[ -n $cache ]] || cache=$(longshot_cache "$version_dir")
    record=(v 1 kit "$kit" version_dir "$version_dir" program_sha256 "$SQUADALA_SHA" made_for "v$tag"
        longshot_from "${base:-$asked}" longshot_none "$([[ -n $base ]] && echo no || echo yes)" longshot_tag "$base_tag"
        longshot_sha256 "$base_sha" cache "$cache" profile_from "$base_profile" game "$game"
        kit_version "$kit_release" module_sha256 "$module_sha")
    build_dir=$(squadala_install_get game_dir) || build_dir=
    [[ -n $build_dir && -d $build_dir ]] && built=1
    squadala_write_install "$sq" "${record[@]}" game_dir "$build_dir" || return 1

    squadala_build_words "$built" "$cache"
    export OOT_COOP_KIT=$kit/data
    squadala_approve_kit_code "$SQUADALA_PROGRAM" "$profile" "$cache"   # (the kit's own mods' code in this build)
    code=0
    squadala_run "$SQUADALA_PROGRAM" "$cache" Building build --profile "$profile" --game "$game" --output user || code=$?
    if ((code == 123)); then say 'Squadala is already running (or building in another window).'; return 1; fi
    if ((code != 0)); then
        say "The game build did not finish (code $code). The builder said why above; its log is build.log in $cache/work."
        [[ -f $SQUADALA_PROGRAM.previous ]] && say "Squadala's program from before this update is kept beside it until the new game is built."
        return 1
    fi
    if [[ -f $SQUADALA_PROGRAM.previous ]]; then
        rm -f "$SQUADALA_PROGRAM.previous"
        say 'The new game is built: the program from before this update was removed.'
    fi
    # (asked once more: with no folder in install.json the log zip, the problem reports and the running-game check see no game)
    local try found_dir=
    for try in 1 2; do
        info=$(squadala_info "$SQUADALA_PROGRAM" "$profile" "$cache") && found_dir=$(longshot_info_get "$info" folder build) || found_dir=
        [[ -z $found_dir ]] || break
    done
    if [[ -n $found_dir ]]; then
        build_dir=$found_dir
    elif [[ -z $build_dir ]]; then
        say "Squadala's program did not say where it built the game. The game starts, but bash start-squadala.sh --logs and the problem reports may miss its log. The next start asks again."
    fi
    squadala_write_install "$sq" "${record[@]}" game_dir "$build_dir" || return 1
    if ((repair)); then
        code=0
        squadala_run "$SQUADALA_PROGRAM" "$cache" 'Checking the game folder' verify --profile "$profile" --repair --output user || code=$?
        if ((code != 0)); then say "The game folder check did not finish (code $code). bash start-squadala.sh --rebuild tries again."; return 1; fi
        say 'Repair: the game folder was checked (a damaged file was put back).'
    fi
    SQUADALA_PROFILE=$profile SQUADALA_CACHE=$cache
}
