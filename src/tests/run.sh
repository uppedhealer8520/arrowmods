#!/usr/bin/env bash
# Run every harness suite and compare with tests/expected. Usage (from src/):
#   tests/run.sh            Linux build of the game (~/la-harness/la)
#   tests/run.sh --win      also the Windows build under Wine (~/la-harness/win)
#   tests/run.sh --update   rewrite tests/expected from this run (check the diff in git first)
# Suites:
#   main      green arrows (greenarrows mod), API 1 mods (tests/compat: Lua splitter, JS counter), rules, sprites, toolbar
#   extra     wireless, one-tick block, detector, mirror, contention (greenarrows mod). The expected
#             output was made by the old built-in C green code: the mod must match it exactly.
#   api2      API 2 test mods (tests/mods) + greenarrows: new types, claims, late phase, JS, Python,
#             C++ plugin, names, priority
#   api2_var  the api2 suite with IDs 44..63 reserved: Lua, JS, Python and C++ variant types
#   t50       types 44/50/63: place, tick, save, load (Linux only)
#   many      tests/many (2.4): more than 20 mod types in one shared pool (variant types): IDs,
#             arrowmods.ids, names, sprite bytes, atlas, toolbar pages, picking, behaviour per
#             variant; many_save (Linux only) saves the map and loads it back
#   inputs    a.inputs (Lua, JS, Python) and the only_one test mod
#   notgates  the notgates mod (NAND, XNOR truth tables) and the spreader mod (same-tick nets, 16-step limit)
#   tooltip   the game's own toolbar tooltip for mod types, plain and variant IDs (Linux only)
#   colours   colour names and numbers, what reaches the shader, white lamps, the lamp menu
#   replay    looping green arrow machines with edits: loop replay on and off must give the same map
#             after every tick, and replay must really have run
#   fast      fast edits off and on, on random maps (tests/fast), with random player actions
#   watch     watch = "back" (the detector) with and without the flag must give the same map; arrows.cell
#   timing    arrowmods.timing: where a step of the real game spends its time
#   lock      the lock mod (modpack/lock), arrows.lock
#   sandbox   tests/sandbox: Lua / Python / JS mods try to escape (files, OS, raw memory, native
#             code); every attempt must fail. A native plugin not in arrowmods-trust.txt must not load.
set -u
cd "$(dirname "$0")/.."
SRC=$PWD
LA=${LA:-$HOME/la-harness/la}
WIN=${WIN:-$HOME/la-harness/win}
EXP=$SRC/tests/expected
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
update=0; win=0
for a in "$@"; do case $a in --update) update=1;; --win) win=1;; esac; done

make -s harness plugins ${MAKEARGS:-} >/dev/null || { echo "build failed"; exit 1; }

mkdir -p "$WORK/ex/mods" "$WORK/green/mods" "$WORK/api2"
cp -r tests/compat/example_lua tests/compat/example_js mods/greenarrows "$WORK/ex/mods/"
cp -r mods/greenarrows "$WORK/green/mods/"
cp -r tests/mods "$WORK/api2/"; cp -r mods/greenarrows "$WORK/api2/mods/"
rm -f "$WORK/api2/mods/e_native/plugin.dll" "$WORK/api2/mods/e_native/plugin.cpp"
echo e_native > "$WORK/api2/arrowmods-trust.txt"

lin() {   # lin <mods dir> [env...]
    local dir=$1; shift
    (cd "$dir" && env "$@" LD_LIBRARY_PATH="$(dirname "$LA")" AM_MODS="$dir" LD_PRELOAD="$SRC/build/linux/harness.so" timeout 120 "$LA" 2>&1)
}
# Paths in output differ per run: strip them.
clean() { sed -e "s|$WORK|WORK|g"; }

