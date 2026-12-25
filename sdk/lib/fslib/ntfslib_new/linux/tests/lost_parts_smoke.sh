#!/bin/sh
# Files whose run list is spread over several records, some of them torn: the check keeps the sound parts, fills the
# lost ones with zeros, and never counts a part as lost whose record is only missing in the list.
set -eu

driver=$1
cut=$2

workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-lostparts.XXXXXX")
trap 'rm -rf "$workdir"' EXIT HUP INT TERM
fail() { echo "$1"; exit 1; }

cat >"$workdir/vol.py" <<'PY'
import struct
import sys

command, path = sys.argv[1:3]
CLUSTER, RECORD = 4096, 1024


def text(name, block):
    return ('%s block %04d\n' % (name, block)).ljust(32, '.').encode()[:32] * (CLUSTER // 32)


if command == 'blocks':
    for name in ('data', 'other', 'holes'):
        for part in range(9):
            with open('%s/%s.%d' % (path, name, part), 'wb') as f:
                f.write(b''.join(text(name, part * 100 + block) for block in range(100)))
    with open(path + '/one', 'wb') as f:
        f.write(text('other', 0))
    sys.exit()
if command == 'contents':
    # contents <file> <name> <blocks> <first>-<last zero block>...
    zero = set(range(100, 200)) if sys.argv[3] == 'holes' else set()
    for part in sys.argv[5:]:
        first, last = part.split('-')
        zero.update(range(int(first), int(last) + 1))
    with open(path, 'rb') as f:
        data = f.read()
    count = int(sys.argv[4])
    expected = b''.join(bytes(CLUSTER) if b in zero else text(sys.argv[3], b) for b in range(count))
    sys.exit(data != expected)

with open(path, 'rb') as f:
    img = bytearray(f.read())
mft = struct.unpack_from('<Q', img, 0x30)[0] * CLUSTER


def plain(offset):
    r = bytearray(img[offset:offset + RECORD])
    usa = struct.unpack_from('<H', r, 4)[0]
    for i in (1, 2):
        r[i * 512 - 2:i * 512] = r[usa + 2 * i:usa + 2 * i + 2]
    return r


def seal(offset, r):
    usa = struct.unpack_from('<H', r, 4)[0]
    for i in (1, 2):
        r[usa + 2 * i:usa + 2 * i + 2] = r[i * 512 - 2:i * 512]
        r[i * 512 - 2:i * 512] = r[usa:usa + 2]
    img[offset:offset + RECORD] = r


def attributes(r):
    p = struct.unpack_from('<H', r, 20)[0]
    while p + 8 <= RECORD and struct.unpack_from('<I', r, p)[0] != 0xffffffff:
        yield struct.unpack_from('<I', r, p)[0], p
        p += struct.unpack_from('<I', r, p + 4)[0]


def runs(r, p):
    p += struct.unpack_from('<H', r, p + 32)[0]
    lcn = 0
    while r[p]:
        n, o = r[p] & 15, r[p] >> 4
        lcn += int.from_bytes(r[p + 1 + n:p + 1 + n + o], 'little', signed=True)
        yield lcn, int.from_bytes(r[p + 1:p + 1 + n], 'little')
        p += 1 + n + o


if command == 'scatter':
    # Every second cluster is marked as in use: what is written next gets runs of one cluster.
    r = plain(mft + 6 * RECORD)
    at = [lcn * CLUSTER + i for kind, p in attributes(r) if kind == 0x80 for lcn, count in runs(r, p)
          for i in range(count * CLUSTER)]
    for i in at[:struct.unpack_from('<Q', img, 40)[0] // 8 // 8]:
        img[i] |= 0xaa
    with open(path, 'wb') as f:
        f.write(img)
    sys.exit()

offsets = []
r = plain(mft)
for kind, p in attributes(r):
    if kind == 0x80:
        for lcn, count in runs(r, p):
            offsets += [(lcn * CLUSTER) + i * RECORD for i in range(count * CLUSTER // RECORD)]
files, pieces = {}, []
for number, offset in enumerate(offsets):
    if number < 24 or img[offset:offset + 4] != b'FILE' or not img[offset + 22] & 1:
        continue
    r = plain(offset)
    base = struct.unpack_from('<Q', r, 32)[0] & 0xffffffffffff or number
    for kind, p in attributes(r):
        if kind == 0x30:
            v = p + struct.unpack_from('<H', r, p + 20)[0]
            files[r[v + 66:v + 66 + 2 * r[v + 64]].decode('utf-16le')] = number
        elif kind == 0x80:
            at = p + struct.unpack_from('<H', r, p + 10)[0]
            stream = r[at:at + 2 * r[p + 9]].decode('utf-16le')
            first, last = struct.unpack_from('<QQ', r, p + 16) if r[p + 8] else (0, 0)
            pieces.append((base, stream, first, last, number, p))


def stream(name):
    name, _, part = name.partition(':')
    return sorted(piece[2:] for piece in pieces if piece[0] == files[name] and piece[1] == part)


if command == 'pieces':
    print(' '.join('%d-%d' % piece[:2] for piece in stream(sys.argv[3])))
    sys.exit()
if command == 'tear':
    # tear <image> <name> <index>...
    for index in sys.argv[4:]:
        img[offsets[stream(sys.argv[3])[int(index)][2]] + 510] ^= 0x5a
elif command == 'give':
    # The record of a part belongs to another file now
    offset = offsets[stream(sys.argv[3])[int(sys.argv[4])][2]]
    r = plain(offset)
    other = files[sys.argv[5]]
    struct.pack_into('<Q', r, 32, other | struct.unpack_from('<H', plain(offsets[other]), 16)[0] << 48)
    seal(offset, r)
elif command == 'flag':
    # As an encrypted stream: the run list is an ordinary one
    for first, last, number, p in stream(sys.argv[3]):
        r = plain(offsets[number])
        struct.pack_into('<H', r, p + 12, 0x4000)
        seal(offsets[number], r)
elif command == 'grow':
    # More clusters than the volume has
    first, last, number, p = stream(sys.argv[3])[0]
    r = plain(offsets[number])
    struct.pack_into('<QQQ', r, p + 40, 1 << 40, 1 << 40, 1 << 40)
    seal(offsets[number], r)
elif command in ('unlist', 'twice'):
    # A stop after the clusters of the list were written, but not its new length
    offset = offsets[files[sys.argv[3]]]
    r = plain(offset)
    p = next(p for kind, p in attributes(r) if kind == 0x20)
    size = struct.unpack_from('<Q', r, p + 48)[0]
    start = next(runs(r, p))[0] * CLUSTER
    entries, at = [], start
    while at < start + size:
        length = struct.unpack_from('<H', img, at + 4)[0]
        entries.append((at, length))
        at += length
    at, length = entries[-1]
    if command == 'twice':
        img[at + length:at + 2 * length] = img[at:at + length]
        length = -length
    struct.pack_into('<QQ', r, p + 48, size - length, size - length)
    seal(offset, r)
with open(path, 'wb') as f:
    f.write(img)
PY

base="$workdir/base.ntfs"
truncate -s 32M "$base"
"$driver" --format "$base" 65536 0 8 PARTS >/dev/null
mkdir "$workdir/blocks"
python3 -I "$workdir/vol.py" blocks "$workdir/blocks"
for file in data other holes streams; do
    "$driver" --create-file "$base" "/$file" >/dev/null
done
"$driver" --set-sparse "$base" /holes 1 >/dev/null
python3 -I "$workdir/vol.py" scatter "$base"
for file in data other holes; do
    for part in 0 1 2 3 4 5 6 7 8; do
        [ "$file $part" = 'holes 1' ] ||
            "$driver" --write "$base" "/$file" $((part * 409600)) "$workdir/blocks/$file.$part" >/dev/null
    done
done
[ "$("$driver" --allocated-ranges "$base" /holes 0 $((900 * 4096)) | head -n 1)" = "0 409600" ] || fail "no hole"
for stream in '' :a :b :c :d :e :f :g :h :i :j :k :l; do
    "$driver" --write "$base" "/streams$stream" 0 "$workdir/blocks/one" >/dev/null
done
"$driver" --check "$base" --fix >/dev/null
"$driver" --check "$base" | grep -q 'errors=0' || fail 'the new volume is not clean'

image="$workdir/image.ntfs"
set -- $(python3 -I "$workdir/vol.py" pieces "$base" data)
[ $# -ge 4 ] || fail "only $# parts"
second=$2 third=$3
last=$(eval "echo \${$#}")
tail=$(($# - 1))

# same <name> <blocks> <zero range>...: the content of a file on the image
same() {
    file=$1
    shift
    "$driver" --cat "$image" "/$file" >"$workdir/content" 2>/dev/null || fail "$name: /$file cannot be read"
    python3 -I "$workdir/vol.py" contents "$workdir/content" "$file" "$@" || fail "$name: content of /$file"
}

repair() {
    "$driver" --check "$image" --fix >"$workdir/fix.txt" 2>&1 || fail "$name: $(cat "$workdir/fix.txt")"
    cp "$image" "$workdir/done"
    "$driver" --check "$image" --fix >"$workdir/again.txt" 2>&1 || fail "$name: second check: $(cat "$workdir/again.txt")"
    cmp -s "$image" "$workdir/done" || fail "$name: the second check wrote again"
    "$driver" --verify-shape "$image" >/dev/null || fail "$name: shape"
}

bytes() { echo "$((${1%-*} * 4096)) $(((${1#*-} + 1) * 4096 - 1))"; }

# parts lost in the middle and at the end
while read -r parts; do
    name="parts $parts"
    cp "$base" "$image"
    python3 -I "$workdir/vol.py" tear "$image" data $parts
    lost=''
    for part in $parts; do
        range=$(python3 -I "$workdir/vol.py" pieces "$base" data | cut -d ' ' -f $((part + 1)))
        lost="$lost $range"
    done
    repair
    same data 900 $lost
    same other 900
    same holes 900
    if [ "$parts" = '1 2' ]; then lost="${second%-*}-${third#*-}"; fi
    for range in $lost; do
        grep -q "^event 65 [0-9a-f]* $(bytes "$range") .data\$" "$workdir/fix.txt" || fail "$name: $(cat "$workdir/fix.txt")"
    done
done <<LIST
1
$tail
1 2
1 $tail
LIST

# Without its first part the length of the data is not known.
for parts in 0 '0 2'; do
    name="parts $parts"
    cp "$base" "$image"
    python3 -I "$workdir/vol.py" tear "$image" data $parts
    repair
    same data 0
    same other 900
    grep -q '^event 66 [0-9a-f]* 0 -1 .data$' "$workdir/fix.txt" || fail "$name: $(cat "$workdir/fix.txt")"
done

name='encrypted'
cp "$base" "$image"
python3 -I "$workdir/vol.py" flag "$image" data
python3 -I "$workdir/vol.py" tear "$image" data 1
repair
same data 0
grep -q '^event 66 ' "$workdir/fix.txt" || fail "$name: $(cat "$workdir/fix.txt")"

name='sparse'
set -- $(python3 -I "$workdir/vol.py" pieces "$base" holes)
[ $# -ge 2 ] || fail "$name: only $# parts"
used=$("$driver" --check "$base" | sed -n 's/.* used=\([0-9]*\) .*/\1/p')
for part in $(seq 1 $(($# - 1))); do
    cp "$base" "$image"
    python3 -I "$workdir/vol.py" tear "$image" holes "$part"
    lost=$(eval "echo \${$((part + 1))}")
    repair
    same holes 900 "$lost"
    now=$(sed -n 's/.* used=\([0-9]*\) .*/\1/p' "$workdir/again.txt")
    [ "$now" -lt "$used" ] || fail "$name: the lost part has clusters again ($used, now $now)"
done

name='streams'
cp "$base" "$image"
lost=''
for stream in a b c d e f g h i j k l; do
    [ "$lost" ] || ! python3 -I "$workdir/vol.py" tear "$image" "streams:$stream" 0 || lost=$stream
done
[ "$lost" ] || fail "$name: none"
repair
for stream in a b c d e f g h i j k l; do
    if grep -q "^event 66 [0-9a-f]* 0 -1 .streams:$stream\$" "$workdir/fix.txt"; then
        "$driver" --cat "$image" "/streams:$stream" >/dev/null 2>&1 && fail "$name: $stream is still there"
    else
        "$driver" --cat "$image" "/streams:$stream" 2>/dev/null | cmp -s - "$workdir/blocks/one" || fail "$name: $stream"
    fi
done
grep -q '^event 66 ' "$workdir/fix.txt" || fail "$name: $(cat "$workdir/fix.txt")"

name='record of another file'
cp "$base" "$image"
python3 -I "$workdir/vol.py" give "$image" data 1 other
repair
same data 900 "$second"
same other 900

# Nothing of the file is written if the lost part does not fit.
name='no space'
cp "$base" "$image"
python3 -I "$workdir/vol.py" grow "$image" data
"$driver" --check "$image" --fix >"$workdir/fix.txt" 2>&1 && fail "$name: accepted"
grep -q '^event 6[56] ' "$workdir/fix.txt" && fail "$name: $(cat "$workdir/fix.txt")"
[ "$(python3 -I "$workdir/vol.py" pieces "$image" data)" = "$(python3 -I "$workdir/vol.py" pieces "$base" data)" ] ||
    fail "$name: the file was changed"

# The list does not name the last record, or names it twice: nothing is lost.
for command in unlist twice; do
    for file in data other holes; do
        name="$command $file"
        cp "$base" "$image"
        python3 -I "$workdir/vol.py" $command "$image" $file
        repair
        grep -q '^event 6[456] ' "$workdir/fix.txt" && fail "$name: $(cat "$workdir/fix.txt")"
        grep -q '^event 68 ' "$workdir/fix.txt" || fail "$name: $(cat "$workdir/fix.txt")"
        same data 900
        same other 900
        same holes 900
    done
done

# a stop after a write: the first ones, then a sample (LOST_PARTS_STEP=1 takes all); the result is always the same
stops=0
cp "$base" "$workdir/torn.ntfs"
python3 -I "$workdir/vol.py" tear "$workdir/torn.ntfs" data 1 "$tail"
python3 -I "$workdir/vol.py" tear "$workdir/torn.ntfs" other 0
python3 -I "$workdir/vol.py" tear "$workdir/torn.ntfs" holes 1
holes=$(python3 -I "$workdir/vol.py" pieces "$base" holes | cut -d ' ' -f 2)
writes=0
while :; do
    name="stop after $writes writes"
    cp "$workdir/torn.ntfs" "$image"
    status=0
    LD_PRELOAD="$cut${LD_PRELOAD:+:$LD_PRELOAD}" CUT_AFTER_WRITES=$writes "$driver" --check "$image" --fix >/dev/null 2>&1 || status=$?
    [ "$status" = 99 ] || break
    repair
    same data 900 "$second" "$last"
    same other 0
    same holes 900 "$holes"
    if [ "$writes" -lt 8 ]; then writes=$((writes + 1)); else writes=$((writes + ${LOST_PARTS_STEP:-31})); fi
    stops=$((stops + 1))
done
[ "$status" = 0 ] || fail "$name: status $status"
[ "$stops" -ge 5 ] || fail "only $stops stops"
echo "lost parts smoke passed, $stops stops"
