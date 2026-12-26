"""Synthetic decoder fixtures. Requires Pillow at test time only."""
from pathlib import Path
from sys import argv
from PIL import Image, ImageCms

root = Path(argv[1])
root.mkdir(parents=True, exist_ok=True)
a = Image.new("RGB", (96, 64), "#1c68ca")
b = Image.new("RGB", a.size, "#ea4141")
a.save(root / "two.tiff", save_all=True, append_images=[b])
a.save(root / "loop.gif", save_all=True, append_images=[b], duration=[80, 150], loop=0)
a.save(root / "ordinary.bmp")
meta = Image.Exif()
meta[274] = 6
meta[271] = "Orosi Test"
profile = ImageCms.ImageCmsProfile(ImageCms.createProfile("sRGB")).tobytes()
a.save(root / "portrait.jpg", exif=meta, icc_profile=profile)
Image.new("RGBA", (80, 40), "#ff000080").save(root / "alpha.png")
(root / "broken.png").write_bytes((root / "alpha.png").read_bytes()[:29])
Image.new("RGB", (9000, 4000), "#43b793").save(root / "large.jpg")
if "WEBP" in Image.registered_extensions().values():
    a.save(root / "optional.webp")
