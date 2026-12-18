// API 2 test (JS): key, extra counter, onLate, type lookup across mods, bool results.
const relay = arrows.type("a_relay:relay");
const id = arrows.define({ key: "pulse", name: "Pulse counter",
  tick(a) {
    if (!a.powered) return;
    const ok = arrows.extra(a.x, a.y, a.extra + 1);
    if (!ok) arrows.log("extra refused");
  } });
let lates = 0;
arrows.onLate(t => { lates++; if (t === 6) arrows.log(`late ran ${lates} times by tick 6`); });
arrows.log(`pulse id ${id}, relay id seen from JS ${relay}, API ${arrows.API}`);
