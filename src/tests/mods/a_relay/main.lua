-- API 2 test: a new type (key) with a send rule and no callback. It must relay a signal forward
-- with the same timing as a normal arrow.
local id = arrows.define { key = "relay", name = "Relay", desc = "Sends forward, like a normal arrow.",
                           rules = { targets = { {0, -1} } },
                           tick = function(a) if a.hit then arrows.log("relay hit by projectile at", a.x, a.y, "tick", a.tick, "powered", a.powered) end end }
arrows.log("relay id", id, "API", arrows.API)
