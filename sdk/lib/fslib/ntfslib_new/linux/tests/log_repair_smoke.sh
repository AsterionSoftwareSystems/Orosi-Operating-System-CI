#!/bin/sh
# A log whose replay stops at half written records: the mount only reports the volume, the check applies
# all other changes and repairs it, also after a stop at any write.
set -eu

driver=$1
mkntfs=$2
ntfscp=$3
ntfscat=$4
cut=$5

workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-logrepair.XXXXXX")
trap 'rm -rf "$workdir"' EXIT HUP INT TERM

base="$workdir/base.ntfs"
truncate -s 16M "$base"
"$mkntfs" -F -Q -q -c 4096 "$base" >/dev/null 2>&1
"$driver" --create-dir "$base" /folder >/dev/null
head -c 8192 /dev/zero | tr '\0' o >"$workdir/data"
"$ntfscp" -f -q "$base" "$workdir/data" /before
printf small >"$workdir/data"
"$ntfscp" -f -q "$base" "$workdir/data" /after
for number in 0 1 2 3 4 5 6 7 8 9; do
    printf 'old content %s' "$number" >"$workdir/data"
    "$ntfscp" -f -q "$base" "$workdir/data" "/file$number"
done
number=10
while [ "$number" -lt 50 ]; do
    "$ntfscp" -f -q "$base" "$workdir/data" "/folder/a-longer-name-to-fill-the-index-$number"
    number=$((number + 1))
done

cat >"$workdir/log.py" <<'PY'
import re
import struct
import sys

PAGE, SEQBITS = 4096, 44
command, path = sys.argv[1:3]
with open(path, 'rb') as f:
    img = bytearray(f.read())
cluster = struct.unpack_from('<H', img, 11)[0] * img[13]
mft = struct.unpack_from('<Q', img, 0x30)[0] * cluster


def lsn(offset):
    return (2 << (64 - SEQBITS)) | (offset >> 3)


