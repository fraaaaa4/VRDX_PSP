# The overlay's letters: ASCII 32-126 and the PSP's four buttons, 8-bit coverage in a 256x128 sheet, with their widths.
import sys
from PIL import Image, ImageDraw, ImageFont

f = ImageFont.truetype(sys.argv[1], 13)
S = 8
H = 17
im = Image.new("L", (256, 128), 0)
d = ImageDraw.Draw(im)
pos = []
x = y = 0


def place(w):
    global x, y
    if x + w + 1 > 256:
        x = 0
        y += H + 1
    p = (x, y)
    x += w + 1
    return p


for c in range(32, 127):
    w = int(round(f.getlength(chr(c))))
    p = place(w)
    g = Image.new("L", (w, H), 0)
    ImageDraw.Draw(g).text((0, 1), chr(c), 255, font=f)
    im.paste(g, p)
    pos.append((*p, w))


def button(draw):
    p = place(15)
    g = Image.new("L", (15 * S, H * S), 0)
    q = ImageDraw.Draw(g)
    q.ellipse((0, S, 15 * S - 1, 16 * S - 1), outline=255, width=10)
    draw(q)
    im.paste(g.resize((15, H), Image.LANCZOS), p)
    pos.append((*p, 15))


c = lambda *v: [(int(a * S), int((b + 1) * S)) for a, b in v]
button(
    lambda q: (q.line(c((4.4, 4.4), (10.6, 10.6)), 255, 13), q.line(c((10.6, 4.4), (4.4, 10.6)), 255, 13))
)  # 127 cross
button(lambda q: q.line(c((4.3, 4.3), (10.7, 4.3), (10.7, 10.7), (4.3, 10.7), (4.3, 3.6)), 255, 12))  # 128 square
button(
    lambda q: q.line(c((7.5, 3.2), (11.4, 10), (3.6, 10), (7.5, 3.2), (8, 4)), 255, 12, joint="curve")
)  # 129 triangle
button(lambda q: q.ellipse([4.1 * S, 5.1 * S, 10.9 * S, 11.9 * S], outline=255, width=12))  # 130 circle
assert y + H <= 128
out = open(sys.argv[2], "w")
out.write(
    "// made by tools/font.py (DejaVu Sans Bold)\n#define FONT_H %d\nstatic const struct { unsigned char x, y, w; } font_at[%d] = {%s};\n"
    % (H, len(pos), ",".join("{%d,%d,%d}" % p for p in pos))
)
b = im.tobytes()
out.write(
    "static const unsigned char font_px[256 * 128] __attribute__((aligned(64))) = {%s};\n"
    % ",".join(str((v + 8) // 17) for v in b)
)
im.save(sys.argv[3])
