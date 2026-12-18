-- Glow colour test: glow = a signal colour number, true (green, 4) or false (no glow).
local violet = arrows.define { key = "violet", name = "Violet", glow = 7 }
local green  = arrows.define { key = "green",  name = "Green",  glow = true }
local dark   = arrows.define { key = "dark",   name = "Dark",   glow = false }
local ok, err = pcall(arrows.define, { key = "bad", name = "Bad", glow = 300 })
arrows.log(("glow ids %d %d %d; glow = 300 %s (%s)"):format(violet, green, dark, ok and "accepted" or "refused", tostring(err)))
