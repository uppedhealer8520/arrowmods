# Changelog

## 2.7 (2026-12-30)

- Speed, compared with 2.6 on a test bench (undo history recording on, as in the game):

  | Map | 2.6 | 2.7 | 2.7 while the machine loops |
  |---|---|---|---|
  | 2,925 green arrows, mostly turns, mirrors and swaps | 435 ticks/s | 1,310 (3x) | 3,230 (7.4x) |
  | 10,000 green pistons | 290 ticks/s | 400 (1.4x) | 775 (2.7x) |
  | No mod arrows | | the same | |

  The full game also draws and keeps undo history, so it runs slower than the bench. The first map runs at
  about 1,500 ticks per second in the real game.

- Loop replay: when a machine with green arrows goes round in a loop, arrowmods records one lap and
  then repeats its edits instead of working them out again. Every tick is checked first, and anything
  different (a click, an edit, another signal) goes back to normal at once, so nothing behaves
  differently. A real map with 2,925 green arrows spends about 60% less time in mods while it loops.
  Turn it off with a file called `arrowmods.noreplay` next to the DLL.
  - Lua mods can take part with `replay = true` and `arrows.memory` (API.md). All other mods run as before.
  - `arrows.on_tick(fn, id)` only runs while an arrow of type `id` is on the map. The spreader mod uses
    it, so having it installed does not stop replay on maps without spreaders.
  - Replace the `greenarrows`, `notgates` and `spreader` folders together with the DLL: the new ones
    need 2.7.
- Fast edits: when a mod turns, mirrors or swaps arrows, the game wires the whole 16x16 chunk and those
  sending into it again. Now arrowmods changes just that arrow instead. Turn it off with a file called
  `arrowmods.nofast` next to the DLL. Tests give the same map after every tick, and
  the same list of changes for "Undo mechanism changes" (M). On a map with about 1,180 such edits per tick,
  the game's own part of a tick drops from 0.64 to 0.06 ms in the real game. Edits next to special arrows
  (delay, detector, pistons...) and pushes still go through the game.
- For Lua mods: `arrows.cell(x, y)` reads a cell without making a table, and `watch = "back"` skips a type's
  `late` while the arrow is unlit and the cell behind it stays the same (API.md). The green arrows use both.
- An empty file called `arrowmods.timing` next to the DLL makes arrowmods log every 5 seconds where the
  game's time goes (game tick, mods, undo history, between ticks). Off by default.
- `arrows.lock(x, y)`: a mod can freeze a cell. Its arrow keeps its signal and no mod can change it.
- The extra mods are now a separate download, the mod pack: `notgates`, `spreader`, `copier`, `mover`
  and the new `lock` (an arrow that freezes the one in front while powered).

- Even without replay and fast edits, maps with mod arrows tick about 1.3 to 1.4x faster than 2.6 (measured on
  two real maps, one with 2,925 mod arrows). Mods behave as before: the state after every tick is the same as in 2.6.
  - The green arrows mod no longer builds text every tick in the Update detector.
  - Finding powered arrows skips cells with no lit neighbour and tests send rules as bit masks.
  - Arrows with nothing to do in a pass are skipped, and edits that would change nothing are not made.
  - `arrows.get` and the lookup of `arrows` are cheaper in every Lua mod.

## 2.6 (2026-12-29)

- Much faster per-tick simulation for maps with many mod arrows. The per-arrow tick dispatch was
  the bulk of arrowmods' cost; three changes, all behaviour-preserving (full harness suite passes):
  - Lua `tick`/`late` no longer rebuild the arrow with 11 field writes per call. The arrow's
    `x, y, powered, …` and the `front`/`back` methods are now resolved on demand from the live
    arrow, so the common "read one field and return" callback costs one lookup, not eleven writes.
  - The chunk-lookup cache is no longer reset after every callback: mod edits are queued and applied
    only after the callback loop, so the map is stable during it and the cache stays warm.
  - New opt-in `tick_powered` type flag: skip the `tick` callback for arrows that aren't powered
    (glow and send rules still run). The bundled green Piston, Swap, Rotator and Mirror use it.
  Harness (100×100 green-arrow grid): idle per-tick mod cost 1450 µs → 400 µs (~3.6×).

## 2.5 (2026-12-20)

- Nine new glow colours (white, cyan, pink, lime, maroon, navy, purple, brown, grey), 15 in all:
  `arrows.colour("cyan")`.
- The lamp menu has all 15 colours, and the lamp's centre dot shows them.
- White lamps light up (and bloom in Bright mode). A detector now sees a lit white lamp, as it
  already saw coloured ones.
- Signal colours 7 and above used to show as purple; they are now the colours above (15 and
  above is grey). Without arrowmods, lamps painted with a new colour show magenta.
- Mods can read `a.inputs`, the number of signals coming into an arrow this tick.
- Tooltips follow the game's layout: new `when` field ("Activates:"), `desc` is "On activation:".
- The Sender and Receiver arrows have tooltips.
- Fixed: mod arrows (and taken-over arrows with a `desc`) showed no tooltip in the toolbar.

## 2.4 (2026-12-19)

### New
- **Up to 5120 mod arrow types** (was 20), in one pool shared by all mods. Mods need no changes to
  use more: `define` keeps returning IDs. The first 210 mod types get their own picture and a place
  in the toolbar; later ones work but draw as a grey arrow and cannot be picked from the toolbar.
- **Toolbar mod pages** (Windows / Proton): `]` switches the whole toolbar to mod arrows, `]` / `[`
  change page, Shift+`]` / Shift+`[` jump between mods. Up to 9 rows of 5 per page, F1 to F9, and
  each mod starts its own row. Page 1 is the normal toolbar, including a map's saved layout.
- Existing IDs 44 to 63 and `arrowmods.ids` entries are unchanged.

### Changed: check these before updating
- A mod's own arrow types now store **0 to 255** in `extra` (was 0 to 65535). Game types (1 to 43)
  are unaffected. A map saved with 2.3 where a mod arrow held more than 255 will load that arrow as
  a different type.
- Maps that use types above 63 do not work correctly in 2.3 or older.
- Mod arrows are no longer in a "Mods" row on the normal toolbar (Windows / Proton); they are on the
  mod pages. Rows made with `arrows.toolbar` stay on the normal toolbar.
- The example mods are gone from the download. `greenarrows` is the only bundled mod.

### Known issues
- Hovering over a mod arrow in the toolbar shows no description.
- Native Linux has no page keys: mod arrows are added to the normal toolbar, as many as fit.
- Arrow behaviour above ID 63 is covered by the automated tests (Linux, and the Windows build under
  Wine) but has had little play in the real game.
- Never tested on real Windows (only Wine and Proton).

## 2.3 (2026-12-18)

First public release: Lua, JavaScript, Python and native mods, sandboxed script mods, 20 new arrow
types, custom glow colours and the `greenarrows` mod.
