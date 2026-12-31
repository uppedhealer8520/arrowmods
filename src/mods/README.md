# Logic Arrows mods (arrowmods 2.5, mod API 2)

Put mods in this `mods` folder, next to `dwmapi.dll` (Windows) or `arrowmods.so` (Linux).
A mod is one file (`mods/mymod.lua`, `mods/mymod.js`, `mods/mymod.py`) or a folder with a
`main.lua`, `main.js`, `main.py` or native `plugin.dll` / `plugin.so` in it (`mods/mymod/main.lua`),
which can hold its sprites too. Lua, JavaScript, Python and C/C++ mods use the same API. The
script name is `arrows`; C and C++ use `am_plugin.h` / `am_plugin.hpp` (see `sdk/cpp`).

**Load order.** Mods load when the game starts, highest priority first, then alphabetically.
Set a priority with `@priority N` in a comment near the top of the script (`-- @priority 10`,
`// @priority 10`, `# @priority 10`), or with `priority = 10` in a `mod.ini` in the mod's folder
(the way for native plugins). The default is 0. Load order decides toolbar row order (and so
the F-keys), which mod's `on_tick` runs first, and which mod wins when two take over one type.

**The green arrows are a mod.** arrowmods itself has no arrows of its own; the green and wireless
rows come from `mods/greenarrows` (priority 100, so its rows stay on F8 and F9). Delete it and
types 32 and 36..41 do nothing.

Messages, errors and anything you print go to `arrowmods.log` next to the DLL. A script callback
that errors 10 times is switched off, and the log says so.

API 1 mods (written for arrowmods 1.x) still work unchanged.

## Quick start

```lua
-- mods/splitter/main.lua: a brand-new arrow that sends to its left and right
arrows.define {
  key = "splitter",                    -- a new arrow type; arrowmods picks its ID (44 and up)
  name = "Splitter",                   -- shown in the game's hover text
  when = "On any incoming signal.",         -- tooltip "Activates:"
  desc = "Sends a signal left and right.",   -- tooltip "On activation:"
  sprite = "splitter.png",             -- optional, draw it pointing up
  rules = { targets = { {-1, 0}, {1, 0} } },   -- where it sends, for the arrow pointing up
}
```

That is a complete mod: the arrow is placed from the toolbar's mod pages (press `]`), saved with the map,
drawn, and it sends with the same timing as a normal arrow. Add `tick` for behaviour of your own.

## Checking that mods loaded

The build label in the main menu's bottom-right corner gets a second line, for example
`arrowmods 2.4: 3 mods` or `arrowmods 2.4: 2 mods, 1 failed, see log`. A mod counts as failed
when loading it logged an error; `arrowmods.log` has the details. If the label is unchanged,
arrowmods is not running (or the game was updated).

## Arrow types

- **New types** (`key = "name"`): you get an ID from 44 up (5120 mod types in total, shared by
  all mods). IDs are kept in `arrowmods.ids` next to the DLL, so a type keeps its ID and saved
  maps keep their arrows. **Keep that file.** `define` returns the ID. The first 210 mod types
  get their own picture and toolbar slot; any beyond that still work but look like a grey arrow.
- **Taking over a game type** (`type = N`, 1..43): your behaviour is added on top of what the game
  does. Taking over 32 or 36..41 replaces the greenarrows mod's arrows. 42 (Logger) and 43
  (Interval) are real game arrows in this build, despite the names `arrows.types.FREE_1` and
  `FREE_2`: taking them over adds to what they already do.
- `arrows.type("othermod:key")` gives another mod's type ID (nil if that mod isn't loaded).
- A map that uses a type whose mod isn't installed shows a grey arrow with "mod not loaded" in its
  hover text. It does nothing until the mod is back.

Named game types: `arrows.types.NORMAL` (1), `DETECTOR` (32), `PISTON` (36), `SWAP` (37),
`ROTATOR` (38), `MIRROR` (39), `RECEIVER` (40), `SENDER` (41), `FREE_1` (42), `FREE_2` (43).

## Colours

`glow` and `arrows.signal` take a signal colour number: 0 off, 1 red, 2 blue, 3 yellow, 4 green,
5 orange, 6 magenta, and from 2.5 also 7..15. You don't need the numbers: ask by name.

```lua
local CYAN = arrows.colour("cyan")
arrows.define { key = "lamp", name = "Lamp", glow = CYAN }
```

The names, all 15 of them: `red`, `orange`, `yellow`, `lime`, `green`, `maroon`, `cyan` (or `teal`), `blue`,
`navy`, `purple`, `magenta`, `pink`, `white`, `grey` (or `gray`), `brown`. Lamps have all of them
in their menu too.

## arrows.define

