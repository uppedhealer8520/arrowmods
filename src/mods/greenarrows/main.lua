-- greenarrows: the green row (F8: detector, piston, swap, rotator, mirror) and the wireless row
-- (F9: receiver, sender), written against the public mod API (API 2). arrowmods has no green
-- arrows of its own any more: without this mod, types 32 and 36..41 do nothing.
--
-- @priority 100  (loads before other mods, so its two toolbar rows come first: F8 and F9)
--
-- Timing matches the old built-in C code tick for tick (checked in the harness, tests/run.sh).

local GLOW = arrows.GLOW
local T = arrows.types
-- Locals, because these run for every arrow on every tick.
local cell, move, swap, rotate, flip = arrows.cell, arrows.move, arrows.swap, arrows.rotate, arrows.flip
local send, signal, front, blocked = arrows.send, arrows.signal, arrows.front, arrows.blocked

-- One integer per cell (coordinates stay far below 2^21), so no string is built every tick.
local function key(x, y) return x * 4194304 + y end

-- replay = true: when a machine loops, arrowmods may repeat a tick's edits without calling these. For
-- that, what the arrows remember is kept in arrows.memory and nothing here uses the tick number.
--
-- The four movers are tick_powered: their tick only runs while they are powered.

-- ---------------------------------------------------------------- piston (36)
-- Every tick it is powered, pushes the arrow in front one cell forward (into an empty cell).
-- arrows.move refuses unmovable arrows, a full or out-of-bounds target and cells another arrow
-- already claimed this tick, the same checks as the built-in piston.
arrows.define {
  type = T.PISTON, name = "Piston", toolbar = false, tick_powered = true, replay = true,
  tick = function(a)
    local fx, fy = a:front(1)
    local tx, ty = a:front(2)
    move(fx, fy, tx, ty)
  end,
}

-- ---------------------------------------------------------------- swap (37)
-- Every tick it is powered, swaps the arrows in front and behind (either may be empty).
arrows.define {
  type = T.SWAP, name = "Swap", toolbar = false, tick_powered = true, replay = true,
  tick = function(a)
    local fx, fy = a:front(1)
    local bx, by = a:back(1)
    local t, r, f, _, e = cell(fx, fy)
    if t then
      local t2, r2, f2, _, e2 = cell(bx, by)
      if t == t2 and r == r2 and f == f2 and e == e2 then
        return   -- swapping two equal arrows changes nothing (and claims nothing)
      end
    end
    swap(fx, fy, bx, by)
  end,
}

-- ---------------------------------------------------------------- rotator (38)
-- Every tick it is powered, turns the arrow in front a quarter turn: clockwise, or
-- counter-clockwise when the rotator itself is flipped.
arrows.define {
  type = T.ROTATOR, name = "Rotator", toolbar = false, tick_powered = true, replay = true,
  desc = "Turns the arrow in front a quarter turn clockwise (counter-clockwise when flipped).",
  tick = function(a)
    local fx, fy = a:front(1)
    local t, r = cell(fx, fy)
    if t then rotate(fx, fy, (r + (a.flip and 3 or 1)) % 4) end
  end,
}

-- ---------------------------------------------------------------- mirror (39)
-- Every tick it is powered, mirrors the arrow in front across the mirror's own axis: facing up or
-- down it swaps left and right, facing left or right it swaps up and down. A reflection also
-- reverses handedness (flip).
arrows.define {
  type = T.MIRROR, name = "Mirror", toolbar = false, tick_powered = true, replay = true,
  tick = function(a)
    local fx, fy = a:front(1)
    local t, r, f = cell(fx, fy)
    if not t then return end
    local nr = (a.rot % 2 == 1) and (6 - r) % 4 or (4 - r) % 4
    if nr ~= r and not rotate(fx, fy, nr) then return end
    flip(fx, fy, not f)
  end,
}

-- ---------------------------------------------------------------- detector (32)
-- Watches the cell behind it. When that cell changes (seen after the tick's moves), it lights up
-- on the next tick and sends a one-tick signal into the cell in front, which lights the tick
-- after: the same delays as a normal arrow lit on the tick after the change.
local prev = arrows.memory()        -- key -> fingerprint of the cell behind
local fire = arrows.memory("next")  -- key -> 1: fires in the next tick
local prev_set, fire_get, fire_set = prev.set, fire.get, fire.set

local function fingerprint(type, rot, flipped, sig, extra)
  if not type then return -1 end
  return (((type * 4 + rot) * 2 + (flipped and 1 or 0)) * 256 + sig) * 65536 + extra
end

arrows.define {
  type = T.DETECTOR, name = "Update detector", glow = false, toolbar = false, replay = true,
  watch = "back",   -- late is skipped while there is nothing to do: unlit, and the cell behind stays the same
  late = function(a)
    if a.locked then                       -- frozen: a lit one keeps sending, an unlit one sees nothing
      if a.signal ~= 0 then send(a:front(1)) end
      return
    end
    local k = key(a.x, a.y)
    local firing = fire_get(k) ~= nil
    if firing then send(a:front(1)) end
    local want = firing and GLOW or 0
    if a.signal ~= want then signal(a.x, a.y, want) end
    local fp = fingerprint(cell(a:back(1)))
    local old = prev_set(k, fp)
    if old ~= nil and fp ~= old then fire_set(k, 1) end
  end,
}

-- ---------------------------------------------------------------- wireless: sender (41), receiver (40)
-- Sender: powered from any side. While powered it looks up to 16 cells ahead in its facing
-- direction, past anything in between, and lights the nearest receiver on the next tick (unless
-- that receiver is blocked). A lit receiver glows and sends into the cell in front, which lights
-- the tick after. Lit state is kept here, not in the map, so it isn't saved (same as built in).
local lit = arrows.memory("next")   -- key of receiver -> 1: lit in the next tick
local lit_get, lit_set = lit.get, lit.set

arrows.define {
  type = T.SENDER, name = "Sender", toolbar = false, replay = true,
  when = "On any incoming signal.",
  desc = "Lights the nearest receiver ahead, up to 16 cells away.",
  late = function(a)            -- after this tick's moves, like the built-in sender
    if not a.powered then return end
    for d = 1, 16 do
      local x, y = front(a.x, a.y, a.rot, d)
      if cell(x, y) == T.RECEIVER then
        if not blocked(x, y) then lit_set(key(x, y), 1) end
        return
      end
    end
  end,
}

arrows.define {
  type = T.RECEIVER, name = "Receiver", glow = false, toolbar = false, replay = true,
  when = "When an active sender points at it from 16 cells away at most, with no receiver in between.",
  desc = "Sends a signal forwards.",
  tick = function(a)
    if a.locked then
      if a.signal ~= 0 then send(a:front(1)) end
      return
    end
    local sending = lit_get(key(a.x, a.y)) ~= nil
    if sending then send(a:front(1)) end
    local want = sending and GLOW or 0
    if a.signal ~= want then signal(a.x, a.y, want) end
  end,
}

-- ---------------------------------------------------------------- toolbar rows (F8, F9)
arrows.toolbar { T.DETECTOR, T.PISTON, T.SWAP, T.ROTATOR, T.MIRROR }
arrows.toolbar { T.RECEIVER, T.SENDER }

arrows.log("greenarrows ready")
