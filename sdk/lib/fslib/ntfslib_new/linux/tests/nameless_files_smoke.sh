#!/bin/sh
# Files in use whose record has no name: a repair takes the name from the folder entry, or puts the file into found.000
# when there is none. A second name comes back too. Stopped at any write, the next repair ends the same way.
set -eu

driver=$1
mkntfs=$2
cut=$3

workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-nameless.XXXXXX")
trap 'rm -rf "$workdir"' EXIT HUP INT TERM
base="$workdir/base.ntfs"
image="$workdir/volume.ntfs"
name=setup

fail()
{
    echo "$name: $1" >&2
    exit 1
}

# strip <image> <name>[:<links>]...: removes this name from its record, which gets the link count
# unlist <image> <name>...: removes the entry from the root index block
cat >"$workdir/tool.py" <<'PY'
import struct
import sys

with open(sys.argv[2], 'rb') as f:
    img = bytearray(f.read())
cluster = img[13] * 512
mft = struct.unpack_from('<Q', img, 0x30)[0] * cluster


def load(at, size):
    r = bytearray(img[at:at + size])
    usa = struct.unpack_from('<H', r, 4)[0]
    for i in range(1, size // 512 + 1):
        r[i * 512 - 2:i * 512] = r[usa + 2 * i:usa + 2 * i + 2]
    return r


def store(at, r):
    usa = struct.unpack_from('<H', r, 4)[0]
    for i in range(1, len(r) // 512 + 1):
        r[usa + 2 * i:usa + 2 * i + 2] = r[i * 512 - 2:i * 512]
        r[i * 512 - 2:i * 512] = r[usa:usa + 2]
    img[at:at + len(r)] = r


def value(r, at):
    return r[at + 66:at + 66 + 2 * r[at + 64]].decode('utf-16-le')


def strip(wanted, links):
    for number in range(24, 200):
        at = mft + number * 1024
        if img[at:at + 4] != b'FILE' or not img[at + 22] & 1:
            continue
        r = load(at, 1024)
        p = struct.unpack_from('<H', r, 20)[0]
        while struct.unpack_from('<I', r, p)[0] != 0xffffffff:
            kind, length = struct.unpack_from('<II', r, p)
            if kind == 0x30 and value(r, p + 24) == wanted:
                used = struct.unpack_from('<I', r, 24)[0]
                r[p:used] = r[p + length:used] + bytes(length)
                struct.pack_into('<I', r, 24, used - length)
                struct.pack_into('<H', r, 18, links)
                store(at, r)
                return
            p += length
    sys.exit('no ' + wanted)


def unlist(wanted):
    for at in range(0, len(img) - 4096, 4096):
        if img[at:at + 4] != b'INDX':
            continue
        r = load(at, 4096)
        p = 24 + struct.unpack_from('<I', r, 24)[0]
        while not r[p + 12] & 2:
            length = struct.unpack_from('<H', r, p + 8)[0]
            if value(r, p + 16) == wanted:
                end = 24 + struct.unpack_from('<I', r, 28)[0]
                r[p:end] = r[p + length:end] + bytes(length)
                struct.pack_into('<I', r, 28, end - 24 - length)
                store(at, r)
                return
            p += length
    sys.exit('no entry ' + wanted)


for item in sys.argv[3:]:
    if sys.argv[1] == 'strip':
        strip(item.split(':')[0], int(item.split(':')[1]))
    else:
        unlist(item)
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

broken()
{
    "$driver" --check "$image" >"$workdir/check.txt" 2>&1 && fail "accepted"
    cp "$image" "$workdir/broken.ntfs"
}

list() { "$driver" --list "$image" "$1" | sort; }

# The files as they were before
same()
{
    { list /; list /dir0; list /dir1; } >"$workdir/now.txt"
    cmp -s "$workdir/names.txt" "$workdir/now.txt" || fail "names differ: $(diff "$workdir/names.txt" "$workdir/now.txt")"
    data big0.bin
    data big1.bin
}

data()
{
    "$driver" --cat "$image" "/$1" >"$workdir/data.bin" || fail "cannot read $1"
    cmp -s "$workdir/big" "$workdir/data.bin" || fail "$1 has other data"
}

# Names as Windows 11 (26100) gives them, in record order
found()
{
    [ "$(list / | awk '{ print $NF }' | grep -v '^more' | sort | tr '\n' ' ')" = "found.000 keep.txt twice.txt " ] || fail "root: $(list /)"
    { echo 00000000file.chk; echo 00000000_dir.chk; echo 10000000file.chk; echo 10000000_dir.chk
      echo 20000000file.chk; echo 30000000file.chk; } | sort >"$workdir/wanted.txt"
    list /found.000 | awk '{ print $NF }' | sort >"$workdir/now.txt"
    cmp -s "$workdir/wanted.txt" "$workdir/now.txt" || fail "found.000: $(cat "$workdir/now.txt")"
    data found.000/00000000file.chk
    data found.000/20000000file.chk
    [ "$(list /found.000/00000000_dir.chk | wc -l)" = 2 ] || fail "files of the folder"
    [ "$(list /found.000/10000000_dir.chk | wc -l)" = 2 ] || fail "files of the folder"
}

# stops <what>: the repair of broken.ntfs, stopped at each write, then finished
stops=0
stopped()
{
    kind=$name
    writes=0
    while :; do
        name="$kind, stop after $writes writes"
        cp "$workdir/broken.ntfs" "$image"
        status=0
        LD_PRELOAD="$cut${LD_PRELOAD:+:$LD_PRELOAD}" CUT_AFTER_WRITES=$writes \
            "$driver" --check "$image" --fix >/dev/null 2>&1 || status=$?
        [ "$status" = 99 ] || break
        repair
        "$1"
        writes=$((writes + 1))
        stops=$((stops + 1))
    done
    [ "$status" = 0 ] || fail "status $status"
    [ "$writes" -ge 3 ] || fail "only $writes stops"
}

# Each file and folder is found again, wherever it is
kept()
{
    { list /; for folder in $(list / | awk '{ print $NF }' | grep '^found'); do list "/$folder"; done; } >"$workdir/now.txt"
    [ "$(grep -c ' 20000 ' "$workdir/now.txt")" = 2 ] || fail "files: $(cat "$workdir/now.txt")"
    [ "$(grep '^d' "$workdir/now.txt" | grep -vc 'found\.[0-9]*$')" = 2 ] || fail "folders: $(cat "$workdir/now.txt")"
}

truncate -s 32M "$base"
"$mkntfs" -F -Q -q -L NAMELESS "$base" 2>/dev/null
head -c 20000 /dev/urandom >"$workdir/big"
echo text >"$workdir/small"
"$driver" --create-file "$base" /keep.txt >/dev/null
for number in 0 1; do
    "$driver" --create-file "$base" "/big$number.bin" >/dev/null
    "$driver" --write "$base" "/big$number.bin" 0 "$workdir/big" >/dev/null
    "$driver" --create-file "$base" "/empty$number.bin" >/dev/null
    "$driver" --create-dir "$base" "/dir$number" >/dev/null
    for child in 1 2; do
        "$driver" --create-file "$base" "/dir$number/child$child.txt" >/dev/null
        "$driver" --write "$base" "/dir$number/child$child.txt" 0 "$workdir/small" >/dev/null
    done
done
"$driver" --create-file "$base" /twice.txt >/dev/null
"$driver" --link "$base" /twice.txt /second.txt >/dev/null
# Enough entries that the root folder has a block
for number in 0 1 2 3 4 5 6 7; do
    "$driver" --create-file "$base" "/more$number.txt" >/dev/null
done
cp "$base" "$image"
clean
{ list /; list /dir0; list /dir1; } >"$workdir/names.txt"

lost='big0.bin:0 big1.bin:1 empty0.bin:0 empty1.bin:1 dir0:0 dir1:1'

name='names still in the folder'
# shellcheck disable=SC2086
tool strip "$image" $lost
broken
repair
same
stopped same

name='one of two names'
cp "$base" "$image"
tool strip "$image" second.txt:2
broken
repair
same
stopped same

name='a name that was removed'
cp "$base" "$image"
tool strip "$image" second.txt:1
broken
repair
list / | grep -q 'second\.txt' && fail "came back"
list / | grep -q 'twice\.txt' || fail "lost the other name"

name='names in no folder'
cp "$base" "$image"
"$driver" --unlink "$image" /second.txt >/dev/null
# shellcheck disable=SC2086
tool strip "$image" $lost
tool unlist "$image" big0.bin big1.bin empty0.bin empty1.bin dir0 dir1
broken
grep -c 'event 72 ' "$workdir/check.txt" | grep -qx 6 || fail "not all reported"
repair
found
stopped kept

echo "nameless files smoke passed, $stops stops"