fail=0
check() {  # check <name> <file>
    local name=$1 out=$2
    if [ $update = 1 ]; then cp "$out" "$EXP/$name.txt"; echo "updated $name"; return; fi
    if diff -q "$EXP/$name.txt" "$out" >/dev/null; then echo "ok    $name"
    else echo "FAIL  $name"; diff "$EXP/$name.txt" "$out" | head -20; fail=1; fi
}

mkdir -p "$EXP"
lin "$WORK/ex"                       | clean > "$WORK/main.txt";  check main  "$WORK/main.txt"
lin "$WORK/green" AM_EXTRA=1         | clean > "$WORK/extra.txt"; check extra "$WORK/extra.txt"
lin "$WORK/api2"  AM_EXTRA=1 AM_API2=1 | clean > "$WORK/api2.txt"; check api2 "$WORK/api2.txt"
grep -E "pusher|watch|twin|late ran|on_tick reached|relay id|relay hit|pulse id|priority|f_pymod|glow ids|\[py\]" "$WORK/api2/arrowmods.log" | clean > "$WORK/api2_log.txt"
check api2_log "$WORK/api2_log.txt"
# the same mods with all 20 original IDs already taken, so every type is a variant (ID 64 and up)
mkdir -p "$WORK/var"; cp -r "$WORK/api2/mods" "$WORK/var/"; cp "$WORK/api2/arrowmods-trust.txt" "$WORK/var/"
for i in $(seq 44 63); do echo "old:gone$i = $i"; done > "$WORK/var/arrowmods.ids"
lin "$WORK/var"   AM_EXTRA=1 AM_API2=1 | clean > "$WORK/api2_var.txt"; check api2_var "$WORK/api2_var.txt"
mkdir -p "$WORK/t50"
lin "$WORK/t50"  AM_EXTRA=1 AM_T50=1 | clean | grep -v "load_preview out" > "$WORK/t50.txt"; check t50 "$WORK/t50.txt"
# many: variant types (the pre-seeded arrowmods.ids keeps an old ID reserved)
mkdir -p "$WORK/many"; cp -r tests/many/. "$WORK/many/"
lin "$WORK/many" AM_EXTRA=1 AM_MANY=1 | clean > "$WORK/many.txt"; check many "$WORK/many.txt"
grep -E "^\[|variant types|^toolbar:|left out|picture slots" "$WORK/many/arrowmods.log" | clean > "$WORK/many_log.txt"
cat "$WORK/many/arrowmods.ids" >> "$WORK/many_log.txt"; check many_log "$WORK/many_log.txt"
rm -rf "$WORK/many2"; mkdir -p "$WORK/many2"; cp -r tests/many/. "$WORK/many2/"
lin "$WORK/many2" AM_EXTRA=1 AM_MANY=1 AM_MANYSAVE=1 | clean | grep -v "load_preview out" | sed -n '/^== save and load/,$p' > "$WORK/many_save.txt"; check many_save "$WORK/many_save.txt"
mkdir -p "$WORK/in/mods"; cp tests/inputs/* "$WORK/in/mods/"; cp -r tests/compat/only_one mods/greenarrows "$WORK/in/mods/"
lin "$WORK/in" AM_EXTRA=1 AM_INPUTS=1 | clean > "$WORK/inputs.txt"; check inputs "$WORK/inputs.txt"
mkdir -p "$WORK/ng/mods"; cp -r ../modpack/notgates ../modpack/spreader "$WORK/ng/mods/"
lin "$WORK/ng" AM_EXTRA=1 AM_NOTGATES=1 | clean > "$WORK/notgates.txt"; check notgates "$WORK/notgates.txt"
lin "$WORK/in" AM_EXTRA=1 AM_TOOLTIP=1 | clean > "$WORK/tooltip.txt"
mkdir -p "$WORK/tipv"; cp -r "$WORK/in/mods" "$WORK/tipv/"; cp "$WORK/var/arrowmods.ids" "$WORK/tipv/"
grep old: "$WORK/var/arrowmods.ids" > "$WORK/tipv/arrowmods.ids"
lin "$WORK/tipv" AM_EXTRA=1 AM_TOOLTIP=1 | clean >> "$WORK/tooltip.txt"; check tooltip "$WORK/tooltip.txt"
mkdir -p "$WORK/col/mods"; cp tests/colours/* "$WORK/col/mods/"
lin "$WORK/col" AM_EXTRA=1 AM_COLOURS=1 | clean > "$WORK/colours.txt"
grep -E "^\[[abc]_" "$WORK/col/arrowmods.log" >> "$WORK/colours.txt"; check colours "$WORK/colours.txt"
replay_ok() {   # replay_ok <name> <on> <off>
    if diff -q <(grep '^t' "$2") <(grep '^t' "$3") >/dev/null && [ "$(grep -c '^t[0-9]' "$2")" = "${4:-1500}" ] &&
       [ "$(sed -n 's/^replayed //p' "$2")" -gt 500 ] && [ "$(sed -n 's/^replayed //p' "$3")" = 0 ]; then echo "ok    $1"
    else echo "FAIL  $1"; diff "$2" "$3" | head -4; fail=1; fi
}
mkdir -p "$WORK/rp"; cp -r "$WORK/green/mods" "$WORK/rp/"; cp -r ../modpack/* "$WORK/rp/mods/"   # spreader is loaded but not on the map: must not stop replay
lin "$WORK/rp" AM_EXTRA=1 AM_REPLAY=1 | tr -d '\r' > "$WORK/rp_on.txt"
lin "$WORK/rp" AM_EXTRA=1 AM_REPLAY=1 ARROWMODS_NOREPLAY=1 > "$WORK/rp_off.txt"
replay_ok replay "$WORK/rp_on.txt" "$WORK/rp_off.txt"
# the same with locks put down, powered and released at random
lin "$WORK/rp" AM_EXTRA=1 AM_REPLAY=1 AM_EDIT_LOCKS=1 > "$WORK/rpl_on.txt"
lin "$WORK/rp" AM_EXTRA=1 AM_REPLAY=1 AM_EDIT_LOCKS=1 ARROWMODS_NOREPLAY=1 > "$WORK/rpl_off.txt"
replay_ok "replay with random locks" "$WORK/rpl_on.txt" "$WORK/rpl_off.txt"
# hard: restarts, steps back, saves and a second map, on each of the game's three copies of update_tick
for ut in 0 1 2; do
    for r in on off; do
        mkdir -p "$WORK/rph$ut$r"; cp -r "$WORK/rp/mods" "$WORK/rph$ut$r/"
        [ $r = off ] && nr=ARROWMODS_NOREPLAY=1 || nr=AM_X=1
        lin "$WORK/rph$ut$r" AM_EXTRA=1 AM_REPLAY=2 AM_UT=$ut $nr > "$WORK/rph$ut$r.txt" &
    done; wait
    replay_ok "replay hard, tick $ut" "$WORK/rph${ut}on.txt" "$WORK/rph${ut}off.txt" 4000
done
# fast: fast edits off and on must give the same map after every tick and redraw the same
# chunks, and record the same changes for undo (M), with a player clicking, undoing, pasting, restarting and stepping back in between
fast_ok() {   # fast_ok <name> <off> <on>
    if [ "$(grep -c '^t[0-9]' "$2")" = 400 ] && diff -q <(grep '^t' "$2") <(grep '^t' "$3") >/dev/null &&
       [ "$(sed -n 's/.*fast edits \([0-9]*\),.*/\1/p' "$3")" -gt 5000 ] && grep -q 'fast edits 0,' "$2"; then echo "ok    $1"
    else echo "FAIL  $1"; diff "$2" "$3" | head -4; fail=1; fi
}
for s in 1 2 3 4 5 6 8 10; do  # 8 and 10: stepping back is the only thing the player does
    python3 tests/fast/map.py "$WORK/fast$s.cells" $s
    [ $s -gt 6 ] && how="AM_PLAYER_ONLY=8" || how="AM_EDITS=5"
    for r in 0 1; do
        mkdir -p "$WORK/fa$s$r"; cp -r "$WORK/green/mods" "$WORK/fa$s$r/"
        lin "$WORK/fa$s$r" AM_EXTRA=1 AM_MAPBENCH=1 AM_MAP="$WORK/fast$s.cells" AM_TRACE=400 AM_SEED=$s AM_UT=$((s % 3)) \
            AM_PLAYER=1 $how AM_FRAME=9 AM_RECORD=1 ARROWMODS_FAST=$r > "$WORK/fast$s$r.txt" &
    done; [ $s = 4 ] && wait
