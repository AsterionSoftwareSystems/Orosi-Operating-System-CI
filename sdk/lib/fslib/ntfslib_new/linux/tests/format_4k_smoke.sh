#!/bin/sh
#
# PROJECT:     LiberNT NTFS library tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Format a 4096-byte sector volume and round-trip files through it
# COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
#
set -eu

driver=$1
ntfsfix=${2:-}

workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-4k.XXXXXX")
trap 'rm -rf "$workdir"' EXIT HUP INT TERM
image="$workdir/4k.ntfs"

head -c 300000 /dev/urandom >"$workdir/big.bin"
printf 'small\n' >"$workdir/small.txt"
printf 'Windows/small.txt=%s\nWindows/sub/big.bin=%s\n' \
    "$workdir/small.txt" "$workdir/big.bin" >"$workdir/files.lst"

"$driver" --format "$image" 16384 2048 1 FOURK 4096
test "$(wc -c <"$image" | tr -d ' ')" -eq $((16384 * 4096))
test "$(od -An -tu2 -j11 -N2 "$image" | tr -d ' ')" -eq 4096
test "$(od -An -tu4 -j28 -N4 "$image" | tr -d ' ')" -eq 2048

probe=$("$driver" --probe "$image")
printf '%s\n' "$probe" | grep -qx 'sector size: 4096'
printf '%s\n' "$probe" | grep -qx 'cluster size: 4096'
printf '%s\n' "$probe" | grep -qx 'label: FOURK'

"$driver" --addfiles "$image" "$workdir/files.lst"
"$driver" --cat "$image" Windows/small.txt | cmp - "$workdir/small.txt"
"$driver" --cat "$image" Windows/sub/big.bin | cmp - "$workdir/big.bin"
"$driver" --check "$image" | grep -q ' errors=0$'

# A4 shapes (A4-SERVER2025-ONDISK-REFERENCE.md section 1 [STABLE]): on a 4Kn
# volume Windows strides fixups by 512, so a 1024-byte record carries USA
# count 3 and a 4096-byte INDX block count 9, whatever the sector size.
bps=$(od -An -tu2 -j11 -N2 "$image" | tr -d ' ')
spc=$(od -An -tu1 -j13 -N1 "$image" | tr -d ' ')
mft_lcn=$(od -An -tu8 -j48 -N8 "$image" | tr -d ' ')
rec=$((mft_lcn * bps * spc))
test "$(od -An -tu2 -j$((rec + 6)) -N2 "$image" | tr -d ' ')" -eq 3
usn=$(od -An -tu2 -j$((rec + 48)) -N2 "$image" | tr -d ' ')
test "$(od -An -tu2 -j$((rec + 510)) -N2 "$image" | tr -d ' ')" -eq "$usn"
test "$(od -An -tu2 -j$((rec + 1022)) -N2 "$image" | tr -d ' ')" -eq "$usn"

indx_off=$(grep -abo INDX "$image" | head -1 | cut -d: -f1)
test -n "$indx_off"
test "$(od -An -tu2 -j$((indx_off + 6)) -N2 "$image" | tr -d ' ')" -eq 9

cp "$image" "$workdir/torn.ntfs"
printf '\377' | dd of="$workdir/torn.ntfs" bs=1 seek=$((rec + 510)) conv=notrunc 2>/dev/null
if "$driver" --check "$workdir/torn.ntfs" 2>/dev/null | grep -q ' errors=0$'; then
    exit 1
fi

if "$driver" --format "$workdir/bad.ntfs" 16384 0 1 BAD 8192 2>/dev/null; then
    exit 1
fi
if "$driver" --format "$workdir/bad.ntfs" 16384 0 1 BAD 1536 2>/dev/null; then
    exit 1
fi
if "$driver" --format "$workdir/bad.ntfs" 16384 0 1 BAD 4096 256 2>/dev/null; then
    exit 1
fi

"$driver" --format "$workdir/512.ntfs" 131072 0 8 DEFAULT
test "$(od -An -tu2 -j11 -N2 "$workdir/512.ntfs" | tr -d ' ')" -eq 512

