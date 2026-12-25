#!/bin/sh
# A repair makes $ObjId and $Reparse again and fills them from the files, also after a stop at any write.
set -eu

driver=$1
mkntfs=$2
ntfscp=$3
cut=$4

workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-makeindex.XXXXXX")
trap 'rm -rf "$workdir"' EXIT HUP INT TERM
base="$workdir/base.ntfs"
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

def runs(at):
    run, cluster = at + struct.unpack_from('<H', img, at + 32)[0], 0
    while img[run]:
        first = run + 1 + (img[run] & 15)
        after = first + (img[run] >> 4)
        cluster += int.from_bytes(img[first:after], 'little', signed=True)
        yield cluster, int.from_bytes(img[run + 1:first], 'little')
        run = after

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
        at = mft + number * 1024 + struct.unpack_from('<H', img, mft + number * 1024 + 20)[0]
        while struct.unpack_from('<I', img, at)[0] != 0xffffffff:
            if img[at + 8]:
                used = next(runs(attribute(6, 0x80)))[0] * img[13] * 512
                for cluster, count in runs(at):
                    for bit in range(cluster, cluster + count):
                        img[used + bit // 8] &= ~(1 << bit % 8)
            at += struct.unpack_from('<I', img, at + 4)[0]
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
elif command == 'dirty':
    at = mft + 3 * 1024 + struct.unpack_from('<H', img, mft + 3 * 1024 + 20)[0]
    while struct.unpack_from('<I', img, at)[0] != 0x70:
        at += struct.unpack_from('<I', img, at + 4)[0]
    img[at + struct.unpack_from('<H', img, at + 20)[0] + 10] |= 1
    open(path, 'wb').write(img)
elif command == 'same-id':
    # The second file gets the object ID of the first
    at = []
    for name in sys.argv[3:5]:
        at.append(mft + find(name) * 1024)
        at[-1] += struct.unpack_from('<H', img, at[-1] + 20)[0]
        while struct.unpack_from('<I', img, at[-1])[0] != 0x40:
            at[-1] += struct.unpack_from('<I', img, at[-1] + 4)[0]
    img[at[1] + 24:at[1] + 40] = img[at[0] + 24:at[0] + 40]
    open(path, 'wb').write(img)
elif command == 'usns':
    count = 0
    for number in range(256):
        r = img[mft + number * 1024:mft + number * 1024 + 1024]
        at = struct.unpack_from('<H', r, 20)[0]
        if r[:4] == b'FILE' and r[22] & 1 and r[at] == 0x10 and struct.unpack_from('<I', r, at + 16)[0] >= 72:
            count += struct.unpack_from('<Q', r, at + 24 + 64)[0] != 0
    print(count)
elif command == 'entries':
    # Every object ID and reparse point has its entry, and both files are finished.
    wanted, found, files, table = set(), set(), [], b''
    at = mft + struct.unpack_from('<H', img, mft + 20)[0]
    while struct.unpack_from('<I', img, at)[0] != 0x80:
        at += struct.unpack_from('<I', img, at + 4)[0]
    for cluster, count in runs(at):
        table += img[cluster * img[13] * 512:(cluster + count) * img[13] * 512]
    for number in range(len(table) // 1024):
        r = bytearray(table[number * 1024:number * 1024 + 1024])
        if r[:4] != b'FILE' or not r[22] & 1:
            continue
        usa = struct.unpack_from('<H', r, 4)[0]
        if any(r[i * 512 + 510:i * 512 + 512] != r[usa:usa + 2] for i in (0, 1)):
            continue
        for i in (0, 1):
            r[i * 512 + 510:i * 512 + 512] = r[usa + 2 + 2 * i:usa + 4 + 2 * i]
        reference = number | struct.unpack_from('<H', r, 16)[0] << 48
        at, name, view, entries = struct.unpack_from('<H', r, 20)[0], '', 0, []
        while struct.unpack_from('<I', r, at)[0] != 0xffffffff:
            kind, length = struct.unpack_from('<II', r, at)
            data = at + struct.unpack_from('<H', r, at + 20)[0]
            if kind == 0x10:
                view = r[data + 35] & 0x20
            elif kind == 0x30:
                name = r[data + 66:data + 66 + 2 * r[data + 64]].decode('utf-16-le')
            elif kind == 0x40:
                wanted.add((bytes(r[data:data + 16]), reference))
            elif kind == 0xc0:
                wanted.add((bytes(r[data:data + 4]), reference))
            elif kind == 0x90:
                entry = data + 16 + struct.unpack_from('<I', r, data + 16)[0]
                while not r[entry + 12] & 2:
                    entries.append(bytes(r[entry:entry + 64]))
                    entry += struct.unpack_from('<H', r, entry + 8)[0]
            elif kind == 0xa0 and number > 11:
                for cluster, count in runs(mft + number * 1024 + at):
                    start = cluster * img[13] * 512
                    for block in range(start, start + count * img[13] * 512, 4096):
                        b = bytearray(img[block:block + 4096])
                        if b[:4] != b'INDX':
                            continue
                        usa = struct.unpack_from('<H', b, 4)[0]
                        for i in range(1, 9):
                            b[i * 512 - 2:i * 512] = b[usa + 2 * i:usa + 2 * i + 2]
                        entry = 24 + struct.unpack_from('<I', b, 24)[0]
                        while not b[entry + 12] & 2:
                            entries.append(bytes(b[entry:entry + 64]))
                            entry += struct.unpack_from('<H', b, entry + 8)[0]
            at += length
        if name in ('$ObjId', '$Reparse'):
            files.append(name)
            if not view or r[22] != 0x0d or len(entries) != len(set(entries)):
                sys.exit(name + ' is not finished')
            for e in entries:
                if name == '$ObjId':
                    found.add((e[16:32], struct.unpack_from('<Q', e, 32)[0]))
                else:
                    found.add((e[16:20], struct.unpack_from('<Q', e, 20)[0]))
    if sorted(files) != ['$ObjId', '$Reparse'] or found != wanted or len(wanted) != int(sys.argv[3]):
        sys.exit('files %s, entries %d of %d' % (files, len(found), len(wanted)))
P

finished()
{
    "$driver" --check "$image" >"$workdir/check" 2>&1 || { cat "$workdir/check" >&2; fail "$1: the check failed"; }
    grep -q 'dirty=0 .*lost=0 freed=0 claimed=0 errors=0' "$workdir/check" || { cat "$workdir/check" >&2; fail "$1: faults left"; }
    "$driver" --show-metadata --list "$image" '/$Extend' >"$workdir/extend"
    [ "$(grep -c 'ObjId\|Reparse' "$workdir/extend")" -eq 2 ] || fail "$1: the names are not in \$Extend"
    python3 -I "$workdir/tool.py" entries "$image" "$2" || fail "$1: the index files are not complete"
}

printf '\102\000\000\000\000\000\000\000\000\021\042\063\104\125\146\167\210\231\252\273\314\335\356\377' >"$workdir/tag"
echo data >"$workdir/data"
truncate -s 16M "$base"
"$mkntfs" -F -Q -q "$base" 2>/dev/null
for name in one two three; do
    "$ntfscp" -f -q "$base" "$workdir/data" /$name
    "$driver" --set-reparse "$base" /$name "$workdir/tag"
done
"$driver" --set-object-id "$base" /one 00112233445566778899aabbccddeeff
"$driver" --set-object-id "$base" /two 102132435465768798a9bacbdcedfe0f
"$ntfscp" -f -q "$base" "$workdir/data" /four
"$driver" --set-object-id "$base" /four 445566778899aabbccddeeff00112233
cp "$base" "$image"
finished "before" 6

# A sound volume is not touched.
"$driver" --check "$image" --fix >/dev/null
cmp "$base" "$image" || fail "a sound volume was written"

# Each file torn alone, then both files already gone.
for name in '$ObjId' '$Reparse'; do
    cp "$base" "$image"
    python3 -I "$workdir/tool.py" tear "$image" "$name"
    "$driver" --check "$image" --fix >/dev/null 2>&1 || true
    finished "torn $name" 6
done
python3 -I "$workdir/tool.py" same-id "$base" one four
python3 -I "$workdir/tool.py" drop "$base" '$Reparse' '$ObjId'

writes=0
while :; do
    cp "$base" "$image"
    status=0
    LD_PRELOAD="$cut${LD_PRELOAD:+:$LD_PRELOAD}" CUT_AFTER_WRITES=$writes "$driver" --check "$image" --fix >/dev/null 2>&1 || status=$?
    [ "$status" -eq 0 ] && break
    [ "$status" -eq 99 ] || fail "write $writes: unexpected status $status"
    "$driver" --check "$image" --fix >/dev/null 2>&1 || fail "write $writes: the second run failed"
    finished "stopped after write $writes" 5
    writes=$((writes + 1))
done
[ "$writes" -ge 8 ] || fail "only $writes writes seen"
finished "without a stop" 5
cp "$image" "$workdir/same"
"$driver" --check "$image" --fix >/dev/null
cmp "$workdir/same" "$image" || fail "the second run wrote"

# The later of two files with the same object ID has lost it, and both files can be used again.
"$driver" --set-object-id "$image" /four 445566778899aabbccddeeff00112233 || fail "the second file kept the object ID"
if "$driver" --set-object-id "$image" /one 556677889900aabbccddeeff00112233 2>/dev/null; then
    fail "the first file lost its object ID"
fi
"$driver" --set-object-id "$image" /three ffeeddccbbaa99887766554433221100 || fail "no new object ID"
if "$driver" --set-object-id "$image" /three 00112233445566778899aabbccddeeff 2>/dev/null; then
    fail "an object ID was given twice"
fi
# Without a journal no file keeps a number of the old one; with it nothing changes.
usns()
{
    python3 -I "$workdir/tool.py" usns "$image"
}
"$driver" --usn-create "$image" 1048576 262144 >/dev/null
for name in one two; do
    "$driver" --set-usn "$image" /$name 1000 >/dev/null
done
[ "$(usns)" -ge 2 ] || fail "no change journal numbers set"
cp "$image" "$workdir/same"
"$driver" --check "$image" --fix >/dev/null
cmp "$workdir/same" "$image" || fail "a volume with a journal was written"
python3 -I "$workdir/tool.py" tear "$image" '$UsnJrnl'
"$driver" --check "$image" --fix >/dev/null 2>&1 || true
"$driver" --check "$image" >/dev/null || fail "the journal was not removed cleanly"
[ "$(usns)" -eq 0 ] || fail "$(usns) files keep the number of the removed journal"

# Enough entries for index blocks, again with stops
truncate -s 16M "$workdir/many.new"
"$mkntfs" -F -Q -q "$workdir/many.new" 2>/dev/null
i=1
while [ $i -le 60 ]; do
    "$ntfscp" -f -q "$workdir/many.new" "$workdir/data" /n$i
    "$driver" --set-reparse "$workdir/many.new" /n$i "$workdir/tag"
    "$driver" --set-object-id "$workdir/many.new" /n$i "$(printf '%032x' $((i * 7919)))"
    i=$((i + 1))
done
base="$workdir/many.new"
cp "$base" "$image"
finished "many before" 120
python3 -I "$workdir/tool.py" drop "$base" '$Reparse' '$ObjId'
many=0
while :; do
    cp "$base" "$image"
    status=0
    LD_PRELOAD="$cut${LD_PRELOAD:+:$LD_PRELOAD}" CUT_AFTER_WRITES=$many "$driver" --check "$image" --fix >/dev/null 2>&1 || status=$?
    [ "$status" -eq 0 ] && break
    [ "$status" -eq 99 ] || fail "many, write $many: unexpected status $status"
    "$driver" --check "$image" --fix >/dev/null 2>&1 || fail "many, write $many: the second run failed"
    finished "many, stopped after write $many" 120
    many=$((many + ${NTFSLIB_STOP_STEP:-23}))
done
finished "many without a stop" 120

# Without room for the index blocks nothing half made stays, and the volume stays dirty.
cp "$base" "$image"
for size in 4194304 1048576 262144 65536 16384 4096; do
    head -c $size /dev/zero >"$workdir/fill"
    i=0
    while "$ntfscp" -f -q "$image" "$workdir/fill" /fill$size.$i 2>/dev/null; do
        i=$((i + 1))
    done
done
python3 -I "$workdir/tool.py" dirty "$image"
"$driver" --check "$image" --fix >"$workdir/check" 2>&1 && fail "full: success reported"
[ "$(grep -c '^event 61 ' "$workdir/check")" -ge 2 ] || { cat "$workdir/check" >&2; fail "full: not reported"; }
grep -q '^event 58 ' "$workdir/check" && fail "full: a file was reported as made"
"$driver" --show-metadata --list "$image" '/$Extend' | grep 'ObjId\|Reparse' && fail "full: an unfinished file stayed"
[ "$("$driver" --reports-dirty "$image" 2>/dev/null || true)" = dirty ] || fail "full: the volume is not dirty"
"$driver" --remove "$image" /fill1048576.0 >/dev/null
"$driver" --check "$image" --fix >/dev/null 2>&1 || fail "full: failed with room again"
finished "full, with room again" 120
echo "make link indexes smoke passed, $writes stops, many up to $many"
