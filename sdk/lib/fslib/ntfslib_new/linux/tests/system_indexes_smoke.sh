#!/bin/sh
# Torn index blocks of the root folder, of $SDH and of $SII: a repair fills the index again, also after a stop at any
# write. A hibernated volume stays as it is.
set -eu

driver=$1
mkntfs=$2
cut=$3

workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-sysindex.XXXXXX")
trap 'rm -rf "$workdir"' EXIT HUP INT TERM
base="$workdir/base.ntfs"
image="$workdir/volume.ntfs"
name=setup

fail()
{
    echo "$name: $1" >&2
    exit 1
}

cat >"$workdir/tool.py" <<'PY'
import struct
import sys

command = sys.argv[1]


def descriptor(number):
    def sid(*parts):
        return bytes([1, len(parts), 0, 0, 0, 0, 0, 5]) + b''.join(struct.pack('<I', p) for p in parts)
    user, system = sid(21, number, number * 7 + 1), sid(18)
    ace = struct.pack('<BBHI', 0, 0, 8 + len(user), 0x1200a9) + user
    acl = struct.pack('<BBHHH', 2, 0, 8 + len(ace), 1, 0) + ace
    return struct.pack('<BBHIIII', 1, 0, 0x8004, 20 + len(acl), 20 + len(acl) + len(system), 0, 20) + acl + system * 2


if command == 'descriptors':
    for number in range(int(sys.argv[3])):
        with open('%s/sd.%d' % (sys.argv[2], number), 'wb') as f:
            f.write(descriptor(number + 1000))
    sys.exit()

# tear|count|mark <image> <record> <index> [<block>]: the blocks of an index, or one of them torn or marked in use
with open(sys.argv[2], 'rb') as f:
    img = bytearray(f.read())
cluster = img[13] * 512
mft = struct.unpack_from('<Q', img, 0x30)[0] * cluster
wanted = int(sys.argv[3])

if command == 'extend':
    # A free record becomes an extension of the wanted one, with its attribute of one type stored as another type.
    old, new = int(sys.argv[4], 16), int(sys.argv[5], 16)
    at = mft + wanted * 1024
    r = bytearray(img[at:at + 1024])
    for i in (1, 2):
        r[i * 512 - 2:i * 512] = r[48 + 2 * i:50 + 2 * i]
    p = struct.unpack_from('<H', r, 20)[0]
    while struct.unpack_from('<I', r, p)[0] != old:
        p += struct.unpack_from('<I', r, p + 4)[0]
    attribute = r[p:p + struct.unpack_from('<I', r, p + 4)[0]]
    struct.pack_into('<I', attribute, 0, new)
    number = 24
    while img[mft + number * 1024:mft + number * 1024 + 4] == b'FILE' and img[mft + number * 1024 + 22] & 1:
        number += 1
    e = bytearray(1024)
    struct.pack_into('<4sHHQHHHHIIQHHI', e, 0, b'FILE', 48, 3, 0, 1, 0, 56, 1, 64 + len(attribute), 1024,
                     wanted | struct.unpack_from('<H', r, 16)[0] << 48, 1, 0, number)
    e[56:56 + len(attribute)] = attribute
    struct.pack_into('<I', e, 56 + len(attribute), 0xffffffff)
    struct.pack_into('<H', e, 48, 1)
    for i in (1, 2):
        e[48 + 2 * i:50 + 2 * i] = e[i * 512 - 2:i * 512]
        struct.pack_into('<H', e, i * 512 - 2, 1)
    img[mft + number * 1024:mft + number * 1024 + 1024] = e
    with open(sys.argv[2], 'wb') as f:
        f.write(img)
    sys.exit()

