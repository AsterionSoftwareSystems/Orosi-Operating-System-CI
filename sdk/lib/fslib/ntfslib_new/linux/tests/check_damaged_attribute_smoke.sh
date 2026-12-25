#!/bin/sh
#
# PROJECT:     Orosi NTFS library tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Delete damaged data attributes, keep the files and everything intact
# COPYRIGHT:   Copyright 2026 Leeway Open Software
#
set -eu

driver=$1
mkntfs=$2
ntfscp=$3
ntfscat=$4

workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-damaged.XXXXXX")
trap 'rm -rf "$workdir"' EXIT HUP INT TERM
image="$workdir/damaged.ntfs"
damaged="badrun length range range0 resident short shorter sizes unmapped"
corrected="allocbig allocodd allocsmall nameoffset textoffset valid"

truncate -s 32M "$image"
"$mkntfs" -F -Q -q -c 4096 -L DAMAGED "$image"
python3 -I -c 'import sys; sys.stdout.buffer.write(bytes((i * 7 + i // 4096) & 0xff for i in range(65536)))' >"$workdir/data"
printf 'small text' >"$workdir/small"
head -c 300 "$workdir/data" >"$workdir/text"
for name in good $damaged $corrected stream name system; do
    source=data
    test "$name" = resident && source=small
    case "$name" in shorter|textoffset) source=text ;; esac
    "$ntfscp" -f -q "$image" "$workdir/$source" "/$name"
done
"$ntfscp" -f -q -N s "$image" "$workdir/data" /stream
for folder in folder hidden; do
    "$driver" --create-dir "$image" "/$folder" >/dev/null
    "$ntfscp" -f -q "$image" "$workdir/data" "/$folder/in-$folder"
done
"$ntfscp" -f -q -N s "$image" "$workdir/data" /name
"$ntfscp" -f -q -N tt "$image" "$workdir/data" /name

cat >"$workdir/damage.py" <<'PY'
import struct
import sys

def pairs(runs):
    out = b''
    for delta, length in runs:
        width = 1
        while not -(1 << (8 * width - 1)) <= delta < (1 << (8 * width - 1)):
            width += 1
        out += bytes([(width << 4) | 1, length]) + delta.to_bytes(width, 'little', signed=True)
    return out

def damage(name, r, pos, used):
    alen = struct.unpack_from('<I', r, pos + 4)[0]
    new = None
    if name == 'name':
        struct.pack_into('<H', r, pos + 10, 0x7F0)
        return
    if name in ('nameoffset', 'textoffset'):
        struct.pack_into('<H', r, pos + 10, 0x7F00)
        return
    if name == 'shorter':
        struct.pack_into('<I', r, pos + 4, 0x20)
        return
    if name in ('allocbig', 'unmapped'):
        struct.pack_into('<Q', r, pos + 0x28, 0x18000)
    if name == 'unmapped':
        struct.pack_into('<Q', r, pos + 0x30, 0x17000)
    if name == 'allocodd':
        struct.pack_into('<Q', r, pos + 0x28, 0x10200)
    if name == 'allocsmall':
        struct.pack_into('<Q', r, pos + 0x28, 0xC000)
    if name == 'valid':
        struct.pack_into('<Q', r, pos + 0x38, 0x18000)
    if name == 'resident':
        struct.pack_into('<I', r, pos + 16, 0x400)
        return
    first = pos + struct.unpack_from('<H', r, pos + 0x20)[0]
    lb, ob = r[first] & 15, r[first] >> 4
    lcn = int.from_bytes(r[first + 1 + lb:first + 1 + lb + ob], 'little', signed=True)
    if name in ('range', 'stream', 'system', 'in-folder', 'in-hidden'):
        new = pairs([(lcn, 8), (0x500000, 4), (-0x500000 + 12, 4)]) + b'\0'
    elif name == 'range0':
        new = pairs([(0x500000, 16)]) + b'\0'
    elif name == 'badrun':
        new = pairs([(lcn, 8)]) + bytes([0x19, 1, 2, 3, 4, 5, 6, 7])
    elif name == 'short':
        new = pairs([(lcn, 8)]) + b'\0'
    elif name == 'length':
        struct.pack_into('<I', r, pos + 4, 0x7F1)
    elif name == 'sizes':
        struct.pack_into('<Q', r, pos + 0x30, 0x7FFFFFFF)
    if new is None:
        return
    attr = bytes(r[pos:first]) + new
    attr += bytes(-len(attr) % 8)
    tail = bytes(r[pos + alen:used])
    if pos + len(attr) + len(tail) > len(r) - 2:
        sys.exit('no room in the record of ' + name)
    r[pos:pos + len(attr) + len(tail)] = attr + tail
    struct.pack_into('<I', r, pos + 4, len(attr))
    struct.pack_into('<I', r, 0x18, used + len(attr) - alen)

