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

# The same delete on a full disk, where the block to the right cannot be
# split: it succeeds, and the volume stays dirty for the check.
left=0
folded=0
delete_full() {
    cp "$workdir/image" "$workdir/full"
    "$frontend" --list "$workdir/full" /d | grep -o '[ak]-[^ ]*' | grep -vx -- "$1" | sort >"$workdir/expected"
    "$frontend" --create-file "$workdir/full" /fill >/dev/null
    offset=0
    for size in 1048576 65536 4096; do
        head -c "$size" /dev/zero >"$workdir/block"
        while "$frontend" --write "$workdir/full" /fill "$offset" "$workdir/block" >/dev/null 2>&1; do
            offset=$((offset + size))
        done
    done
    "$frontend" --track-dirty --remove "$workdir/full" "/d/$1" >/dev/null || fail "$order: delete of $1 failed on a full disk"
    lost "$workdir/full" "delete of $1 on a full disk"
    if clean "$workdir/full"; then
        "$frontend" --check "$workdir/full" | grep -q '^dirty=0 ' || fail "$order: a complete delete of $1 left the volume dirty"
        folded=$((folded + 1))
        return 0
    fi
    left=$((left + 1))
    "$frontend" --check "$workdir/full" | grep -q '^dirty=1 ' || fail "$order: not marked for the check after $1"
    "$frontend" --remove "$workdir/full" /fill >/dev/null
    "$frontend" --check "$workdir/full" --fix >/dev/null || true
    clean "$workdir/full" || fail "$order: not repaired after the delete of $1 on a full disk"
    lost "$workdir/full" "repair after the delete of $1 on a full disk"
}
for number in $(seq 0 "$short"); do
    test "$number" -lt $((short - 3)) || delete_cut "$(key "$number")"
    test "$number" -lt $((short - 3)) || delete_full "$(key "$number")"
    "$frontend" --remove "$workdir/image" "/d/$(key "$number")" >/dev/null
    clean "$workdir/image" || fail "$order: the volume is not clean after delete $number"
done
test "$left" -gt 0 && test "$folded" -gt 0 || fail "full disk: $left blocks left, $folded folded, both must occur"
test "$cuts" -gt 100 || fail "only $cuts cuts, the preload library did not work"
echo "empty index leaf: 4 shapes, $cuts cuts, $left on a full disk, no name lost"
