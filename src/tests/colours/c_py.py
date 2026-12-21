print("py", arrows.colour("navy"))
try:
    arrows.colour("mauve")
except Exception as e:
    print("unknown refused:", str(e))
