-- 2.4 test: 45 types from one mod, more than the 20 host types. IDs come from one shared pool
-- (arrowmods.ids is pre-seeded with "old:gone = 50", which must stay reserved).
-- Odd k sends forward, even k sends to its right; t25 counts powered ticks in extra; t26 places
-- the JS mod's "third" type in front of it when powered.
local ids = {}
for k = 1, 45 do
  local def = { key = "t" .. k, name = "Bulk " .. k, desc = "Bulk test type " .. k .. ".",
                rules = { targets = { k % 2 == 1 and {0, -1} or {1, 0} } } }
  if k == 1 then def.sprite = "red.png" end
  if k == 22 then def.sprite = "blue.png" end
  if k == 25 then def.tick = function(a) if a.powered then arrows.extra(a.x, a.y, a.extra + 1) end end end
  if k == 26 then def.tick = function(a)
      if a.powered then
        local third = arrows.type("n_js:third")
        local x, y = a:front()
        arrows.log(("t26 at (%d,%d) type %d extra %d sets type %s at (%d,%d): %s"):format(a.x, a.y, a.type, a.extra, tostring(third), x, y,
                   tostring(arrows.set(x, y, third, a.rot, false, 7))))
      end
    end end
  ids[k] = arrows.define(def)
end
arrows.log("bulk ids " .. table.concat(ids, " "))