done; wait
grep -q "^tundo" "$WORK/fast41.txt" || { echo "FAIL  nothing recorded for undo"; fail=1; }
for s in 1 2 3 4 5 6 8 10; do fast_ok "fast edits, map $s" "$WORK/fast${s}0.txt" "$WORK/fast${s}1.txt"; done
# on by default, off with an arrowmods.nofast file
for r in 0 1; do
    mkdir -p "$WORK/fs$r"; cp -r "$WORK/green/mods" "$WORK/fs$r/"; [ $r = 0 ] && : > "$WORK/fs$r/arrowmods.nofast"
    (unset ARROWMODS_FAST; lin "$WORK/fs$r" AM_EXTRA=1 AM_MAPBENCH=1 AM_MAP="$WORK/fast1.cells" AM_TRACE=400 AM_SEED=1 AM_EDITS=5) > "$WORK/fs$r.txt"
done
fast_ok "fast edits: on by default, arrowmods.nofast" "$WORK/fs0.txt" "$WORK/fs1.txt"
# watch: greenarrows with and without its watch line, with random edits and player actions
mkdir -p "$WORK/nowatch"; cp -r "$WORK/rp/mods" "$WORK/nowatch/"; sed -i '/watch = "back"/d' "$WORK/nowatch/mods/greenarrows/main.lua"
for s in 1 2 3 4 5 6; do
    python3 tests/fast/map.py "$WORK/watch$s.cells" $s detectors
    [ $((s % 2)) = 0 ] && nr=ARROWMODS_NOREPLAY=1 || nr=AM_X=1
    for d in rp nowatch; do
        mkdir -p "$WORK/wa$s$d"; cp -r "$WORK/$d/mods" "$WORK/wa$s$d/"
        lin "$WORK/wa$s$d" AM_EXTRA=1 AM_MAPBENCH=1 AM_MAP="$WORK/watch$s.cells" AM_TRACE=1500 AM_SEED=$s AM_EDITS=5 AM_EDIT_LOCKS=1 \
            AM_PLAYER=1 $nr > "$WORK/wa$s$d.txt" &
    done
