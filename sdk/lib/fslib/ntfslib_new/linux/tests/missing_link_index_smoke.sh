#!/bin/sh
# Files with a reparse point or an object ID on a volume whose $Reparse and $ObjId are gone.
set -eu

driver=$1
mkntfs=$2
ntfscp=$3

workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-noindex.XXXXXX")
trap 'rm -rf "$workdir"' EXIT HUP INT TERM
image="$workdir/volume.ntfs"

fail()
{
    echo "$1" >&2
    exit 1
}

cat >"$workdir/tool.py" <<'P'
import struct, sys

command, path = sys.argv[1:3]
img = bytearray(open(path, 'rb').read())
mft = struct.unpack_from('<Q', img, 0x30)[0] * img[13] * 512

def find(name):
    wanted = name.encode('utf-16-le')
    for number in range(256):
        r = img[mft + number * 1024:mft + number * 1024 + 1024]
        if r[:4] != b'FILE' or not r[22] & 1:
            continue
        at = struct.unpack_from('<H', r, 20)[0]
        while at + 8 < 1024:
            kind, length = struct.unpack_from('<II', r, at)
            if kind == 0xffffffff or not length:
                break
            if kind == 0x30 and r[at + 0x18 + 0x42:at + 0x18 + 0x42 + 2 * r[at + 0x18 + 0x40]] == wanted:
                return number
            at += length
    sys.exit('no record for ' + name)

if command == 'tear':
    for name in sys.argv[3:]:
        img[mft + find(name) * 1024 + 510] ^= 0x5a
    open(path, 'wb').write(img)
