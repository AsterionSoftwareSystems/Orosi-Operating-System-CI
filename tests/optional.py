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