blocks, bitmap = [], 0
# A security file with many descriptors is spread over several records
for number in range(400):
    r = bytearray(img[mft + number * 1024:mft + number * 1024 + 1024])
    base = struct.unpack_from('<Q', r, 32)[0] & 0xffffffffffff
    if r[:4] != b'FILE' or not r[22] & 1 or wanted not in (number, base):
        continue
    usa = struct.unpack_from('<H', r, 4)[0]
    for i in (1, 2):
        r[i * 512 - 2:i * 512] = r[usa + 2 * i:usa + 2 * i + 2]
    p = struct.unpack_from('<H', r, 20)[0]
    while struct.unpack_from('<I', r, p)[0] != 0xffffffff:
        kind, length = struct.unpack_from('<II', r, p)
        label = r[p + struct.unpack_from('<H', r, p + 10)[0]:][:2 * r[p + 9]].decode('utf-16-le')
        if kind == 0xa0 and label == sys.argv[4]:
            q, lcn = p + struct.unpack_from('<H', r, p + 32)[0], 0
            while r[q]:
                first = q + 1 + (r[q] & 15)
                after = first + (r[q] >> 4)
                lcn += int.from_bytes(r[first:after], 'little', signed=True)
                size = int.from_bytes(r[q + 1:first], 'little') * cluster
                blocks += [lcn * cluster + o for o in range(0, size, 4096)]
                q = after
        if kind == 0xb0 and label == sys.argv[4] and not r[p + 8]:
            bitmap = mft + number * 1024 + p + struct.unpack_from('<H', r, p + 20)[0]
        p += length
blocks = [b for b in blocks if img[b:b + 4] == b'INDX']
if command == 'count':
    print(len(blocks))
