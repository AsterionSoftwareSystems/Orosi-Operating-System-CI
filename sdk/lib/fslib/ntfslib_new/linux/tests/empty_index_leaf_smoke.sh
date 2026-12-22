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
# Deletes a name from the image, first cut at each write on a copy.
delete_cut() {
    victim=$1
    "$frontend" --list "$workdir/image" /d | grep -o '[ak]-[^ ]*' | grep -vx -- "$victim" | sort >"$workdir/expected"
    writes=0
    while :; do
        cp "$workdir/image" "$workdir/cut"
        status=0
        CUT_AFTER_WRITES=$writes LD_PRELOAD=$cut_writes \
            "$frontend" --remove "$workdir/cut" "/d/$victim" >/dev/null 2>&1 || status=$?
        test "$status" -eq 99 || break
        lost "$workdir/cut" "delete of $victim cut after $writes writes"
        # The repair is cut as well, then runs to its end.
        CUT_AFTER_WRITES=$((writes % 7)) LD_PRELOAD=$cut_writes \
            "$frontend" --check "$workdir/cut" --fix >/dev/null 2>&1 || true
        "$frontend" --check "$workdir/cut" --fix >/dev/null || true
        clean "$workdir/cut" || fail "$order: delete of $victim cut after $writes writes was not repaired"
        lost "$workdir/cut" "repair after the delete of $victim cut after $writes writes"
        cuts=$((cuts + 1))
        writes=$((writes + 1))
    done
    test "$status" -eq 0 || fail "$order: delete of $victim failed with $status"
}
lost() {
    "$frontend" --list "$1" /d | grep -o '[ak]-[^ ]*' | sort -u >"$workdir/names"
    test -z "$(comm -23 "$workdir/expected" "$workdir/names")" || fail "$order: $2 lost a name"
}

for order in first middle last; do
    cp "$workdir/base" "$workdir/image"
    index=0
    while test "$index" -lt "$names"; do
        case $order in
            first) number=$index ;;
            last) number=$((names - 1 - index)) ;;
            middle) number=$(((names / 2 + index) % names)) ;;
        esac
        test "$index" -ge 30 || delete_cut "$(name "$number")"
        "$frontend" --remove "$workdir/image" "/d/$(name "$number")" >/dev/null
        clean "$workdir/image" || fail "$order: the volume is not clean after delete $index"
        index=$((index + 1))
    done
done

# One short key in the root, long names filling the block to its right: no
# key of that block fits the root when the block to the left runs empty.
order=full-neighbour
key() { printf 'k-%02d' "$1"; }
"$mkntfs" -F -Q -q "$workdir/image" >/dev/null 2>&1
"$frontend" --create-dir "$workdir/image" /d >/dev/null
for number in $(seq 0 45); do
    "$frontend" --create-file "$workdir/image" "/d/$(key "$number")" >/dev/null
done
short=45
for number in $(seq 0 18); do
    long=$(printf 'k-x%02d-%057d' "$number" 0)
    "$frontend" --create-file "$workdir/image" "/d/$long" >/dev/null
    for _ in 1 2 3; do
        test "$short" -ge 18 || break
        "$frontend" --remove "$workdir/image" "/d/$(key "$short")" >/dev/null
        short=$((short - 1))
    done
done
clean "$workdir/image" || fail "$order: not clean before the deletes"
for number in $(seq 0 "$short"); do
    test "$number" -lt $((short - 3)) || delete_cut "$(key "$number")"
    "$frontend" --remove "$workdir/image" "/d/$(key "$number")" >/dev/null
    clean "$workdir/image" || fail "$order: the volume is not clean after delete $number"
done
test "$cuts" -gt 100 || fail "only $cuts cuts, the preload library did not work"
echo "empty index leaf: 4 shapes, $cuts cuts, no name lost"
