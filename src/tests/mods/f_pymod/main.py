# Python test mod: a new type "py" that rotates the arrow in front of it while powered.
logged = [False]
late_n = [0]

def on_tick_arrow(a):
    if a.powered:
        x, y = a.front()
        c = arrows.get(x, y)
        if c:
            arrows.rotate(x, y, (c.rot + 1) % 4)
        if not logged[0]:
            logged[0] = True
            arrows.log("py tick: powered at", a.x, a.y, "front", (x, y))

ID = arrows.define(key="py", name="Py arrow", desc="Rotates the arrow in front while powered.",
                   rules={"targets": [[0, -1]]}, tick=on_tick_arrow)

def late(t):
    late_n[0] += 1
    if late_n[0] <= 2:
        arrows.log("py on_late tick", t)
arrows.on_late(late)

def tk(t):
    if t < 2:
        print("py on_tick", t)
arrows.on_tick(tk)

arrows.log("py id", ID, "a_relay:relay =", arrows.type("a_relay:relay"), "API", arrows.API)
