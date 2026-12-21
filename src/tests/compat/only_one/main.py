# Only One: on when exactly one input is on. Off with none, or with two or more.
# While on it lights yellow and sends forward, with the same timing as a normal arrow.
# Needs arrowmods 2.5 (a.inputs).

YELLOW = 3

def tick(a):
    on = a.inputs == 1
    colour = YELLOW if on else 0
    if a.signal != colour:
        arrows.signal(a.x, a.y, colour)
    if on:
        x, y = a.front()
        arrows.send(x, y)

arrows.define(key="only_one", name="Only One",
              when="When exactly one input is on.",
              desc="Sends a signal forwards.",
              sprite="icon.png", glow=False, tick=tick)
