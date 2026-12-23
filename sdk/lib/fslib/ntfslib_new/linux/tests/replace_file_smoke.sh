#!/bin/sh
# A file replaced by rename: cut at any write, the name opens the old or the
# new content, and one repair leaves a clean volume that has lost neither.
set -eu

frontend=$1
mkntfs=$2
cut_writes=$3
workdir=$(mktemp -d "${TMPDIR:-/tmp}/ntfslib-replace.XXXXXX")
trap 'rm -r -- "$workdir"' EXIT HUP INT TERM

fail() { echo "replace_file: $case_name: $*" >&2; exit 1; }
clean() { "$frontend" --check "$1" | grep -q 'errors=0$'; }
content() { "$frontend" --cat "$1" "$2" 2>/dev/null | head -c 3; }
put() {
    "$frontend" $short --create-file "$1" "$2" >/dev/null
    "$frontend" --write "$1" "$2" 0 "$3" >/dev/null
}

awk 'BEGIN { for (i = 0; i < 3000; i++) printf "OLD" }' >"$workdir/old"
awk 'BEGIN { for (i = 0; i < 5000; i++) printf "NEW" }' >"$workdir/new"
printf OLD >"$workdir/old-small"
printf NEW >"$workdir/new-small"
total=0

# name, short names or not, temporary name, new spelling, size suffix, files in the folder, second link
replace() {
    case_name=$1 short=$2 source=$3 target=$4 size=$5 fill=$6 link=$7
    truncate -s 0 "$workdir/base"
    truncate -s 16M "$workdir/base"
    "$mkntfs" -F -Q -q "$workdir/base" >/dev/null 2>&1
    "$frontend" --create-dir "$workdir/base" /app >/dev/null
    "$frontend" --create-dir "$workdir/base" /tmp >/dev/null
    index=0
    while test "$index" -lt "$fill"; do
        "$frontend" $short --create-file "$workdir/base" "/app/filler-with-a-long-name-$index.dat" >/dev/null
        index=$((index + 1))
    done
    put "$workdir/base" /app/registry.json "$workdir/old$size"
    put "$workdir/base" "$source" "$workdir/new$size"
    test -z "$link" || "$frontend" --link "$workdir/base" /app/registry.json "$link" >/dev/null
    clean "$workdir/base" || fail "not clean before the test"

    writes=0
    while :; do
        cp "$workdir/base" "$workdir/cut"
        status=0
        CUT_AFTER_WRITES=$writes LD_PRELOAD=$cut_writes \
            "$frontend" $short --replace "$workdir/cut" "$source" "$target" >/dev/null 2>&1 || status=$?
        test "$status" -eq 99 || break
        before=$(content "$workdir/cut" "$target")
        case $before in OLD | NEW) ;; *) fail "cut after $writes writes: the name does not open" ;; esac
        "$frontend" --check "$workdir/cut" --fix >/dev/null || true
        clean "$workdir/cut" || fail "cut after $writes writes: not repaired"
        after=$(content "$workdir/cut" "$target")
        test "$after" = "$before" || fail "cut after $writes writes: the repair changed the file"
        test "$after" = NEW || test "$(content "$workdir/cut" "$source")" = NEW ||
            fail "cut after $writes writes: the new content is lost"
        test -z "$link" || test "$(content "$workdir/cut" "$link")" = OLD ||
            fail "cut after $writes writes: the second link lost its file"
        writes=$((writes + 1))
    done
    test "$status" -eq 0 || fail "failed with $status"
    test "$writes" -gt 3 || fail "only $writes cuts, the preload library did not work"
    clean "$workdir/cut" || fail "not clean after the replace"
    test "$(content "$workdir/cut" "$target")" = NEW || fail "the name does not open the new file"
    test -z "$(content "$workdir/cut" "$source")" || fail "the temporary name is still there"
    test -z "$link" || test "$(content "$workdir/cut" "$link")" = OLD || fail "the second link lost its file"
    total=$((total + writes))
}

replace plain "" /app/registry.json.tmp /app/registry.json "" 0 ""
replace small "" /app/registry.json.tmp /app/registry.json -small 0 ""
replace short-names --short-names /app/registry.json.tmp-1 /app/registry.json "" 0 ""
replace large-folder --short-names /app/zz-registry.json.tmp /app/registry.json "" 90 ""
replace other-folder --short-names /tmp/registry.json.tmp-1 /app/registry.json "" 0 ""
replace second-link "" /app/registry.json.tmp /app/registry.json "" 0 /tmp/link.json
replace new-spelling --short-names /app/registry.json.tmp-1 /app/REGISTRY.json "" 0 ""
echo "replace file: 7 cases, $total cuts, the name always opened"