done; wait
for s in 1 2 3 4 5 6; do
    if [ "$(grep -c '^t[0-9]' "$WORK/wa${s}rp.txt")" = 1500 ] && diff -q <(grep '^t' "$WORK/wa${s}rp.txt") <(grep '^t' "$WORK/wa${s}nowatch.txt") >/dev/null &&
       [ "$(sed -n 's/.*late calls skipped //p' "$WORK/wa${s}rp.txt")" -gt 1000 ] && grep -q 'late calls skipped 0$' "$WORK/wa${s}nowatch.txt"; then echo "ok    watch, map $s"
    else echo "FAIL  watch, map $s"; diff "$WORK/wa${s}rp.txt" "$WORK/wa${s}nowatch.txt" | head -4; fail=1; fi
done
# the replay runs above again without the flag: locks, restarts, steps back and a second map
lin "$WORK/nowatch" AM_EXTRA=1 AM_REPLAY=2 AM_UT=0 ARROWMODS_NOREPLAY=1 > "$WORK/wah.txt"
diff -q <(grep '^t' "$WORK/wah.txt") <(grep '^t' "$WORK/rph0off.txt") >/dev/null && echo "ok    watch, second map" || { echo "FAIL  watch, second map"; fail=1; }
mkdir -p "$WORK/cell/mods"; cp -r tests/cell mods/greenarrows "$WORK/cell/mods/"
lin "$WORK/cell" AM_EXTRA=1 AM_MAPBENCH=1 AM_MAP="$WORK/fast1.cells" AM_TRACE=100 AM_SEED=1 AM_EDITS=5 >/dev/null
grep -q "cell: arrows true, empty cells true, wrong 0" "$WORK/cell/arrowmods.log" && echo "ok    arrows.cell" || { echo "FAIL  arrows.cell"; grep cell "$WORK/cell/arrowmods.log" | head -4; fail=1; }
# timing: off by default; with arrowmods.timing all seven functions are hooked and the log gets its line
timing_ok() {   # timing_ok <name> <log>
    if grep -q "^timing is on" "$2" && grep -qE "^timing: [1-9][0-9]* steps/s, .* [1-9][0-9]* mod edits per step \([1-9][0-9]* fast\) \| us per step: total [1-9]" "$2"; then echo "ok    $1"
    else echo "FAIL  $1"; grep timing "$2" | head -4; fail=1; fi
}
mkdir -p "$WORK/tm"; cp -r "$WORK/green/mods" "$WORK/tm/"; : > "$WORK/tm/arrowmods.timing"
lin "$WORK/tm" AM_EXTRA=1 AM_MAPBENCH=1 AM_TIME=1 AM_RECORD=1 AM_MAP="$WORK/fast4.cells" >/dev/null &
# lock: the lock mod with every game type and with movers, other locks and an empty cell
lin "$WORK/rp" AM_EXTRA=1 AM_LOCK=1 | clean > "$WORK/lock.txt"; check lock "$WORK/lock.txt"
# sandbox: escapes logged by the test mods, plus the untrusted native plugin (same e_native)
mkdir -p "$WORK/sb/mods"; cp -r tests/sandbox/. "$WORK/sb/mods/"; cp -r tests/mods/e_native "$WORK/sb/mods/"
rm -f "$WORK/sb/mods/e_native/plugin.dll" "$WORK/sb/mods/e_native/plugin.cpp"
lin "$WORK/sb" >/dev/null
grep -E "SB |e_native|native plugin|not loaded|sandbox" "$WORK/sb/arrowmods.log" | clean > "$WORK/sandbox.txt"
check sandbox "$WORK/sandbox.txt"

