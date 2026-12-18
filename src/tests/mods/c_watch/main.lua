-- API 2 test: the late phase. Watches the cell behind it after this tick's moves; on a change it
-- sends a pulse forward (arriving next tick).
local prev = {}
local function fp(c) return c and (c.type .. ":" .. c.rot .. ":" .. tostring(c.flip)) or "-" end
arrows.define { key = "watch", name = "Watcher", glow = false,
  late = function(a)
    local k = a.x .. "," .. a.y
    local bx, by = a:back(1)
    local now = fp(arrows.get(bx, by))
    if prev[k] and prev[k] ~= now then
      arrows.log(("t%d watch (%d,%d) sees %s -> %s"):format(a.tick, a.x, a.y, prev[k], now))
      arrows.send(a:front(1))
    end
    prev[k] = now
  end }
