-- demo_api2: two new arrow types (IDs 44..63) for checking API 2 in the real game:
-- they appear in the "Mods" toolbar row, show their name and description on hover, work, and
-- survive saving and loading the map.

-- Fork: sends to its left and right, like a normal arrow sends forward (a send rule only).
arrows.define {
  key = "fork", name = "Fork", sprite = "fork.png",
  desc = "Sends a signal to its left and right.",
  rules = { targets = { {-1, 0}, {1, 0} } },
}

-- Shove: while powered, pushes the arrow in front one cell forward (keeps its state). It needs an
-- arrow in front and an empty cell after it. Every powered tick is logged (arrowmods.log).
arrows.define {
  key = "shove", name = "Shove", sprite = "shove.png",
  desc = "Pushes the arrow in front one cell forward, into an empty cell.",
  tick = function(a)
    if not a.powered then return end
    local fx, fy = a:front(1)
    local tx, ty = a:front(2)
    local f, t = arrows.get(fx, fy), arrows.get(tx, ty)
    local ok = arrows.move(fx, fy, tx, ty)
    arrows.log(("t%d shove (%d,%d) rot %d: front %s, target %s, move %s"):format(a.tick, a.x, a.y, a.rot,
      f and ("type " .. f.type) or "empty", t and ("type " .. t.type) or "empty", tostring(ok)))
  end,
}

arrows.log("demo_api2 ready: fork", arrows.type("demo_api2:fork"), "shove", arrows.type("demo_api2:shove"))