wait; timing_ok timing "$WORK/tm/arrowmods.log"
grep -q "timing" "$WORK/fs1/arrowmods.log" && { echo "FAIL  timing is not off by default"; fail=1; }

[ -n "${KEEP_WGSL:-}" ] && { mkdir -p "$KEEP_WGSL/lin" "$KEEP_WGSL/win"; cp "$WORK/col"/colour_*.wgsl "$KEEP_WGSL/lin/"; }

if [ $win = 1 ]; then
    winrun() {  # winrun <mods src dir or empty> <out> [env...]
        local mods=$1 out=$2; shift 2
        rm -rf "$WORK/win"; cp -r "$WIN" "$WORK/win"
        rm -rf "$WORK/win/mods" "$WORK/win/arrowmods.log" "$WORK/win/arrowmods.ids" "$WORK/win/harness_out.txt"
        mkdir -p "$WORK/win/mods"; [ -n "$mods" ] && cp -r "$mods"/. "$WORK/win/mods/"
        cp "$SRC/build/windows-harness/dwmapi.dll" "$WORK/win/"
        echo e_native > "$WORK/win/arrowmods-trust.txt"
        case " $* " in *AM_IDS_SEED=1*) cp "$SRC/tests/many/arrowmods.ids" "$WORK/win/";; esac   # many: pre-seeded IDs
        (cd "$WORK/win" && env "$@" WINEDLLOVERRIDES="dwmapi=n,b" WINEDEBUG=-all timeout 300 wine "Logic Arrows.exe" >/dev/null 2>&1)
        tr -d '\r' < "$WORK/win/harness_out.txt" | clean > "$out"
    }
    winrun "$WORK/ex/mods" "$WORK/w_main.txt"
    winrun "$WORK/green/mods" "$WORK/w_extra.txt" AM_EXTRA=1
    mkdir -p "$WORK/wapi"; cp -r tests/mods/. mods/greenarrows "$WORK/wapi/"; rm -f "$WORK/wapi/e_native/plugin.so" "$WORK/wapi/e_native/plugin.cpp"
    winrun "$WORK/wapi" "$WORK/w_api2.txt" AM_EXTRA=1 AM_API2=1
    winrun "$WORK/in/mods" "$WORK/w_inputs.txt" AM_EXTRA=1 AM_INPUTS=1
    winrun "$WORK/col/mods" "$WORK/w_colours.txt" AM_EXTRA=1 AM_COLOURS=1
    grep -q "patched 1" "$WORK/w_colours.txt" && grep -q "clamp: 0.0,15.0" "$WORK/w_colours.txt" && grep -q "lamp menu: built 1, 9 buttons added" "$WORK/w_colours.txt" && grep -q "wall menu: built 1, 0 buttons added" "$WORK/w_colours.txt" && diff -q <(grep "^lamps" "$WORK/colours.txt") <(grep "^lamps" "$WORK/w_colours.txt") >/dev/null && echo "ok    win colours" || { echo "FAIL  win colours"; fail=1; }
    [ -n "${KEEP_WGSL:-}" ] && cp "$WORK/win"/colour_*.wgsl "$KEEP_WGSL/win/"
    winrun "$SRC/tests/many/mods" "$WORK/w_many.txt" AM_EXTRA=1 AM_MANY=1 AM_IDS_SEED=1
    winrun "$WORK/rp/mods" "$WORK/w_lock.txt" AM_EXTRA=1 AM_LOCK=1
    winrun "$WORK/rp/mods" "$WORK/w_rp.txt" AM_EXTRA=1 AM_REPLAY=1
    replay_ok "win replay (== Linux, replay off)" "$WORK/w_rp.txt" "$WORK/rp_off.txt"
    for r in 0 1; do winrun "$WORK/green/mods" "$WORK/w_fast$r.txt" AM_EXTRA=1 AM_MAPBENCH=1 AM_MAP="$WORK/fast4.cells" AM_TRACE=400 AM_SEED=4 AM_EDITS=5 AM_FRAME=9 AM_RECORD=1 ARROWMODS_FAST=$r; done
    winrun "$WORK/green/mods" "$WORK/w_tm.txt" AM_EXTRA=1 AM_MAPBENCH=1 AM_TIME=1 AM_MAP="$WORK/fast4.cells" ARROWMODS_TIMING=1; timing_ok "win timing" "$WORK/win/arrowmods.log"
    grep -q "^tundo" "$WORK/w_fast1.txt" || { echo "FAIL  win: nothing recorded for undo"; fail=1; }
    fast_ok "win fast edits" "$WORK/w_fast0.txt" "$WORK/w_fast1.txt"
    for s in main extra api2 inputs many lock; do
        if diff -q "$WORK/$s.txt" "$WORK/w_$s.txt" >/dev/null; then echo "ok    win $s (== Linux)"
        else echo "FAIL  win $s"; diff "$WORK/$s.txt" "$WORK/w_$s.txt" | head -10; fail=1; fi
    done
fi
[ $fail = 0 ] && echo "all passed" || echo "SOME FAILED"
exit $fail
