#!/usr/bin/env bash
# Builds plugin.cpp into counter/plugin.dll (Windows, also for the game under Proton) and
# counter/plugin.so (native Linux). Needs g++ and, for Windows, MinGW (x86_64-w64-mingw32-g++).
# Rename "counter" to your mod's name. Copy that folder into the game's mods folder.
set -e
cd "$(dirname "$0")"
NAME=${NAME:-counter}
mkdir -p "$NAME"
if command -v x86_64-w64-mingw32-g++ >/dev/null; then
    x86_64-w64-mingw32-g++ -std=c++20 -O2 -shared -static -s -o "$NAME/plugin.dll" plugin.cpp
    echo "built $NAME/plugin.dll"
fi
if [ "$(uname)" = Linux ]; then
    g++ -std=c++20 -O2 -shared -fPIC -fvisibility=hidden -s -o "$NAME/plugin.so" plugin.cpp
    echo "built $NAME/plugin.so"
fi
