# Example arrowmods Python mod: a "Counter" arrow. Every tick it is powered it counts up in its
# own stored number (extra, saved with the map); on every 4th count it sends a signal forward.
# Put this file in the game's mods folder as mods/counter/main.py (or mods/counter.py).
#
# @priority 0   (optional: higher numbers load first)

def tick(a):
    if not a.powered:
        return
    n = (a.extra + 1) % 4
    arrows.extra(a.x, a.y, n)
    if n == 0:
        x, y = a.front()
        arrows.send(x, y)

ID = arrows.define(key="counter", name="Counter",
                   desc="Counts powered ticks; every 4th one it sends a signal forward.",
                   tick=tick)
print("counter has ID", ID)   # print goes to arrowmods.log
