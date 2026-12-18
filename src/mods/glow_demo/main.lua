-- glow_demo: 16 arrows, each lit in a different signal colour (glow = 1 .. 16) so you can see
-- which colours the game can show. Every arrow keeps itself powered, so just place one: it glows
-- straight away. The number on the arrow is its glow value; the hover name says it too.
-- In-game result: 1 red, 2 blue, 3 yellow, 4 green, 5 orange, 6 purple; 7 and above look like 6.
local COLOUR = { "red", "blue", "yellow", "green", "orange", "purple" }
for n = 1, 16 do
  local label = COLOUR[n] or "purple again"
  arrows.define {
    key = "glow" .. n, name = "Glow " .. n .. " (" .. label .. ")", sprite = "glow" .. n .. ".png",
    desc = "Glows " .. label .. " (glow = " .. n .. ").",
    glow = n,
    tick = function(a) arrows.send(a.x, a.y) end,   -- powers itself again next tick
  }
end
arrows.log("glow_demo ready: glow 1..16")
