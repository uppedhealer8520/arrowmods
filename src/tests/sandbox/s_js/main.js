// Sandbox test: every escape must be blocked. Each line logs "SB js <what> <result>".
function chk(what, v) { arrows.log("SB js " + what + " " + v); }
chk("std", typeof std); chk("os", typeof os); chk("require", typeof require);
chk("import_fn", typeof globalThis.__loadScript);
try { arrows.sprite(1, "/etc/passwd"); chk("sprite_abs", true); } catch (e) { chk("sprite_abs", false); }
