-- arrows.cell must say the same as arrows.get, for every cell of a 48x48 block, lit or not, empty or not.
local seen, empty, bad = 0, 0, 0
arrows.on_tick(function(tick)
  for y = 0, 47 do for x = 0, 47 do
    local c, n = arrows.get(x, y), select("#", arrows.cell(x, y))
    local t, r, f, s, e = arrows.cell(x, y)
    if not c then
      empty = empty + 1
      if t ~= nil or n ~= 1 then bad = bad + 1 end
    else
      seen = seen + 1
      if n ~= 5 or t ~= c.type or r ~= c.rot or f ~= c.flip or s ~= c.signal or e ~= c.extra then bad = bad + 1 end
    end
  end end
  if tick == 50 then arrows.log(("cell: arrows %s, empty cells %s, wrong %d"):format(seen > 0, empty > 0, bad)) end
end)
