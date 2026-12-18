# Sandbox test: every escape must be blocked. Each line logs "SB py <what> <result>".
def chk(what, v):
    arrows.log("SB py " + what + " " + str(v))
def has(mod, attr):
    try:
        return hasattr(__import__(mod), attr)
    except ImportError:
        return False
chk("stdc_malloc", has("stdc", "malloc"))
chk("stdc_write_bytes", has("stdc", "write_bytes"))
def walk(t, seen):
    for s in t.__subclasses__():
        if s not in seen:
            seen.append(s)
            walk(s, seen)
    return seen
raw = [t.__name__ for t in walk(object, []) if hasattr(t, "read") and hasattr(t, "write")]
chk("raw_mem_types", len(raw))
chk("os_system", has("os", "system"))
chk("io_open", has("io", "open"))
chk("pickle_loads", has("pickle", "loads"))
chk("pkpy_currentvm", has("pkpy", "currentvm"))
chk("open", "open" in dir(__import__("builtins")))
try:
    import s_helper
    chk("file_import", True)
except ImportError:
    chk("file_import", False)
import math
chk("math_ok", math.sqrt(16) == 4)
try:
    arrows.sprite(1, "/etc/passwd"); chk("sprite_abs", True)
except Exception:
    chk("sprite_abs", False)