image, wanted = sys.argv[1], sys.argv[2:]
with open(image, 'r+b') as f:
    data = bytearray(f.read())
    raw = struct.unpack_from('<b', data, 0x40)[0]
    cluster = struct.unpack_from('<H', data, 0x0B)[0] * data[0x0D]
    size = 1 << -raw if raw < 0 else raw * cluster
    done = set()
    for off in range(0, len(data) - size, size):
        if data[off:off + 4] != b'FILE':
            continue
        r = bytearray(data[off:off + size])
        usa, count = struct.unpack_from('<HH', r, 4)
        for i in range(1, count):
            r[i * 512 - 2:i * 512] = r[usa + 2 * i:usa + 2 * i + 2]
        pos = struct.unpack_from('<H', r, 0x14)[0]
        used = struct.unpack_from('<I', r, 0x18)[0]
        name, parent, streams = None, 0, {}
        while pos + 8 <= used:
            atype, alen = struct.unpack_from('<II', r, pos)
            if atype == 0xFFFFFFFF or alen == 0:
                break
            if atype == 0x30:
                parent = pos + struct.unpack_from('<H', r, pos + 20)[0]
                name = r[parent + 66:parent + 66 + 2 * r[parent + 64]].decode('utf-16le')
            if atype == 0x80:
                streams[r[pos + 9]] = pos
            pos += alen
        if name not in wanted:
            continue
        if name != 'hidden':
            damage(name, r, streams[1 if name in ('stream', 'name') else 0], used)
        if name in ('system', 'hidden'):
            # $Extend and all below it is metadata, which the repair leaves alone.
            struct.pack_into('<Q', r, parent, 11 | 11 << 48)
        for i in range(1, count):
            r[usa + 2 * i:usa + 2 * i + 2] = r[i * 512 - 2:i * 512]
            r[i * 512 - 2:i * 512] = r[usa:usa + 2]
        data[off:off + size] = r
        done.add(name)
    if done != set(wanted):
        sys.exit('not damaged: %s' % (set(wanted) - done))
    f.seek(0)
    f.write(data)
PY

cp "$image" "$workdir/system.ntfs"
cp "$image" "$workdir/hidden.ntfs"
cp "$image" "$workdir/small.ntfs"
python3 -I "$workdir/damage.py" "$image" $damaged $corrected stream name in-folder

# Without --fix the damage is reported and not one byte changes.
cp "$image" "$workdir/before.ntfs"
if "$driver" --check "$image" >"$workdir/before.txt"; then
    exit 1
fi
cmp "$image" "$workdir/before.ntfs"

# One repair deletes 11 attributes, cuts 2 records, inserts 10 empty attributes, corrects 6 and leaves nothing to report.
"$driver" --check "$image" --fix >"$workdir/fix.txt"
test "$(grep -c '^event 52 ' "$workdir/fix.txt")" -eq 11
test "$(grep -c '^event 53 ' "$workdir/fix.txt")" -eq 2
test "$(grep -c '^event 67 ' "$workdir/fix.txt")" -eq 6
test "$(grep -c '^event 23 ' "$workdir/fix.txt")" -eq 10
test "$(grep -c '^event 69 ' "$workdir/fix.txt")" -eq 1
for name in $damaged $corrected stream name in-folder; do
    grep -Eq "^event 54 [0-9a-f]+ $name\$" "$workdir/fix.txt"
