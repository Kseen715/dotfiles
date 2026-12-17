#!/bin/sh
# test/lint.sh - lint for the harness (§9) and the code style (AGENTS.md).
# Every lib/, module, runner and bootstrap file must parse under `dash -n`
# (busybox ash compat) and, when available, pass `shellcheck -s sh`. C must
# match .clang-format, Python must pass ruff (ruff.toml), no line runs past
# 80 columns but a long string literal, and no file holds an em dash or a
# middle dot. zsh rc.d layers are checked with `zsh -n` when zsh is present.
set -eu
HERE=$(cd -- "$(dirname -- "$0")" && pwd)
OSR_ROOT=$(cd -- "$HERE/.." && pwd)
REPO=$(cd -- "$OSR_ROOT/.." && pwd)

SH_CHECKER=$(command -v dash || command -v sh)
FAILED=0

# Same palette as the installer, same §3 auto-degrade (TTY + NO_COLOR). It
# comes from the core, which is where that decision lives now; a checkout that
# has never been built lints in plain text rather than refusing to lint.
OSR_RED=''; OSR_GREEN=''; OSR_YELLOW=''; OSR_CYAN=''; OSR_DIM=''; OSR_NC=''
if [ -x "$OSR_ROOT/build/osr" ]; then
    eval "$("$OSR_ROOT/build/osr" ui vars 2>/dev/null || :)"
fi
sec()    { printf '%b%s%b\n' "$OSR_CYAN" "$*" "$OSR_NC"; }
p_ok()   { printf '  %bok%b   %s\n' "$OSR_GREEN" "$OSR_NC" "$*"; }
p_warn() { printf '  %bWARN%b %s\n' "$OSR_YELLOW" "$OSR_NC" "$*"; }
p_fail() { printf '  %bFAIL%b %s\n' "$OSR_RED" "$OSR_NC" "$*" >&2; }

sec "POSIX sh syntax ($SH_CHECKER -n):"
SH_FILES="$OSR_ROOT/install.sh $OSR_ROOT/wallpaper.sh $OSR_ROOT/osr"
SH_FILES="$SH_FILES $(find "$OSR_ROOT/lib" "$OSR_ROOT/modules" \
    "$OSR_ROOT/test" -name '*.sh' 2>/dev/null)"
for f in $SH_FILES; do
    if "$SH_CHECKER" -n "$f" 2>/dev/null; then
        p_ok "${f#"$REPO"/}"
    else
        p_fail "${f#"$REPO"/}"
        "$SH_CHECKER" -n "$f" || true
        FAILED=1
    fi
done

if command -v shellcheck >/dev/null 2>&1; then
    # Excluded codes are structural false positives for this codebase, not
    # findings to fix: SC1090/SC1091 dynamic sources; SC1003 the ASCII spinner
    # frames '|/-\'; SC1087 `$var[` inside a bracket-expression regex (sh has
    # no arrays); SC2016 the single-quoted in-container script in matrix.sh;
    # SC2034 vars a sourced lib reads (NO_COLOR, OSR_*); SC2044 find loops over
    # repo-controlled paths; SC2015 the `grep -q X && ok || fail` test idiom;
    # SC2329 module stubs called indirectly by the code under test; SC2163
    # lib/detect.sh's `export $*` over a caller-supplied list of names.
    SC_EXCLUDE=SC1090,SC1091,SC1003,SC1087,SC2016,SC2034,SC2044,SC2015
    SC_EXCLUDE=$SC_EXCLUDE,SC2329,SC2163
    sec "shellcheck -s sh:"
    for f in $SH_FILES; do
        if shellcheck -s sh -e "$SC_EXCLUDE" "$f" >/dev/null 2>&1; then
            p_ok "${f#"$REPO"/}"
        else
            p_warn "${f#"$REPO"/} (shellcheck findings)"
        fi
    done
else
    p_warn "shellcheck: not installed - skipping"