```lua
local ID = arrows.define {
  key = "pusher",             -- new type (or type = 1..43 to take one over)
  name = "Pusher",            -- hover text title
  when = "On any incoming signal.",      -- tooltip "Activates:", any text
  desc = "Pushes the arrow in front.",   -- tooltip "On activation:", any text
  glow = true,                -- true = green (default), false = none, or a colour: 1 red, 2 blue, 3 yellow, 4 green, 5 orange, 6 magenta, or any from arrows.colour
  toolbar = true,             -- put it on the toolbar's mod pages (default true)
  tick_powered = true,        -- optional (2.6): only call tick on powered arrows (big speed-up for
                              -- types that do nothing while unpowered); glow and rules still apply
  replay = true,              -- optional (2.7, Lua): allows arrowmods to repeat this type's edits when a
                              -- machine loops. Only for types that keep nothing in variables (use
                              -- arrows.memory) and use no random numbers; see API.md
  watch = "back",             -- optional (2.7, Lua): skip late while the arrow is unlit and the cell behind
                              -- it stays the same, for types that only react to changes there; see API.md
  sprite = "pusher.png",      -- optional, relative to the mod's folder; any size, scaled to 256x256
  rules = { ... },            -- optional, same as arrows.rules
  tick = function(a) end,     -- optional, every tick, for every arrow of this type
  late = function(a) end,     -- optional, every tick after the tick's edits are applied
}
```

`tick` and `late` get one arrow, `a`:

- `a.x`, `a.y`: position. Up is y - 1.
- `a.rot`: 0 up, 1 right, 2 down, 3 left. `a.flip`: true or false.
- `a.extra`: a number stored in the arrow and saved with the map. Use it for the arrow's own
  state. For your own (`key`) types it is 0 to 255; for the game's types 0 to 65535.
- `a.signal`: the arrow's current signal colour (0 means none).
- `a.powered`: true if a signal reaches it this tick. This follows the game's own rules: it is
  true on exactly the ticks a normal arrow in the same place would light up, including a signal
  put straight into the arrow (a key binding, key mode) and a projectile hitting it.
- `a.inputs`: how many signals are coming in this tick (2.5): arrows sending into it, plus sends
  from mods, player input and projectile hits. `a.powered` is the same as `a.inputs > 0`. It is 0
  while the arrow is blocked. Inputs that are off can't be seen.
- `a.hit`: true if a projectile hit it this tick (it is then also `powered`). The game itself
  ignores projectiles that land on the green arrows and on mod types; arrowmods powers them.
- `a.locked` (Lua, 2.7): a mod has locked this cell for this tick (`arrows.lock`, see API.md).
- `a.tick`: the tick number.
- `a:front(d)` / `a:back(d)` (JS: `a.front(d)` / `a.back(d)`): the cell d steps ahead or behind
  (default 1). Lua returns `x, y`, JS returns `[x, y]`.

The `a` object is reused, so read from it, don't keep it.

## One tick, in order

1. arrowmods works out which arrows are powered this tick.
2. The game runs its own tick.
3. **tick**: every arrow's `tick(a)`, then every `arrows.on_tick(fn)`. They see the map as the
   game left it. Edits are queued.
4. The queued edits are applied, in the order they were made.
5. **late**: every arrow's `late(a)`, then every `arrows.on_late(fn)`. They see the map after
   step 4, so they see this tick's moves. Their edits are applied right after.

A signal you `send` arrives on the next tick, from either phase.

## Reading and changing the map (inside callbacks only)

