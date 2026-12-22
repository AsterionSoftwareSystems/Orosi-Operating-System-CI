#!/bin/sh
# Deletes never leave a linked index block without entries, and a delete cut
# at any write loses no other name and stays repairable.
set -eu

frontend=$1
mkntfs=$2
cut_writes=$3
names=100
workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-empty-leaf.XXXXXX")
trap 'rm -r -- "$workdir"' EXIT HUP INT TERM

name() { printf 'a-rather-long-name-to-fill-the-index-blocks-soon-%04d' "$1"; }
clean() { "$frontend" --check "$1" | grep -q 'errors=0$'; }
fail() { echo "empty_index_leaf: $*" >&2; exit 1; }
live() { "$frontend" --list "$1" /d | grep -o 'a-rather-long-name[^ ]*' | sort; }

truncate -s 16M "$workdir/base"
"$mkntfs" -F -Q -q "$workdir/base" >/dev/null 2>&1
"$frontend" --create-dir "$workdir/base" /d >/dev/null
index=0
while test "$index" -lt "$names"; do
    "$frontend" --create-file "$workdir/base" "/d/$(name "$index")" >/dev/null
    index=$((index + 1))
done
clean "$workdir/base" || fail "the volume is not clean before the test"

cuts=0
for order in first middle last; do
    cp "$workdir/base" "$workdir/image"
    index=0
    while test "$index" -lt "$names"; do
        case $order in
            first) number=$index ;;
            last) number=$((names - 1 - index)) ;;
            middle) number=$(((names / 2 + index) % names)) ;;
        esac
        victim=$(name "$number")
        if test "$index" -lt 30; then
            live "$workdir/image" | grep -v "^$victim\$" >"$workdir/expected"
            writes=0
            while :; do
                cp "$workdir/image" "$workdir/cut"
                status=0
                CUT_AFTER_WRITES=$writes LD_PRELOAD=$cut_writes \
                    "$frontend" --remove "$workdir/cut" "/d/$victim" >/dev/null 2>&1 || status=$?
                test "$status" -eq 99 || break
                live "$workdir/cut" | uniq >"$workdir/names"
                test -z "$(comm -23 "$workdir/expected" "$workdir/names")" ||
                    fail "$order: delete $index cut after $writes writes lost a name"
                "$frontend" --check "$workdir/cut" --fix >/dev/null || true
                clean "$workdir/cut" || fail "$order: delete $index cut after $writes writes was not repaired"
                live "$workdir/cut" >"$workdir/names"
                test -z "$(comm -23 "$workdir/expected" "$workdir/names")" ||
                    fail "$order: the repair of delete $index cut after $writes writes lost a name"
                cuts=$((cuts + 1))
                writes=$((writes + 1))
            done
            test "$status" -eq 0 || fail "$order: delete $index failed with $status"
        fi
        "$frontend" --remove "$workdir/image" "/d/$victim" >/dev/null
        clean "$workdir/image" || fail "$order: the volume is not clean after delete $index"
        index=$((index + 1))
    done
done
test "$cuts" -gt 100 || fail "only $cuts cuts, the preload library did not work"
echo "empty index leaf: 3 delete orders, $cuts cuts, no name lost"
