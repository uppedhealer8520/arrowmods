-- API 2 test: move and claims. While powered, push the arrow in front one cell forward.
arrows.define { key = "pusher", name = "Pusher",
  tick = function(a)
    if not a.powered then return end
    local fx, fy = a:front(1)
    local tx, ty = a:front(2)
    local ok = arrows.move(fx, fy, tx, ty)
    arrows.log(("t%d pusher (%d,%d) move (%d,%d)->(%d,%d): %s"):format(a.tick, a.x, a.y, fx, fy, tx, ty, tostring(ok)))
  end }
