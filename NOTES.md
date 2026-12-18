# arrowmods: working notes (2026-12-18)

Read this first when picking the project back up. The detailed TODOs live in README.md.

## Where things are
- Repo: ~/Desktop/projects/logic-arrows-mods (symlink ~/arrowmods). Git: last commit 1f38a8a "Receiver glows green".
- Game: ~/.steam/steam/steamapps/common/Logic Arrows (Steam Flatpak, Proton). Its dwmapi.dll is the same build as src/build/windows/dwmapi.dll (1.1, built 2026-12-16). Its arrowmods.log shows "mods loaded: 0".
- The `dist/` folder is the 1.0 build (arrowmods.so hash equals commit 8b71f72). Steam does NOT use it.
- Harness runs under Wine: copy of the game in /tmp/claude-1000/s/047433961342/scratchpad/game, with build/windows-harness/dwmapi.dll copied in. Output goes to harness_out.txt in that folder.

## Done today
1. Greenarrows split from the API: planned, written in README.md TODO ("split the API and the greenarrows mod").
2. Greenarrows rewrite in Lua: src/mods/greenarrows/main.lua (NEW, untracked). Uses only the public API. Not loaded by the game yet, not tested in game. A mock test passed (mock at scratchpad/mock.lua). Its differences from the built-in code are listed in README.md "Status".
3. One-tick tests added to src/harness_am.c (uncommitted): type 9 feeding a rotator, a mirror and a swap. All three behaved correctly in the harness (one action each).
4. Bug notes added to README.md: projectile bug, one-tick bug, type 44 plan, API gaps for names/descriptions.

## Open bugs (reported by the user)
- **Projectiles from the transmitter (sender 41) do not activate green arrows.** Sender only lights receivers via rx_tick (arrowmods.c ~816-830). Projectiles (type 31) are not handled in the green path. Need: how the projectile is made, a failing layout, what the receiver does.
- **One-tick symptoms (user report, in the Steam game):** mirror does nothing, swap does nothing, rotator rotates twice, all "when ticked once". NOT reproduced in the harness with a type 9 feeder. Open question: does "ticked once" mean the one-tick block (type 9) or the game's single-step button? The game hooks update_tick variants 0, 1 and 2; the harness only calls variant 0.
- Mirror had no harness test before today.

## Names and descriptions for arrows (question, not started)
- Mod `name` is stored but never shown. Hover text for types 1-43 comes from the game; types 44+ have none (arrows_info::info_for_arrow_type returns None above 43).
- Plan: add `desc`, hook info_for_arrow_type for 44+ and mod types, after the 44..63 work. Check whether the game's hover can show a description at all.

## Next steps (in order)
1. Ask the user: which "ticked once" they mean, and the exact layout (see the question in the last session).
2. Projectile bug: get the layout and what the user sees.
3. Greenarrows Lua mod: rebuild, copy mods/greenarrows to the game's mods folder, check the log says it loaded, test in game. Only then remove the built-in green code from arrowmods.c.
4. Types 44..63 (README "PLANNED"), after the harness test.

## Working rules (from the user)
- Only write notes when asked to note something. Do not start code changes unless asked.
- Keep notes in README.md TODO style.
