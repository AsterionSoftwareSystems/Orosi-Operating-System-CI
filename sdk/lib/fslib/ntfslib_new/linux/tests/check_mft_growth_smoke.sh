#!/bin/sh
#
# PROJECT:     Orosi NTFS library tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     A repair that has to grow the MFT does not free the new MFT clusters in the same pass
# COPYRIGHT:   Copyright 2026 Leeway Open Software
#
set -eu

driver=$1
mkntfs=$2

workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-mftgrowth.XXXXXX")
trap 'rm -rf "$workdir"' EXIT HUP INT TERM
image="$workdir/growth.ntfs"
tool="$workdir/mft.py"

truncate -s 32M "$image"
"$mkntfs" -F -Q -q -c 4096 -L GROWTH "$image"
python3 -I -c 'import sys; sys.stdout.buffer.write(b"a" * 12288)' >"$workdir/a.bin"
"$driver" --create-file "$image" /a.bin >/dev/null
"$driver" --write "$image" /a.bin 0 "$workdir/a.bin" >/dev/null

cat >"$tool" <<'EOF'
import struct
import sys

image, action = sys.argv[1], sys.argv[2]
f = open(image, 'r+b')
data = bytearray(f.read())
sector = struct.unpack_from('<H', data, 0x0B)[0]
cluster = sector * data[0x0D]
mft_lcn = struct.unpack_from('<Q', data, 0x30)[0]
raw = struct.unpack_from('<b', data, 0x40)[0]
size = 1 << -raw if raw < 0 else raw * cluster


def unfix(r):
    usa, count = struct.unpack_from('<HH', r, 4)
    for i in range(1, count):
        r[i * sector - 2:i * sector] = r[usa + 2 * i:usa + 2 * i + 2]
    return r


def refix(r):
    usa, count = struct.unpack_from('<HH', r, 4)
    for i in range(1, count):
        r[usa + 2 * i:usa + 2 * i + 2] = r[i * sector - 2:i * sector]
        r[i * sector - 2:i * sector] = r[usa:usa + 2]
    return r


def attrs(r):
    pos = struct.unpack_from('<H', r, 0x14)[0]
    while pos + 8 <= len(r):
        kind, length = struct.unpack_from('<II', r, pos)
        if kind == 0xFFFFFFFF or length == 0:
            return
        yield kind, pos, length
        pos += length


def runs(r, pos):
    at = pos + struct.unpack_from('<H', r, pos + 0x20)[0]
    lcn, out = 0, []
    while r[at]:
        ls, os_ = r[at] & 15, r[at] >> 4
        length = int.from_bytes(r[at + 1:at + 1 + ls], 'little')
        lcn += int.from_bytes(r[at + 1 + ls:at + 1 + ls + os_], 'little', signed=True)
        out.append((lcn, length))
        at += 1 + ls + os_
    return out


mft0 = unfix(bytearray(data[mft_lcn * cluster:mft_lcn * cluster + size]))
mft_runs, mft_records, bitmap = [], 0, b''
for kind, pos, length in attrs(mft0):
    if kind == 0x80 and mft0[pos + 8]:
        mft_runs = runs(mft0, pos)
        mft_records = struct.unpack_from('<Q', mft0, pos + 0x30)[0] // size
    if kind == 0xB0:
        if mft0[pos + 8]:
            lcn, count = runs(mft0, pos)[0]
            bitmap = bytes(data[lcn * cluster:(lcn + count) * cluster])
        else:
            value = pos + struct.unpack_from('<H', mft0, pos + 0x14)[0]
            bitmap = bytes(mft0[value:value + struct.unpack_from('<I', mft0, pos + 0x10)[0]])


def record(number):
    vcn = number * size // cluster
    for lcn, count in mft_runs:
        if vcn < count:
            off = (lcn + vcn) * cluster + number * size % cluster
            return off, unfix(bytearray(data[off:off + size]))
        vcn -= count
    sys.exit('record %u is not mapped' % number)


