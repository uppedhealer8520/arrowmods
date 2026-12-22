# Draws the sprites for the notgates and spreader mods (256x256, transparent, pointing up).
# Usage: python3 -I tools/make_icons.py   (from the repo root)
from PIL import Image, ImageDraw
import os

YELLOW = (242, 194, 48, 255)
CYAN = (46, 196, 214, 255)
S = 4  # draw at 4x and shrink, for smooth edges

def canvas():
    im = Image.new("RGBA", (256 * S, 256 * S), (0, 0, 0, 0))
    return im, ImageDraw.Draw(im)

def finish(im, path):
    im.resize((256, 256), Image.LANCZOS).save(path)

def arrow(d, colour, tip=70):
    # head: triangle; shaft: rectangle. Coordinates in 256 space, scaled by S.
    d.polygon([(128 * S, tip * S), (36 * S, 150 * S), (220 * S, 150 * S)], fill=colour)
    d.rectangle([92 * S, 146 * S, 164 * S, 236 * S], fill=colour)

def bubble(d, colour):
    # the "not" circle at the tip, drawn as a ring so it reads against the arrow
    r = 26
    cx, cy = 128, 40
    d.ellipse([(cx - r) * S, (cy - r) * S, (cx + r) * S, (cy + r) * S], outline=colour, width=12 * S)

def bars(d, bg):
    # two cut lines across the shaft: the "exclusive" mark
    for y in (188, 212):
        d.rectangle([80 * S, y * S, 176 * S, (y + 8) * S], fill=(0, 0, 0, 0))

root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "mods")

im, d = canvas(); arrow(d, YELLOW); bubble(d, YELLOW)
finish(im, os.path.join(root, "notgates", "nand.png"))

im, d = canvas(); arrow(d, YELLOW); bubble(d, YELLOW); bars(d, None)
finish(im, os.path.join(root, "notgates", "xnor.png"))

im, d = canvas()
d.rectangle([108 * S, 24 * S, 148 * S, 232 * S], fill=CYAN)
d.rectangle([24 * S, 108 * S, 232 * S, 148 * S], fill=CYAN)
d.ellipse([84 * S, 84 * S, 172 * S, 172 * S], fill=CYAN)
d.ellipse([108 * S, 108 * S, 148 * S, 148 * S], fill=(0, 0, 0, 0))
finish(im, os.path.join(root, "spreader", "spreader.png"))