else:
    block = int(sys.argv[5])
    if command == 'mark':
        img[bitmap + block // 8] |= 1 << block % 8
    else:
        img[blocks[block] + 510] ^= 0x5a
    with open(sys.argv[2], 'wb') as f:
        f.write(img)
PY
tool() { python3 -I "$workdir/tool.py" "$@"; }

clean()
{
    "$driver" --check "$image" >"$workdir/check.txt" 2>&1 || fail "check: $(tail -n 4 "$workdir/check.txt")"
    grep -q ' errors=0$' "$workdir/check.txt" || fail "check: $(tail -n 4 "$workdir/check.txt")"
}

repair()
{
    "$driver" --check "$image" --fix >"$workdir/fix.txt" 2>&1 || fail "repair: $(tail -n 4 "$workdir/fix.txt")"
    clean
}

# The names of the root folder and the descriptors of every 20th file
contents()
{
    "$driver" --list "$image" / | awk '{ print $NF }' | sort
    number=0
    while [ "$number" -lt "$files" ]; do
        "$driver" --security "$image" "/file$number"
        number=$((number + 20))
    done
}

same()
{
    contents >"$workdir/now.txt" 2>&1 || fail "cannot read the files"
    cmp -s "$workdir/contents.txt" "$workdir/now.txt" || fail "names or descriptors differ"
}

files=200
truncate -s 32M "$base"
"$mkntfs" -F -Q -q -L SYSINDEX "$base" 2>/dev/null
tool descriptors "$workdir" 220
number=0
while [ "$number" -lt "$files" ]; do
    "$driver" --create-file "$base" "/file$number" >/dev/null
    "$driver" --set-security "$base" "/file$number" "$workdir/sd.$number" >/dev/null
    number=$((number + 1))
done
printf 'no hibernation  ' >"$workdir/awake"
printf 'hibr            ' >"$workdir/hibernated"
"$driver" --create-file "$base" /power.tmp >/dev/null
"$driver" --write "$base" /power.tmp 0 "$workdir/awake" >/dev/null
"$driver" --rename "$base" /power.tmp /hiberfil.sys >/dev/null
cp "$base" "$image"
clean
contents >"$workdir/contents.txt"

# Each block of each index
for index in '5 $I30' '9 $SDH' '9 $SII'; do
    record=${index% *}
    label=${index#* }
    blocks=$(tool count "$base" "$record" "$label")
    [ "$blocks" -ge 3 ] || fail "only $blocks blocks in $label"
    block=0
    while [ "$block" -lt "$blocks" ]; do
        name="$label block $block"
        cp "$base" "$image"
        tool tear "$image" "$record" "$label" "$block"
        "$driver" --check "$image" >"$workdir/check.txt" 2>&1 && fail "accepted"
        repair
        same
        block=$((block + 1))
    done
done

# A split that was cut short: a block in use that no node links
for label in '$SDH' '$SII'; do
    name="$label with an unlinked block"
    cp "$base" "$image"
    tool mark "$image" 9 "$label" 63
    "$driver" --check "$image" >"$workdir/check.txt" 2>&1 && fail "accepted"
    repair
    same
done

# A stop while an attribute of the root folder moved to a new record: the copy goes, but not what only it has.
name='copy of a root attribute'
cp "$base" "$image"
tool extend "$image" 5 50 50
"$driver" --check "$image" >"$workdir/check.txt" 2>&1 && fail "accepted"
repair
same
name='root attribute that only the extension has'
cp "$base" "$image"
tool extend "$image" 5 50 40
"$driver" --check "$image" --fix >"$workdir/fix.txt" 2>&1 && fail "dropped"
same

name='hibernated volume'
cp "$base" "$image"
"$driver" --rename "$image" /hiberfil.sys /power.tmp >/dev/null
"$driver" --write "$image" /power.tmp 0 "$workdir/hibernated" >/dev/null
"$driver" --rename "$image" /power.tmp /hiberfil.sys >/dev/null
block=0
blocks=$(tool count "$image" 5 '$I30')
cp "$image" "$workdir/sleeping.ntfs"
while [ "$block" -lt "$blocks" ]; do
    cp "$workdir/sleeping.ntfs" "$image"
    tool tear "$image" 5 '$I30' "$block"
    cp "$image" "$workdir/before.ntfs"
    "$driver" --check "$image" --fix >/dev/null 2>&1 || :
    cmp -s "$image" "$workdir/before.ntfs" || fail "written with block $block torn"
    block=$((block + 1))
done

# A new descriptor, stopped at each write: the indexes are equal again after a repair.
stops=0
writes=0
while :; do
    name="new descriptor, stop after $writes writes"
    cp "$base" "$image"
    status=0
    LD_PRELOAD="$cut${LD_PRELOAD:+:$LD_PRELOAD}" CUT_AFTER_WRITES=$writes \
        "$driver" --set-security "$image" /file1 "$workdir/sd.210" >/dev/null 2>&1 || status=$?
    [ "$status" = 99 ] || break
    repair
    same
    writes=$((writes + 1))
    stops=$((stops + 1))
done
[ "$status" = 0 ] || fail "status $status"
[ "$stops" -ge 3 ] || fail "only $stops stops"

# All three indexes torn, stopped at writes over the whole repair
cp "$base" "$workdir/torn.ntfs"
tool tear "$workdir/torn.ntfs" 5 '$I30' 1
tool tear "$workdir/torn.ntfs" 9 '$SDH' 1
tool tear "$workdir/torn.ntfs" 9 '$SII' 1
writes=0
while :; do
    name="repair, stop after $writes writes"
    cp "$workdir/torn.ntfs" "$image"
    status=0
    LD_PRELOAD="$cut${LD_PRELOAD:+:$LD_PRELOAD}" CUT_AFTER_WRITES=$writes \
        "$driver" --check "$image" --fix >/dev/null 2>&1 || status=$?
    [ "$status" = 99 ] || break
    "$driver" --check "$image" >/dev/null 2>&1 && same
    repair
    same
    writes=$((writes + ${SYSTEM_INDEXES_STEP:-37}))
    stops=$((stops + 1))
done
[ "$status" = 0 ] || fail "status $status"
echo "system indexes smoke passed, $stops stops"