def named(name):
    for number in range(mft_records):
        off, r = record(number)
        if r[0:4] != b'FILE' or not struct.unpack_from('<H', r, 0x16)[0] & 1:
            continue
        for kind, pos, length in attrs(r):
            if kind == 0x30:
                value = pos + struct.unpack_from('<H', r, pos + 0x14)[0]
                if r[value + 66:value + 66 + 2 * r[value + 64]].decode('utf-16le') == name:
                    return number, off, r
    sys.exit('no file ' + name)


if action == 'free':
    # Records 16 to 23 are kept for the MFT itself and never handed out
    free = sum(1 for n in range(mft_records) if not 16 <= n < 24 and not bitmap[n // 8] >> (n % 8) & 1)
    print(free)
elif action == 'size':
    print(sum(count for _, count in mft_runs))
elif action == 'plant':
    # a.bin keeps its name and times; its unnamed data is listed in the base record of $Volume
    anum, aoff, a = named('a.bin')
    bnum, _, b = named('$Volume')
    bseq = struct.unpack_from('<H', b, 0x10)[0]
    aseq = struct.unpack_from('<H', a, 0x10)[0]
    keep, entries, data_pos = [], b'', None
    for kind, pos, length in attrs(a):
        if kind == 0x80:
            data_pos = (pos, length)
            continue
        ident = struct.unpack_from('<H', a, pos + 0x0E)[0]
        entries += struct.pack('<IHBBQQH6x', kind, 0x20, 0, 0x1A, 0, anum | aseq << 48, ident)
        keep.append((pos, length))
    if data_pos is None:
        sys.exit('a.bin has no data attribute')
    entries += struct.pack('<IHBBQQH6x', 0x80, 0x20, 0, 0x1A, 0, bnum | bseq << 48, 0)
    ident = struct.unpack_from('<H', a, 0x28)[0]
    struct.pack_into('<H', a, 0x28, ident + 1)
    body = b''.join(bytes(a[p:p + l]) for p, l in keep if struct.unpack_from('<I', a, p)[0] < 0x20)
    rest = b''.join(bytes(a[p:p + l]) for p, l in keep if struct.unpack_from('<I', a, p)[0] > 0x20)
    listattr = struct.pack('<IIBBHHHIHBB', 0x20, 0x18 + len(entries), 0, 0, 0x18, 0, ident,
                           len(entries), 0x18, 0, 0) + entries
    first = struct.unpack_from('<H', a, 0x14)[0]
    new = body + listattr + rest + struct.pack('<II', 0xFFFFFFFF, 0)
    if first + len(new) > size - 8:
        sys.exit('the list does not fit')
    a[first:first + len(new)] = new
    a[first + len(new):size - 2] = bytes(size - 2 - first - len(new))
    struct.pack_into('<I', a, 0x18, first + len(new))
    f.seek(aoff)
    f.write(refix(a))
    print(anum, bnum)
EOF

# A new volume has no free record left once a.bin is created
if test "$(python3 -I "$tool" "$image" free)" -ne 0; then
    echo "fixture: the MFT still has free records" >&2
    exit 1
fi
before=$(python3 -I "$tool" "$image" size)
python3 -I "$tool" "$image" plant >/dev/null

rc=0
"$driver" --check "$image" >"$workdir/before.txt" || rc=$?
if test "$rc" -eq 0; then
    cat "$workdir/before.txt" >&2
    echo "the list that names another file was not reported" >&2
    exit 1
fi
"$driver" --check "$image" --fix >"$workdir/fix.txt" || true
after=$(python3 -I "$tool" "$image" size)
if test "$after" -le "$before"; then
    cat "$workdir/fix.txt" >&2
    echo "fixture: the repair did not grow the MFT ($before clusters, then $after)" >&2
    exit 1
fi
# Event 11: the verify pass found clusters in use marked free, so the repair freed the grown MFT
if grep -q "^event 11 " "$workdir/fix.txt"; then
    cat "$workdir/fix.txt" >&2
    echo "the repair freed clusters of the MFT it had grown" >&2
    exit 1
fi
rc=0
"$driver" --check "$image" >"$workdir/after.txt" || rc=$?
if test "$rc" -ne 0 || grep -q "^event " "$workdir/after.txt"; then
    cat "$workdir/fix.txt" "$workdir/after.txt" >&2
    echo "check after the repair that grew the MFT: exit $rc" >&2
    exit 1
fi
