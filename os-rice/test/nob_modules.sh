#!/bin/sh
# nob refuses a tree whose modules need each other in a loop, or need a module
# that does not exist: the C core follows those rows without checking again.
set -eu

ROOT=$(cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT HUP INT TERM

mkdir "$TMP/modules"
for f in nob.c nob.h nob89.h; do ln -s "$ROOT/$f" "$TMP/$f"; done

# module <name> <what it needs>
module() {
    printf 'OSR_MODULE("%s", %s, OSR_POSIX, NOT_THEMABLE)\n' "$1" "$1" \
        >"$TMP/modules/$1.c"
    printf 'OSR_NEED("module", "==", "%s", NEED_WARN)\n' "$2" \
        >>"$TMP/modules/$1.c"
}

# refused <message> -- nob fails on the tree and says so.
refused() {
    if (cd "$TMP" && "$ROOT/build/nob") >"$TMP/out" 2>&1; then
        printf 'nob accepted a tree it should refuse: %s\n' "$1" >&2
        exit 1
    fi
    grep -q "$1" "$TMP/out" || { cat "$TMP/out" >&2; exit 1; }
}

module aa bb
module bb cc
module cc aa
refused 'in a loop: aa -> bb -> cc -> aa'

module cc cc
refused 'in a loop: .*cc -> cc'

module cc nosuch
refused "there is no module called 'nosuch'"

printf 'nob module tests passed\n'
