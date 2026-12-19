// 2.4 test: a second mod's types continue the shared pool after m_bulk's.
const first = arrows.define({ key: "first", name: "JS First", sprite: "gold.png", rules: { targets: [[0, -1]] } });
const second = arrows.define({ key: "second", name: "JS Second", desc: "Reads its neighbour.",
  late: (a) => { if (a.powered) { const c = arrows.get(a.x - 1, a.y); arrows.log(`second at ${a.x},${a.y} type ${a.type} sees left type ${c ? c.type : "none"} extra ${c ? c.extra : "-"}`); } } });
const third = arrows.define({ key: "third", name: "JS Third", glow: 1, rules: { targets: [[0, -1]] } });
arrows.log(`js ids ${first} ${second} ${third}, m_bulk:t30 = ${arrows.type("m_bulk:t30")}`);
