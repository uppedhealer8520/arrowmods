# Changelog

## 2.5 (2026-12-20)

- Nine new glow colours (white, cyan, pink, lime, maroon, navy, purple, brown, grey), 15 in all:
  `arrows.colour("cyan")`.
- The lamp menu has all 15 colours, and the lamp's centre dot shows them.
- White lamps light up (and bloom in Bright mode). A detector now sees a lit white lamp, as it
  already saw coloured ones.
- `only_one` is bundled: a gate that is on when exactly one input is on.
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
