# arrowmods: developer notes

**arrowmods 2.7** (loop replay, fast edits, `arrows.lock`, `arrows.cell`, `replay` and `watch` type flags, `arrows.memory`, mod pack. 2.6: much faster per-tick simulation for maps with many mod arrows, opt-in `tick_powered` type flag; see CHANGELOG.md. 2.5: 15 glow colours, lamp menu, white lamps. 2.4: up to 5120 mod arrow types through variants, toolbar mod pages; see CHANGELOG.md. 2.3: glow = any signal colour 0..255; 2.2: script mods sandboxed, native plugins need arrowmods-trust.txt). Contract: API.md. Mod author guide: src/mods/README.md.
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
- Loop replay (src/am_replay.h, 2.7): records one lap of a looping machine and then queues the recorded
  edits while every tick still checks out; the game's own tick always runs.
- Fast edits (src/am_fast.h, 2.7): turns, mirrors and swaps by mods change the one cell in the game's data; the
  game would rewire whole chunks. src/am_time.h logs where a step's time goes (`arrowmods.timing` file).
- Power sources for managed arrows: normal signals, direct input (key bindings, key mode;
  hook on add_incoming_signal) and projectiles (hook on projectile_incoming, `hit` flag).
- Main menu: the build label gets "arrowmods 2.7: N mods[, N failed, see log]".
- No arrow behaviour of its own. The green and wireless arrows are the `greenarrows` mod
  (src/mods/greenarrows, priority 100, rows F8 and F9). The other mods are in modpack/ and released
  as their own zip.
- `tools/pack.sh` builds the release zips into dist/<version>/.

## Known issues and open work

- Toolbar order in maps made before 2.0: the Mods row lands on F8 and greenarrows' rows after
  it. New maps are right. Not investigated.
- N (restart) only resets signals. Moves and rotations made by mods stay and get autosaved.
  The user decided to keep N as it is (2026-12-18).
- Mod state outside the map (Lua tables, e.g. greenarrows' detector and receiver memory) is not
  saved. Use `extra` for anything that must survive a reload.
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

## Variant types (2.4)

Hard limit is 63 real IDs (widening the 6-bit field means rewriting cell packing everywhere).
So 44..63 are hosts: the extra high byte = variant (256 per host), low byte = the mod's state.
Logical ID L = host + 20 * variant (44..63 = variant 0, exactly the old IDs), max 5163; one
shared pool in arrowmods.ids. Mods only ever see logical IDs and the low byte of extra.
- Sprites: the 4 sprite-index sites (render_base x2, push_signal_highlight_instance,
  encode_chunk_arrow_instance) jump to generated code that maps (host, variant) to a sprite
  byte through a 256x256 table. Bytes: 44..63 hosts, 64 = grey "unknown variant", 65..254 =
  variant types in ID order ("alias bytes", max 190). The atlas grows to 16 or 32 rows of cells
  (2048x4096 / 2048x8192); the 3 WGSL shaders that assume 8 rows and the 3 UI icon functions
  (cell height = height / 8, type limit 63) are patched. Variant types beyond 190 work but draw
  grey and get no toolbar slot.
- Toolbar: slots hold alias bytes; hooking SelectedMap::set_single_arrow_with_payloads turns an
  alias into host + extra before anything is placed, so maps only ever hold real cells. Controls
  also gets a hidden row with all used hosts, so pasting variant arrows is allowed.
- Toolbar pages. The game shows groups of up to 5 slots (refresh_layout -> reconcile_layout
  makes a Vec<[u8; 5]>; the default toolbar is 8 groups of 2..5). Page 1 is the normal toolbar
  (game groups + mods' arrows.toolbar rows). Mod pages hold only the other mod types: groups
  of 5, a new group for each mod, 9 groups a page. A flip swaps GameToolbarUi's whole group list
  (+0x1e8) and calls refresh_layout; page 1's own list is kept aside and put back unchanged.
  A map with a saved toolbar layout ("Configure toolbar", `toolbar_layout` in the map file) makes
  refresh_layout lay the groups over that layout (+0x230 / +0x210 set): on a mod page that gave
  empty rows and rows up to F18. refresh_layout is hooked: on a mod page it runs with the
  layout hidden (default layout, groups in order), then the fields are put back; page 1 still
  uses the saved layout. The game's F-keys (F1..F9 only) and digits pick from the rows shown.
  A flip is skipped if the list isn't the one arrowmods last saw (toolbar freed or rebuilt);
  set_player_rights (map opened) frees the kept list and starts on page 1 again. Controls'
  list always has every group, so picking, placing and pasting don't depend on the page.
  Keys, Windows build only (GetAsyncKeyState while the game window has focus): `]` / `[` next /
  previous page (wrapping), Shift+`]` / Shift+`[` next / previous mod. Linux native has no page keys:
  the mod groups are added to the normal toolbar (at most 12 rows in all, as far as they fit).
- Harness suite `many` (tests/many): IDs, arrowmods.ids, names, encoded sprite bytes, atlas,
  pages, picking, behaviour per variant; `many_save` (Linux): save and load keep the variant.
- Not checked by the harness, seen in the Windows build under Proton (2026-12-19): page flips
  redraw cleanly and page 1 comes back unchanged, variant sprites on the map, in the toolbar
  and in the map thumbnail, placing, Q-pick, copy/paste, undo/redo, save and reopen.
  Toolbar hover text did not show for mod types; fixed in 2.5 (the game needs an "activates" line).
