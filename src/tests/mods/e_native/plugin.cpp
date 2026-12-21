// API 2 test: a native C++ plugin. "twin" sends forward and backward (send rule) and, while
// powered, turns the arrow on its right a quarter turn (a claim shared with every other mover).
#include "am_plugin.hpp"

static bool init() {
    int twin = am::define({ .key = "twin", .name = "Twin",
        .tick = [](const am::Arrow &a) {
            if (!a.powered) return;
            am::Pos r = am::front(a.pos(), a.rot + 1);
            if (auto c = am::get(r)) {
                bool ok = am::rotate(r, (c->rot + 1) & 3);
                am::log("t%u twin (%d,%d) rotates (%d,%d): %s", a.tick, a.x, a.y, r.x, r.y, ok ? "true" : "false");
            }
        },
        .when = "C++ when." });
    if (!twin) return false;
    am::rules(twin, { {0, -1}, {0, 1} });
    am::on_tick([](uint32_t t) { if (t == 3) am::log("native on_tick reached tick 3"); });
    am::log("twin id %d, relay id %d, pulse id %d", twin, am::type_of("a_relay:relay"), am::type_of("d_jsmod:pulse"));
    return true;
}
AM_PLUGIN(init)
