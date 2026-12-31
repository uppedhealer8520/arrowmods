-- mover: moves one cell forward every tick it is not powered. It stops at walls and at any
-- arrow in its way (it does not push). When powered it does nothing.

arrows.define {
  key = "mover",
  name = "Mover",
  when = "While it has no incoming signal.",
  desc = "Moves one cell forward. Stops at walls and arrows in its way.",
  sprite = "icon.png",
  tick = function(a)
    if a.powered then return end
    local fx, fy = a:front(1)
    if arrows.blocked(fx, fy) then return end
    arrows.move(a.x, a.y, fx, fy)
  end,
}
