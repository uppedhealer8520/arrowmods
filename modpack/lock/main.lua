-- lock: while powered, freezes the arrow in front of it.
--
-- A frozen arrow keeps its signal: a lit one stays lit and keeps sending, an unlit one stays off
-- whatever comes in. Other mod arrows can't move, turn, change or replace it. You can still edit it.
-- When the power stops it carries on as normal.
--
-- Like a signal, the lock reaches the cell in front on the next tick and ends one tick after the
-- power does. Needs arrowmods 2.7 (arrows.lock).

arrows.define {
  key = "lock",
  name = "Lock",
  when = "On any incoming signal.",
  desc = "Freezes the arrow in front: it keeps its signal and mods can't change it.",
  sprite = "lock.png",
  glow = arrows.colour("orange"),
  replay = true,
  late = function(a)
    if a.powered then arrows.lock(a:front(1)) end   -- after this tick's moves
  end,
}