# A quick format over a used volume must still clear records 16-23: fill them with in-use FILE records first
python3 -I - "$workdir/512.ntfs" <<'EOF'
import struct, sys
f = open(sys.argv[1], 'r+b')
boot = f.read(512)
bps, spc = struct.unpack_from('<HB', boot, 11)
mft = struct.unpack_from('<Q', boot, 0x30)[0] * bps * spc
for n in range(16, 24):
    record = bytearray(b'FILE' + bytes(1020))
    struct.pack_into('<H', record, 0x16, 1)
    f.seek(mft + n * 1024)
    f.write(record)
EOF
"$driver" --reformat "$workdir/512.ntfs" 131072 0 8 DEFAULT

# As Windows formats: records 12-15 are in use and set in the $MFT bitmap; 16-23 are all zero and clear
for volume in "$image" "$workdir/512.ntfs"; do
python3 -I - "$volume" <<'EOF'
import mmap, struct, sys
f = open(sys.argv[1], 'rb')
d = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
bps, spc = struct.unpack_from('<HB', d, 11)
cs = bps * spc
mft = struct.unpack_from('<Q', d, 0x30)[0] * cs
cpr = struct.unpack_from('<b', d, 0x40)[0]
rs = cpr * cs if cpr > 0 else 1 << -cpr
def record(n):
    r = bytearray(d[mft + n * rs:mft + (n + 1) * rs])
    uo, uc = struct.unpack_from('<HH', r, 4)
    for i in range(1, uc):
        r[i * 512 - 2:i * 512] = r[uo + 2 * i:uo + 2 * i + 2]
    return r
r0 = record(0)
off = struct.unpack_from('<H', r0, 0x14)[0]
bitmap = None
while struct.unpack_from('<I', r0, off)[0] != 0xFFFFFFFF:
    kind, length = struct.unpack_from('<II', r0, off)
    if kind == 0xB0:
        a = r0[off:off + length]
        if a[8]:
            run = a[struct.unpack_from('<H', a, 0x20)[0]:]
            ls, os_ = run[0] & 15, run[0] >> 4
            lcn = int.from_bytes(run[1 + ls:1 + ls + os_], 'little', signed=True)
            bitmap = d[lcn * cs:lcn * cs + 8]
        else:
            vo = struct.unpack_from('<H', a, 0x14)[0]
            bitmap = bytes(a[vo:vo + 8])
    off += length
assert bitmap is not None
for n in range(12, 24):
    if n >= 16:
        assert not any(d[mft + n * rs:mft + (n + 1) * rs]), n
        assert not bitmap[n // 8] >> (n % 8) & 1, n
        continue
    r = record(n)
    assert r[:4] == b'FILE' and struct.unpack_from('<H', r, 0x16)[0] & 1, n
    assert bitmap[n // 8] >> (n % 8) & 1, n
EOF
done

# 512n/512e non-regression: the 512-sector shape is unchanged (USA count 3,
# trailers stamped with the update sequence number).
mft_lcn512=$(od -An -tu8 -j48 -N8 "$workdir/512.ntfs" | tr -d ' ')
rec512=$((mft_lcn512 * 512 * 8))
test "$(od -An -tu2 -j$((rec512 + 6)) -N2 "$workdir/512.ntfs" | tr -d ' ')" -eq 3
usn512=$(od -An -tu2 -j$((rec512 + 48)) -N2 "$workdir/512.ntfs" | tr -d ' ')
test "$(od -An -tu2 -j$((rec512 + 510)) -N2 "$workdir/512.ntfs" | tr -d ' ')" -eq "$usn512"
test "$(od -An -tu2 -j$((rec512 + 1022)) -N2 "$workdir/512.ntfs" | tr -d ' ')" -eq "$usn512"

if [ -n "$ntfsfix" ]; then
    "$ntfsfix" -n "$image" >/dev/null
    "$ntfsfix" -n "$workdir/512.ntfs" >/dev/null
fi