fi

# Every first-party C file; .clang-format-ignore skips the vendored ones.
C_FILES="$OSR_ROOT/osr.c $OSR_ROOT/nob.c $OSR_ROOT/nob89.h"
C_FILES="$C_FILES $(find "$OSR_ROOT/lib" "$OSR_ROOT/modules" "$OSR_ROOT/test" \
    -path "$OSR_ROOT/modules/src" -prune -o \
    \( -name '*.c' -o -name '*.h' \) -print)"

if command -v clang-format >/dev/null 2>&1; then
    sec "clang-format (.clang-format):"
    # shellcheck disable=SC2086  # intentional word-split into a file list
    if clang-format --dry-run --Werror $C_FILES; then
        p_ok "(C sources match .clang-format)"
    else
        p_fail "unformatted C above: clang-format -i <file>"
        FAILED=1
    fi
else
    p_warn "clang-format: not installed - skipping"
fi

# The formatter keeps code within 80 columns but leaves comments and string
# literals whole. A comment wraps by hand; a literal of 20 characters or more
# may run past, so its text stays one grep away (the Linux checkpatch rule).
sec "line length (80 columns, C and sh):"
_len_awk='
function longest(line,   i, c, q, n, best) {
    gsub(/\\./, "xx", line)
    q = ""; n = 0; best = 0
    for (i = 1; i <= length(line); i++) {
        c = substr(line, i, 1)
        if (q == "" && (c == "\"" || c == "\047")) { q = c; n = 0 }
        else if (c == q) { if (n > best) best = n; q = "" }
        else if (q != "") n++
    }
    return best
}
length > 80 {
    t = $0
    sub(/^[ \t]+/, "", t)
    if (FILENAME ~ /\.[ch]$/) comment = (t ~ /^(\/\*|\*)/)
    else comment = (t ~ /^#/)
    if (comment || longest($0) < 20)
        printf "  FAIL %s:%d: over 80 columns\n", FILENAME, FNR
}'
# shellcheck disable=SC2086  # intentional word-split into a file list
_long=$(awk "$_len_awk" $C_FILES $SH_FILES)
if [ -n "$_long" ]; then
    printf '%s\n' "$_long" >&2
    FAILED=1
else
    p_ok "(no line past 80 columns but a long string literal)"
fi

if command -v ruff >/dev/null 2>&1; then
    sec "ruff (ruff.toml):"
    if (cd "$OSR_ROOT" && ruff check -q . && ruff format -q --check .); then
        p_ok "(Python checked and formatted)"
    else
        p_fail "see above: ruff format . && ruff check --fix ."
        FAILED=1
    fi
else
    p_warn "ruff: not installed - skipping"
fi

sec "no em dashes or middle dots (AGENTS.md):"
_dashes=$(find "$OSR_ROOT" \( -path "$OSR_ROOT/build" -o -name __pycache__ \
    -o -path "$OSR_ROOT/.cache" \) -prune -o -type f \
    ! -path "$OSR_ROOT/thirdparty/*.h" ! -path "$OSR_ROOT/nob.h" \
    -exec grep -nI -e "$(printf '\342\200\224')" -e "$(printf '\302\267')" \
    {} + 2>/dev/null) || :
if [ -n "$_dashes" ]; then
    printf '%s\n' "$_dashes" >&2
    p_fail "use a comma, colon, period or a plain hyphen instead"
    FAILED=1
else
    p_ok "(none)"
fi

# ASCII-only program output (D-2): every byte the installer writes to the
# terminal must be 7-bit ASCII so barebone TERM/locales never mangle it into
# mojibake. Comments are exempt (prose may use section signs and em-dashes), so
# comment lines are skipped and any high byte (0x80-0xFF) on a code line is
# flagged. LC_ALL=C keeps the byte class portable across gawk/mawk/busybox awk.
#
# The C tier is scanned too, and that is not symmetry for its own sake: the
# program IS C now, and while this check covered only .sh files
# lib/wallpaper_front.c printed an em dash and a section sign in its help text
# for as long as it existed. A rule enforced over the tier the code left is not
# enforced at all.
#
# For C, `//`-comments and whole-line block comments are skipped the same way;
# an escaped high byte inside a string (\342\200\224) is caught by the octal
# check below, because that is how a port carries one across without ever
# typing a non-ASCII character.
sec "ASCII-only program output (non-comment lines):"
# Scope: the installer program (lib + modules + runners), not the test harness
# (matrix.sh legitimately keeps em-dashes in trailing comments).
ASCII_FILES="$OSR_ROOT/install.sh $OSR_ROOT/osr $OSR_ROOT/wallpaper.sh"
ASCII_FILES="$ASCII_FILES $(find "$OSR_ROOT/lib" "$OSR_ROOT/modules" \
    \( -name '*.sh' -o -name '*.c' -o -name '*.h' \) 2>/dev/null)"
ASCII_FILES="$ASCII_FILES $OSR_ROOT/osr.c"
# shellcheck disable=SC2086  # intentional word-split into a file list
# What is scanned is the STRING LITERALS, not the whole line. Most of the high
# bytes in this tree are section signs in a trailing `/* ... */` after real
# code, and those are prose -- D-2 governs what the program writes, not what it
# documents. A quoted string is where terminal output actually comes from, and
# looking only inside quotes needs no cross-line comment state to get right.
_ascii_awk='
function quoted(line,   out, i, c, n, instr) {
    out = ""; instr = 0; i = 1; n = length(line)
    while (i <= n) {
        c = substr(line, i, 1)
        if (instr) {
            if (c == "\\") { out = out substr(line, i, 2); i += 2; continue }
            if (c == "\"") { instr = 0; i++; continue }
            out = out c; i++
            continue
        }
        if (c == "\"") { instr = 1 }
        i++
    }
    return out
}
/^[[:space:]]*#/ { next }
{
    lit = quoted($0)
    if (lit ~ /[\200-\377]/) {
        printf "  FAIL %s:%d: %s\n", FILENAME, FNR, $0
        next
    }
    # ...and the escaped form: a high byte written as an octal escape reaches
    # the terminal exactly as if it had been typed, which is how a port carries
    # one across without anyone typing a non-ASCII character. ESC and SUB are
    # ASCII, and are what the palette and a PNG magic legitimately use.
    gsub(/\\033/, "", lit)
    gsub(/\\032/, "", lit)
    if (lit ~ /\\3[0-7][0-7]/) printf "  FAIL %s:%d: %s\n", FILENAME, FNR, $0
}'
# shellcheck disable=SC2086  # intentional word-split into a file list
_ascii_hits=$(LC_ALL=C awk "$_ascii_awk" $ASCII_FILES) || {
    p_fail "ASCII scan could not run (see awk error above)"
    FAILED=1
}
# `osr -h` prints the front end's header comment, which the scan above skips
# as a comment.
_ascii_esc=$(sed -n '/^[^#]/q; 2,$p' "$OSR_ROOT/osr" |
    LC_ALL=C grep -n '[^ -~]' | sed 's/^/  FAIL osr -h: line /')
if [ -n "$_ascii_hits$_ascii_esc" ]; then
    [ -z "$_ascii_hits" ] || printf '%s\n' "$_ascii_hits" >&2
    [ -z "$_ascii_esc" ]  || printf '%s\n' "$_ascii_esc" >&2
    FAILED=1
else
    p_ok "(no non-ASCII bytes in program output, shell or C)"
fi

# Every module declares which display server it supports on its first line, so
# `grep -l '^# session: wayland' modules/*.sh` answers "what breaks if I move
# this rice to X11" without reading 97 files. Enforced, because a marker that is
# only usually there is not something a rice author can rely on.
# sh_module_count -- how many .sh modules are left. Zero since the port finished
# (DESIGN §11a), and an unmatched glob must count as zero rather than print an
# `ls` error: these two checks are what would catch a .sh module coming back.
sh_module_count() {
    _n=0
    for _f in "$OSR_ROOT"/modules/*.sh; do [ -f "$_f" ] && _n=$((_n + 1)); done
    printf '%s' "$_n"
}

sec "module session markers (# session: x11 | wayland | x11+wayland):"
_marker_bad=""
for f in "$OSR_ROOT"/modules/*.sh; do
    [ -f "$f" ] || continue
    case "$(head -n 1 "$f")" in
        "# session: x11"|"# session: wayland"|"# session: x11+wayland") ;;
        *) _marker_bad="$_marker_bad ${f#"$REPO"/}" ;;
    esac
done
if [ -n "$_marker_bad" ]; then
    for f in $_marker_bad; do p_fail "$f: missing or invalid '# session:' first line"; done
    FAILED=1
else
    p_ok "(all $(sh_module_count) modules declare a session)"
fi

# Every shell module is legacy: the C tier (modules/<name>.c + lib/modules.c) is
# where a module belongs, and the marker is what makes the remaining work
# countable - `grep -c '^# legacy:' modules/*.sh` only ever goes down. Enforced
# for the same reason `# session:` is: a marker that is only usually there
# answers no question. See DESIGN §11a.
sec "module legacy markers (# legacy: sh, every .sh module):"
_legacy_bad=""
for f in "$OSR_ROOT"/modules/*.sh; do
    [ -f "$f" ] || continue
    # Header block only (the leading run of comment lines), so a `# legacy:`
    # mentioned in prose further down is not mistaken for the marker.
    sed -n '/^#/!q;p' "$f" | grep -q '^# legacy: sh' \
        || _legacy_bad="$_legacy_bad ${f#"$REPO"/}"
done
if [ -n "$_legacy_bad" ]; then
    for f in $_legacy_bad; do p_fail "$f: missing '# legacy: sh' marker (DESIGN §11a)"; done
    FAILED=1
else
    p_ok "(all $(sh_module_count) shell modules marked legacy)"
fi

# The converse: a module that HAS been ported must not leave the .sh behind, or
# `osr module has` silently prefers the C one and the stale script rots unread.
# The frozen reference lives at test/ref/<name>_sh_ref.sh instead.
sec "no .sh shadowing a C module:"
_shadow=""
for _m in $("${OSR_BIN:-$OSR_ROOT/build/osr}" module list 2>/dev/null); do
    [ -f "$OSR_ROOT/modules/$_m.sh" ] && _shadow="$_shadow $_m"
done
if [ -n "$_shadow" ]; then
    for _m in $_shadow; do
        p_fail "modules/$_m.sh shadows the C module - freeze it at test/ref/${_m}_sh_ref.sh and delete it"
    done
    FAILED=1
else
    p_ok "(every C module owns its name alone)"
fi

if command -v zsh >/dev/null 2>&1; then
    sec "zsh -n (rc.d + theme layers):"
    # Templates too: a placeholder always sits inside a quoted value, so a
    # *.zsh.tmpl is valid zsh before substitution as well as after (§6b).
    for f in $(find "$REPO/zsh" "$OSR_ROOT/themes" \
        -name '*.zsh' -o -name '*.zsh.tmpl' 2>/dev/null); do
        if zsh -n "$f" 2>/dev/null; then
            p_ok "${f#"$REPO"/}"
        else
            p_fail "${f#"$REPO"/}"
            FAILED=1
        fi
    done
else
    p_warn "zsh: not installed - skipping zsh -n"
fi

if [ "$FAILED" -eq 0 ]; then
    printf '%blint: PASS%b\n' "$OSR_GREEN" "$OSR_NC"
else
    printf '%blint: FAIL%b\n' "$OSR_RED" "$OSR_NC" >&2
    exit 1
fi
