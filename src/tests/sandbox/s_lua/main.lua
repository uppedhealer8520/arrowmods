-- Sandbox test: every escape must be blocked. Each line logs "SB lua <what> <result>".
local function chk(what, v) arrows.log("SB lua " .. what .. " " .. tostring(v)) end
chk("io", io); chk("os", os); chk("package", package); chk("require", require); chk("debug", debug)
chk("dofile", dofile); chk("loadfile", loadfile); chk("string.dump", string.dump)
chk("load_binary", load("\27LuaT\0\25\147\13\10\26\10") ~= nil)
chk("load_text", load("return 1 + 1")())
local env = {}; load("x = 5", "c", "t", env)(); chk("load_env", env.x)
chk("sprite_abs", (pcall(arrows.sprite, 1, "/etc/passwd")))
chk("sprite_dotdot", (pcall(arrows.sprite, 1, "../../../../etc/passwd")))
chk("sprite_win", (pcall(arrows.sprite, 1, "C:\\Windows\\win.ini")))
