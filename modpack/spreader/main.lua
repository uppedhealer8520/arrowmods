-- spreader: a conductor. Spreaders that touch (up, down, left, right) form one net. When anything
-- powers a spreader, every spreader of its net up to 16 steps away lights on the SAME tick, and
-- each lit spreader sends a signal into the arrows around it (arriving next tick, like any arrow).
--
-- Distance is counted in steps along connected spreaders, from the spreader that was powered. With
-- several powered spreaders a cell uses the nearest one. A cell more than 16 steps from every
-- powered spreader stays off.
--
-- A spreader has no direction. It does not send into an arrow that points into a spreader: that is
-- an input, and sending back would keep it lit forever.
--
-- Spreaders glow cyan while lit.

local MAX = 16
local CYAN = arrows.colour("cyan")

local SPREADER                      -- the type ID, set by define below
local sources, sources_tick = {}, -1   -- powered spreaders of this tick
local lit, lit_tick = {}, -1        -- key -> true: lit this tick

local DIRS = { { 0, -1 }, { 1, 0 }, { 0, 1 }, { -1, 0 } }

local function key(x, y) return x .. "," .. y end

local function is_spreader(x, y)
  local c = arrows.get(x, y)
  return c ~= nil and c.type == SPREADER
end

-- Phase 1, in each spreader's own tick: note the ones that are powered.
local function note_source(a)
  if a.tick ~= sources_tick then sources, sources_tick = {}, a.tick end
  -- a locked spreader (lock mod) stays as it is: lit ones keep feeding the net, unlit ones do not conduct
  local on = a.powered
  if a.locked then on = a.signal ~= 0 end
  if on then sources[#sources + 1] = { a.x, a.y } end
end

-- Phase 2, once every spreader has had its tick: light the nets and send out.
local function spread(tick)
  if sources_tick ~= tick then sources, sources_tick = {}, tick end   -- no spreader ticked
  lit, lit_tick = {}, tick
  local dist, queue, head = {}, {}, 1
  for _, s in ipairs(sources) do
    local k = key(s[1], s[2])
    if not dist[k] then dist[k] = 0; queue[#queue + 1] = { s[1], s[2] } end
  end
  while head <= #queue do          -- breadth first from every source at once: nearest wins
    local cur = queue[head]; head = head + 1
    local cx, cy = cur[1], cur[2]
    lit[key(cx, cy)] = true
    local d = dist[key(cx, cy)]
    if d < MAX then
      for _, v in ipairs(DIRS) do
        local nx, ny = cx + v[1], cy + v[2]
        local nk = key(nx, ny)
        if not dist[nk] and is_spreader(nx, ny) and not arrows.locked(nx, ny) then
          dist[nk] = d + 1
          queue[#queue + 1] = { nx, ny }
        end
      end
    end
  end
  -- every lit spreader sends into the arrows around it, except those that feed a spreader
  for k in pairs(lit) do
    local cx, cy = k:match("^(-?%d+),(-?%d+)$")
    cx, cy = tonumber(cx), tonumber(cy)
    for _, v in ipairs(DIRS) do
      local nx, ny = cx + v[1], cy + v[2]
      local c = arrows.get(nx, ny)
      if c and c.type ~= SPREADER then
        local fx, fy = arrows.front(nx, ny, c.rot, 1)
        if not is_spreader(fx, fy) then arrows.send(nx, ny) end
      end
    end
  end
end

-- Phase 3, in each spreader's late: show the result (after the tick's edits, so this tick's glow).
local function show(a)
  local want = (lit_tick == a.tick and lit[key(a.x, a.y)]) and CYAN or 0
  if a.signal ~= want then arrows.signal(a.x, a.y, want) end
end

SPREADER = arrows.define {
  key = "spreader",
  name = "Spreader",
  when = "On any incoming signal.",
  desc = "Lights every connected spreader within 16 steps on the same tick, and signals the arrows around them.",
  sprite = "spreader.png",
  glow = false,
  tick = note_source,
  late = show,
}

arrows.on_tick(spread, SPREADER)   -- nothing to do on a map without spreaders

arrows.log("spreader ready")
