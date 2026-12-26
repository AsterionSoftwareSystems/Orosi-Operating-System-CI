"""Generate independent WIC probes. Test-only Pillow, pillow-heif, numpy, tifffile and rawpy."""
from pathlib import Path
import sys

import numpy as np
from PIL import Image
import pillow_heif
import rawpy
import tifffile

root = Path(sys.argv[1])
root.mkdir(parents=True, exist_ok=True)
pillow_heif.register_heif_opener()
image = Image.new("RGB", (128, 96), (32, 112, 204))
image.save(root / "control.png")
image.save(root / "control.jpg", quality=95)
for ext in ("webp", "avif", "heic"):
    path = root / f"color.{ext}"
    image.save(path, quality=95)
    with Image.open(path) as check:
        check.load()
        assert check.size == image.size
        assert max(abs(x-y) for x, y in zip(check.convert("RGB").getpixel((32, 32)), (32, 112, 204))) < 8
    print(ext, check.size)

# Uncompressed RGGB sensor, DNG 1.1 with one D65 matrix.
raw = np.tile(np.array([[800, 1800], [1800, 2600]], dtype=np.uint16), (48, 64))
if "--gradient" in sys.argv[2:]:
    # Avoid a uniform field that auto-exposure can render entirely white.
    raw = np.tile(np.repeat(np.arange(64, dtype=np.uint16) ** 2, 2), (96, 1))
tags = [
    (50706, "B", 4, (1, 1, 0, 0), False),
    (50707, "B", 4, (1, 1, 0, 0), False),
    (50708, "s", 0, "Orosi Validation", False),
    (33421, "H", 2, (2, 2), False),
    (33422, "B", 4, (0, 1, 1, 2), False),
    (50717, "I", 1, 4095, False),
    (50721, "2i", 9, (1, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 1, 1), False),
    (50778, "H", 1, 21, False),
]
path = root / "sensor.dng"
tifffile.imwrite(path, raw, photometric=32803, metadata=None, extratags=tags)
with rawpy.imread(str(path)) as check:
    assert np.array_equal(check.raw_image_visible, raw)
    print("DNG", check.postprocess().shape)

# Same sensor, with a distinct rendered image in the reduced-resolution IFD.
path = root / "preview.dng"
rgb = np.full((72, 96, 3), (32, 112, 204), dtype=np.uint8)
with tifffile.TiffWriter(path) as writer:
    writer.write(rgb, photometric="rgb", subfiletype=1, subifds=1, metadata=None,
                 extratags=[t for t in tags if t[0] not in (33421, 33422, 50717)])
    writer.write(raw, photometric=32803, subfiletype=0, metadata=None,
                 extratags=[t for t in tags if t[0] in (33421, 33422, 50717)])
with tifffile.TiffFile(path) as tif:
    assert tif.pages[0].subfiletype == 1
    assert np.array_equal(tif.pages[0].asarray(), rgb)
with rawpy.imread(str(path)) as check:
    assert np.array_equal(check.raw_image_visible, raw)
    print("DNG with preview", check.postprocess().shape)
