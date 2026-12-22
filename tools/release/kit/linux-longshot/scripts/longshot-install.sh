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
# Row bs-14: the program Squadala put in OUTDIR before (and <program>.previous) is tried first, by its SHA-256 in the
# list's deltas (the last 2 released Squadala programs, base squadala-<version>); a missing or failed one goes on to
# BASE's delta, then the whole file (today's path).
# The program before is kept as <program>.previous until a game is built with the new one. Sets SQUADALA_VIA (present,
# delta, full), SQUADALA_SHA and SQUADALA_PROGRAM. Fails (said) when not even the full file could be had; nothing old
# is replaced before the new program is whole and checked.
squadala_fetch_builder() {
    local m out=$2 base=${3-} base_sha=${4-} program url full_name full_sha full_size d dname dsha dsize dbase
    local stage made why= said= zstd arg i own osha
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
    for i in 0 1 2 3; do
        arg=$(json_flat_get "$m" "decode/$i")
        [[ -n $arg ]] && decode+=("$arg")
    done
    zstd=$(squadala_zstd) || zstd=
    # (bs-14) the program Squadala installed before, then the one a game was last built with: the smallest delta
    for own in "$SQUADALA_PROGRAM" "$SQUADALA_PROGRAM.previous"; do
        [[ -z $SQUADALA_VIA && -n $zstd && -f $own ]] || continue
        osha=$(sha256_of "$own") || continue
        d=platforms/linux-x64/deltas/$osha
        dname=$(json_flat_get "$m" "$d/name")
        [[ -n $dname && $dname != */* ]] || continue
        dsha=$(json_flat_get "$m" "$d/sha256")
        dsize=$(json_flat_get "$m" "$d/size")
        dbase=$(json_flat_get "$m" "$d/base")
        if [[ $dbase == squadala-* ]]; then dbase="your Squadala ${dbase#squadala-}"; else dbase="your Longshot $dbase"; fi
        say "Downloading the Squadala builder: $(squadala_size "$dsize") (made from $dbase; the whole file would be $(squadala_size "$full_size"))."
        why=
        if ! fetch_verified "$stage/$dname" "$dsha" "$url$dname"; then
            why=$KIT_FETCH_WHY
        elif ! "$zstd" "${decode[@]}" -q -f --patch-from="$own" "$stage/$dname" -o "$made" 2>"$stage/zstd.txt"; then
            why="zstd could not apply it ($(tr '\r\n' '  ' <"$stage/zstd.txt"))"
        elif [[ $(sha256_of "$made") != "$full_sha" ]]; then
            why='the result is not the released file (SHA-256 differs)'
        else
            SQUADALA_VIA=delta
        fi
        rm -f "$stage/$dname"
        [[ -n $SQUADALA_VIA ]] || { say "The small download did not work ($why)."; rm -f "$made"; }
    done
    if [[ -z $SQUADALA_VIA && -n $base_sha ]]; then
        d=platforms/linux-x64/deltas/$base_sha
        dname=$(json_flat_get "$m" "$d/name")
        dsha=$(json_flat_get "$m" "$d/sha256")
        dsize=$(json_flat_get "$m" "$d/size")
        dbase=$(json_flat_get "$m" "$d/base")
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

# The player's own co-op files in a module home (as longshot-install.ps1's $SquadalaPlayerFiles; gold-race is a folder).
SQUADALA_PLAYER_FILES='coop.ini coop-options.ini player-key.txt coop-player.ini coop-name-checked.txt coop-bans.txt
    coop-saves.ini coop-difficulty.ini coop-ngplus.ini coop-character-ages.txt gold-race
    player-id.txt coop-host-key.txt coop-banlist.txt coop-known.txt'

# squadala_install_module KIT VERSIONDIR [PREVIOUSVERSIONDIR]: the co-op module's one home on v4, <version>/squadala/: hookshot_coop.so and
# any library beside it, the window icon, coop.ini and coop-options.ini (when there is none), coop-kit.txt (the kit's
# data folder). A new Longshot version has a new, empty home, so first the player's own files are copied from the version
# before (install.json's version_dir). A file already there is never written over.
squadala_install_module() {
    local kit=$1 to=$2/squadala before=${3-} so n
    [[ -f $kit/data/longshot/hookshot_coop.so ]] || { say "No data/longshot/hookshot_coop.so in this kit: co-op cannot be put in."; return 1; }
    mkdir -p "$to" || return 1
    if [[ -n $before ]]; then
        for n in $SQUADALA_PLAYER_FILES; do
            [[ -e $before/squadala/$n && ! -e $to/$n ]] || continue
            cp -a -- "$before/squadala/$n" "$to/$n" || { say "Your co-op file $n could not be copied from $before."; return 1; }
        done
    fi
    for so in "$kit"/data/longshot/*.so; do
        cp -f -- "$so" "$to/${so##*/}.new" && mv -f -- "$to/${so##*/}.new" "$to/${so##*/}" || return 1
    done
    # (the Steam link beside the module, design-steam-relay-0144: the module starts it from its own folder)
    if [[ -f $kit/data/longshot/squadala-steam-link ]]; then
        cp -f -- "$kit/data/longshot/squadala-steam-link" "$to/squadala-steam-link.new" &&
            chmod 755 "$to/squadala-steam-link.new" && mv -f -- "$to/squadala-steam-link.new" "$to/squadala-steam-link" || return 1
        cp -f -- "$kit/data/longshot/steam_appid.txt" "$to/steam_appid.txt" || return 1
    fi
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
# Their upscalers come along, but never NVIDIA DLSS: its license is the builder's to write (licenses), and a first build
# whose profile lists DLSS without it is refused ("The game could not be built ... --accept-licenses nvidia", issue 435);
# squadala_upscaler_args asks for it before the build, as the Windows kit (no upscaler or license copied there).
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
            [[ ${u,,} == dlss ]] && continue
            ups+=${ups:+,}$u
        done
    fi
    if [[ -z $ups ]]; then
        IFS=, read -r -a sub <<<"$upscalers"
        for u in ${sub[@]+"${sub[@]}"}; do [[ -n $u && ${u,,} != dlss ]] && ups+=${ups:+,}$u; done
        sub=
    fi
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

# NVIDIA DLSS on Longshot 4 (issue 435). The builder (Longshot v4.1 build-driver runtimes.rs check_accepted) refuses a
# build whose profile lists dlss while profile.json's licenses has no "nvidia" at its DLSS pin (an update only leaves it
# out: build.rs upscaler_dropped). On Linux DLSS is the one upscaler with a license (runtimes.rs vendors: AMD's and
# Intel's files are Windows only). The pin is runtimes.rs DLSS_REPO's, as upscalers-v4.ps1's dlss Pin (the test keeps
# the two the same).
SQUADALA_DLSS_PIN=9981c6350dc58c0ce21f024fd65e31e851c31689
SQUADALA_DLSS_NOTICE="NVIDIA DLSS needs NVIDIA's DLSS SDK (v310.9.16), under the NVIDIA RTX SDKs license: https://github.com/NVIDIA/DLSS/blob/$SQUADALA_DLSS_PIN/LICENSE.txt. The files are the vendor's, not Longshot's; they stay on this PC, in the builder's cache and the game folder. Never share a game folder built with them."

# squadala_profile_upscalers PROFILE: profile.json's upscalers, lower case, comma separated ('' for none).
squadala_profile_upscalers() {
    local flat u i out=
    flat=$(json_flat "$1/profile.json") || return 0
    for ((i = 0; i < 16; i++)); do
        u=$(json_flat_get "$flat" "upscalers/$i")
        [[ -n $u ]] || break
        out+=${out:+,}${u,,}
    done
    printf '%s' "$out"
}

# squadala_dlss_held PROFILE: profile.json holds NVIDIA's license at this builder's DLSS pin.
squadala_dlss_held() {
    [[ $(json_flat_get "$(json_flat "$1/profile.json")" licenses/nvidia) == "$SQUADALA_DLSS_PIN" ]]
}

# squadala_upscaler_args PROFILE THEIRS ASKED MODE: the builder arguments for THIS build so that it never stops on NVIDIA's
# license (the Windows kit's Get-SquadalaStartUpscalerArgs and Set-SquadalaUpscaler, for DLSS). THEIRS: the upscalers
# the player's own Longshot builds with (comma separated); ASKED: install.json upscalers_asked; MODE: '' (a start),
# on (--dlss) or off (--no-dlss). DLSS is asked in a terminal when the profile lists it without the license, when the
# player's Longshot builds with it and it was never asked, or on --dlss: yes -> "--accept-licenses nvidia" (and dlss
# added to the list); no -> taken off the list. With nobody to ask, a profile listing DLSS without the license builds
# without it (taken off the list, said; --dlss from a terminal puts it back). --upscaler replaces the profile's whole
# list (play.rs), so the whole list is passed. Leaves SQUADALA_UP_ARGS (array) and SQUADALA_UP_ASKED (ASKED, or dlss
# once someone answered). Never fails.
squadala_upscaler_args() {
    local profile=$1 theirs=${2-} asked=${3-} mode=${4-} mine has=0 held=0 want=0 yes=0 drop=0 a= u keep=
    local -a list=()
    SQUADALA_UP_ARGS=() SQUADALA_UP_ASKED=$asked
    mine=$(squadala_profile_upscalers "$profile")
    [[ -n $mine ]] && IFS=, read -r -a list <<<"$mine"
    [[ ,$mine, == *,dlss,* ]] && has=1
    ((has)) && squadala_dlss_held "$profile" && held=1
    if [[ $mode == off ]]; then
        ((has)) || { say "NVIDIA DLSS is not in Squadala's game: nothing to change."; return 0; }
        drop=1 SQUADALA_UP_ASKED=dlss
        say 'NVIDIA DLSS off: the game is built again without it.'
    elif ((has && held)); then
        [[ $mode == on ]] && say "NVIDIA DLSS is in Squadala's game already (Graphics, Upscaler)."
        return 0
    else
        if [[ $mode == on ]] || ((has)); then want=1
        elif [[ ,${theirs,,}, == *,dlss,* && ,$asked, != *,dlss,* && ${SQUADALA_RESTART:-0} != 1 ]]; then want=1; fi
        ((want)) || return 0
        if kit_tty; then
            say ''
            if ((has)); then say "NVIDIA DLSS (NVIDIA RTX graphics cards) is chosen in Squadala's profile, but NVIDIA's license is not accepted for it yet:"
            else say "NVIDIA DLSS (NVIDIA RTX graphics cards): Squadala's builder downloads NVIDIA's files, under NVIDIA's own license:"; fi
            say "  $SQUADALA_DLSS_NOTICE"
            read -r -p "  Accept NVIDIA's license and build with DLSS? (y/n; n builds without it) " a || a=
            SQUADALA_UP_ASKED=dlss
            if [[ ${a,,} =~ ^(y|yes|j|ja)$ ]]; then yes=1
            else
                ((has)) && drop=1
                say "  NVIDIA's license not accepted: the game is built without DLSS (bash start-squadala.sh --dlss asks again)."
            fi
        elif ((has)); then
            drop=1
            say "NVIDIA DLSS is left out of this build: NVIDIA's license is not accepted for it in Squadala, and it can only be accepted in a terminal. To have DLSS: bash start-squadala.sh --dlss from a terminal."
        else
            [[ $mode == on ]] && say "NVIDIA DLSS needs NVIDIA's license accepted: run bash start-squadala.sh --dlss from a terminal."
            return 0
        fi
    fi
    if ((yes)); then
        if ((!has)); then
            list+=(dlss)
            SQUADALA_UP_ARGS+=(--upscaler "$(IFS=,; printf '%s' "${list[*]}")")
        fi
        SQUADALA_UP_ARGS+=(--accept-licenses nvidia)
    elif ((drop)); then
        for u in ${list[@]+"${list[@]}"}; do [[ $u == dlss ]] || keep+=${keep:+,}$u; done
        SQUADALA_UP_ARGS=(--upscaler "${keep:-none}")
    fi
    return 0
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
    local to=$1/install.json sep= seen
    shift
    # (the lost-device mark, problem_report.py mark_devlost_seen, is kept: no caller names it)
    seen=$(json_str "$to" devlost_seen) && [[ $seen ]] && set -- "$@" devlost_seen "$seen"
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

# squadala_shader_retry GAMEDIR TRIED RESTART(0|1): the Windows kit's Get-SquadalaShaderRetry (longshot-install.ps1), same rules.
# A shader preparation that stopped (Longshot's watchdog: nothing moved for 300 s; vk_main.cpp writes cache/longshot_prepare_skipped)
# leaves cache/longshot_prepare_failed_key.txt (shaders.rs note_failed), and Longshot's own check (would_prepare) never prepares
# again for that key. We try ONCE more per failed key: the note is removed before the build, so this build prepares again. The key
# tried is kept in install.json (shader_retry): the same key again is said and left (no loop). Not on a restart from the game's
# menu. Says its lines; leaves SQUADALA_SHADER_ACTION (none|retry|tried|later|builder) and SQUADALA_SHADER_KEY. Never fails a start.
squadala_shader_retry() {
    local dir=${1-} tried=${2-} restart=${3-0} failed key= skip=0 stopped
    SQUADALA_SHADER_ACTION=none SQUADALA_SHADER_KEY=
    [[ -n $dir ]] || return 0
    failed=$dir/cache/longshot_prepare_failed_key.txt
    [[ -f $dir/cache/longshot_prepare_skipped ]] && skip=1
    if [[ -f $failed ]]; then key=$(tr -d '\r' <"$failed" 2>/dev/null | head -n1); key=${key#"${key%%[![:space:]]*}"}; key=${key%"${key##*[![:space:]]}"}; fi
    ((skip)) || [[ -n $key ]] || return 0
    SQUADALA_SHADER_KEY=$key
    stopped='The last shader preparation on this PC stopped (nothing moved for 5 minutes: the GPU driver or low memory), so the game builds each shader the first time it is drawn and loading screens are long.'
    say "$stopped"
    if [[ -z $key ]]; then
        # (no failed note: Longshot's own check prepares again in this build)
        SQUADALA_SHADER_ACTION=builder
        say '  shaders: Longshot prepares them again in this build.'
    elif [[ $key == "$tried" ]]; then
        SQUADALA_SHADER_ACTION=tried
        say "  shaders: already tried once more for this driver and game, not again. Update the GPU driver and close big programs (a new driver tries again by itself), or delete $failed to try at the next start."
    elif ((restart)); then
        SQUADALA_SHADER_ACTION=later
        say '  shaders: tried once more at the next start from start-squadala.sh (not on a restart from the game).'
    elif rm -f -- "$failed" 2>/dev/null && [[ ! -e $failed ]]; then
        SQUADALA_SHADER_ACTION=retry
        say "  Preparing the shaders once more in this build (a few minutes). If it stops again, the game still starts and it is not tried again."
    else
        say "  shaders: $failed could not be removed: not tried again."
    fi
    return 0
}

# squadala_shader_retry_result GAMEDIR ACTION CODE: after the build, how the one retry above ended ('' when there was none).
squadala_shader_retry_result() {
    local dir=${1-} action=${2-} code=${3-0}
    [[ $action == retry || $action == builder ]] && [[ -n $dir ]] || return 0
    if ((code != 0)); then say '  shaders: the build did not finish, so the preparation is tried once more at the next start.'
    elif [[ -f $dir/cache/longshot_prepare_failed_key.txt || -f $dir/cache/longshot_prepare_skipped ]]; then
        say '  shaders: the preparation stopped again: the game builds each shader when it is first drawn (not tried again for this driver).'
    else say '  shaders: prepared again: loading screens should be short again.'; fi
    return 0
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
# fix-owner5b-u3 (review CHANGES 1 of fix-native-tabs-cs): only the pin's folder (KIT's data/longshot/CHARACTER-SELECT.txt
# folder=, with the kit's coop-charsel.txt) and the pack, and only when every file in its exefs is the kit's own code
# (sha256: the pin's code_sha256=, comma-separated; the pack's SQUADALA_PACK_CODE_SHA256, charsel-native.ips): a .ips put
# in beside it by hand or by another tool is the player's to accept in the Mods tab, as longshot-install.ps1 does.
SQUADALA_PACK_CODE_SHA256=e9e93e0b94d6946038455bc3767b149b479958fcfc17e3e381e41657cb691b5a
squadala_kit_code_foreign() {   # DIR HASH... : prints the exefs files (relative) whose sha256 is none of HASH
    local dir=$1 x h ok w; shift
    while IFS= read -r -d '' x; do
        h=$(sha256_of "$x") || h=
        ok=0
        for w in "$@"; do [[ -n $w && $h == "$w" ]] && ok=1; done
        ((ok)) || printf '%s\n' "${x#"$dir/exefs/"}"
    done < <(find "$dir/exefs" -type f -print0 2>/dev/null)
}
# squadala_bundled_mods KIT PROFILE (build-legacy-glitches-0144, owner 0.15.0): the mods the kit carries whole
# (KIT/data/longshot/mods/<folder>, each a manifest mod with a mod.toml: Legacy Glitches by Layz), as longshot-install.ps1
# Install-SquadalaBundledMods: each put into <profile>/mods/<folder> with the kit's stamp (coop-bundled.txt, the copy's
# content stamp), NEVER switched on (Longshot enters a manifest folder it has not listed off: the Mods tab's switch is the
# player's). A folder there without the stamp is the player's own: left alone; one with the kit's stamp now: nothing.
# Made in mods/_<folder>.new (Longshot skips a folder starting with _) and swapped in. Never stops the start.
# Prints the folders that hold the kit's copy now, one per line (squadala_approve_kit_code accepts their code).
SQUADALA_BUNDLED_STAMP=coop-bundled.txt
squadala_bundled_stamp() {   # DIR: sha256 of its "<file>:<sha256>" lines (C order), the stamp file left out
    [[ -d $1 ]] || return 0
    (cd "$1" && find . -type f ! -path "./$SQUADALA_BUNDLED_STAMP" -print0 | LC_ALL=C sort -z |
        while IFS= read -r -d '' x; do printf '%s:%s\n' "${x#./}" "$(sha256_of "$x")"; done) | sha256sum | cut -d' ' -f1
}
squadala_bundled_mods() {
    local kit=$1 profile=$2 src f dst want had name
    [[ -d $kit/data/longshot/mods ]] || return 0
    for src in "$kit"/data/longshot/mods/*/; do
        src=${src%/}; f=${src##*/}
        [[ $f =~ ^[A-Za-z0-9][A-Za-z0-9._-]*$ && -f $src/mod.toml ]] || continue
        dst=$profile/mods/$f
        want=$(squadala_bundled_stamp "$src")
        if [[ -e $dst ]]; then
            [[ -f $dst/$SQUADALA_BUNDLED_STAMP ]] || continue   # (the player's own copy)
            if [[ $(head -n1 "$dst/$SQUADALA_BUNDLED_STAMP" | tr -d '\r') == "$want" ]]; then printf '%s\n' "$f"; continue; fi
        fi
        had=0; [[ -e $dst ]] && had=1
        if rm -rf -- "$profile/mods/_$f.new" && mkdir -p "$profile/mods" && cp -R -- "$src" "$profile/mods/_$f.new" &&
            printf '%s\n' "$want" >"$profile/mods/_$f.new/$SQUADALA_BUNDLED_STAMP" && rm -rf -- "$dst" && mv -- "$profile/mods/_$f.new" "$dst"; then
            name=$(sed -n 's/^[[:space:]]*name[[:space:]]*=[[:space:]]*"\([^"]*\)".*/\1/p' "$dst/mod.toml" | head -n1)
            say "  ${name:-$f}: $( ((had)) && echo updated || echo added) in the Mods tab (off until you switch it on there)" >&2
            printf '%s\n' "$f"
        else
            say "  $f: the kit's copy could not be put into the profile; the next start tries again." >&2
        fi
    done
}
squadala_mod_toml_id() {   # DIR: its mod.toml's id, empty without one
    [[ -f $1/mod.toml ]] && sed -n 's/^[[:space:]]*id[[:space:]]*=[[:space:]]*"\([^"]*\)".*/\1/p' "$1/mod.toml" | head -n1
}

squadala_approve_kit_code() {
    local program=$1 profile=$2 cache=$3 kit=${4:-} d f py out pick id sha folders=() code csf= cshash= foreign bundled= kh
    if [[ -n $kit && -f $kit/data/longshot/CHARACTER-SELECT.txt ]]; then
        csf=$(pin_get "$kit/data/longshot/CHARACTER-SELECT.txt" folder) || csf=
        cshash=$(pin_get "$kit/data/longshot/CHARACTER-SELECT.txt" code_sha256) || cshash=
    fi
    for d in "$profile"/mods/*/; do
        d=${d%/}; f=${d##*/}
        bundled=; [[ -n $kit && -f $d/$SQUADALA_BUNDLED_STAMP && -f $kit/data/longshot/mods/$f/mod.toml ]] && bundled=1
        [[ $f == coop-puppet || ( -n $csf && $f == "$csf" && -f $d/coop-charsel.txt ) || -n $bundled ]] || continue
        compgen -G "$d/exefs/*" >/dev/null || continue
        if [[ $f == coop-puppet ]]; then foreign=$(squadala_kit_code_foreign "$d" "$SQUADALA_PACK_CODE_SHA256")
        elif [[ -n $bundled ]]; then   # (a mod the kit carries whole: its own exefs files)
            kh=(); while IFS= read -r -d '' x; do kh+=("$(sha256_of "$x")"); done < <(find "$kit/data/longshot/mods/$f/exefs" -type f -print0 2>/dev/null)
            foreign=$(squadala_kit_code_foreign "$d" ${kh[@]+"${kh[@]}"})
        else foreign=$(IFS=,; squadala_kit_code_foreign "$d" $cshash); fi
        if [[ -n $foreign ]]; then
            say "  $f: its exefs has code the kit did not put there ($(printf '%s' "$foreign" | tr '\n' ' ')): the kit leaves it to you; if the Mods tab says it waits, accept it there only if you trust it."
            continue
        fi
        folders+=("$f"$'\t'"$(squadala_mod_toml_id "$d")")   # (the folder and its mod.toml id: a manifest mod's row has that id)
    done
    ((${#folders[@]})) || return 0
    py=
    for x in python3 python; do   # (the first that runs: Windows has a python3 stub that only opens the Store)
        command -v "$x" >/dev/null 2>&1 && "$x" -c '' >/dev/null 2>&1 </dev/null && { py=$(command -v "$x"); break; }
    done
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
for a in sys.argv[1:]:
    f, _, mid = a.partition("\t")
    for r in rows:
        if isinstance(r, dict) and (r.get("id") in ("local/" + f, mid or None) or r.get("path") == "mods/" + f):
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

# squadala_pack_step KIT PROFILE CACHE GAME (phase I6 on Linux, as puppet-pack.ps1): the puppet pack (how you see the other
# players, and the title menu's Host/Join rows) made from the game file into the profile's manual mod mods/coop-puppet,
# which Longshot 4 loads as local/coop-puppet. Made into mods/_coop-puppet.new (Longshot skips a folder that starts with _)
# and swapped in by renames, so a make that fails or is cut off leaves the pack from before. Made again only when its
# stamp changes (the pack tool's files, Character Select's characters), when a file its manifest names is gone
# (squadala_pack_gap), or with SQUADALA_PACK_FRESH=1 (--pack). On every start a pack in place is switched on in Longshot's
# list by squadala_enable_mod (so an enable that failed once is tried again); one the player switched off in the Mods tab
# stays off.
# Run before the build, which reads the pack. Never stops the start (a pack that cannot be made is said).
# Not here yet (Windows has them): the make beside the build, kept packs for other Character Select sets (data/pack-variants).
squadala_any_python() {   # the first python that runs (Windows has a python3 stub that only opens the Store)
    local x
    for x in python3 python; do
        command -v "$x" >/dev/null 2>&1 && "$x" -c '' >/dev/null 2>&1 </dev/null && { command -v "$x"; return 0; }
    done
    return 1
}
# squadala_builder_python KIT (build-linux-v4-i3-0144; the Linux twin of puppet-pack.ps1 Get-SquadalaPackPython): the
# Python of Longshot's Linux builder (numpy, zstandard, astc_encoder, texture2ddecoder: the pack tool and Character
# Select's tool run on it). Longshot 4 carries no Python and tools.lock has no linux-x64 Python (the Linux AppImage
# carries its own), so its one pinned source is the AppImage data/longshot/LINUX.txt names, as on Windows the Python is
# the one hookshot\TOOLS.txt's tools.lock names. Places, first hit: Squadala home's python/ (unpacked once, stamped with
# that AppImage's SHA-256, shared by every kit), else a 0.13 kit's data/builder/image (already on this PC), else the
# AppImage downloaded once (Longshot's server, then the co-op mirror; SHA-256 checked), unpacked (no FUSE) into
# <home>/python and the 95 MB file deleted. Sets SQUADALA_BUILDER_PY (its python3), or fails with SQUADALA_BUILDER_PY_WHY.
# Call it directly (not in $(...)): the two variables are its answer. No v3 build is run.
SQUADALA_BUILDER_PY='' SQUADALA_BUILDER_PY_WHY=''
# squadala_builder_python_here KIT: that Python when it is on this PC already (nothing downloaded), else nothing.
squadala_builder_python_here() {
    local pin=$1/data/longshot/LINUX.txt to want
    to=$(squadala_home)/python
    want=$( [[ -f $pin ]] && pin_get "$pin" sha256 ) || want=''
    if [[ -x $to/usr/python/bin/python3 && ( -z $want || $(cat "$to/.stamp" 2>/dev/null) == "$want" ) ]]; then
        printf '%s\n' "$to/usr/python/bin/python3"
    elif [[ -x $1/data/builder/image/usr/python/bin/python3 ]]; then
        printf '%s\n' "$1/data/builder/image/usr/python/bin/python3"
    fi
    return 0
}
squadala_builder_python() {
    # (fix-kit-download-part-race-0151, as Get-SquadalaPackPython's 'Python' mutex: one window per Squadala home gets and
    # unpacks it (shared python.new/python.old); a second one waits up to 10 min, then takes the Python the first put in)
    local lk='' rc=0 dl
    dl=$(squadala_home)/downloads
    if command -v flock >/dev/null 2>&1 && mkdir -p "$dl" 2>/dev/null && exec {lk}>"$dl/.python.lock"; then
        if ! flock -n "$lk"; then
            say "  Another Squadala window is getting Longshot's builder Python: waiting for it ..."
            if ! flock -w "${SQUADALA_PY_WAIT:-600}" "$lk"; then
                exec {lk}>&-
                SQUADALA_BUILDER_PY='' SQUADALA_BUILDER_PY_WHY='another Squadala window is still getting it: the next start uses it'; return 1
            fi
        fi
    else lk=''; fi
    squadala_builder_python_get "$@" || rc=$?
    # (row 2133: there is not enough, it must run here too; one unpacked by an earlier kit as well)
    if ((rc == 0)) && ! squadala_python_fit "$SQUADALA_BUILDER_PY"; then
        SQUADALA_BUILDER_PY='' SQUADALA_BUILDER_PY_WHY=$SQUADALA_FIT_WHY rc=1
    fi
    [[ -z $lk ]] || exec {lk}>&-
    return $rc
}
squadala_builder_python_get() {
    local kit=$1 pin=$1/data/longshot/LINUX.txt sq to py name url want mirror dl new old
    SQUADALA_BUILDER_PY='' SQUADALA_BUILDER_PY_WHY=''
    sq=$(squadala_home) to=$sq/python
    py=$to/usr/python/bin/python3
    want=$( [[ -f $pin ]] && pin_get "$pin" sha256 ) || want=''
    local here
    here=$(squadala_builder_python_here "$kit")
    if [[ -n $here ]]; then SQUADALA_BUILDER_PY=$here; return 0; fi
    name=$( [[ -f $pin ]] && pin_get "$pin" appimage ) || name=''
    url=$( [[ -f $pin ]] && pin_get "$pin" url ) || url=''
    if [[ -z $want || -z $name || -z $url || ! $name =~ ^[A-Za-z0-9._-]+$ ]]; then
        SQUADALA_BUILDER_PY_WHY='the kit has no data/longshot/LINUX.txt (unzip the whole kit again)'; return 1
    fi
    if [[ $url != https://git.magicbean.dev/MagicBeanDev/Longshot/releases/download/* && -z ${OOT_COOP_FETCH_LOCAL-} ]]; then
        SQUADALA_BUILDER_PY_WHY="data/longshot/LINUX.txt names no Longshot release download ($url)"; return 1
    fi
    mirror=${OOT_COOP_MIRROR:-$(pin_get "$pin" mirror || true)}
    mirror=${mirror%/}
    [[ -z $mirror || $mirror == https://* || -n ${OOT_COOP_FETCH_LOCAL-} ]] || mirror=''
    dl=$sq/downloads new=$to.new old=$to.old
    mkdir -p "$dl" || { SQUADALA_BUILDER_PY_WHY="$dl could not be made"; return 1; }
    say "  Getting Longshot's builder Python (about 95 MB, once) ..."
    if [[ ! -f $dl/$name || $(sha256_of "$dl/$name") != "$want" ]]; then
        if ! fetch_verified "$dl/$name" "$want" "$url" ${mirror:+"$mirror/$name"}; then
            SQUADALA_BUILDER_PY_WHY="its download failed: $KIT_FETCH_WHY"; return 1
        fi
    fi
    chmod +x "$dl/$name"
    rm -rf "$new" "$old"
    mkdir -p "$new" || { SQUADALA_BUILDER_PY_WHY="$new could not be made"; return 1; }
    if ! squadala_appimage_unpack "$dl/$name" "$new"; then
        rm -rf "$new"
        SQUADALA_BUILDER_PY_WHY="its AppImage could not be unpacked: $SQUADALA_UNPACK_WHY"; return 1
    fi
    if [[ ! -x $new/squashfs-root/usr/python/bin/python3 ]]; then
        rm -rf "$new"
        SQUADALA_BUILDER_PY_WHY="$name was unpacked but has no usr/python/bin/python3"; return 1
    fi
    printf '%s' "$want" >"$new/squashfs-root/.stamp"
    # (the new folder REPLACES python/: the old one kept aside until the new one is in, as Get-SquadalaPackPython)
    if [[ -e $to ]] && ! mv -T -- "$to" "$old"; then rm -rf "$new"; SQUADALA_BUILDER_PY_WHY="$to is in use"; return 1; fi
    if ! mv -T -- "$new/squashfs-root" "$to"; then
        [[ -e $old && ! -e $to ]] && mv -T -- "$old" "$to"
        rm -rf "$new"; SQUADALA_BUILDER_PY_WHY="$to could not be written"; return 1
    fi
    rm -rf "$new" "$old" "$dl/$name"
    SQUADALA_BUILDER_PY=$py
}

# squadala_pack_python KIT (fix-linux-no-coop-0141): SQUADALA_PACK_PY, the Python that can make the pack. The pack tool needs
# the zstandard package (tools/puppet_pack/zs.py, nup.py: "this tool needs the 'zstandard' Python package"); the python3 of
# SteamOS and of most distros has none, so on 0.14.0 every make failed and no pack was ever made (no Multiplayer row on the
# title, the others' look and your own tunic colour missing: rows 587/642/647/652/653, Discord 12-10). As the 0.13 kit did
# (build.sh: the pack on Longshot's builder Python, numpy added): that Python first when it is here (squadala_builder_python:
# about 95 MB, got once, as squadala_charsel), else the PC's python3/python when it has zstandard, else that Python got. None: 1, SQUADALA_PACK_PY_WHY says
# why. numpy (Character Select's voices only) is pip-installed once into the builder's Python, as squadala_charsel does.
# OOT_COOP_PACK_PY (tests): used as it is.
SQUADALA_PACK_PY='' SQUADALA_PACK_PY_WHY=''
squadala_py_zstd() { "$1" -I -c 'import zstandard' >/dev/null 2>&1 </dev/null; }
squadala_pack_python() {
    local kit=$1 bpy x pc=''
    SQUADALA_PACK_PY='' SQUADALA_PACK_PY_WHY=''
    if [[ -n ${OOT_COOP_PACK_PY-} ]]; then SQUADALA_PACK_PY=$OOT_COOP_PACK_PY; return 0; fi
    # (the builder Python already on this PC first: squadala_builder_python downloads only when it has none in place)
    bpy=$(squadala_builder_python_here "$kit")
    if [[ -z $bpy ]] || ! squadala_py_zstd "$bpy"; then
        for x in python3 python; do
            command -v "$x" >/dev/null 2>&1 && "$x" -c '' >/dev/null 2>&1 </dev/null || continue
            [[ -n $pc ]] || pc=$(command -v "$x")
            if squadala_py_zstd "$x"; then SQUADALA_PACK_PY=$(command -v "$x"); return 0; fi
        done
        say "  The puppet pack needs Python's zstandard package${pc:+ ($pc has none)}: using Longshot's builder Python (it has it)."
        bpy=''
        squadala_builder_python "$kit" && bpy=$SQUADALA_BUILDER_PY
        if [[ -z $bpy ]] || ! squadala_py_zstd "$bpy"; then
            [[ -z $bpy ]] || SQUADALA_BUILDER_PY_WHY="its zstandard does not load: $(squadala_last_line "$("$bpy" -I -c 'import zstandard' 2>&1 </dev/null)")"
            if [[ -n $pc ]]; then
                SQUADALA_PACK_PY_WHY="$pc has no zstandard package and Longshot's builder Python could not be had${SQUADALA_BUILDER_PY_WHY:+ ($SQUADALA_BUILDER_PY_WHY)}"
            else
                SQUADALA_PACK_PY_WHY="no python3 on this PC and Longshot's builder Python could not be had${SQUADALA_BUILDER_PY_WHY:+ ($SQUADALA_BUILDER_PY_WHY)}"
            fi
            return 1
        fi
    fi
    SQUADALA_PACK_PY=$bpy
    if ! "$bpy" -I -c 'import numpy' >/dev/null 2>&1 </dev/null; then
        "$bpy" -I -m pip install --quiet --disable-pip-version-check --retries 1 --timeout 15 numpy </dev/null >/dev/null 2>&1 || true
    fi
    return 0
}
squadala_charsel_dirs() {   # MODS: the folders (relative) a Character Select characters.json is looked for in, as the pack
    # tool's character_select_folders: each folder in MODS, then each mod folder deeper down (romfs or exefs in it, up to
    # four deep, none of its folders starting with '-', '_' or '.', not under contents/: merge_tables.py find_mods).
    # Row 2095: his release zip extracted into mods puts the mod at <zip folder>/mods/OoT Character Select.
    ( cd "$1" 2>/dev/null || exit 0
      for d in */; do if [[ -d $d ]]; then printf '%s\n' "${d%/}"; fi; done | LC_ALL=C sort || true
      { find . -mindepth 3 -maxdepth 5 -name characters.json -not -path '*/[-_.]*' -not -path './contents/*' 2>/dev/null || true; } |
          while IFS= read -r f; do
              f=${f#./}; f=${f%/characters.json}
              if [[ -d $f/romfs || -d $f/exefs ]]; then printf '%s\n' "$f"; fi
          done | LC_ALL=C sort || true )
}
squadala_pack_stamp() {   # KIT PROFILE: one line that changes when the pack must be made again
    local tool=$1/data/tools/puppet_pack cs_json cs_name models stamp tab
    stamp="pack:4 menus:1 tool:$(cd "$tool" && LC_ALL=C sha256sum -- *.py $(compgen -G "*.json") | sha256sum | cut -d' ' -f1)"
    # (the Character Select mod, as build.sh: its folder, characters and NPC models, and the Characters tab the pack is
    # made for. With only his default part (no NPC models) the tab alone changed and the pack was never made again: it
    # kept co-op's own tab beside his, both adding his saved values (Windows row 530 Get-PuppetPackHint; rows 2095-2097))
    while IFS= read -r cs_name; do
        cs_json=$2/mods/$cs_name/characters.json
        [[ -f $cs_json && $cs_name != [-_.]* ]] || continue
        grep -q '"OoT Character Select"' "$cs_json" 2>/dev/null || continue
        models=$(cd "${cs_json%/*}/romfs/Model" 2>/dev/null && LC_ALL=C ls -1 | { grep -E '^Player_(Child|Adult)_C[0-9]{3}\.Player_(Child|Adult)\.bfres\.zs$' || true; } | sha256sum | cut -d' ' -f1) || models=none
        tab=own   # (his code patch in his exefs: his Characters tab, build.py charsel_native_wanted)
        if ls -1 "${cs_json%/*}/exefs" 2>/dev/null | grep -qiE '\.(ips|pchtxt)$'; then tab=his; fi
        stamp+=" charsel:$cs_name characters:$(sha256_of "$cs_json") models:$models tab:$tab"
        break
    done < <(squadala_charsel_dirs "$2/mods")
    printf '%s' "$stamp"
}
# squadala_pack_gap PY MOD: the first file the pack's manifest names that is gone (a make cut off half way, a hand-copied
# pack): the look files and each tunic's files, as v3 build.sh pack_gap and Windows Get-KitPuppetPackGaps. Empty: none.
squadala_pack_gap() {
    [[ -f $2/coop_puppet.json ]] || return 0
    "$1" -I -B -c '
import json, os, sys
d = sys.argv[1]
try:
    m = json.load(open(os.path.join(d, "coop_puppet.json"), encoding="utf-8"))
except Exception:
    print("coop_puppet.json"); sys.exit()
if not isinstance(m, dict):
    print("coop_puppet.json"); sys.exit()
want = list((m.get("look_files") or {}).values())
want += ["romfs/" + f for fs in (m.get("tunics") or {}).values() for f in (fs or [])]
# (fix-pack-stale-why-0144: the own green tunic copy the module needs; a pack before npc-colour has none.
# Only with a green tunic: the tool writes it with green, so a pack made without green is never made again for it)
if "green" in (m.get("tunics") or {}):
    want.append("coop_self/green.Angin_Tile_S_Alb.bntx.zs")
gone = [f for f in want if f and not os.path.isfile(os.path.join(d, f))]
if gone:
    print(gone[0])
# (design-trial-hud-icons-0152 phase 2: every pack the tool makes now says "hud_icons", 0 when it made none; a manifest
# without the key is from an older tool, so the Trial HUD shows names only. The key only, never its files: no loop)
elif "hud_icons" not in m:
    print("the Trial HUD icons (coop_puppet.json \"hud_icons\")")
' "$2" 2>/dev/null </dev/null || true
}
# design-pack-parts-0144 phase 4: squadala_pack_held NOTE: 0 while a make started beside the game at an earlier start runs
# (REFRESH: it holds one byte of NOTE, data/pack-make.txt, past its text: build.py --lock, parts.MakeLock).
squadala_pack_held() {
    [[ -f $1 ]] || return 1
    local py
    py=$(squadala_any_python) || return 1
    "$py" -I -c 'import fcntl, sys
f = open(sys.argv[1], "r+b")
try:
    fcntl.lockf(f, fcntl.LOCK_EX | fcntl.LOCK_NB, 1, 1 << 20, 0)
except OSError:
    sys.exit(0)
sys.exit(1)' "$1" 2>/dev/null </dev/null
}
# squadala_pack_plan PY TOOL GAME MOD STORE: the tool's plan for the pack in place (build.py --plan, parts.plan_pack) as
# "<answer> <parts made> <of> <minutes>"; empty when it gives none (an older tool, an error: a wait).
squadala_pack_plan() {
    "$1" -I -B "$2/build.py" --romfs "$3" --mod-dir "$4" --parts-store "$5" --plan </dev/null 2>/dev/null | tail -n 1 |
        "$1" -I -c 'import json, sys
try:
    d = json.loads(sys.stdin.read())
    print(d["answer"], int(d.get("make", 0)), int(d.get("of", 9)), max(1, -(-int(d.get("seconds", 60)) // 60)))
except Exception:
    pass' 2>/dev/null
}
SQUADALA_PACK_MADE=0   # 1 when the step ends with a current pack in place (--pack says so)
squadala_pack_step() {   # the make (squadala_pack_make), then the pack in place switched on in Longshot's list
    local program=${SQUADALA_PROGRAM-}
    squadala_pack_make "$@"
    [[ -n $program && -f $2/mods/coop-puppet/coop_puppet.json ]] && squadala_enable_mod "$program" "$2" "$3" coop-puppet
    return 0
}
# fix-v4-pack-missing-0141: why this start has no pack, handed to the game by start.sh as SQUADALA_PACK_WHY (the module's
# "no puppet pack at ..." line says it: a problem report carries no line of this window). Empty: none said.
SQUADALA_PACK_WHY=
# fix-pack-make-crash-0144: squadala_pack_last_error LOG: the make's last word for the why line (160 characters at most):
# a Python that stopped itself (-X faulthandler) says its fatal line, then its stack newest call first: that line and its
# newest frame ('Fatal Python error: Aborted @ bfres.py:120 in read'); else the last line that is not empty.
squadala_pack_last_error() {
    local fatal frame
    fatal=$(grep -E '^Fatal Python error:' "$1" 2>/dev/null | tail -n 1)
    if [[ -n $fatal ]]; then
        frame=$(sed -n '/^Fatal Python error:/,$p' "$1" 2>/dev/null | grep -m1 -E '^ *File "[^"]+", line [0-9]+ in ' |
            sed -E 's|^ *File "([^"]*/)?([^"/]+)", line ([0-9]+) in (.*)$|\2:\3 in \4|')
        printf '%s' "$fatal${frame:+ @ $frame}" | cut -c1-160
    else
        grep -v '^[[:space:]]*$' "$1" 2>/dev/null | tail -n 1 | cut -c1-160
    fi
}
squadala_signal_words() {   # N: ', SIGABRT: ...' for the signals a crash ends with, '' for others
    case $1 in
        6) printf ', SIGABRT: its Python or a native part stopped itself' ;;
        11) printf ', SIGSEGV: a bad memory access in its Python or a native part' ;;
        9) printf ', SIGKILL: stopped from outside (out of memory?)' ;;
        4) printf ', SIGILL: a native part needs a CPU feature this PC lacks' ;;
        7) printf ', SIGBUS' ;;
    esac
}
# squadala_pack_fail_tail KIT WHY: the failed make's own last lines (the why, then pack-make.log's last 30), kept in
# data/logs/pack-make-failed.txt for the problem report (problem_report.py new_report pack_tail_file) and collect-logs:
# the game's log only has the why line (240 characters). A whole pack made removes it. Never stops the start.
squadala_pack_fail_tail() {
    local f=$1/data/logs/pack-make-failed.txt
    mkdir -p "$1/data/logs" 2>/dev/null || return 0
    {
        printf 'why: %s\nwhen: %s UTC\npack-make.log (last lines):\n' "$2" "$(date -u '+%Y-%m-%d %H:%M:%S')"
        grep -v '^[[:space:]]*$' "$1/data/pack-make.log" 2>/dev/null | tail -n 30 | cut -c1-300 | sed 's/^/  /'
    } >"$f" 2>/dev/null || true
}
squadala_pack_make() {
    SQUADALA_PACK_MADE=0 SQUADALA_PACK_WHY=
    local kit=$1 profile=$2 cache=$3 game=$4 tool=$1/data/tools/puppet_pack py stamp mod new old rc had=0 gap failed_bg=
    mod=$profile/mods/coop-puppet new=$profile/mods/_coop-puppet.new old=$profile/mods/_coop-puppet.old
    # (a kill between the two renames below left the pack as _coop-puppet.old: put it back before anything is removed)
    [[ ! -e $mod && -f $old/coop_puppet.json ]] && mv "$old" "$mod"
    if [[ ! -f $tool/build.py ]]; then
        say "  No puppet pack: this kit has no pack tool ($tool/build.py). The other players show as names only."
        SQUADALA_PACK_WHY='this kit has no pack tool (data/tools/puppet_pack/build.py)'
        return 0
    fi
    # REFRESH (design-pack-parts-0144 phase 4): a make started beside the game still runs -> none over it, the pack in
    # place is played; one that ended whole ("ready") goes in now, before the mods list and the build; one that failed is said.
    local note=$kit/data/pack-make.txt
    if squadala_pack_held "$note"; then
        say '  Puppet pack: a new one is still being made beside the game (started at an earlier start); this start plays with the pack in place, and the new one goes in at the next start.'
        SQUADALA_PACK_WHY='a new pack was still being made beside the game (started at an earlier start): it goes in at the next start'
        return 0
    fi
    case $(head -n 1 "$note" 2>/dev/null) in
        ready)
            if [[ -f $new/coop_puppet.json ]]; then
                cp -f "$kit/data/pack-new.stamp" "$new/.coop-stamp" 2>/dev/null || rm -f "$new/.coop-stamp"
                if { [[ ! -e $mod ]] || mv "$mod" "$old"; } && mv "$new" "$mod"; then
                    rm -rf "$old"
                    rm -f "$kit/data/logs/pack-make-failed.txt"
                    say '  Puppet pack: the one made beside the game is in place now.'
                else
                    [[ ! -e $mod && -e $old ]] && mv "$old" "$mod"
                fi
            fi ;;
        failed)
            failed_bg=1
            say '  The puppet pack made beside the game last time could not be made (data/pack-make.log says why): the pack in place stays, and it is made again.'
            squadala_pack_fail_tail "$kit" "the make beside the game failed" ;;
    esac
    rm -f "$note" "$kit/data/pack-new.stamp"
    stamp=$(squadala_pack_stamp "$kit" "$profile") || stamp=
    [[ -f $mod/coop_puppet.json ]] && had=1
    if [[ -z ${SQUADALA_PACK_FRESH-} && -n $stamp && -f $mod/coop_puppet.json && $(cat "$mod/.coop-stamp" 2>/dev/null) == "$stamp" ]]; then
        # (any Python reads the manifest; none: the files are not checked, the pack in place is kept)
        py=$(squadala_any_python) || py=
        gap=''
        [[ -n $py ]] && gap=$(squadala_pack_gap "$py" "$mod")
        if [[ -z $gap ]]; then
            say '  puppet pack: up to date (made again only when the pack tool or the Character Select characters change)'
            SQUADALA_PACK_MADE=1 SQUADALA_PACK_WHY='judged up to date (not made again)'
            return 0
        fi
        say "  puppet pack: $gap is missing from it, so it is made again."
    fi
    squadala_pack_python "$kit" || {
        say "  No puppet pack this time ($SQUADALA_PACK_PY_WHY): the title has no Multiplayer row (press - on the title, View on a Steam Deck, for the Multiplayer tab) and the other players show as names only. Install it (your distro's python3-zstandard package; on NixOS python3.withPackages (p: [ p.zstandard ]) in environment.systemPackages: a pip install --user one is not seen, the pack runs its Python isolated), or start again to retry."
        SQUADALA_PACK_WHY="$SQUADALA_PACK_PY_WHY (the pack tool needs zstandard)"
        return 0
    }
    py=$SQUADALA_PACK_PY
    # REFRESH: the pack in place is whole and the tool's plan says it can be played (same format, same game): the make runs
    # in a session of its own (setsid: closing this window does not stop it) at low priority (--background), holding
    # data/pack-make.txt (--lock); its pack waits in _coop-puppet.new and goes in at the next start (above).
    if ((had)) && [[ -z ${SQUADALA_PACK_FRESH-} && -z $(squadala_pack_gap "$py" "$mod") ]]; then
        local p_ans='' p_make=0 p_of=9 p_min=1
        read -r p_ans p_make p_of p_min <<<"$(squadala_pack_plan "$py" "$tool" "$game" "$mod" "$kit/data/pack-parts")" || true
        if [[ $p_ans == refresh || $p_ans == none ]]; then
            rm -rf "$new" "$old"
            mkdir -p "$profile/mods" "$kit/data/voice-cache"
            printf '%s' "$stamp" >"$kit/data/pack-new.stamp"
            local bg=("$py" -I -B -u -X faulthandler "$tool/build.py" --romfs "$game" --mod-dir "$new" --title-rows --pause-tab
                --puppet-body=auto --puppet-liftable=auto --puppet-pvp=auto --enemy-forms --puppet-carry --voice-cache "$kit/data/voice-cache"
                --parts-store "$kit/data/pack-parts" --lock "$note" --background --out "$kit/data/pack-make.log" --err "$kit/data/pack-make.err")
            if command -v setsid >/dev/null 2>&1; then setsid "${bg[@]}" </dev/null >/dev/null 2>&1 9>&- &
            else nohup "${bg[@]}" </dev/null >/dev/null 2>&1 9>&- &
            fi
            disown 2>/dev/null || true
            if ((p_make > 0)); then p_ans="$p_make of $p_of parts are"; else p_ans='it is'; fi
            say "  Puppet pack: $p_ans being made again beside the game (about $p_min min); the game starts now with the pack in place, and the new pack goes in at your next start."
            SQUADALA_PACK_WHY="being made again beside the game: it goes in at the next start${failed_bg:+; the make beside the game failed last time (data/pack-make.log says why)}"
            return 0
        fi
    fi
    say '  Making the puppet pack (how you see the other players; 1 to 4 minutes; with the Character Select mod about 20 minutes the FIRST time: its characters'\'' voices are made from your game, then kept for later updates) ... The lines below count up: it is working, keep this window open.'
    # (numpy makes Character Select's voices from the game's own clips; without it they are silent, by design)
    "$py" -I -c 'import numpy' 2>/dev/null ||
        say "  numpy is not installed for $py: Character Select's characters stay silent (pip install numpy, then start with --pack)."
    rm -rf "$new" "$old"
    mkdir -p "$profile/mods" "$kit/data/voice-cache"
    rc=$kit/data/pack-make.rc
    rm -f "$rc"
    { "$py" -I -B -u -X faulthandler "$tool/build.py" --romfs "$game" --mod-dir "$new" --title-rows --pause-tab --puppet-body=auto \
            --puppet-liftable=auto --puppet-pvp=auto --enemy-forms --puppet-carry --voice-cache "$kit/data/voice-cache" --parts-store "$kit/data/pack-parts" \
            </dev/null 9>&- 2>&1 && echo 0 >"$rc" || echo $? >"$rc"; } | tee "$kit/data/pack-make.log" | sed 's/^/    /'   # (the make's own exit code, not sed's)
    if [[ $(cat "$rc" 2>/dev/null) != 0 || ! -f $new/coop_puppet.json ]]; then
        local last code what
        last=$(squadala_pack_last_error "$kit/data/pack-make.log")
        code=$(cat "$rc" 2>/dev/null || echo '?')
        what="the make failed (code $code)"
        # (fix-pack-make-crash-0144: 128+N is bash's code for a make killed by signal N: a crash, named as one)
        if [[ $code =~ ^[0-9]+$ ]] && ((code > 128 && code < 160)); then
            what="the make failed: it crashed (signal $((code - 128))$(squadala_signal_words $((code - 128))))"
        fi
        SQUADALA_PACK_WHY="$what${last:+; it said: $last}"
        squadala_pack_fail_tail "$kit" "$SQUADALA_PACK_WHY"
        rm -f "$rc"
        rm -rf "$new"
        if ((had)); then say '  The puppet pack could not be made (the lines above say why): the one from before stays. Every start tries again.'
        else say '  The puppet pack could not be made (the lines above say why): the game starts, but until it is made the title has no Multiplayer row (press - on the title, View on a Steam Deck, for the Multiplayer tab) and the other players show as names only. Every start tries again.'
        fi
        return 0
    fi
    rm -f "$rc"
    printf '%s' "$stamp" >"$new/.coop-stamp"
    if [[ -e $mod ]] && ! mv "$mod" "$old"; then
        rm -rf "$new"
        say '  The puppet pack was made but could not be put in place (is a file in it held open?): the one from before stays. Every start tries again.'
        SQUADALA_PACK_WHY='made, but the pack in place could not be moved aside (a file in it held open?)'
        return 0
    fi
    if ! mv "$new" "$mod"; then
        [[ -e $old ]] && mv "$old" "$mod"
        rm -rf "$new"
        say '  The puppet pack was made but could not be put in place: the one from before stays. Every start tries again.'
        SQUADALA_PACK_WHY='made, but it could not be put in place (a rename failed)'
        return 0
    fi
    rm -rf "$old"
    rm -f "$kit/data/logs/pack-make-failed.txt"
    SQUADALA_PACK_MADE=1
    say '  Puppet pack: made.'
    return 0
}

# fix-linux-v4-charsel: Character Select on Longshot 4, as longshot-install.ps1 Invoke-SquadalaCharacterSelect (design-v4-kit-mods
# P4): the 0.13 start's own step (scripts/charsel.sh charsel_step: asked once, the Characters page for every kit, the NPC
# characters on the player's yes, asked again with yes as the default when the last game picked one of them
# (coop-charsel-wanted.txt in the profile's mods), out after uninstall-character-select.sh, again after
# reinstall-character-select.sh) on Squadala's profile mods, before the code approval and the build so his ExeFS is in this
# build. His tool's Python is Longshot's builder's (squadala_builder_python: data/longshot/LINUX.txt's AppImage, once, the
# same Longshot release whose tools.lock Python the Windows kit uses); the game RomFS it reads is taken out of the .nup only
# when it runs, into <home>/downloads/charsel-romfs, removed here. The kit's copy is switched on (squadala_enable_mod) before
# the one-copy check. Never stops the start. Prints nothing on stdout but the step's lines.
# squadala_charsel KIT PROFILE GAME PROGRAM CACHE
squadala_charsel() {
    local kit=$1 profile=$2 game=$3 program=$4 cache=$5 sq py
    [[ -f $kit/data/longshot/CHARACTER-SELECT.txt && -f $kit/scripts/charsel.sh ]] || return 0
    sq=$(squadala_home)
    py=${OOT_COOP_CHARSEL_PY-}   # (OOT_COOP_CHARSEL_PY: tests)
    if [[ -z ${OOT_COOP_CHARSEL_PY-} ]]; then
        if squadala_builder_python "$kit"; then py=$SQUADALA_BUILDER_PY; else
            say "Character Select was not installed: Longshot's builder Python (it runs his tool) could not be had: $SQUADALA_BUILDER_PY_WHY. The game and co-op work without it; start again to retry."
            return 0
        fi
        # (numpy: his tool and his characters' voices; as build.sh does for the pack)
        if ! "$py" -I -c 'import numpy' >/dev/null 2>&1; then
            "$py" -I -m pip install --quiet numpy >/dev/null 2>&1 || true
        fi
    fi
    (
        KIT=$kit DATA=$kit/data LS=$kit/data/longshot PY=$py offline=${OOT_COOP_OFFLINE-}
        CS_HOME=$profile/mods CS_DL=$sq/downloads/charsel CS_ROMFS=$sq/downloads/charsel-romfs CS_NUP=$game
        mkdir -p "$CS_HOME"
        . "$kit/scripts/charsel.sh"
        charsel_step
        folder=$(charsel_folder) || folder=
        [[ -n $folder && -f $CS_HOME/$folder/coop-charsel.txt ]] && squadala_enable_mod "$program" "$profile" "$cache" "$folder"
        charsel_copies
    ) || say 'Character Select: its step stopped (said why above). The game starts without a change to it.'
    rm -rf "$sq/downloads/charsel-romfs" "$sq/downloads/charsel-romfs.part"
    return 0
}

# After the build, as Complete-SquadalaCharacterSelect: built (0) -> the state kept for an undo goes; not built -> the
# profile's mods go back to what the game was built with (the answer stays, the next start tries again); 123 (another
# start is building) -> nothing touched. squadala_charsel_done KIT PROFILE CODE
squadala_charsel_done() {
    local kit=$1 profile=$2 code=$3
    [[ -f $kit/data/longshot/CHARACTER-SELECT.txt && -f $kit/scripts/charsel.sh ]] || return 0
    ((code != 123)) || return 0
    (
        DATA=$kit/data LS=$kit/data/longshot CS_HOME=$profile/mods
        . "$kit/scripts/charsel.sh"
        if ((code == 0)); then charsel_confirm
        elif charsel_undo; then say 'Character Select: the game could not be built with it, so it is taken back out for now (the next start tries again).'
        fi
    ) || true
    return 0
}

# squadala_enable_mod PROGRAM PROFILE CACHE FOLDER: the kit's own mod <profile>/mods/FOLDER switched on in Longshot's list with
# Longshot's own `mod --profile P --output json enable ID`, as longshot-install.ps1 Enable-SquadalaMods: a folder the list
# does not name is entered off ("copied") once the list is recorded, so the kit's fresh copy would stay off and its code out
# of the game. No entry, or off with "copied" (Longshot's own record) -> enable; on -> nothing; off without "copied" (the
# player switched it off in the Mods tab) -> left off, said. ID: its mod.toml's id, else local/FOLDER (Get-KitModId).
# A failed enable is one line; the start goes on. Reads profile.json with python3 (said and skipped without it).
squadala_enable_mod() {
    local program=$1 profile=$2 cache=$3 f=$4 py= x st id out code=0 err
    [[ -d $profile/mods/$f ]] || return 0
    for x in python3 python; do
        command -v "$x" >/dev/null 2>&1 && "$x" -c '' >/dev/null 2>&1 </dev/null && { py=$(command -v "$x"); break; }
    done
    if [[ -z $py ]]; then
        say "  $f: not checked in Longshot's list (no python3 on this PC); if it is off in the Mods tab, switch it on there."
        return 0
    fi
    st=$("$py" -I -B -c '
import json, os, re, sys
mods, f = sys.argv[1], sys.argv[2]
mid = "local/" + f
try:
    with open(os.path.join(mods, f, "mod.toml"), encoding="utf-8") as t:
        for line in t:
            m = re.match(r"\s*id\s*=\s*\"([^\"]+)\"", line)
            if m:
                mid = m.group(1)
                break
except OSError:
    pass
state = "none"
try:
    with open(os.path.join(os.path.dirname(mods), "profile.json"), encoding="utf-8") as p:
        j = json.load(p)
    for e in (j.get("mods") or []) if isinstance(j, dict) else []:
        if isinstance(e, dict) and e.get("id") == mid:
            state = "on" if e.get("on", True) is True else ("copied" if e.get("copied") is True else "off")
            break
except (OSError, ValueError):
    pass
print(state + "\t" + mid)
' "$profile/mods" "$f") || { say "  $f: Longshot's list could not be read; if it is off in the Mods tab, switch it on there."; return 0; }
    id=${st#*$'\t'} st=${st%%$'\t'*}
    case $st in
        on) return 0 ;;
        off) say "  $f: left off (switched off in Squadala's Mods tab; switch it on there to have it in the game)."; return 0 ;;
    esac
    out=$( (cd "${program%/*}" && LONGSHOT_CACHE=$cache "$program" mod --profile "$profile" --output json enable "$id") </dev/null 2>/dev/null 9>&-) || code=$?
    if ((code == 0)); then
        say "  $f: switched on ($([[ $st == none ]] && echo "it was not in Longshot's list yet" || echo "it was off in Longshot's list"))"
        return 0
    fi
    err=$(printf '%s' "$out" | "$py" -I -B -c '
import json, sys
c = t = ""
for line in sys.stdin.read().splitlines():
    line = line.strip()
    if line.startswith("{"):
        try:
            e = (json.loads(line) or {}).get("error") or {}
        except (ValueError, AttributeError):
            continue
        c, t = str(e.get("code") or ""), str(e.get("text") or "")
print(c + ": " + t if c else "")
') || err=
    case $err in
        needs_trust:*) say "  $f: not switched on ($err). Accept it in the Mods tab." ;;
        not_found:*) say "  $f: not switched on ($err). Its folder is missing: the next start puts it back." ;;
        *) say "  $f: not switched on (${err:-exit $code}). Switch it on in the Mods tab." ;;
    esac
    return 0
}

# squadala_mod_id MODS FOLDER: Longshot 4's id for MODS/FOLDER: its mod.toml's id (OOTRR 0.9.1's seeds: local/randomizer-
# <seed in lower case>), else local/FOLDER (kit-paths.ps1 Get-KitModId).
squadala_mod_id() {
    local id=
    [[ -f $1/$2/mod.toml ]] && id=$(sed -n 's/^[[:space:]]*id[[:space:]]*=[[:space:]]*"\([^"]*\)".*/\1/p' "$1/$2/mod.toml" | head -n 1)
    printf '%s\n' "${id:-local/$2}"
}

# squadala_remove_mod PROGRAM PROFILE CACHE FOLDER: <profile>/mods/FOLDER out with Longshot's own `mod remove` (its entry and
# folder together; deleting the folder by hand would leave a stale entry), as longshot-install.ps1 Remove-SquadalaModFolder.
# Prints '' when it is gone, else why not.
squadala_remove_mod() {
    local program=$1 profile=$2 cache=$3 f=$4 id out code=0
    id=$(squadala_mod_id "$profile/mods" "$f")
    out=$( (cd "${program%/*}" && LONGSHOT_CACHE=$cache "$program" mod --profile "$profile" --output json remove "$id") </dev/null 2>/dev/null 9>&-) || code=$?
    if ((code != 0)); then
        # (no entry in Longshot's list at all: the folder alone goes)
        if [[ $out == *'"not_found"'* ]] && ! grep -qF "\"$id\"" "$profile/profile.json" 2>/dev/null; then
            rm -rf "$profile/mods/$f"
        else
            printf '%s\n' "$(printf '%s' "$out" | grep -o '"code"[[:space:]]*:[[:space:]]*"[^"]*"' | head -n 1 | sed 's/.*"\([^"]*\)"$/\1/')" | sed "s/^$/exit $code/"
            return 0
        fi
    fi
    [[ -d $profile/mods/$f ]] && printf 'its folder is still there\n'
    return 0
}

# The randomizer on Longshot 4 (the Linux twin of longshot-install.ps1 Invoke-SquadalaRandoStep; 0.13 does it in build.sh
# step 5): OOTRR (data/longshot/OOTRR.txt) into <Squadala home>/tools/ootrr, where the module finds it (coop_rando.cpp
# FindOotrr with CoopStartMerge::SquadalaHome; fix-rando-npcmod-linux-win-0142: the Linux Longshot 4 start put it nowhere,
# so Mods > Randomizer said "OOTRR ... is not in tools/ootrr in Squadala's folder"). Another release than the one there
# before: the seeds this PC can make again go with Longshot's `mod remove` (the game makes them again); a seed without its
# seed file here is kept and marked (row 474). Runs before the build, while the game is closed.
# squadala_rando_step KIT HOME PROGRAM PROFILE CACHE
squadala_rando_step() {
    local kit=$1 sq=$2 program=$3 profile=$4 cache=$5 rel had d name control why
    [[ -f $kit/data/longshot/OOTRR.txt ]] || return 0
    kit_ootrr_install "$kit/data/longshot/OOTRR.txt" "$sq" "$sq/downloads" "${OOT_COOP_OFFLINE-}" "${OOT_COOP_FETCH_LOCAL-}" || return 0
    rel=$KIT_OOTRR_REL had=${KIT_OOTRR_HAD%% *}
    [[ -n $had && $had != "$rel" ]] || return 0
    control=$profile/mods/oot-remake-randomizer
    for d in "$profile"/mods/randomizer-*/; do
        [[ -f ${d}coop-seed.txt && -f ${d}coop-rando.txt ]] || continue   # (put in by hand: the player's, kept)
        name=$(basename "$d")
        if [[ ! -f $control/$name.ootrr ]]; then
            : >"${d}coop-seed-kept.txt" || true
            say "  randomizer: seed $name kept (made with OOTRR $had, and this PC has no seed file to make it again with $rel): it may not match the other players' any more; ask the host for the seed made with the new OOTRR, or type its seed $(head -n 1 "${d}coop-seed.txt" | tr -d '\r') in Mods > Randomizer."
            continue
        fi
        why=$(squadala_remove_mod "$program" "$profile" "$cache" "$name")
        rm -f "$control/$name.ootrr" "$control/$name.spoiler.txt"
        if [[ -n $why ]]; then say "  randomizer: seed $name could not be removed for OOTRR $rel ($why)"
        else say "  randomizer: seed $name removed for OOTRR $rel: the game makes it again at its next start (another world: start a new save)"; fi
    done
}

# squadala_is_nup FILE: FILE is a .nup package (it starts with NUP 01, as Longshot's builder and the pack tool read it).
SQUADALA_NUP_WORDS='Your game file is the .nup your dumper wrote when you dumped the game: one big file (about 25 GB) whose name ends in .nup.'
squadala_is_nup() {
    [[ -f $1 ]] || return 1
    [[ $(head -c 4 -- "$1" 2>/dev/null | od -An -tx1 | tr -d ' \n') == 4e555001 ]]
}

# squadala_install KIT [--game FILE] [--repair] [--dlss|--no-dlss]: find, say, install, build. Leaves SQUADALA_PROGRAM, SQUADALA_PROFILE
# and SQUADALA_CACHE for the start. Fails (said) when the game is not ready.
squadala_install() {
    local kit=$1 repair=0 choose=0 game_arg= sq list bases was_from= none= asked= found line how base= facts= theirs tag version_dir
    local base_exe= base_sha= base_tag= base_profile= base_upscalers= base_game= cache= profile game= stored= v3= built=0 code=0
    local kit_release module_sha was_release was_module was_sha info build_dir record free was_retry= retry_key= f place to prebuilt
    local up_mode= was_asked=
    shift
    while (($#)); do
        case $1 in
            --repair) repair=1 ;;
            --dlss) up_mode=on ;;
            --no-dlss) up_mode=off ;;
            --game) game_arg=${2-}; shift ;;
            --choose-game) choose=1 ;;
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
    squadala_stray_builders_say "$kit"
    # (fix-disk-path-follows-longshot-0142: the home goes on the file system of the build cache / the Longshot / the kit,
    # never forced into ~/.local/share; an install there is moved once, squadala_move_home)
    if place=$(squadala_home_place "$kit" "$base" "$cache"); then
        to=${place%%$'\t'*}
        if [[ -f $to/install.json ]]; then
            squadala_set_home_pointer "$to" && { say "Squadala uses its folder $to again (${place#*$'\t'}); $sq is left as it is."; sq=$to; }
        elif [[ -d $sq && -n $(ls -A -- "$sq" 2>/dev/null) ]]; then
            say "Moving Squadala's folder to $to, ${place#*$'\t'}, so the game is not built where $sq is..."
            squadala_move_home "$sq" "$to" && sq=$to
        elif squadala_set_home_pointer "$to"; then
            say "Squadala puts its game in $to, ${place#*$'\t'}."
            sq=$to
        fi
    fi
    version_dir=$sq/longshot-$tag
    [[ -n $cache ]] || cache=$(squadala_cache_for '' "$sq" "$(squadala_install_get cache || true)" "$(longshot_cache "$version_dir")")
    # (room before anything is written: 4 GB beside Squadala, plus the game's unpacked files where the build puts them)
    prebuilt=0
    [[ -n $(ls -A -- "$version_dir/builds" 2>/dev/null) ]] && prebuilt=1
    squadala_room "$sq" "$cache" "$prebuilt" || return 1
    mkdir -p "$sq" || { say "Cannot make $sq (is its drive there?)."; return 1; }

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
    squadala_install_module "$kit" "$version_dir" "$(squadala_install_get version_dir)" || return 1

    profile=$(squadala_profile_dir)
    game=$game_arg
    # (every stored path is checked before it is used: the profile's game file that is gone (moved, renamed, its drive not
    # mounted, a reinstall after an uninstall that kept the profile) is said and the next source is asked; the answer is
    # stored in the profile below, so a dead path is never taken again; Resolve-SquadalaGame on Windows)
    # (a file is the game only when it is a .nup, NUP 01 at its start, as Longshot's builder reads it: report Sammy-Sama
    # 12-10 (0.14.0, Windows) gave longshot.exe, which was stored and built from; Test-SquadalaNupFile on Windows)
    stored=$(squadala_profile_game "$profile") || stored=
    # (--choose-game, the Windows kit's Tools\Choose Game File.bat: the PC's .nup files in a numbered list even when there
    # is one, or another dragged in; nothing chosen keeps the stored one; Select-SquadalaAnotherGame on Windows)
    if [[ -z $game ]] && ((choose)); then
        if ! kit_tty; then
            say '--choose-game needs a terminal to answer in: nothing changed.'
        else
            say 'Choose another game file for Squadala.'
            [[ -n $stored ]] && say "  The one you use now: $stored"
            kit_nup_check "$kit/data/builder/image/usr/python/bin/python3" "$kit/data/tools/puppet_pack" "$kit/data"
            say 'Looking for game files (.nup) on this PC...'
            kit_find_nups "$kit" "$stored" "${KIT_NUP_CHECK[@]}"
            KIT_NUP_PICK=''
            if ((${#KIT_NUPS[@]})); then KIT_NUP_LIST=1 kit_pick_nup; else say '  No other game file found on this PC.'; fi
            game=$KIT_NUP_PICK
            if [[ -z $game ]]; then
                read -r -p 'Drag your game file (the .nup) into this window, then press Enter (Enter alone = keep the one you have): ' game || game=
                game=${game#[\"\']}; game=${game%[\"\' ]}; game=${game%[\"\']}
            fi
            if [[ -n $game ]] && squadala_is_nup "$game"; then
                game=$(cd "$(dirname "$game")" && pwd)/${game##*/}
                if [[ $game == "$stored" ]]; then say '  That is the one you use now: nothing changed.'
                else
                    kit_newer_nups "$game" "$kit" "$sq/game-file-answers.txt"
                    for f in ${KIT_NEWER[@]+"${KIT_NEWER[@]}"}; do kit_nup_answered "$sq/game-file-answers.txt" "$f"; done
                    say "  Using $game from now on: the game is built from it."
                fi
            elif [[ -n $game ]]; then
                say "$game is not your game file (not a .nup). $SQUADALA_NUP_WORDS"; game=
            fi
        fi
    fi
    if [[ -z $game && -n $stored ]]; then
        if squadala_is_nup "$stored"; then
            game=$stored
            # (0.14.1: a newer .nup beside it, the kit or the kit's parent is asked about once, lib.sh kit_ask_newer_nup;
            # names only until a new file is there, then dumpcheck.py; no Python yet: not asked, as before)
            if ((!choose)) && declare -F kit_ask_newer_nup >/dev/null && kit_tty; then
                kit_newer_nups "$stored" "$kit" "$sq/game-file-answers.txt"
                if ((${#KIT_NEWER[@]})); then
                    kit_nup_check "$kit/data/builder/image/usr/python/bin/python3" "$kit/data/tools/puppet_pack" "$kit/data"
                    if [[ ${KIT_NUP_CHECK[0]} != true ]]; then
                        kit_ask_newer_nup "$stored" "$kit" "$sq/game-file-answers.txt" "${KIT_NUP_CHECK[@]}"
                        [[ -n $KIT_NUP_PICK ]] && squadala_is_nup "$KIT_NUP_PICK" && game=$(cd "$(dirname "$KIT_NUP_PICK")" && pwd)/${KIT_NUP_PICK##*/}
                    fi
                fi
            fi
        elif [[ -f $stored ]]; then say "Squadala's stored game file is wrong: $stored is not a .nup. $SQUADALA_NUP_WORDS"
        else say "Your game file is not at $stored any more (moved, renamed, or its drive is not mounted)."; fi
    fi
    [[ -z $game && -n $base_game ]] && squadala_is_nup "$base_game" && game=$base_game
    if [[ -z $game && -f $kit/data/game-files.txt ]]; then
        IFS= read -r game <"$kit/data/game-files.txt" || true
        game=${game%$'\r'}
        [[ $game == *.nup ]] && squadala_is_nup "$game" || game=
    fi
    if [[ -z $game ]] && declare -F kit_find_game_answer >/dev/null; then
        # (owner 12-10, 0.14.1: the PC is looked through before the question, lib.sh kit_find_game_answer; the right game
        # only: dumpcheck.py with the builder's Python, else the PC's)
        kit_nup_check "$kit/data/builder/image/usr/python/bin/python3" "$kit/data/tools/puppet_pack" "$kit/data"
        kit_find_game_answer "$kit" "$stored" "${KIT_NUP_CHECK[@]}"
        game=$KIT_NUP_PICK
    fi
    if [[ -z $game ]] && kit_tty; then
        read -r -p 'Drag your game file (the .nup) into this window, then press Enter: ' game || game=
        game=${game#[\"\']}; game=${game%[\"\' ]}; game=${game%[\"\']}
    fi
    if [[ -n $game && -f $game ]] && ! squadala_is_nup "$game"; then
        say "$game is not your game file (not a .nup). $SQUADALA_NUP_WORDS"
        game=
    fi
    if [[ -z $game ]]; then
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
    # (NVIDIA DLSS, issue 435: its license asked before the build, so the build never stops on it; the answer is in the
    # profile, written by the builder; install.json upscalers_asked only keeps whether it was asked)
    was_asked=$(squadala_install_get upscalers_asked) || was_asked=
    squadala_upscaler_args "$profile" "$base_upscalers" "$was_asked" "$up_mode"
    record+=(upscalers_asked "$SQUADALA_UP_ASKED")
    # (the failed shader key the kit already tried once more: kept across starts, squadala_shader_retry)
    was_retry=$(squadala_install_get shader_retry) || was_retry=
    record+=(shader_retry "$was_retry")
    build_dir=$(squadala_install_get game_dir) || build_dir=
    [[ -n $build_dir && -d $build_dir ]] && built=1
    squadala_write_install "$sq" "${record[@]}" game_dir "$build_dir" || return 1

    squadala_build_words "$built" "$cache"
    # (a shader preparation that stopped last time: tried once more in this build; never stops the start)
    squadala_shader_retry "$([[ $built == 1 ]] && echo "$build_dir")" "$was_retry" "${SQUADALA_RESTART:-0}"
    if [[ $SQUADALA_SHADER_ACTION == retry ]]; then
        record=("${record[@]:0:${#record[@]}-2}" shader_retry "$SQUADALA_SHADER_KEY")
        squadala_write_install "$sq" "${record[@]}" game_dir "$build_dir" || return 1
    fi
    export OOT_COOP_KIT=$kit/data
    squadala_charsel "$kit" "$profile" "$game" "$SQUADALA_PROGRAM" "$cache"   # (before the code approval and the build: his ExeFS in this build)
    squadala_rando_step "$kit" "$sq" "$SQUADALA_PROGRAM" "$profile" "$cache"   # (OOTRR into <home>/tools/ootrr, as Windows)
    squadala_pack_step "$kit" "$profile" "$cache" "$game"
    squadala_bundled_mods "$kit" "$profile" >/dev/null   # (build-legacy-glitches-0144: the mods the kit carries whole, put in off)
    squadala_approve_kit_code "$SQUADALA_PROGRAM" "$profile" "$cache" "$kit"   # (the kit's own mods' code in this build)
    code=0
    squadala_run "$SQUADALA_PROGRAM" "$cache" Building build --profile "$profile" --game "$game" ${SQUADALA_UP_ARGS[@]+"${SQUADALA_UP_ARGS[@]}"} --output user || code=$?
    squadala_charsel_done "$kit" "$profile" "$code"
    squadala_shader_retry_result "$([[ $built == 1 ]] && echo "$build_dir")" "$SQUADALA_SHADER_ACTION" "$code"
    if ((code == 123)); then say 'Squadala is already running (or building in another window).'; return 1; fi
    if ((code != 0)); then
        say "The game build did not finish (code $code). The builder said why above; its log is build.log in $cache/work."
        [[ -f $SQUADALA_PROGRAM.previous ]] && say "Squadala's program from before this update is kept beside it until the new game is built."
        return 1
    fi
    # Seeds older than the other mods' size tables (a puppet pack made again), built again in their own folders from
    # the profile's game file now that every size-table mod of this start is in place, before play (Windows:
    # longshot-install.ps1 Update-SquadalaRandoSeeds; a stale seed aborts the game while it loads).
    f=$(KIT_SEED_MODS=$profile/mods rando_tables | while IFS= read -r t; do printf '%s\t%s\n' "$(stat -c %Y "$t" 2>/dev/null || echo 0)" "$t"; done | sort -rn | head -n 1 | cut -f2-)
    [[ -z $f ]] || kit_rebuild_stale_seeds "$profile/mods" "$sq/tools/ootrr/ootrr" "$game" "$f" || true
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

# --- Co-op not in the game (fix-deck-no-mp-menu, player report "No Multiplayer menu after building", 0.14.0 Steam Deck) ---
# --- Where Squadala's home goes (fix-disk-path-follows-longshot-0142; the Windows twin is longshot-install.ps1
# Select-SquadalaHomePlace / Move-SquadalaHome / Test-SquadalaRoom). The builder hard-links the game's unpacked files
# from its cache into <home>/longshot-<tag>/builds/ only on one file system; across file systems it copies them (about
# 26 GB). So the home goes on the file system of the build cache (the player's Longshot's), else of their Longshot,
# else of the kit (an SD card on a Steam Deck); ~/.local/share/squadala only when that is the same one or SQUADALA_HOME
# names a place. A home put elsewhere is named in <data home>/squadala-home.txt (lib.sh squadala_home).
SQUADALA_FIRST_BUILD_KB=$((26 * 1024 * 1024))   # (the game's unpacked files: into a cold cache, or copied across file systems)

squadala_near() { local p=$1; while [[ -n $p && ! -e $p ]]; do p=${p%/*}; done; printf '%s\n' "${p:-/}"; }   # PATH or its nearest parent that is there
squadala_fs() { stat -c %d -- "$(squadala_near "$1")" 2>/dev/null; }   # PATH: its file system (device number)
squadala_free_kb() { df -Pk -- "$(squadala_near "$1")" 2>/dev/null | awk 'NR == 2 { print $4 }'; }
squadala_mount() { df -P -- "$(squadala_near "$1")" 2>/dev/null | awk 'NR == 2 { print $6 }'; }
squadala_cache_warm() { [[ -d $1 && -n $(ls -A -- "$1" 2>/dev/null) ]]; }
squadala_home_free() { [[ ! -e $1 ]] || [[ -d $1 && ( -f $1/install.json || -z $(ls -A -- "$1" 2>/dev/null) ) ]]; }

# squadala_cache_for BASE_CACHE HOME WAS_CACHE DEFAULT: the builder cache for a home: their Longshot's; else the one
# install.json kept on the home's file system; else DEFAULT (longshot_cache's) when on the home's; else <home>/longshot-cache.
squadala_cache_for() {
    local base=$1 sq=$2 was=$3 def=$4 fs
    [[ -n $base ]] && { printf '%s\n' "$base"; return 0; }
    fs=$(squadala_fs "$sq")
    if [[ -n $was && $(squadala_fs "$was") == "$fs" ]]; then printf '%s\n' "$was"
    elif [[ -n $def && $(squadala_fs "$def") == "$fs" ]]; then printf '%s\n' "$def"
    else printf '%s\n' "$sq/longshot-cache"; fi
}

# squadala_home_place KIT BASE CACHE: "<folder><TAB><why>" when the home should go elsewhere; fails when it stays
# (SQUADALA_HOME set, moved before, the wanted file system is the default's, no room or no writable place there).
squadala_home_place() {
    local kit=$1 base=$2 cache=$3 def top root= anchor why want free t mnt own= spare=
    local -a tries=()
    [[ ${SQUADALA_HOME-} == /* ]] && return 1
    def=$(squadala_default_home)
    [[ $(squadala_home) == "$def" ]] || return 1
    top=${KIT_TOP:-$kit}
    if [[ -n $base ]]; then root=${base%/}; [[ $root == */data/versions/* ]] && root=${root%/data/versions/*}; fi
    if [[ -n $base && -n $cache ]] && squadala_cache_warm "$cache"; then anchor=$cache why="next to your Longshot's build cache"
    elif [[ -n $root ]]; then anchor=$root why='next to your Longshot'
    else anchor=$top why='next to the Squadala folder'; fi
    want=$(squadala_fs "$anchor") || return 1
    [[ -n $want && $want != "$(squadala_fs "$def")" ]] || return 1
    free=$(squadala_free_kb "$anchor")
    [[ $free =~ ^[0-9]+$ ]] && ((free < SQUADALA_FREE_KB)) && return 1
    for t in "$top" "$root"; do
        [[ -n $t && -n ${t%/*} && $(squadala_fs "$t") == "$want" ]] && tries+=("${t%/*}/squadala-data")
    done
    mnt=$(squadala_mount "$anchor")
    [[ -n $mnt ]] && tries+=("${mnt%/}/squadala-data")
    # (a place that is a Squadala home already, from a move whose pointer is gone, is named again and never copied over;
    # it is taken only when the default holds nothing of its own or only the spare copy a move left, MOVED.txt)
    [[ -n $(ls -A -- "$def" 2>/dev/null | grep -vx 'MOVED.txt') ]] && own=1
    [[ -f $def/MOVED.txt ]] && spare=1
    for t in "${tries[@]}"; do
        squadala_home_free "$t" || continue
        [[ -f $t/install.json && -n $own && -z $spare ]] && continue   # (two homes: neither is copied over the other)
        mkdir -p -- "$t" 2>/dev/null && [[ -w $t ]] && { printf '%s\t%s\n' "$t" "$why"; return 0; }
    done
    return 1
}

squadala_set_home_pointer() {   # DIR: named in <data home>/squadala-home.txt (written beside, then moved over)
    local p
    p=$(squadala_home_pointer)
    mkdir -p -- "${p%/*}" && printf '%s\n' "${1%/}" >"$p.new" && mv -f -- "$p.new" "$p"
}

squadala_tree_list() {   # DIR: every file under DIR but longshot-*/builds and game-files, "<size> <path>" sorted
    (cd -- "$1" && find . \( -path './longshot-*/builds' -o -path ./game-files \) -prune -o -type f -printf '%s %p\n' | LC_ALL=C sort)
}

# squadala_move_home FROM TO: copies the home but the game folders (longshot-*/builds, built again from the cache on
# the new file system) and game-files (links, made again), checks every file's size, rewrites FROM's paths in
# install.json and the profiles' profile.json (and links into the home), names TO in the pointer; then on FROM only what
# the start makes again goes (longshot-*, downloads, tools, pack, game-files; never a .nup): the profiles (saves,
# settings, mods) and install.json stay as a spare copy, MOVED.txt says so. Fails (said) with nothing removed and TO
# emptied when the copy failed.
squadala_move_home() {
    local from=${1%/} to=${2%/} f t l n before after kb
    if ! (cd -- "$from" && tar -cf - --exclude='./longshot-*/builds' --exclude=./game-files .) | (cd -- "$to" && tar -xf -) ||
        [[ $(squadala_tree_list "$from") != "$(squadala_tree_list "$to")" ]]; then
        find "$to" -mindepth 1 -delete 2>/dev/null
        say "Squadala could not be moved to $to (a copy did not finish). Nothing was removed from $from."
        return 1
    fi
    while IFS= read -r -d '' l; do
        t=$(readlink -- "$l")
        [[ $t == "$from" || $t == "$from"/* ]] && ln -sfn -- "$to${t#"$from"}" "$l"
    done < <(find "$to" -type l -print0)
    for f in "$to/install.json" "$to"/profile*/profile.json; do
        [[ -f $f ]] || continue
        before=$(cat -- "$f"); after=${before//"$from"/"$to"}
        [[ $after == "$before" ]] || printf '%s\n' "$after" >"$f"
    done
    squadala_set_home_pointer "$to" || { find "$to" -mindepth 1 -delete 2>/dev/null; say "Squadala could not write $(squadala_home_pointer). Nothing was removed from $from."; return 1; }
    kb=$(du -sk -- "$from" 2>/dev/null | awk '{ print $1 }')
    for n in "$from"/longshot-* "$from/downloads" "$from/tools" "$from/pack" "$from/game-files"; do
        [[ -d $n ]] || continue
        find "$n" \( -type f -o -type l \) ! -name '*.nup' -delete 2>/dev/null
        find "$n" -depth -type d -empty -delete 2>/dev/null
    done
    kb=$(( ${kb:-0} - $(du -sk -- "$from" 2>/dev/null | awk '{ print $1 }') ))
    printf 'Squadala now lives in %s (moved there on %s, the file system of your Longshot or of the Squadala folder).\nThis folder keeps only your saves, settings and mods from before the move, as a spare copy. Squadala no longer uses it:\nonce the game runs from %s, you can delete it.\n' "$to" "$(date +%F)" "$to" >"$from/MOVED.txt" 2>/dev/null
    say "Squadala moved its folder from $from to $to (your saves, settings and mods with it)."
    say "$((kb / 1048576)) GB of old game files there were removed; the game is built again in $to (a few minutes). $from keeps a spare copy of your saves, settings and mods: delete it once the game runs (MOVED.txt there says so)."
}

# squadala_room HOME CACHE BUILT: room before the build writes: 4 GB on the home's file system, plus the game's unpacked
# files on the cache's when it is cold and on the home's when the cache is on another (copied). Fails with the words said.
squadala_room() {
    local sq=$1 cache=$2 built=${3:-0} base_kb extra hf cf nh nc=0 free
    base_kb=${OOT_COOP_TEST_FREE_KB:-$SQUADALA_FREE_KB}
    extra=${OOT_COOP_TEST_FIRST_BUILD_KB:-${OOT_COOP_TEST_FREE_KB:+0}}; extra=${extra:-$SQUADALA_FIRST_BUILD_KB}
    hf=$(squadala_fs "$sq"); cf=$(squadala_fs "$cache"); nh=$base_kb
    if ((!built)); then
        squadala_cache_warm "$cache" || nc=$extra
        [[ -n $cf && $cf != "$hf" ]] && nh=$((nh + extra))
    fi
    if [[ $cf == "$hf" ]]; then nh=$((nh + nc)); nc=0; fi
    free=$(squadala_free_kb "$sq")
    if [[ $free =~ ^[0-9]+$ ]] && ((free < nh)); then
        say "Squadala needs about $(( (nh + 1048575) / 1048576 )) GB free in $sq (it has $((free / 1048576)) GB). Nothing was written. Free some space there, or put Squadala elsewhere: set SQUADALA_HOME to a folder on another drive (docs/setup-linux.md), then start Squadala again."
        return 1
    fi
    free=$(squadala_free_kb "$cache")
    if ((nc)) && [[ $free =~ ^[0-9]+$ ]] && ((free < nc)); then
        say "Longshot's build cache ($cache) needs about $(( (nc + 1048575) / 1048576 )) GB free for the first build (it has $((free / 1048576)) GB). Nothing was written. Free some space there, then start Squadala again."
        return 1
    fi
    return 0
}

# On Longshot 4 co-op is only in OUR program playing from <Squadala home>/longshot-<tag>/builds/<name>/: the co-op module
# is loaded from longshot-<tag>/squadala/ (patches-v4 0027 hos_coop_home.h), and a game anywhere else says nothing about
# co-op at all. The release page lists the kit's own downloads (squadala-builder-<version>-linux-x64): started by hand,
# that file is Longshot's own launcher building and playing a plain game beside itself (no Multiplayer tab, no Host/Join).

# squadala_stray_builders DIR...: the squadala-builder-* programs a player downloaded by hand, at the top of each DIR (the
# places a browser or a file manager puts them), one path a line, each once. Not the deltas (.zst), the Windows .exe or
# the list, and never a file in Squadala's own home.
squadala_stray_builders() {
    local d f real sq
    local -A seen=()
    sq=$(squadala_home)
    for d in "$@"; do
        [[ -n $d && -d $d ]] || continue
        for f in "$d"/squadala-builder-*; do
            [[ -f $f && $f != *.zst && $f != *.exe && $f != *.json ]] || continue
            real=$(cd "$(dirname "$f")" && pwd -P)/${f##*/}
            [[ $real == "$sq"/* || -n ${seen[$real]-} ]] && continue
            seen[$real]=1
            printf '%s\n' "$real"
        done
    done
    return 0
}

# squadala_stray_builders_say KIT: says each squadala-builder-* file found by hand (Downloads, Desktop, Documents, the home
# folder, the folder the kit is in) and what to start instead. Never stops the start.
squadala_stray_builders_say() {
    local f top=${KIT_TOP:-$1}
    while IFS= read -r f; do
        say "$f is a file this kit downloads for itself. Started by itself it is plain Longshot: no Multiplayer tab, no co-op. You can delete it (and the folders it made beside it). Squadala is start-squadala.sh, or the Squadala entry in your menu and in Steam."
    done < <(squadala_stray_builders "$HOME/Downloads" "$HOME/Desktop" "$HOME/Documents" "$HOME" "$(dirname "$top")")
    return 0
}

# squadala_coop_said: what co-op did in a game, from its log lines (stdin): started (the module loaded), failed (it did not
# load, lacks an export or stays off; its line says why), off (HOS_COOP=0), none (the game's own lines, "[hos ...]", but no co-op line: not a Squadala
# game folder), nogame (no line of the game at all: it never started, or its log went elsewhere; nothing to tell from).
squadala_coop_said() {
    awk '/coop: .*(did not load|co-op off|stays off)/ { f = 1 } /coop: module (loaded|found|started)/ { s = 1 } /coop: off/ { o = 1 } /\[hos / { g = 1 }
         END { print f ? "failed" : s ? "started" : o ? "off" : g ? "none" : "nogame" }'
}

# squadala_coop_after_game LOGS FROM STAMP GAMEDIR: after a game of this kit: the game's output from byte FROM of
# LOGS/game-output.log, and GAMEDIR's longshot_log.txt when it is newer than STAMP, read by squadala_coop_said. Says it
# when co-op was not in the game, and keeps the answer in LOGS/coop-last-game.txt (the next start and --logs see it).
squadala_coop_after_game() {
    local logs=$1 from=$2 stamp=$3 dir=${4-} text= log state why
    if [[ -f $logs/game-output.log ]]; then text=$(tail -c +$((from + 1)) -- "$logs/game-output.log" 2>/dev/null) || text=; fi
    if [[ -n $dir ]]; then
        log=$(squadala_log_dir "$dir")/longshot_log.txt
        if [[ -f $log && ( ! -f $stamp || $log -nt $stamp ) ]]; then text+=$'\n'$(cat -- "$log" 2>/dev/null || true); fi
    fi
    [[ -n ${text//[$'\n\r ']/} ]] || return 0   # (no log of this game at all: nothing to tell from)
    state=$(printf '%s\n' "$text" | squadala_coop_said)
    [[ $state != nogame ]] || return 0
    printf '%s %s\n' "$(date -u '+%Y-%m-%d %H:%M:%S')" "$state" >"$logs/coop-last-game.txt" 2>/dev/null || true
    case $state in
        failed)
            why=$(printf '%s\n' "$text" | grep -m1 -o -E 'coop: .*(did not load|co-op off|stays off).*' || true)
            say "Co-op did not load in this game ($why). Send bash start-squadala.sh --logs with a problem report." ;;
        none)
            say "This game had no co-op (its log has no 'coop: module' line). Send bash start-squadala.sh --logs with a problem report." ;;
    esac
    return 0
}

# squadala_coop_last_say LOGS: at a start, what the last game's check above found, once (Steam's Game Mode shows no
# terminal, so its game's answer is said at the next start from a terminal).
squadala_coop_last_say() {
    local f=$1/coop-last-game.txt line
    [[ -f $f ]] || return 0
    IFS= read -r line <"$f" || line=
    case ${line##* } in
        failed | none) say "The last game had no co-op (checked ${line% *} UTC). If it says so again, send bash start-squadala.sh --logs with a problem report." ;;
    esac
    rm -f -- "$f"
    return 0
}
