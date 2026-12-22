#!/bin/sh
# Every index entry the formatter writes into an index root has a fully
# defined header: bytes 0x0D to 0x0F are zero. The entries of $Extend are built
# in a stack buffer and used to carry whatever was there.
set -eu

driver=$1

command -v python3 >/dev/null 2>&1 || exit 77

workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-entryhdr.XXXXXX")
trap 'rm -rf "$workdir"' EXIT HUP INT TERM

check()
{
    python3 - "$1" <<'PYEOF'
import struct
import sys

image = open(sys.argv[1], "rb")
boot = image.read(512)
bytes_per_sector, sectors_per_cluster = struct.unpack_from("<HB", boot, 11)
cluster = bytes_per_sector * sectors_per_cluster
mft = struct.unpack_from("<Q", boot, 48)[0] * cluster
size_code = struct.unpack_from("<b", boot, 64)[0]
record_size = 1 << -size_code if size_code < 0 else size_code * cluster

roots = 0
for number in range(16, -1, -1):
    image.seek(mft + number * record_size)
    record = bytearray(image.read(record_size))
    if record[:4] != b"FILE":
        continue
    usa_offset, usa_count = struct.unpack_from("<HH", record, 4)
    for sector in range(1, usa_count):
        end = sector * 512
        record[end - 2:end] = record[usa_offset + 2 * sector:usa_offset + 2 * sector + 2]
    offset = struct.unpack_from("<H", record, 20)[0]
    while True:
        kind, length = struct.unpack_from("<II", record, offset)
        if kind == 0xFFFFFFFF:
            break
        if kind == 0x90:
            value_length, value_offset = struct.unpack_from("<IH", record, offset + 16)
            value = record[offset + value_offset:offset + value_offset + value_length]
            first, total = struct.unpack_from("<II", value, 16)
            position = 16 + first
            roots += 1
            while position < 16 + total:
                entry_length = struct.unpack_from("<H", value, position + 8)[0]
                flags = value[position + 12]
                rest = bytes(value[position + 13:position + 16])
                if flags & ~3 or rest != b"\0\0\0":
                    raise SystemExit("record %d: index entry at 0x%x has header bytes %s" %
                                     (number, position, bytes(value[position + 12:position + 16]).hex()))
                if flags & 2 or entry_length == 0:
                    break
                position += entry_length
        offset += length
if roots < 4:
    raise SystemExit("only %d index roots found in the system files" % roots)
PYEOF
}

image="$workdir/s512.ntfs"
truncate -s 64M "$image"
"$driver" --format "$image" 131072 0 8 HDR >/dev/null
check "$image"

image="$workdir/s4096.ntfs"
truncate -s 64M "$image"
"$driver" --format "$image" 16384 2048 1 HDR4K 4096 >/dev/null
check "$image"

echo "format entry header smoke passed"
