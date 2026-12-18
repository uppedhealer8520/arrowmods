// Example arrowmods C++ plugin: a "Counter" arrow. Every tick it is powered it counts up in its own
// stored number (extra, saved with the map); on every 4th count it sends a signal forward.
// Build with ./build.sh, then copy the "counter" folder into the game's mods folder.
#include "am_plugin.hpp"

static bool init() {
    int id = am::define({
        .key = "counter", .name = "Counter",
        .desc = "Counts powered ticks; every 4th one it sends a signal forward.",
        .tick = [](const am::Arrow &a) {
            if (!a.powered) return;
            int n = (a.extra + 1) % 4;
            am::extra(a.pos(), n);
            if (n == 0) am::send(a.front());
        },
    });
    am::log("counter has ID %d", id);
    return id != 0;   // false = the mod failed to load (logged)
}
AM_PLUGIN(init)