elif command == 'drop':
    # Remove the files as a repair does: name, record, bit in the bitmap of $MFT
    def attribute(number, kind):
        at = mft + number * 1024 + struct.unpack_from('<H', img, mft + number * 1024 + 20)[0]
        while struct.unpack_from('<I', img, at)[0] != kind:
            at += struct.unpack_from('<I', img, at + 4)[0]
        return at
    def fixup(commit):
        at = mft + 11 * 1024
        usa = at + struct.unpack_from('<H', img, at + 4)[0]
        for i in (1, 2):
            tail = at + i * 512 - 2
            if commit:
                img[usa + 2 * i:usa + 2 * i + 2] = img[tail:tail + 2]
                img[tail:tail + 2] = img[usa:usa + 2]
            else:
                img[tail:tail + 2] = img[usa + 2 * i:usa + 2 * i + 2]
    for name in sys.argv[3:]:
        number = find(name)
        fixup(False)
        at = attribute(11, 0x90)
        node = at + struct.unpack_from('<H', img, at + 20)[0] + 16
        end = node + struct.unpack_from('<I', img, node + 4)[0]
        entry = node + struct.unpack_from('<I', img, node)[0]
        while struct.unpack_from('<Q', img, entry)[0] & 0xffffffffffff != number:
            assert not img[entry + 12] & 2
            entry += struct.unpack_from('<H', img, entry + 8)[0]
        size = struct.unpack_from('<H', img, entry + 8)[0]
        img[entry:end] = img[entry + size:end] + bytes(size)
        struct.pack_into('<I', img, node + 4, struct.unpack_from('<I', img, node + 4)[0] - size)
        fixup(True)
        img[mft + number * 1024 + 22] &= 0xfe
        at = attribute(0, 0xb0)
        run = at + struct.unpack_from('<H', img, at + 32)[0]
        first = run + 1 + (img[run] & 15)
        cluster = int.from_bytes(img[first:first + (img[run] >> 4)], 'little')
        img[cluster * img[13] * 512 + number // 8] &= ~(1 << number % 8)
    open(path, 'wb').write(img)
elif command == 'record':
    number = find(sys.argv[3])
    sys.stdout.write(img[mft + number * 1024:mft + number * 1024 + 1024].hex())
P

clean()
{
    "$driver" --check "$1" >"$workdir/check" 2>&1 || { cat "$workdir/check" >&2; fail "$2: the check failed"; }
    grep -q 'freed=0 claimed=0 errors=0' "$workdir/check" || { cat "$workdir/check" >&2; fail "$2: the check found faults"; }
}

free()
{
    "$driver" --volume-data "$1" | sed -n 's/^free-clusters //p'
}

# A tag that is not Microsoft's may stand on a file with data.
printf '\102\000\000\000\000\000\000\000\000\021\042\063\104\125\146\167\210\231\252\273\314\335\356\377' >"$workdir/tag"
head -c 200000 /dev/zero | tr '\000' D >"$workdir/data"

truncate -s 32M "$image"
"$mkntfs" -F -Q -q "$image"
"$ntfscp" -f -q "$image" "$workdir/data" /keep
# $MFT and the root folder grow once before the count.
for name in w1 w2 w3 w4; do
    "$ntfscp" -f -q "$image" "$workdir/data" /$name
done
for name in w1 w2 w3 w4; do
    "$driver" --remove "$image" /$name
done
before=$(free "$image")
[ -n "$before" ] || fail "no number of free clusters"
for name in tagged both withid plain; do
    "$ntfscp" -f -q "$image" "$workdir/data" /$name
done
"$driver" --set-reparse "$image" /tagged "$workdir/tag"
"$driver" --set-reparse "$image" /both "$workdir/tag"
"$driver" --set-object-id "$image" /both 00112233445566778899aabbccddeeff
"$driver" --set-object-id "$image" /withid 102132435465768798a9bacbdcedfe0f
clean "$image" "both files present"

# An index file that cannot be read: the delete reports it, but the clusters come back.
cp "$image" "$workdir/unreadable"
python3 -I "$workdir/tool.py" tear "$workdir/unreadable" '$Reparse' '$ObjId'
for name in tagged both withid; do
    full=$(free "$workdir/unreadable")
    if "$driver" --remove "$workdir/unreadable" /$name 2>/dev/null; then
        fail "the unreadable index was not reported"
    fi
    [ $(($(free "$workdir/unreadable") - full)) -ge 49 ] || fail "unreadable index: the clusters of $name are lost"
done

python3 -I "$workdir/tool.py" drop "$image" '$Reparse' '$ObjId'
clean "$image" "files removed"
"$driver" --show-metadata --list "$image" '/$Extend' >"$workdir/extend"
if grep -q 'Reparse\|ObjId' "$workdir/extend"; then
    fail "the index files are still there"
fi

# Setting is refused before anything is written.
cp "$image" "$workdir/same"
if "$driver" --set-reparse "$image" /plain "$workdir/tag" 2>/dev/null; then
    fail "a reparse point was set without \$Reparse"
fi
python3 -I "$workdir/tool.py" record "$image" plain >"$workdir/one"
python3 -I "$workdir/tool.py" record "$workdir/same" plain | cmp - "$workdir/one" || fail "the refused file was changed"
if "$driver" --set-object-id "$image" /plain ffeeddccbbaa99887766554433221100 2>/dev/null; then
    fail "an object ID was set without \$ObjId"
fi

# Removing a reparse point works.
cp "$image" "$workdir/removed"
"$driver" --delete-reparse "$workdir/removed" /tagged "$workdir/tag" || fail "a reparse point could not be removed"
if "$driver" --reparse "$workdir/removed" /tagged >/dev/null 2>&1; then
    fail "the reparse point is still there"
fi
clean "$workdir/removed" "reparse point removed"

# Deleting gives all clusters back.
for name in tagged both withid plain; do
    "$driver" --remove "$image" /$name || fail "$name could not be deleted"
    clean "$image" "$name deleted"
done
after=$(free "$image")
[ "$after" -ge "$before" ] || fail "clusters lost: $before free before, $after after"
echo "missing link index smoke passed"
