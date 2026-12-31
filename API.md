# arrowmods API 2: spec

Status: implemented 2026-12-18 (all 7 steps of "Order of work"; tests: src/tests/run.sh).
Later additions are listed in "Added in 2.1" at the end. This is the contract the "full API" is built to. Anything not
listed here is out of scope for API 2. Decisions marked **(decided)** were made while writing this
and can be changed.

## Goals

1. A mod can add a brand-new arrow type (IDs 44..63) with its own sprite, name, behaviour and
   send rules, and it behaves like a first-class arrow: saved, loaded, copied, pasted, drawn.
2. A mod can re-implement every green arrow (detector, piston, swap, rotator, mirror,
   receiver, sender) with the same timing as the old built-in C code. greenarrows is the
   acceptance test (the built-in code was removed in 2.1).
3. Lua, JavaScript, Python (2.1) and C/C++ all see the same API. The C ABI is the source of truth; Lua and JS
   are bindings over it.
4. API 1 mods keep working unchanged.

## Feasibility (checked)

- Types 44..63 place, tick, save and load back without a crash (harness `AM_EXTRA=1 AM_T50=1`,
  Linux, 2026-12-18). The game's `is_saveable_arrow_type` is true for every type >= 36.
- They do nothing on their own: the engine's send-rule table has 44 entries and treats 44+ as
  "no rule". arrowmods drives them (see "Send rules").
- They are drawn as type 26 until the renderer and icon patches land (README "PLANNED").

## Arrow types and IDs

- 1..43: the game's types. A mod may take one over with `type = N` (API 1 behaviour).
- 44..5163: mod types (2.4; 44..63 before). A mod asks by name, arrowmods assigns the ID **(decided)**:
  ```lua
  local SPLIT = arrows.define { key = "splitter", name = "Splitter", ... }   -- returns the ID
  ```
- IDs are kept in `arrowmods.ids` next to the DLL/.so, one line per type: `mod:key = 47`.
  An ID is reused on every later start, so saved maps keep their arrows. A removed mod keeps its
  IDs reserved. One pool shared by all mods; a new key takes the lowest free ID. If all 5120
  are used, `define` fails with an error in the log.
- 2.4: IDs above 63 are stored as a host type 44..63 with the variant in the high byte of
  `extra`. Mods never see that: `get`, `a.type` and `set` use the ID, and `extra` of a mod type
  is 0..255 (game types keep 0..65535). The first 190 IDs above 63 get their own sprite and
  toolbar slot; later ones work but draw as a grey arrow and are left out of the toolbar.
- Toolbar pages: page 1 is the normal toolbar (the game's groups and mods' `toolbar{}` rows).
  `]` switches the whole toolbar to pages with only the mods' other types (`toolbar = true`):
  groups of 5 like the game's, a new group for each mod, 9 groups a page. `]` / `[` move
  through the pages and back round to page 1; Shift+`]` / Shift+`[` jump to the next /
  previous mod. Picking, placing and pasting work the same on every page. Pages are in the Windows
  build only: native Linux adds the mod groups to the normal toolbar, as many as fit in 12 rows.
- `arrows.type("othermod:key")` looks up another mod's ID (nil if not loaded). Mods load in
  alphabetical order, so look up at tick time or name your mod to load later.

## The tick (one map tick N)

Order, fixed **(decided)**:

1. **pre**: arrowmods works out which managed arrows are powered on tick N (game rules: exactly
   when a normal arrow in that cell would light up).
2. **engine**: the game runs its own tick.
3. **tick**: every managed arrow's `tick(a)` runs, then every `on_tick(n)`. They see the map as
   the engine left it. Edits are queued.
