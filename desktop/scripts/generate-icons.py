from pathlib import Path
import cairosvg
from PIL import Image
import io

root = Path(__file__).resolve().parents[1]
assets = root / "assets"
svg = assets / "smax-loop-icon.svg"
png = assets / "smax-loop-icon.png"
ico = assets / "smax-loop-icon.ico"

cairosvg.svg2png(url=str(svg), write_to=str(png), output_width=1024, output_height=1024)
image = Image.open(io.BytesIO(png.read_bytes())).convert("RGBA")
image.save(ico, format="ICO", sizes=[(16,16),(24,24),(32,32),(48,48),(64,64),(128,128),(256,256)])
print(f"Generated {png} and {ico}")
