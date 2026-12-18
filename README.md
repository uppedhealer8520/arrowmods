# arrowmods: developer notes

**arrowmods 2.3** (2026-12-18, glow = any signal colour 0..255; 2.2: script mods sandboxed, native plugins need arrowmods-trust.txt). Contract: API.md. Mod author guide: src/mods/README.md.
C++ kit: sdk/cpp. Python example: sdk/python.
Tests: `cd src && tests/run.sh` (add `--win` for the Windows build under Wine, `--update` to
re-record expected output after checking the diff).
Game build: 07d780c972394cf4 (Linux symbols; Windows offsets found by matching code). Every
patch and hook checks the original bytes first and does nothing on a mismatch.

## Building

arrowmods is a mod loader for the Steam game Logic Arrows. It contains no game files: it is a
`dwmapi.dll` proxy (Windows / Proton) or an `LD_PRELOAD` library (Linux) that patches the running
game, after checking the original bytes. You need your own copy of the game.

```
git clone --recursive <this repo>      # --recursive fetches third_party/quickjs (quickjs-ng)
cd <repo>/src && make                  # build/windows/dwmapi.dll and build/linux/arrowmods.so
```

Needs gcc and mingw-w64 (`x86_64-w64-mingw32-gcc`). See `src/INSTALL.txt` to install. The test
suite (`src/tests/run.sh`) runs a patched copy of your own game install (`~/la-harness`), so it
only works on a machine set up that way.

## What is in the DLL

- Loader: Lua, JavaScript, Python (pocketpy) and native plugins (.dll/.so) from `mods/`,
  sorted by priority (high first), then name. Priority: `priority = N` in `mod.ini`, or
  `@priority N` near the top of the main script.
- Arrow types 44..63 (renderer patched at 4 sites), ID registry `arrowmods.ids`, names and
  tooltips, toolbar rows (one per `arrows.toolbar` call, in load order, plus an automatic
  "Mods" row), sprites.
- Tick engine: pre_tick (power), the game's tick, post_tick (sends, tick callbacks, edits with
  claims, late phase).
- Power sources for managed arrows: normal signals, direct input (key bindings, key mode;
  hook on add_incoming_signal) and projectiles (hook on projectile_incoming, `hit` flag).
- Main menu: the build label gets "arrowmods 2.3: N mods[, N failed, see log]".
- No arrow behaviour of its own. The green and wireless arrows are the `greenarrows` mod
  (src/mods/greenarrows, priority 100, rows F8 and F9).

## Known issues and open work

- Toolbar order in maps made before 2.0: the Mods row lands on F8 and greenarrows' rows after
  it. New maps are right. Not investigated.
- N (restart) only resets signals. Moves and rotations made by mods stay and get autosaved.
  The user decided to keep N as it is (2026-12-18).
- Mod state outside the map (Lua tables, e.g. greenarrows' detector and receiver memory) is not
  saved. Use `extra` for anything that must survive a reload.
- The example mods (example_lua, example_js) take over types 42 and 43, which are the game's
  Logger and Interval. They should define new types instead.
- Not yet seen in the real game: projectile power, the menu label, tooltips of mod types,
  saving and reloading a map with mod types.
- Never tested on real Windows (only Wine and Proton).

## Engine notes (Linux build, `objdump -d -C la`)

- The type is stored in 6 bits, so the max is 63 (0 = empty): 20 new IDs (44..63). The atlas
  is 8x8 = 64 cells (cell = type-1).
- send_rule_table::TABLE ([SendRuleDirections;44] @0x54c8210) is bounds-checked; 44+ means
  "no rule", so arrowmods drives those types itself.
- save::is_saveable_arrow_type is true for every type >= 36; load has no type checks.
- encode_chunk_arrow_instance, render_base (x2) and push_signal_highlight_instance draw anything
  above 43 as type 26 unless patched (limit raised to 63).
- info_for_arrow_type returns None for > 43; arrowmods supplies names and descriptions.
- projectile_incoming (0x487e850; Windows RVA 0x8e1f60) ignores projectiles landing on 21, 32,
  36..41 and 44+.
- add_incoming_signal is only called for player input (key mode, key bindings, stepping).
- N does not call restore_snapshot; the sim runs on the edited map.
- Game type names (AM_NAMES=1 in the harness): 1 Arrow ... 30 Transmitter, 31 Projectile,
  32 Update detector, 36 Piston, 37 Swap, 38 Rotator, 39 Mirror, 40/41 receiver/sender,
  42 Logger, 43 Interval.
- Other functions with type-limit compares, not reviewed: ScriptWorld::copy_region,
  process_projectiles_before_inner, apply_spawn_requests, apply_multi_projectile_collision,
  restore_snapshot, Controls::handle_paste_result, arrow_catalog::categories,
  LevelPrediction::step.

## Idea (not started): more than 20 new arrows through variants

Hard limit is 63 real IDs (widening the 6-bit field means rewriting cell packing everywhere).
Instead use 44..63 as hosts: the extra high byte = variant (256 per host), low byte = state.
Hard parts: per-variant sprites need a render hook that picks a sprite by extra (main risk),
and the toolbar places types, not variants, so it needs a variant picker.