| Lua | Returns | |
| --- | --- | --- |
| `arrows.get(x, y)` | `nil` or `{type, rot, flip, signal, extra}` | |
| `arrows.blocked(x, y)` | bool | blocked by an active blocker (the game's check) |
| `arrows.will_receive(x, y)` | bool | a signal reaches (x, y) next tick |
| `arrows.in_bounds(x, y)` | bool | inside the map's limits |
| `arrows.claimed(x, y)` | bool | another arrow already changes this cell this phase |
| `arrows.set(x, y, type, rot, flip, extra)` | bool | place or replace an arrow (a fresh one) |
| `arrows.remove(x, y)` | bool | |
| `arrows.move(x1, y1, x2, y2)` | bool | move an arrow into an empty cell; it keeps its state |
| `arrows.swap(x1, y1, x2, y2)` | bool | swap two cells (either may be empty) |
| `arrows.rotate(x, y, rot)` | bool | set rotation 0..3 |
| `arrows.flip(x, y, flip)` | bool | |
| `arrows.extra(x, y, value)` | bool | set the stored number |
| `arrows.signal(x, y, colour)` | bool | set the signal colour (`arrows.GLOW` = 4 is green; the game's shaders decide what the other numbers look like) |
| `arrows.send(x, y)` | bool | send a signal into (x, y), arriving next tick |
| `arrows.tick()` | number | |

Anytime: `arrows.front(x, y, rot, d)`, `arrows.log(...)` (JS: also `console.log`),
`arrows.API` (2). JS names are camelCase: `willReceive`, `inBounds`, `onTick`, `onLate`.
Python uses the Lua names; see "Python" below.

### Claims: who gets to change a cell

`set`, `remove`, `move`, `swap`, `rotate` and `flip` **claim** the cells they touch for the
current phase. If another arrow already claimed one of them, the call returns false and does
nothing. The first arrow in tick order wins. One arrow may change the same cell several times
(rotate and flip it, for example). `extra`, `signal` and `send` don't claim.

`move` and `swap` also check right away: the arrow must exist and be movable (projectiles,
script blocks, messages and flashes are not), and a move needs an empty target inside the map.
Every mod goes through the same claims (greenarrows included), so two mods' pistons never move
the same arrow in one tick.

## arrows.rules: where an arrow sends

```lua
arrows.rules(ID, {
  colour = 1,                      -- signal colour it sends while lit (0 = any; types 1..43 only)
  targets = { {0, -1}, {1, 0} },   -- for the arrow pointing up: forward, and the cell to its right
})
arrows.rules(ID, nil)              -- sends nothing
```

Targets are written for the arrow pointing **up** and not flipped; they are turned and mirrored
for the other directions. Each target must be one step (`{0,-1}`), one diagonal step (`{1,-1}`)
or two steps straight (`{0,-2}`), up to 4. For types 1..43 the game's own table is changed; for
new types arrowmods sends while the arrow is powered. Either way the timing is a normal arrow's.

## Sprites, names, toolbar

- `arrows.sprite(ID, "file.png")` or `sprite =`: a PNG with transparency, drawn pointing up,
  scaled to 256x256, used in both themes.
- `name`, `when` and `desc` make the tooltip, laid out like the game's: the name, then
  "Activates: `when`" and "On activation: `desc`". Write any text in them. A new type that leaves
  `when` out says "On any incoming signal."; one without `desc` is described from its `rules` if it
  has any. A taken-over game type keeps the game's text for what you leave out.
- `arrows.toolbar{ ... }` adds a row of your own to the normal toolbar (rows show 5 slots, like
  the game's). Rows get the F-keys after the game's, in load order.
- Every type defined with `toolbar = true` that no row holds goes on the mod pages. In the
  Windows build press `]` to switch the whole toolbar to them: each mod gets its own groups of 5,
  9 groups a page. `]` / `[` go to the next / previous page (after the last comes the normal
  toolbar again), Shift+`]` / Shift+`[` jump to the next / previous mod. The native Linux build has
  no page keys yet: the groups are added to the normal toolbar instead, as many as fit in 12 rows.

## Python

Python mods run on pocketpy (Python 3 syntax, built into arrowmods: nothing to install). There is
no `os`, no file access and no pip packages. Each mod has its own globals; `arrows` is already
there (`import arrows` works too). `print` goes to the log.

```python
def tick(a):                       # a.x, a.y, a.rot, a.flip, a.extra, a.signal, a.powered, a.hit, a.tick
    if a.powered:
        x, y = a.front()           # a.front(d=1) / a.back(d=1) return (x, y)
        c = arrows.get(x, y)       # None or an object: c.type, c.rot, c.flip, c.signal, c.extra
        if c: arrows.rotate(x, y, (c.rot + 1) % 4)

ID = arrows.define(key="turner", name="Turner", desc="Turns the arrow in front.", tick=tick)
arrows.rules(ID, {"targets": [[0, -1]]})
```

`arrows.define` takes keyword arguments or one dict, with the same keys as in Lua. Full example:
`sdk/python/main.py`.

## C and C++ plugins

A plugin is `mods/name/plugin.dll` (Windows, also under Proton) or `mods/name/plugin.so`
(Linux). Plugins are native code with full access to the computer, so arrowmods only loads one
whose folder name is a line in `arrowmods-trust.txt`, next to the `mods` folder (for example a
line `mymod`). Include `am_plugin.hpp` (C++17) or `am_plugin.h` (plain C):

```cpp
#include "am_plugin.hpp"
static bool init() {
    int id = am::define({ .key = "blinker", .name = "Blinker",
        .tick = [](const am::Arrow &a) { if (a.powered) am::send(a.front()); } });
    return id != 0;
}
AM_PLUGIN(init)
```

Build it for Windows with MinGW:
`x86_64-w64-mingw32-g++ -std=c++20 -O2 -shared -static -I<arrowmods src> -o plugin.dll plugin.cpp -s`
or for Linux: `g++ -std=c++20 -O2 -shared -fPIC -fvisibility=hidden -I<src> -o plugin.so plugin.cpp`.
`tests/mods/e_native/plugin.cpp` is a working example. The C API has the same functions as the
table above (`host->move(...)` etc.); see the comments in `am_plugin.h`.

## Example

- `greenarrows/main.lua`: the whole green and wireless rows written as a mod. It matches the
  old built-in code tick for tick (checked in the test harness).

Delete or rename a mod's folder to turn it off. Names starting with `.` are skipped.

## Notes

- Lua, JavaScript and Python mods are sandboxed: no files, no OS, no network, no loading native
  code, and sprites only from the mod's own folder. Native plugins are not sandboxed and need a
  line in `arrowmods-trust.txt`; only trust plugins whose source you have seen or whose author
  you trust.
- The game also simulates copies of a map (previews, level predictions), and mods run on those too.
- If the game updates, the log says "game build not recognised" and nothing is changed until
  arrowmods is updated.
