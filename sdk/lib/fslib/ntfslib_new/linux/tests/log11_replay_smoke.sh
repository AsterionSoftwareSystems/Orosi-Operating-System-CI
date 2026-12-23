#!/bin/sh
# An open LFS 1.1 log is replayed when all of it can be read, also when its
# last page exists only as a tail copy; otherwise the volume is read-only.
set -eu

driver=$1
mkntfs=$2
ntfsinfo=$3

workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-log11.XXXXXX")
trap 'rm -rf "$workdir"' EXIT HUP INT TERM

blank="$workdir/blank.ntfs"
truncate -s 32M "$blank"
"$mkntfs" -F -Q -q "$blank" >/dev/null 2>&1
offset=$("$ntfsinfo" -f -v -i 2 "$blank" 2>/dev/null | awk '/Runlist:/ { getline; print $2; exit }')
cluster=$("$ntfsinfo" -f -m "$blank" 2>/dev/null | awk '/Cluster Size:/ { print $3; exit }')

cat > "$workdir/log11.py" <<'PY'
import struct, sys
command, image, lcn, cluster = sys.argv[1], sys.argv[2], int(sys.argv[3], 16), int(sys.argv[4])
page, seqbits, target = 4096, 44, 5000     # target: a free cluster in the middle of the volume
def lsn(offset): return (2 << (64 - seqbits)) | (offset >> 3)
def seal(p, count_at):
    struct.pack_into('<HH', p, 4, count_at, page // 512 + 1)
    struct.pack_into('<H', p, count_at, 7)
    for i in range(page // 512):
        end = (i + 1) * 512 - 2
        p[count_at + 2 + 2 * i:count_at + 4 + 2 * i] = p[end:end + 2]
        struct.pack_into('<H', p, end, 7)
    return p
def restart_page(checkpoint, current):
    p = bytearray(page)
    p[0:4] = b'RSTR'
    struct.pack_into('<IIHHH', p, 0x10, page, page, 0x30, 1, 1)
    struct.pack_into('<QHHHHIHHQIHH', p, 0x30, current, 1, 0xffff, 0, 0, seqbits, 0xe0, 0x40,
                     2 * 1024 * 1024, 0, 0x30, 0x40)
    struct.pack_into('<QQHHH', p, 0x70, checkpoint, checkpoint, 0xffff, 0xffff, 0)
    struct.pack_into('<I8s', p, 0x70 + 0x1c, 8, 'NTFS'.encode('utf-16le'))
    return seal(p, 0x1e)
def record(this, kind, data):
    return struct.pack('<QQQIHHIIH6x', this, 0, 0, len(data), 0, 0, kind, 0, 0) + data
def record_page(data, last, last_end, next_free, flags=1):
    p = bytearray(page)
    p[0:4] = b'RCRD'
    struct.pack_into('<QIHHH6xQ', p, 8, last, flags, 1, 1, next_free, last_end)
    p[0x40:0x40 + len(data)] = data
    return seal(p, 0x28)
if command == 'check':
    with open(image, 'rb') as f:
        f.seek(target * cluster)
        sys.exit(f.read(4) != b'\xe0\x1f\0\0')
first = 4 * page + 0x40
crossing = command in ('crossing', 'crossing-lost', 'start-in-tail', 'fragment')
restart = struct.pack('<II', 1, 0).ljust(0xf40 if crossing else 0x40, b'\0')
second = first + 0x30 + len(restart)
checkpoint = record(lsn(first), 2, restart)
bits = struct.pack('<II', 5, 8)
change = record(lsn(second), 1,
                struct.pack('<12HQQ', 0x15, 0, 0x28, len(bits), 0x28, 0, 0, 1, 0, 0, 0, 0, 0, target) + bits)
if crossing:
    # the change starts in page 4 and ends in page 5, which is only in the tail copy
    stream = checkpoint + change
    room = page - 0x40
    home = record_page(stream[:room], lsn(second), lsn(first), 0x40 + len(checkpoint))
    rest = stream[room:]
    assert rest
    tail = record_page(rest, 5 * page, lsn(second), (0x40 + len(rest) + 7) & ~7)
else:
    home = record_page(checkpoint, lsn(first), lsn(first), 0x40 + len(checkpoint))
    tail = record_page(checkpoint + change, 4 * page, lsn(second), 0x40 + len(checkpoint + change))
after = b'\xff' * page
if command == 'start-in-tail':
    # page 4 is newer in its tail copy, where the change starts; page 5 is in place
    after = record_page(rest, lsn(second), lsn(second), (0x40 + len(rest) + 7) & ~7)
    tail = record_page(stream[:room], 4 * page, lsn(first), 0x40 + len(checkpoint))
    home = record_page(checkpoint, lsn(first), lsn(first), 0x40 + len(checkpoint))
if command == 'fragment':
    # no record ends in the tail copy, and its home page is left from the round before
    tail = record_page(rest, 5 * page, 0, 0x40, 0)
    after = record_page(rest, lsn(second) - (1 << (64 - seqbits)), lsn(second) - (1 << (64 - seqbits)),
                        (0x40 + len(rest) + 7) & ~7)
if command.endswith('-lost'):
    tail = bytearray(b'\xff' * page)
if command == 'tail-ahead':
    # the tail copy says it ends later than the last record that can be read
    tail = record_page(checkpoint, 4 * page, lsn(second), 0x40 + len(checkpoint))
current = lsn(second) if command.endswith('-lost') else lsn(first)
with open(image, 'r+b') as f:
    f.seek(lcn * cluster)
    f.write(restart_page(lsn(first), current) * 2 + b'\xff' * page + tail + home + after)
PY

run() {
    image="$workdir/$1.ntfs"
    cp "$blank" "$image"
    python3 "$workdir/log11.py" "$1" "$image" "$offset" "$cluster"
    result=$("$driver" --recover "$image" 2>/dev/null || true)
    [ "$result" = "$2" ] || { echo "$1: $result, expected $2"; exit 1; }
    if [ "$2" = writable ]; then
        python3 "$workdir/log11.py" check "$image" "$offset" "$cluster" ||
            { echo "$1: the logged change was not redone"; exit 1; }
        result=$("$driver" --recover "$image" 2>/dev/null || true)
        [ "$result" = writable ] || { echo "$1: $result at the second mount"; exit 1; }
    elif python3 "$workdir/log11.py" check "$image" "$offset" "$cluster"; then
        echo "$1: written to although the log is not complete"; exit 1
    fi
}

run tail writable
run crossing writable
run start-in-tail writable
run tail-lost read-only
run fragment read-only
run crossing-lost read-only
run tail-ahead read-only

echo "LFS 1.1 replay smoke passed"
