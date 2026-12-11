from pathlib import Path
from PIL import Image, ImageDraw

root = Path(__file__).resolve().parents[1]
assets = root / "assets"
png = assets / "smax-loop-icon.png"
ico = assets / "smax-loop-icon.ico"

scale = 2
size = 512 * scale
image = Image.new("RGBA", (size, size), (0, 0, 0, 0))
draw = ImageDraw.Draw(image)
draw.rounded_rectangle((0, 0, size - 1, size - 1), radius=112 * scale, fill="#EDE6FA")

stroke = "#65518F"
width = 18 * scale
paths = [
    [(315, 62), (226, 147), (302, 169), (260, 223)],
    [(92, 279), (164, 218), (220, 261), (256, 269), (332, 204), (410, 279)],
    [(92, 381), (204, 454), (260, 383), (326, 430), (420, 365)],
]
for points in paths:
    draw.line([(x * scale, y * scale) for x, y in points], fill=stroke, width=width, joint="curve")
    radius = width // 2
    for x, y in points:
        cx, cy = x * scale, y * scale
        draw.ellipse((cx-radius, cy-radius, cx+radius, cy+radius), fill=stroke)

eye_width = 16 * scale
draw.line((137*scale, 328*scale, 198*scale, 328*scale), fill=stroke, width=eye_width)
draw.line((314*scale, 322*scale, 375*scale, 322*scale), fill=stroke, width=eye_width)

image = image.resize((1024, 1024), Image.Resampling.LANCZOS)
image.save(png, format="PNG", optimize=True)
image.save(ico, format="ICO", sizes=[(16,16),(24,24),(32,32),(48,48),(64,64),(128,128),(256,256)])
print(f"Generated {png} and {ico}")
