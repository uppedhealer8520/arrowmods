-- Example Lua mod: a "Splitter" on the unused arrow slot 40.
-- While powered, it sends a signal to the cells on its left and right every tick.

arrows.define {
  type = arrows.types.FREE_1,      -- 40: unused by the game, already has a green sprite
  name = "Splitter",
  sprite = "splitter.png",         -- optional: any size, scaled to 256x256
  glow = true,                     -- glow green while powered (default)
  toolbar = true,                  -- show it in the "Mods" toolbar row (default)

  -- called every tick for every Splitter on the map
  tick = function(a)
    if not a.powered then return end
    local left, right = (a.rot + 3) % 4, (a.rot + 1) % 4
    arrows.send(arrows.front(a.x, a.y, left))
    arrows.send(arrows.front(a.x, a.y, right))
  end,
}

arrows.log("splitter ready")
