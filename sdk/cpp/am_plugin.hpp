// am_plugin.hpp - C++17 wrapper over am_plugin.h. Header only.
//
//   #include "am_plugin.hpp"
//   static bool init() {
//       int id = am::define({ .key = "blinker", .name = "Blinker",
//                             .tick = [](const am::Arrow &a) { if (a.powered) am::send(a.front()); } });
//       return id != 0;
//   }
//   AM_PLUGIN(init)
//
// Callbacks may be lambdas with captures; they are kept for the whole game. An exception thrown
// from a callback is caught and logged (it never crosses into the game).
#pragma once
#include "am_plugin.h"
#include <cstdio>
#include <deque>
#include <exception>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace am {

inline const AmHost *&host() { static const AmHost *h = nullptr; return h; }

struct Pos { int32_t x, y; };
inline constexpr Pos DIR[4] = { {0, -1}, {1, 0}, {0, 1}, {-1, 0} };
inline Pos front(Pos p, int rot, int d = 1) { rot &= 3; return { p.x + DIR[rot].x * d, p.y + DIR[rot].y * d }; }

struct Arrow : AmArrow {
    Pos pos() const { return { x, y }; }
    Pos front(int d = 1) const { return am::front(pos(), rot, d); }
    Pos back(int d = 1) const { return am::front(pos(), rot, -d); }
};
using ArrowFn = std::function<void(const Arrow &)>;
using TickFn = std::function<void(uint32_t)>;

template <class... A> void log(const char *fmt, A... a) {
    if constexpr (sizeof...(A) == 0) host()->log("[%s] %s", host()->mod_name, fmt);
    else {
        char b[1024]; std::snprintf(b, sizeof b, fmt, a...);
        host()->log("[%s] %s", host()->mod_name, b);
    }
}

namespace detail {
    inline std::deque<ArrowFn> &arrow_fns() { static std::deque<ArrowFn> v; return v; }
    inline std::deque<TickFn> &tick_fns() { static std::deque<TickFn> v; return v; }
    inline void call_arrow(void *u, const AmArrow *a) {
        try { (*static_cast<ArrowFn *>(u))(*static_cast<const Arrow *>(a)); }
        catch (const std::exception &e) { log("callback threw: %s", e.what()); }
        catch (...) { log("callback threw"); }
    }
    inline void call_tick(void *u, uint32_t t) {
        try { (*static_cast<TickFn *>(u))(t); }
        catch (const std::exception &e) { log("callback threw: %s", e.what()); }
        catch (...) { log("callback threw"); }
    }
    // tick and late share one user pointer in AmTypeDesc, so a pair is stored
    struct Pair { ArrowFn tick, late; };
    inline std::deque<Pair> &pairs() { static std::deque<Pair> v; return v; }
    inline void call_tick_of(void *u, const AmArrow *a) { call_arrow(&static_cast<Pair *>(u)->tick, a); }
    inline void call_late_of(void *u, const AmArrow *a) { call_arrow(&static_cast<Pair *>(u)->late, a); }
}

struct Type {
    std::string key;            // new type (ID 44 and up, from arrowmods.ids), or
    int type = 0;               // 1..43 to take over a game type
    std::string name, desc, sprite;
    bool glow = true, toolbar = true;
    int glowColour = 0;         // 1..255 = glow in this signal colour instead of green (0 = green)
    ArrowFn tick, late;
    std::string when;           // tooltip "Activates:" line; desc is "On activation:"
    bool tickPowered = false;   // call tick only when the arrow is powered (speed hint, 2.6+)
};

// Load time (inside the init function)
inline int define(const Type &t) {
    auto &p = detail::pairs().emplace_back(detail::Pair{ t.tick, t.late });
    AmTypeDesc d{};
    d.size = sizeof d;
    d.type = t.type;
    d.key = t.key.empty() ? nullptr : t.key.c_str();
    d.name = t.name.c_str();
    d.desc = t.desc.empty() ? nullptr : t.desc.c_str();
    d.when = t.when.empty() ? nullptr : t.when.c_str();
    d.glow = t.glow; d.glow_colour = t.glowColour; d.toolbar = t.toolbar;
    d.tick_powered = t.tickPowered;
    d.sprite = t.sprite.empty() ? nullptr : t.sprite.c_str();
    d.tick = t.tick ? detail::call_tick_of : nullptr;
    d.late = t.late ? detail::call_late_of : nullptr;
    d.user = &p;
    return host()->define(&d);
}
inline bool rules(int type, std::vector<Pos> targets, int colour = 0) {
    std::vector<int> flat;
    for (auto &p : targets) { flat.push_back(p.x); flat.push_back(p.y); }
    return host()->rules(type, colour, reinterpret_cast<const int (*)[2]>(flat.data()), (int)targets.size());
}
inline bool no_rules(int type) { return host()->rules_clear(type); }
inline bool sprite(int type, const std::string &png) { return host()->sprite(type, png.c_str()); }
inline bool toolbar(const std::vector<int> &types) { return host()->toolbar(types.data(), (int)types.size()); }
inline bool on_tick(TickFn f) { return host()->on_tick(detail::call_tick, &detail::tick_fns().emplace_back(std::move(f))); }
inline bool on_late(TickFn f) { return host()->on_late(detail::call_tick, &detail::tick_fns().emplace_back(std::move(f))); }
// The signal colour for a name such as "cyan" (use it as glowColour, or with signal()), or 0.
inline int colour(const std::string &name) { return host()->colour(name.c_str()); }
inline int type_of(const std::string &mod_colon_key) { return host()->type_of(mod_colon_key.c_str()); }

// Inside callbacks
inline std::optional<AmCell> get(Pos p) { AmCell c; if (host()->get(p.x, p.y, &c)) return c; return std::nullopt; }
inline bool blocked(Pos p) { return host()->blocked(p.x, p.y); }
inline bool will_receive(Pos p) { return host()->will_receive(p.x, p.y); }
inline bool in_bounds(Pos p) { return host()->in_bounds(p.x, p.y); }
inline bool claimed(Pos p) { return host()->claimed(p.x, p.y); }
inline uint32_t tick() { return host()->tick(); }
inline bool set(Pos p, int type, int rot = 0, bool flip = false, int extra = 0) { return host()->set(p.x, p.y, type, rot, flip, extra); }
inline bool remove(Pos p) { return host()->remove(p.x, p.y); }
inline bool move(Pos from, Pos to) { return host()->move(from.x, from.y, to.x, to.y); }
inline bool swap(Pos a, Pos b) { return host()->swap(a.x, a.y, b.x, b.y); }
inline bool rotate(Pos p, int rot) { return host()->rotate(p.x, p.y, rot); }
inline bool flip(Pos p, bool f) { return host()->flip(p.x, p.y, f); }
inline bool extra(Pos p, int v) { return host()->extra(p.x, p.y, v); }
inline bool signal(Pos p, int colour) { return host()->signal(p.x, p.y, colour); }
inline bool send(Pos p) { return host()->send(p.x, p.y); }

inline constexpr int GLOW = 4;

} // namespace am

// Defines am_plugin_init: stores the host, then runs fn (a bool() function).
#define AM_PLUGIN(fn)                                                            \
    extern "C" AM_EXPORT int am_plugin_init(const AmHost *h) {                   \
        if (!h || h->api < AM_API_VERSION || h->size < sizeof(AmHost)) return 0;  \
        am::host() = h;                                                          \
        try { return fn() ? 1 : 0; } catch (...) { return 0; }                   \
    }
