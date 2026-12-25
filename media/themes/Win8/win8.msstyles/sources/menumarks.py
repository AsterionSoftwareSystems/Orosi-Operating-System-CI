"""Draws the check and radio marks of popup menus: normal, disabled, bullet, bullet disabled, 16x16 each."""
import os
import struct

SIZE = 16
KEY = (255, 0, 255)
CHECK = ((3.5, 8.5), (6.5, 11.5), (12.5, 5.0))
MARKS = {"NORMAL": (44, 255, 120), "LIGHT": (249, 0, 159)}


def distance(px, py, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    t = max(0.0, min(1.0, ((px - a[0]) * dx + (py - a[1]) * dy) / (dx * dx + dy * dy)))
    return ((px - a[0] - t * dx) ** 2 + (py - a[1] - t * dy) ** 2) ** 0.5


def coverage(x, y, bullet):
    px, py = x + 0.5, y + 0.5
    if bullet:
        inside = 2.9 - ((px - 8) ** 2 + (py - 8) ** 2) ** 0.5
    else:
        inside = 0.75 - min(distance(px, py, CHECK[0], CHECK[1]), distance(px, py, CHECK[1], CHECK[2]))
    return max(0.0, min(1.0, inside + 0.5))


def draw(path, back, normal, disabled):
    rows = []
    for color, bullet in ((normal, False), (disabled, False), (normal, True), (disabled, True)):
        for y in range(SIZE):
            row = b""
            for x in range(SIZE):
                part = coverage(x, y, bullet)
                gray = round(back + (color - back) * part)
                row += bytes(KEY[::-1] if part == 0 else (gray, gray, gray))
            rows.append(row)
    data = b"".join(reversed(rows))
    header = struct.pack("<IiiHHIIiiII", 40, SIZE, len(rows), 1, 24, 0, len(data), 0, 0, 0, 0)
    with open(path, "wb") as out:
        out.write(b"BM" + struct.pack("<IHHI", 54 + len(data), 0, 0, 54) + header + data)


if __name__ == "__main__":
    folder = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "bitmaps")
    for name, colors in MARKS.items():
        draw(os.path.join(folder, name + "_MENUMARKS.bmp"), *colors)
