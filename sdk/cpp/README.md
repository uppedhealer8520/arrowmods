# arrowmods C++ plugins

Everything needed to write a mod in C++ (or plain C) without the arrowmods source:

- `am_plugin.hpp`: the C++20 API (`am::define`, `am::move`, ...). Include this one.
- `am_plugin.h`: the plain C ABI underneath (use it directly from C).
- `plugin.cpp`: a complete example (a counting arrow).
- `build.sh`: builds `counter/plugin.dll` (Windows / Proton) and `counter/plugin.so` (Linux).

Copy the built folder into the game's `mods` folder. The functions are the same as in Lua; see
`mods/README.md` for what each one does. Load priority for a plugin goes in a `mod.ini` next to it:
`priority = 10` (higher loads first). Exceptions thrown in callbacks are caught and logged.
On Windows without a build script: `x86_64-w64-mingw32-g++ -std=c++20 -O2 -shared -static -s -o plugin.dll plugin.cpp`
(with MSVC: `cl /std:c++20 /O2 /LD plugin.cpp /Fe:plugin.dll`).