done
"$driver" --check "$image" >"$workdir/after.txt"
grep -q 'lost=0 .*errors=0$' "$workdir/after.txt"

# The files are still there and empty, in the listing too; the others keep their data.
"$driver" --list-info "$image" / >"$workdir/list.txt"
for name in $damaged; do
    grep -Eq "^- +0 +0 $name " "$workdir/list.txt"
    test "$("$ntfscat" "$image" "/$name" | wc -c)" -eq 0
done
for name in $corrected; do
    test "$name" = textoffset || grep -Eq "^- +65536 +65536 $name " "$workdir/list.txt"
done
"$ntfscat" "$image" /textoffset | cmp - "$workdir/text"
for name in good allocbig allocodd allocsmall nameoffset valid stream name system; do
    "$ntfscat" "$image" "/$name" | cmp - "$workdir/data"
done
for name in stream name; do
    if "$ntfscat" -n s "$image" "/$name" >/dev/null 2>&1; then
        exit 1
    fi
done
# Only the length of an attribute decides whether what follows can be kept.
"$ntfscat" -n tt "$image" /name | cmp - "$workdir/data"

# A second repair has nothing to write.
cp "$image" "$workdir/repaired.ntfs"
"$driver" --check "$image" --fix >/dev/null
cmp "$image" "$workdir/repaired.ntfs"

# Damaged metadata is reported and stays as it is.
python3 -I "$workdir/damage.py" "$workdir/system.ntfs" system
python3 -I "$workdir/damage.py" "$workdir/hidden.ntfs" hidden in-hidden

# So is an intact volume whose boot sector gives a size that ends at the first file.
first=$("$driver" --retrieval-pointers "$workdir/small.ntfs" /good 0 | awk 'NR == 2 { print $2 }')
cat >"$workdir/size.py" <<'PY'
import struct
import sys

with open(sys.argv[1], 'r+b') as f:
    boot = bytearray(f.read(512))
    struct.pack_into('<Q', boot, 0x28, int(sys.argv[2]) * boot[0x0D])
    f.seek(0)
    f.write(boot)
PY
python3 -I "$workdir/size.py" "$workdir/small.ntfs" "$first"
for kind in system hidden small; do
    if "$driver" --check "$workdir/$kind.ntfs" --fix >"$workdir/$kind.txt"; then
        exit 1
    fi
    grep -q '^event 3 ' "$workdir/$kind.txt"
    if grep -Eq '^event (23|52|53|54) ' "$workdir/$kind.txt"; then
        exit 1
    fi
done
dd if="$image" of="$workdir/small.ntfs" bs=512 count=1 conv=notrunc 2>/dev/null
for name in good $damaged; do
    source=data
    test "$name" = resident && source=small
    test "$name" = shorter && source=text
    "$ntfscat" "$workdir/small.ntfs" "/$name" | cmp - "$workdir/$source"
done

: >"$workdir/empty"
# With real damage on such a volume, that file is repaired and the intact ones still keep their data.
python3 -I "$workdir/damage.py" "$workdir/small.ntfs" badrun
python3 -I "$workdir/size.py" "$workdir/small.ntfs" "$first"
if "$driver" --check "$workdir/small.ntfs" --fix >"$workdir/small.txt"; then
    exit 1
fi
test "$(grep -c '^event 52 ' "$workdir/small.txt")" -eq 1
grep -Eq '^event 54 [0-9a-f]+ badrun$' "$workdir/small.txt"
dd if="$image" of="$workdir/small.ntfs" bs=512 count=1 conv=notrunc 2>/dev/null
for name in good $damaged; do
    source=data
    test "$name" = resident && source=small
    test "$name" = shorter && source=text
    test "$name" = badrun && source=empty
    "$ntfscat" "$workdir/small.ntfs" "/$name" | cmp - "$workdir/$source"
done
