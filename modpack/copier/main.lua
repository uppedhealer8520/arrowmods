-- copier: when powered, copies the arrow behind it into the cell in front of it.
-- The copy keeps its direction, flip and extra. It is only placed in an empty, unblocked cell.
-- Walls (31, 33, 34, 35) are not copied. A copier can copy a copier.

local UNCOPYABLE = { [31] = true, [33] = true, [34] = true, [35] = true }

arrows.define {
  key = "copier",
  name = "Copier",
  when = "On any incoming signal.",
  desc = "Copies the arrow behind it into the empty cell in front.",
  sprite = "icon.png",
  tick = function(a)
    if not a.powered then return end
    local bx, by = a:back(1)
    local src = arrows.get(bx, by)
    if not src or UNCOPYABLE[src.type] then return end
    local fx, fy = a:front(1)
    if arrows.get(fx, fy) or arrows.blocked(fx, fy) then return end
    arrows.set(fx, fy, src.type, src.rot, src.flip, src.extra)
  end,
}