4. **apply**: queued edits are applied in the order they were made.
5. **late**: every managed arrow's `late(a)` runs, then every `on_late(n)`. They see the map
   after step 4 (after this tick's moves). Edits are queued again and applied right after.

`late` is what a detector needs: it sees the moves made this tick, like the built-in one.

## Edits and claims

Edits are still queued, but each one is checked when it is **made**, and the call returns
true or false straight away **(decided)**:

- A *structural* edit (`set`, `remove`, `move`, `swap`, `rotate`, `flip`) claims every cell it
  touches for this phase. A second structural edit on a claimed cell returns false and is
  dropped. The first one in tick order wins.
- `move` and `swap` also check the cells now: the source must hold an arrow, the target must be
  empty (move) and in bounds. Unmovable types (31, 33, 34, 35) are refused.
- `extra`, `signal` and `send` don't claim. For `extra` and `signal` the last write wins. Sends
  add up.
- Moved arrows keep their signal state (a spent one-tick block stays spent).
- The built-in movers (when not replaced by a mod) claim cells too, so mods and built-ins can't
  move the same arrow twice in one tick.
- `arrows.claimed(x, y)` says whether a cell is claimed in this phase.

## Lua / JS API

Load time (top level of the mod only):

| Call | What it does |
| --- | --- |
| `define{ key, type, name, when, desc, sprite, rules, glow, toolbar, tick_powered, replay, watch, tick, late }` | define or take over a type, returns its ID. `key` for a new type, `type` for 1..43 |
| `rules(id, { colour, targets })`, `rules(id, nil)` | send rules, for any type 1..5163 |
| `sprite(id, "file.png")` | sprite, for any type 1..5163 |
| `toolbar{ ids... }` | add a toolbar row |
| `on_tick(fn)`, `on_late(fn)` | global callbacks for phases 3 and 5 |
| `on_tick(fn, id)` | Lua only (2.7): the same, but only on ticks where the map has an arrow of mod type `id` |
| `memory()`, `memory("next")` | Lua only (2.7): a store `{ get, set }` for `replay` types, see below |
| `type("mod:key")` | ID of another mod's type |

During a callback (`tick`, `late`, `on_tick`, `on_late`):

| Call | Returns |
| --- | --- |
| `get(x, y)` | nil, or `{ type, rot, flip, signal, extra }` |
| `cell(x, y)` | Lua only (2.7): the same as `get`, but as five values `type, rot, flip, signal, extra` (one nil when empty). Quicker, as no table is made |
| `blocked(x, y)` | the cell is blocked by an active blocker (the game's own check) |
| `will_receive(x, y)` | a signal reaches (x, y) next tick |
| `in_bounds(x, y)`, `claimed(x, y)`, `tick()` | |
| `lock(x, y)`, `locked(x, y)` | Lua only (2.7): lock a cell for the next tick; is it locked in this one |
| `set(x, y, type, rot, flip, extra)`, `remove(x, y)` | bool |
| `move(x1, y1, x2, y2)`, `swap(x1, y1, x2, y2)` | bool |
| `rotate(x, y, rot)`, `flip(x, y, flip)` | bool |
| `extra(x, y, v)`, `signal(x, y, colour)`, `send(x, y)` | bool |

Anytime: `front(x, y, rot, d)`, `log(...)`, `arrows.API` (= 2), `arrows.types`, `arrows.GLOW`.

`glow` is `true` (green, signal colour 4), `false` (none) or a number 0..255: the signal colour the arrow
shows while powered (2.3). Each number is a fixed colour: 1..6 are the game's own (checked in the game
2026-12-18), 7..15 are added by arrowmods (2.5). `colour(name)` gives the number for a name. Anything above 15 shows as 15 (grey).

| glow | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 | 14 | 15 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| name | red | blue | yellow | green | orange | magenta | white | cyan | pink | lime | maroon | navy | purple | brown | grey |

Native plugins: `AmTypeDesc.glow_colour` (C++ SDK: `Type::glowColour`), 0 = use `glow`.

`tick_powered` (2.6, default false): when set, a type's `tick` callback is only called for arrows
that are powered this tick; `glow` and send `rules` still apply every tick. It is a speed hint for
the common type that does nothing while unpowered (`if not a.powered then return end`) — on a map
with many idle arrows of the type it skips the per-arrow call entirely. It does not change `late`.
Native plugins: `AmTypeDesc.tick_powered` (C++ SDK: `Type::tickPowered`).

`replay` (2.7, default false, Lua only): a promise that what this type's callbacks do depends only on the
map, the arrow `a` and `arrows.memory`. When a machine loops, arrowmods then repeats the recorded edits
of a tick instead of calling them, after checking on every tick that all they read is the same as when
it was recorded. Results do not change; without the flag nothing is ever replayed. A type with `replay`
must not keep state in Lua variables or use random numbers. Reading `a.tick` / `arrows.tick()`, logging
and errors are allowed, but that tick is then not replayed. One callback of a type without the flag, or
any loaded mod's `on_tick` / `on_late` (except `on_tick(fn, id)` while no `id` is on the map), stops replay for the whole map.

`watch = "back"` (2.7, Lua only): a promise that this type's `late` does nothing while the arrow is unlit and
the cell behind it stays the same. `late` is then skipped on those ticks. It still runs when that cell
differs from the tick before (type, rotation, flip, signal or extra), on the tick after that, while the
arrow is lit or locked, and when the arrow is new or was turned. `tick` is not affected. The Update detector uses it.

`arrows.memory()` (at load time) returns a store with `store.get(key)` and `store.set(key, value)`: keys
and values are whole numbers, `nil` removes, `set` returns the value that was there. With
`arrows.memory("next")` a value can only be read during the tick after the one that set it. Both are
for callbacks only, and like Lua variables they are not saved with the map.

`arrows.lock(x, y)` (2.7) locks a cell for the next tick, the same delay as a signal; call it every tick to
hold it. While a cell is locked its arrow keeps its signal, a mod arrow keeps its power (`a.powered`,
`a.inputs`), and every edit of the cell by a mod is refused (the call returns false), whichever mod runs
first. Callbacks still run: a type that sets its own glow or sends by hand should check `a.locked` and
carry on with what it was doing. Players can still edit the cell.

Replay is off with an `arrowmods.noreplay` file next to the library or the env var `ARROWMODS_NOREPLAY`.

Fast edits (turns, mirrors and swaps without the game wiring whole chunks again) are off with an
`arrowmods.nofast` file next to the library or the env var `ARROWMODS_FAST=0`. Mods need no changes.

The arrow `a` passed to `tick` / `late`: `x, y, type, rot, flip, extra, signal, powered, hit, inputs, tick`, `locked` (Lua, 2.7),
`a:front(d)`, `a:back(d)`. JS uses camelCase (`willReceive`, `inBounds`, `onTick`, `onLate`).

## Send rules

`rules` works for every type. For 1..43 the game's table is patched (API 1). For 44..63
arrowmods does the sending: a powered arrow of that type sends into its targets, arriving next
tick, the same timing as a normal arrow. `colour` is ignored for 44..63 **(decided)**.

## Names and descriptions

`name`, `when` (2.5) and `desc` make the tooltip of mod types and taken-over types, by hooking
`i18n::arrow_description_text_opt`: `name` -> "name", `when` -> "activates" (shown as "Activates:"),
`desc` -> "activation" (shown as "On activation:"). The game shows no tooltip without name and
activates, so a mod type always gets both lines: `when` defaults to "On any incoming signal.", `desc`
to a line made from the send rule. A taken-over type keeps the game's text for what the mod leaves out.
`AmTypeDesc.when` is the last field, so older plugins are unaffected.
An ID 44..63 whose mod isn't loaded shows "Mod arrow (mod not loaded)" and the registry key.

## C / C++ plugins

- A plugin is `mods/name/plugin.dll` (Windows) or `mods/name/plugin.so` (Linux), loaded in the
  same order as scripts (priority, then name; see "Added in 2.1").
- It exports one function: `int am_plugin_init(const AmHost *host)`. Return 0 to refuse loading.
- `AmHost` is a struct of function pointers that starts with `uint32_t api, size`. New functions
  are only ever added at the end, so an older plugin keeps working with a newer arrowmods.
- Callbacks are `void (*)(void *user, const AmArrow *a)` and `void (*)(void *user, uint32_t tick)`.
- Claims belong to the callback that made them: one arrow may edit the same cell several times
  (a mirror rotates and flips), other arrows are refused **(decided while porting greenarrows)**.
- `am_plugin.h` is plain C. `am_plugin.hpp` wraps it for C++ (lambdas, RAII-free, header only).
- Build with MinGW for Windows (that's what arrowmods itself uses); MSVC also works because the
  ABI is plain C.
- Plugins are unsandboxed native code, so they are **off by default**: a plugin loads only if its
  folder name is a line in `arrowmods-trust.txt` next to the `mods` folder (not inside it, so a
  mod can't trust itself). An untrusted plugin is logged as an error and counts as a failed mod.
- Script mods are sandboxed (2.2): Lua gets base (without `dofile` / `loadfile`; `load` takes
  text only), `string`, `table`, `math`, `utf8`, `coroutine`, and no `io`, `os`, `package`,
  `debug`. Python has no file, OS or raw-memory access (`stdc`, `pickle`, `pkpy`, `importlib`
  are emptied; no file imports). JavaScript has no `std` / `os`. Sprite paths must be inside the
  mod's own folder (no absolute paths, no `..`). `tests/run.sh` suite `sandbox` checks all of it.

## Out of scope for API 2

- A picker for variant types beyond the 190 with a toolbar slot.
- Hooks outside the tick (on place, on remove, on click), UI, sounds.

## Order of work

1. Core: phases (tick, late), claims, `move`, `swap`, `blocked`, bool results. Harness tests.
2. IDs 44..63: AM_NTYPES 64, soft send rules for 44+, renderer and icon patches (Linux and
   Windows). Harness tests.
3. ID registry (`key`, `arrowmods.ids`, `arrows.type`).
4. C ABI (`am_plugin.h`, `.hpp`, plugin loader). An example C++ plugin.
5. Lua and JS bindings brought up to date. API 1 examples still pass.
6. Names and descriptions.
7. Acceptance: greenarrows ported to API 2, matches the built-in code in the harness, then a
   test in the real game by the user.

## Added in 2.5

- **Input count.** `a.inputs` (`AmArrow.inputs`, the last field, so older plugins are unaffected):
  the number of signals coming into a managed arrow this tick. Each arrow sending into it counts
  once, as do each mod `send`, player input and projectile hit. `powered` is `inputs > 0`.

- **Colour names.** `colour("cyan")` (`AmHost.colour`, appended at the end) returns the signal colour
  number for a name, for `glow` or `signal`. 15 names (table under "Lua / JS API"), `gray` and `teal` (= cyan)
  also work, case is ignored; anything else is an error. The game caps signal colours at 6, so arrowmods raises
  the cap and rewrites the shaders' colour tables.
- **Lamps** can be any of the 15: the lamp menu gets three more rows and the centre dot is tinted.
- **White lamps** (colour 0) light with signal 7 when powered. Unlike before, their signal is then
  nonzero, so detectors see them.

## Added in 2.1 (2026-12-18)

- **Load order.** Mods load by priority, highest first, then by name. A mod sets it with
  `priority = N` in `mod.ini` in its folder, or `@priority N` in a comment in the first 4 KB of
  its main script. Default 0. Toolbar rows follow load order.
- **Python.** `.py` files and `folder/main.py` run under pocketpy (a Python 3 subset, no OS
  module). Same API as Lua, snake_case; `print` goes to the log.
- **The built-in green code is gone.** arrowmods has no arrow behaviour of its own; the green
  and wireless arrows are the `greenarrows` mod (priority 100).
- **Direct input.** A signal put straight into a managed arrow (key bindings, key mode) powers
  it like a normal arrow (hook on `add_incoming_signal`).
- **Projectiles.** The game ignores projectiles that land on 32, 36..41 and 44+. arrowmods
  hooks `projectile_incoming`: a managed arrow hit by one is powered in that same tick, and
  callbacks see `hit` = true (`AmArrow.hit`, the last field, so older plugins are unaffected).
- **Main menu label.** The build label in the main menu gets a second line,
  "arrowmods 2.4: N mods", plus ", N failed, see log" when a mod logged a load error.
- **Types 42 and 43** are the game's Logger and Interval, not free types (the names
  `FREE_1`/`FREE_2` are kept for compatibility).
