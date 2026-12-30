-- notgates: NAND and XNOR, the "not" versions of the AND and XOR gates. Both glow yellow.
--
-- A gate looks at how many signals come into it this tick (a.inputs: each arrow sending into it
-- counts once, from any side) and, when its rule says so, sends a signal into the cell in front.
-- The signal arrives next tick, the same timing as a normal arrow.
--
--   inputs   NAND   XNOR
--     0       on     on      Both gates are ON with no input: they are the "not" versions.
--     1       on     off
--     2       off    on
--     3       off    off     (XNOR: on when the number of inputs is even)
--
-- A blocked gate gets no inputs and stays off.

local YELLOW = arrows.colour("yellow")

local function define_gate(key, name, sprite, when, fires)
  arrows.define {
    key = key,
    name = name,
    when = when,
    desc = "Sends a signal forwards.",
    sprite = sprite,
    glow = false,           -- the glow follows the output, not the input: set by hand below
    replay = true,
    tick = function(a)
      if a.locked then         -- frozen by a lock arrow: a gate that is on keeps sending
        if a.signal ~= 0 then arrows.send(a:front(1)) end
        return
      end
      local on = not arrows.blocked(a.x, a.y) and fires(a.inputs)
      if on then arrows.send(a:front(1)) end
      local want = on and YELLOW or 0
      if a.signal ~= want then arrows.signal(a.x, a.y, want) end
    end,
  }
end

define_gate("nand", "NAND gate", "nand.png",
  "Always, unless 2 or more signals come in at once.",
  function(n) return n < 2 end)

define_gate("xnor", "XNOR gate", "xnor.png",
  "Always, unless an odd number of signals come in at once.",
  function(n) return n % 2 == 0 end)

arrows.log("notgates ready")
