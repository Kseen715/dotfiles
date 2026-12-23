#!/bin/sh
# test/glibc.sh - does each module's glibc need still match its release? A
# vendor's next build may ask for a newer glibc than the OSR_NEED row says.
#
#   sh test/glibc.sh                  every module below, four at a time
#   sh test/glibc.sh telegram ...     these modules
#   sh test/glibc.sh -f <path>...     only measure files or directories
#
# Downloads each release into $TMPDIR (all of them are several GB, DataGrip
# alone is over 1 GB) and reads the newest GLIBC_ version its binaries import.
# Needs curl, tar and binutils. Exit 1 when a row is not what was measured.
set -eu
OSR_ROOT=$(cd -- "$(dirname -- "$0")/.." && pwd)
ARCH=$(uname -m)

# newest_glibc PATH... - the newest glibc version imported by any ELF file
# there; objdump passes over every other file.
newest_glibc() {
    find "$@" -type f -exec objdump -T {} + 2>/dev/null |
        sed -n 's/.*\*UND\*.*(\{0,1\}GLIBC_\([0-9][0-9.]*\).*/\1/p' |
        sort -Vu | tail -n 1
}

# latest_tag REPO - the newest release tag, from where GitHub redirects.
latest_tag() {
    basename "$(curl -fsSLI -o /dev/null -w '%{url_effective}' \
        "https://github.com/$1/releases/latest")"
}

# release_url MODULE - the Linux asset of its OSR_RELEASE row, as a tarball.
release_url() {
    sed -n '/^OSR_RELEASE(/,/)$/p' "$OSR_ROOT/modules/$1.c" | tr '\n' ' ' |
        awk -F'"' '{ print $4, $8 }' | {
        read -r _repo _asset
        _tag=$(latest_tag "$_repo")
        printf 'https://github.com/%s/releases/download/%s/%s\n' \
            "$_repo" "$_tag" "$_asset" |
            sed "s/{version}/${_tag#v}/; s/{arch}/$ARCH/; s/{pkg}/.tar.gz/"
    }
}

# url_of MODULE - where its newest release is.
url_of() {
    _yandex=https://repo.yandex.ru/yandex-browser/deb
    case "$1" in
        telegram) echo https://telegram.org/dl/desktop/linux ;;
        datagrip) echo 'https://download.jetbrains.com/product?code=DG&latest&distribution=linux' ;;
        yandex-browser)
            curl -fsSL "$_yandex/dists/stable/main/binary-amd64/Packages" |
                awk -v base="$_yandex" '
                    /^Package:/ { ours = $2 == "yandex-browser-stable" }
                    ours && /^Filename:/ { print base "/" $2; exit }'
            ;;
        *) release_url "$1" ;;
    esac
}

# unpack FILE DIR - a tarball, or the data of a .deb.
unpack() {
    if [ "$(head -c 7 "$1")" = '!<arch>' ]; then
        _data=$(ar t "$1" | grep '^data\.tar')
        ar p "$1" "$_data" >"$1.data"
        tar -xf "$1.data" -C "$2"
    else
        tar -xf "$1" -C "$2"
    fi
}

# check MODULE - measure its release against its row.
check() {
    _row=$(sed -n 's/^OSR_NEED("glibc", ">=", "\([0-9.]*\)".*/\1/p' \
        "$OSR_ROOT/modules/$1.c")
    [ -n "$_row" ] || { echo "?    $1: it has no glibc row"; return 1; }
    TMP=$(mktemp -d)
    trap 'rm -rf "$TMP"' EXIT HUP INT TERM

    mkdir "$TMP/tree"
    _url=$(url_of "$1")
    if ! curl -fsSL --retry 2 -o "$TMP/file" "$_url" ||
        ! unpack "$TMP/file" "$TMP/tree"; then
        echo "?    $1: could not fetch $_url"
        return 1
    fi
    _have=$(newest_glibc "$TMP/tree")
    if [ "$_have" = "$_row" ]; then
        echo "OK   $1: $_row"
    else
        echo "NOK  $1: the row says $_row, the release needs ${_have:-none}"
        return 1
    fi
}

if [ "${1:-}" = -f ]; then
    shift
    newest_glibc "$@"
elif [ $# -eq 1 ]; then
    check "$1"
else
    # amnezia-vpn is left out: its release is an installer that unpacks itself,
    # so install it and measure /opt/AmneziaVPN with -f.
    if [ $# -gt 0 ]; then
        printf '%s\n' "$@"
    else
        grep -l '^OSR_NEED("glibc"' "$OSR_ROOT"/modules/*.c |
            sed 's|.*/||; s|\.c$||' | grep -v '^amnezia-vpn$'
    fi | xargs -n 1 -P 4 sh "$0"
fi