def seal(p, count_at):
    struct.pack_into('<HH', p, 4, count_at, len(p) // 512 + 1)
    struct.pack_into('<H', p, count_at, 7)
    for i in range(len(p) // 512):
        end = (i + 1) * 512 - 2
        p[count_at + 2 + 2 * i:count_at + 4 + 2 * i] = p[end:end + 2]
        struct.pack_into('<H', p, end, 7)
    return p


def plain(offset, size):
    p = bytearray(img[offset:offset + size])
    usa = struct.unpack_from('<H', p, 4)[0]
    for i in range(size // 512):
        end = (i + 1) * 512 - 2
        p[end:end + 2] = p[usa + 2 + 2 * i:usa + 4 + 2 * i]
    return p


def attributes(r):
    p = struct.unpack_from('<H', r, 20)[0]
    while struct.unpack_from('<I', r, p)[0] != 0xffffffff:
        yield struct.unpack_from('<I', r, p)[0], p
        p += struct.unpack_from('<I', r, p + 4)[0]


records, blocks = {}, []
number = 24
while img[mft + number * 1024:mft + number * 1024 + 4] == b'FILE':
    r = plain(mft + number * 1024, 1024)
    for kind, p in attributes(r):
        if kind == 0x30:
            v = p + struct.unpack_from('<H', r, p + 20)[0]
            records[r[v + 66:v + 66 + 2 * r[v + 64]].decode('utf-16le')] = number
    number += 1
r = plain(mft + 2048, 1024)
run = next(p + struct.unpack_from('<H', r, p + 32)[0] for kind, p in attributes(r) if kind == 0x80)
n, o = r[run] & 15, r[run] >> 4
log = int.from_bytes(r[run + 1 + n:run + 1 + n + o], 'little', signed=True) * cluster
for offset in range(0, len(img) - cluster, cluster):
    if img[offset:offset + 4] == b'INDX' and 'a-longer'.encode('utf-16le') in img[offset:offset + 4096]:
        blocks.append(offset)

if command == 'tear':
    for name in sys.argv[3:]:
        offset = blocks[0] if name == 'index' else mft + (int(name) if name.isdigit() else records[name]) * 1024
        img[offset + 510] ^= 0x5a
elif command == 'log':
    stream = b''
    first = 4 * PAGE + 0x40

    def add(kind, data, transaction=0):
        global stream, last
        data += b'\0' * (-len(data) % 8)
        last = lsn(first + len(stream))
        stream += struct.pack('<QQQIHHIIH6x', last, 0, 0, len(data), 0, 0, kind, transaction, 0) + data

    def change(operation, offset, data, at=0, inner=0):
        data = bytes(data)
        add(1, struct.pack('<12HQQ', operation, 0, 0x28, len(data), 0x28, len(data), 0, 1, at, inner,
                           offset % cluster // 512, 0, 0, offset // cluster) + data)

    add(2, struct.pack('<II', 1, 0).ljust(0x40, b'\0'))
    for i in range(10):
        offset = mft + records['file%d' % i] * 1024
        r = plain(offset, 1024)
        p = next(p for kind, p in attributes(r) if kind == 0x80)
        if i == 9:
            # The log holds this record completely, and then one more change to it.
            change(0x02, offset, r)
        change(0x07, offset, b'new', p, struct.unpack_from('<H', r, p + 20)[0])
    # The clusters of the file "before" now belong to the file "after", whose record the log holds completely.
    old = plain(mft + records['before'] * 1024, 1024)
    new = plain(mft + records['after'] * 1024, 1024)
    p = next(p for kind, p in attributes(old) if kind == 0x80)
    data = old[p:p + struct.unpack_from('<I', old, p + 4)[0]]
    n, o = data[0x40] & 15, data[0x40] >> 4
    lcn = int.from_bytes(data[0x41 + n:0x41 + n + o], 'little', signed=True)
    img[lcn * cluster:lcn * cluster + 8192] = b'n' * 8192
    p = next(p for kind, p in attributes(new) if kind == 0x80)
    end = p + len(data)
    new[p:end + 8] = data + b'\xff\xff\xff\xff\0\0\0\0'
    struct.pack_into('<I', new, 0x18, end + 8)
    change(0x02, mft + records['after'] * 1024, new[:end + 8])
    # A new time in an index entry: file name attribute at 0x10 in the entry, last access at 0x20 in the name.
    b = plain(blocks[0], 4096)
    entry = 0x18 + struct.unpack_from('<I', b, 0x18)[0]
    change(0x14, blocks[0], b[entry + 0x18:entry + 0x18 + 0x38], entry, 0)
    if 'undo' in sys.argv[3:]:
        # A change whose transaction never ended: replayed, and then taken back
        offset = mft + records['file8'] * 1024
        r = plain(offset, 1024)
        p = next(p for kind, p in attributes(r) if kind == 0x80)
        add(1, struct.pack('<12HQQ', 0x07, 0x07, 0x28, 3, 0x30, 3, 0, 1, p, struct.unpack_from('<H', r, p + 20)[0],
                           offset % cluster // 512, 0, 0, offset // cluster) + b'bad'.ljust(8, b'\0') + b'new', 0x18)
    assert len(stream) <= PAGE - 0x40

    p = bytearray(PAGE)
    p[0:4] = b'RCRD'
    struct.pack_into('<QIHHH6xQ', p, 8, last, 1, 1, 1, 0x40 + len(stream), last)
    p[0x40:0x40 + len(stream)] = stream
    page = seal(p, 0x28)
    p = bytearray(PAGE)
    p[0:4] = b'RSTR'
    struct.pack_into('<IIHHH', p, 0x10, PAGE, PAGE, 0x30, 1, 1)
    struct.pack_into('<QHHHHIHHQIHH', p, 0x30, last, 1, 0xffff, 0, 0, SEQBITS, 0xe0, 0x40, 2 * 1024 * 1024, 0, 0x30, 0x40)
    struct.pack_into('<QQHHH', p, 0x70, lsn(first), lsn(first), 0xffff, 0xffff, 0)
    struct.pack_into('<I8s', p, 0x70 + 0x1c, 8, 'NTFS'.encode('utf-16le'))
    restart = seal(p, 0x1e)
    img[log:log + 5 * PAGE] = restart * 2 + b'\xff' * 2 * PAGE + page
elif command == 'extend':
    # Moves the stream $Bad of $BadClus to record 16, as a long run list would.
    base, extension = plain(mft + 8 * 1024, 1024), plain(mft + 12 * 1024, 1024)
    parts = [bytes(base[p:p + struct.unpack_from('<I', base, p + 4)[0]]) for kind, p in attributes(base)]
    start = struct.unpack_from('<H', base, 20)[0]
    entries = b''
    for part in parts:
        name = part[struct.unpack_from('<H', part, 10)[0]:][:2 * part[9]]
        size = (0x1a + len(name) + 7) & ~7
        entry = struct.pack('<IHBBQQH', struct.unpack_from('<I', part)[0], size, part[9], 0x1a, 0,
                            16 | 16 << 48 if name else 8 | 8 << 48,
                            struct.unpack_from('<H', part, 14)[0])
        entries += (entry + name).ljust(size, b'\0')
    moved = next(part for part in parts if part[9])
    parts.remove(moved)
    parts.insert(1, struct.pack('<IIBBHHHIHH', 0x20, 24 + len(entries), 0, 0, 24, 0, 100, len(entries), 24, 0) + entries)
    for number, record, content in ((8, base, parts), (16, extension, [moved])):
        begin = struct.unpack_from('<H', record, 20)[0]
        content = b''.join(content) + b'\xff\xff\xff\xff\0\0\0\0'
        record[begin:] = content.ljust(1024 - begin, b'\0')
        struct.pack_into('<I', record, 24, begin + len(content))
        struct.pack_into('<H', record, 40, 101)
        if number == 16:
            struct.pack_into('<HHH', record, 16, 16, 0, begin)
            if struct.unpack_from('<H', record, 4)[0] >= 48:
                struct.pack_into('<I', record, 44, 16)
            struct.pack_into('<H', record, 22, 1)
            struct.pack_into('<Q', record, 32, 8 | 8 << 48)
        img[mft + number * 1024:mft + number * 1024 + 1024] = seal(record, struct.unpack_from('<H', record, 4)[0])
    r = plain(mft, 1024)
    p = next(p for kind, p in attributes(r) if kind == 0xb0)
    p += struct.unpack_from('<H', r, p + 32)[0]
    n, o = r[p] & 15, r[p] >> 4
    img[int.from_bytes(r[p + 1 + n:p + 1 + n + o], 'little', signed=True) * cluster + 2] |= 1
elif command == 'zero':
    img[mft + int(sys.argv[3]) * 1024:mft + int(sys.argv[3]) * 1024 + 1024] = bytes(1024)
elif command == 'number':
    print(records[sys.argv[3]], struct.unpack_from('<H', img, mft + records[sys.argv[3]] * 1024 + 16)[0])
elif command == 'free':
    # Sound, not in use, and with the next sequence number
    r = img[mft + int(sys.argv[3]) * 1024:mft + int(sys.argv[3]) * 1024 + 1024]
    usa = struct.unpack_from('<H', r, 4)[0]
    sound = r[:4] == b'FILE' and all(r[i * 512 + 510:i * 512 + 512] == r[usa:usa + 2] for i in range(2))
    sys.exit(not (sound and not r[22] & 1 and struct.unpack_from('<H', r, 16)[0] == int(sys.argv[4]) + 1))
elif command == 'missize':
    # The record says it is larger than it is; its fixup stays sound
    struct.pack_into('<I', img, mft + records[sys.argv[3]] * 1024 + 28, 2048)
elif command == 'clear-bit':
    # The bitmap of $MFT says that the record is free
    at = next(p for kind, p in attributes(plain(mft, 1024)) if kind == 0xb0) + mft
    run = at + struct.unpack_from('<H', img, at + 32)[0]
    start = run + 1 + (img[run] & 15)
    first = int.from_bytes(img[start:start + (img[run] >> 4)], 'little') * cluster
    img[first + records[sys.argv[3]] // 8] &= ~(1 << records[sys.argv[3]] % 8)
elif command == 'where':
    print('%d-%d' % (log, log + 2 * PAGE))
elif command == 'damage-page':
    # Older than the other one, or not readable
    offset = log + int(sys.argv[3]) * PAGE
    if sys.argv[4] == 'older':
        for at in (offset + 0x30, offset + 0x70, offset + 0x78):
            struct.pack_into('<Q', img, at, struct.unpack_from('<Q', img, at)[0] - 8)
    else:
        img[offset + 1022] ^= 0x5a
elif command == 'mark':
    for page in sys.argv[3:]:
        img[log + int(page) * PAGE:log + int(page) * PAGE + 4] = b'CHKD'
elif command == 'foreign':
    offset = mft + records[sys.argv[3]] * 1024
    img[offset:offset + 4] = b'XXXX'
with open(path, 'wb') as f:
    f.write(img)
PY

fail() { echo "$1"; exit 1; }

# state <image> <expected>: what a mount reports; it must not write to a volume that needs the check
state() {
    cp "$1" "$workdir/before"
    result=$("$driver" --reports-dirty "$1" 2>/dev/null || true)
    [ "$result" = "$2" ] || fail "$name: a mount reports '$result', expected $2"
    cmp -s "$1" "$workdir/before" || fail "$name: a mount wrote to the volume"
}

# contents <image> <torn names>: every other file has the content from the log
contents() {
    for number in 0 1 2 3 4 5 6 7 8 9; do
        case " $2 " in
            *" file$number "*) [ "$number" = 9 ] || continue ;;
        esac
        [ "$("$ntfscat" "$1" "/file$number")" = "new content $number" ] || fail "$name: file$number"
    done
    "$ntfscat" "$1" /after | cmp -s - "$workdir/reused" || fail "$name: the file that got the clusters"
    number=10
    while [ "$number" -lt 50 ]; do
        [ "$("$ntfscat" "$1" "/folder/a-longer-name-to-fill-the-index-$number")" = 'old content 9' ] ||
            fail "$name: /folder file $number"
        number=$((number + 1))
    done
}

finish() {
    "$driver" --check "$1" --fix >"$workdir/fix.txt" 2>&1 || fail "$name: $(cat "$workdir/fix.txt")"
    cp "$1" "$workdir/done"
    "$driver" --check "$1" --fix >"$workdir/again.txt" 2>&1 || fail "$name: second check"
    cmp -s "$1" "$workdir/done" || fail "$name: the second check wrote again"
    contents "$1" "$2"
}

head -c 8192 /dev/zero | tr '\0' n >"$workdir/reused"
cp "$base" "$workdir/undo.ntfs"
python3 -I "$workdir/log.py" log "$workdir/undo.ntfs" undo
python3 -I "$workdir/log.py" tear "$workdir/undo.ntfs" before
python3 -I "$workdir/log.py" log "$base"
image="$workdir/image.ntfs"

python3 -I "$workdir/log.py" tear "$base" before

name=whole
cp "$base" "$image"
finish "$image" ""
grep -q '^event 55 ' "$workdir/fix.txt" && fail "$name: changes left out"

# torn records, changes left out
while read -r count torn; do
    name="torn $torn"
    cp "$base" "$image"
    python3 -I "$workdir/log.py" tear "$image" $torn
    [ "$count" = 0 ] || state "$image" dirty
    finish "$image" "$torn"
    if [ "$count" = 0 ]; then
        grep -q '^event 55 ' "$workdir/fix.txt" && fail "$name: changes left out"
    else
        grep -q "^event 55 $count 0\$" "$workdir/fix.txt" || fail "$name: $(cat "$workdir/fix.txt")"
    fi
done <<'LIST'
1 file0
1 file4
0 file9
1 index
2 file1 file8
3 file0 file5 index
1 file3 file9
LIST

# The freed record holds nothing of the old file: Windows reads it when it uses the record again.
name='freed record'
record=$(python3 -I "$workdir/log.py" number "$workdir/base.ntfs" file4)
cp "$base" "$image"
python3 -I "$workdir/log.py" tear "$image" file4
finish "$image" file4
python3 -I "$workdir/log.py" free "$image" $record || fail "$name: not a sound free record"

# The same for a record that can be read, but is damaged.
name='freed readable record'
cp "$base" "$image"
finish "$image" ""
python3 -I "$workdir/log.py" missize "$image" file4
finish "$image" file4
python3 -I "$workdir/log.py" free "$image" $record || fail "$name: not a sound free record"

# An older check left torn records like this: free in the bitmap, but still marked as in use.
name='torn free record'
cp "$base" "$image"
finish "$image" ""
python3 -I "$workdir/log.py" tear "$image" file4
python3 -I "$workdir/log.py" clear-bit "$image" file4
finish "$image" file4
python3 -I "$workdir/log.py" free "$image" $record || fail "$name: not a sound free record"

# a record that was never torn by a power cut: the log points to the wrong place
name=foreign
cp "$base" "$image"
python3 -I "$workdir/log.py" foreign "$image" file4
state "$image" clean
cp "$image" "$workdir/before"
"$driver" --check "$image" --fix >/dev/null 2>&1 && fail "$name: accepted"
cmp -s "$image" "$workdir/before" || fail "$name: the check wrote to the volume"

# Without a sound record of every system file nothing may be repaired: the volume stays as it is.
for number in 0 1 2 3 4 5 6 7 8 9 10 11; do
    name="record $number"
    cp "$base" "$image"
    python3 -I "$workdir/log.py" tear "$image" "$number" file0
    cp "$image" "$workdir/before"
    result=$("$driver" --reports-dirty "$image" 2>/dev/null || true)
    [ "$result" != dirty ] || fail "$name: a mount asks for the check"
    "$driver" --check "$image" --fix >/dev/null 2>&1 && fail "$name: accepted"
    cmp -s "$image" "$workdir/before" || fail "$name: the check wrote to the volume"
done

name=whole
cp "$base" "$image"
finish "$image" ""
cp "$image" "$workdir/closed.ntfs"
for number in 1 4 5 6 7 8 9 10 11; do
    name="record $number, no log"
    cp "$workdir/closed.ntfs" "$image"
    python3 -I "$workdir/log.py" tear "$image" "$number"
    cp "$image" "$workdir/before"
    "$driver" --check "$image" --fix >/dev/null 2>&1 && fail "$name: accepted"
    cmp -s "$image" "$workdir/before" || fail "$name: the check wrote to the volume"
done

cp "$base" "$workdir/torn.ntfs"
python3 -I "$workdir/log.py" tear "$workdir/torn.ntfs" file0 file5 index
for from in closed torn; do
    name="record 11, zero, $from"
    cp "$workdir/$from.ntfs" "$image"
    python3 -I "$workdir/log.py" zero "$image" 11
    cp "$image" "$workdir/before"
    "$driver" --check "$image" --fix >/dev/null 2>&1 && fail "$name: accepted"
    cmp -s "$image" "$workdir/before" || fail "$name: the check wrote to the volume"
done

name=extension
cp "$workdir/closed.ntfs" "$image"
python3 -I "$workdir/log.py" extend "$image"
cp "$image" "$workdir/before"
"$driver" --check "$image" --fix >"$workdir/fix.txt" 2>&1 || fail "$name: $(cat "$workdir/fix.txt")"
grep -q '^event ' "$workdir/fix.txt" && fail "$name: $(cat "$workdir/fix.txt")"
python3 -I "$workdir/log.py" tear "$image" 16
cp "$image" "$workdir/before"
"$driver" --check "$image" --fix >/dev/null 2>&1 && fail "$name: accepted"
cmp -s "$image" "$workdir/before" || fail "$name: the check wrote to the volume"

# the mark of an interrupted repair, in one page or in both
for pages in 0 1 '0 1'; do
    name="mark $pages"
    cp "$base" "$image"
    python3 -I "$workdir/log.py" mark "$image" $pages
    state "$image" dirty
done

# a stop after a write: the first ones, then a sample (LOG_REPAIR_STEP=1 takes all)
writes=0
stops=0
while :; do
    name="stop after $writes writes"
    cp "$workdir/torn.ntfs" "$image"
    status=0
    LD_PRELOAD="$cut${LD_PRELOAD:+:$LD_PRELOAD}" CUT_AFTER_WRITES=$writes "$driver" --check "$image" --fix >/dev/null 2>&1 || status=$?
    [ "$status" = 99 ] || break
    finish "$image" "file0 file5"
    if [ "$writes" -lt 8 ]; then writes=$((writes + 1)); else writes=$((writes + ${LOG_REPAIR_STEP:-13})); fi
    stops=$((stops + 1))
done
[ "$status" = 0 ] || fail "$name: status $status"
[ "$writes" -gt 10 ] || fail "only $writes writes"

# Every write to the restart pages: stopped before it, after its first sector, and with only the other sectors written.
# With both pages sound, one of them older, and one not readable.
range=$(python3 -I "$workdir/log.py" where "$workdir/torn.ntfs")
for damage in none '0 older' '1 older' '0 unreadable' '1 unreadable'; do
    cp "$workdir/torn.ntfs" "$workdir/pages.ntfs"
    [ "$damage" = none ] || python3 -I "$workdir/log.py" damage-page "$workdir/pages.ntfs" $damage
    for part in none first last; do
        writes=0
        while :; do
            name="restart pages: $damage, write $writes, part $part"
            cp "$workdir/pages.ntfs" "$image"
            status=0
            LD_PRELOAD="$cut${LD_PRELOAD:+:$LD_PRELOAD}" CUT_AFTER_WRITES=$writes CUT_RANGE=$range CUT_PART=$part \
                "$driver" --check "$image" --fix >/dev/null 2>&1 || status=$?
            [ "$status" = 99 ] || break
            finish "$image" "file0 file5"
            writes=$((writes + 1))
            stops=$((stops + 1))
        done
        [ "$status" = 0 ] || fail "$name: status $status"
        [ "$writes" -ge 5 ] || fail "$name: only $writes writes"
    done
done

# The same for a log that is replayed as a whole and then emptied. A mount accepts the volume at every stop.
for damage in none '0 older' '1 older' '0 unreadable' '1 unreadable'; do
    cp "$base" "$workdir/pages.ntfs"
    [ "$damage" = none ] || python3 -I "$workdir/log.py" damage-page "$workdir/pages.ntfs" $damage
    for part in none first last; do
        writes=0
        while :; do
            name="empty the log: $damage, write $writes, part $part"
            cp "$workdir/pages.ntfs" "$image"
            status=0
            LD_PRELOAD="$cut${LD_PRELOAD:+:$LD_PRELOAD}" CUT_AFTER_WRITES=$writes CUT_RANGE=$range CUT_PART=$part \
                "$driver" --check "$image" --fix >/dev/null 2>&1 || status=$?
            [ "$status" = 99 ] || break
            cp "$image" "$workdir/mount.ntfs"
            result=$("$driver" --reports-dirty "$workdir/mount.ntfs" 2>/dev/null || true)
            [ "$result" = clean ] || fail "$name: a mount reports '$result'"
            finish "$image" ""
            writes=$((writes + 1))
            stops=$((stops + 1))
        done
        [ "$status" = 0 ] || fail "$name: status $status"
        [ "$writes" -ge 1 ] || fail "$name: no write"
    done
done
# A change that was taken back. That is written after the log is emptied: a stop between the two leaves the change in
# the file, and the dirty mark, written before, makes the next mount ask for the check.
name='undo'
cp "$workdir/undo.ntfs" "$image"
finish "$image" ""
for part in none first last; do
    writes=0
    while :; do
        name="empty the log after an undo: write $writes, part $part"
        cp "$workdir/undo.ntfs" "$image"
        status=0
        LD_PRELOAD="$cut${LD_PRELOAD:+:$LD_PRELOAD}" CUT_AFTER_WRITES=$writes CUT_RANGE=$range CUT_PART=$part \
            "$driver" --check "$image" --fix >/dev/null 2>&1 || status=$?
        [ "$status" = 99 ] || break
        cp "$image" "$workdir/mount.ntfs"
        result=$("$driver" --reports-dirty "$workdir/mount.ntfs" 2>/dev/null || true)
        [ "$result" = dirty ] || fail "$name: a mount reports '$result'"
        finish "$image" file8
        case "$("$ntfscat" "$image" /file8)" in
            'new content 8'|'bad content 8') ;;
            *) fail "$name: file8" ;;
        esac
        writes=$((writes + 1))
        stops=$((stops + 1))
    done
    [ "$status" = 0 ] || fail "$name: status $status"
    [ "$writes" -ge 3 ] || fail "$name: only $writes writes"
done
echo "log repair smoke passed, $stops stops"
