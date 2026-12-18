# Vendored third-party sources

Everything in this directory is upstream code. Refreshing a dependency means
replacing the files and updating the record below, so a diff against upstream
stays meaningful.

## How a library is carried

- **One header per library**, made by `amalgamate_<name>.py` (shared
  machinery in `amalgamate_lib.py`). Including it declares the API; exactly
  one unit, `lib/<name>.c`, defines `<NAME>_IMPLEMENTATION` and holds the
  code.
- **Never edit a header by hand.** Every local change lives in its script, so
  a version bump stays a re-run rather than a merge. The script's docstring
  has the refresh commands, and the comment it writes at the top of the
  header lists what it changed.
- **C89.** The scripts rewrite upstream's `//` comments and `inline`, so
  every unit builds at `-std=c89` like the rest of the tree. All but
  `lib/yaml.c` build at `-w`: upstream's warnings are upstream's to fix, and
  `yaml.h` is included tree-wide (`nob.c`'s `vendored_src`). The archive
  decoders are checked with `gcc`, `i686-w64-mingw32-gcc` and
  `x86_64-w64-mingw32-gcc`.
- **Why they exist at all:** the Windows XP tier and a minimal POSIX box may
  have no TLS 1.2, no `tar`, `unzip`, `7z` or `zstd`, so the binary carries
  its own. `lib/archive.c` is the one door to the decoders.

## bearssl.h -- BearSSL 0.6

* Upstream: <https://bearssl.org/> (Thomas Pornin), MIT licence, reproduced in
  the header comment of `bearssl.h`.
* Tarball: <https://bearssl.org/bearssl-0.6.tar.gz>,
  sha256 `6705bba1714961b41a728dfc5debbe348d2966c117649392f8c8139efc83ff14`.
  Upstream publishes no checksum of its own; the hash above is of the tarball
  fetched on 2026-09-07, so a later refresh is a deliberate change rather
  than a silent one.
* Taken: `inc/` and `src/`. `amalgamate_bearssl.py` does not use
  `amalgamate_lib.py`: it carries BearSSL-specific surgery.
* Why: Windows XP's schannel tops out at TLS 1.0, so WinINet cannot complete
  a handshake with any host worth fetching from today. BearSSL is the TLS 1.2
  stack `lib/tls.c` speaks over a raw WinSock socket on that tier. Modern
  Windows keeps using WinINet.
* Build note: the one extension left is `unsigned __int128`, which
  `src/inner.h` turns on for itself on 64-bit gcc/clang and which the 32-bit
  XP tier never reaches.

## bzip2.h -- bzip2 1.0.8

* Upstream: <https://sourceware.org/bzip2/> (Julian Seward), BSD-like licence,
  reproduced in the header comment of `bzip2.h`.
* Tarball: <https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz>,
  sha256 `ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269`,
  matching upstream's published hash.
* Taken: the seven library sources and `bzlib.h`. The compressor is carried
  even though nothing here compresses: `bzlib.c` holds both halves of the
  public API, so removing one would mean forking upstream's file rather than
  configuring it.
* Why: `lib/archive.c` opens `.tar.bz2` without a system `tar` or `bunzip2`.

## cacert.pem -- Mozilla CA bundle

* Upstream: <https://curl.se/ca/cacert.pem> (curl's extract of Mozilla's
  root store), dated 2026-08-13, 121 roots.
* sha256 `f66dff1bdf8f96060b8177976f8b7d9254bc89bc4db933d769f7384d28480bc9`,
  matching <https://curl.se/ca/cacert.pem.sha256> as published.
* Why: BearSSL ships no trust store, and XP's own root store is long expired,
  so the bundle travels with the binary: `nob` turns this file into a byte
  array (`build/cacert_pem.c`) and `lib/tls.c` decodes it into trust anchors
  at first use. Refreshing trust is a file swap plus a rebuild.

## lzmasdk.h -- LZMA SDK 25.01 decoders

* Upstream: <https://www.7-zip.org/sdk.html> (Igor Pavlov), public domain,
  reproduced in the header comment of `lzmasdk.h`.
* Tarball: <https://www.7-zip.org/a/lzma2501.7z>,
  sha256 `cbc3babd589d971e45971d787ff100be8aaa5eab15b2694497ec3e447009e1f2`.
  Upstream publishes no checksum of its own; the hash above is of the archive
  fetched on 2026-09-09.
* Taken: the decode half of `C/`: the object list of `C/Util/7z/makefile.gcc`
  (upstream's own minimal 7z extractor) plus the xz side (`Xz.c`, `XzDec.c`,
  `XzIn.c`, `XzCrc64.c`) and the two units they share. Nothing that
  compresses is carried, and neither is any `*Opt.c`: those reach for
  SSE/SHA-NI intrinsics the 32-bit XP tier has no CPU for. The plain C paths
  are selected by `Z7_CRC_NUM_TABLES` / `Z7_CRC64_NUM_TABLES` in the header's
  prologue.
* Why: `lib/archive.c` opens 7z and xz, and through xz most of the `.tar.xz`
  downloads `lib/build.c` fetches. XP has no `tar.exe` and no `7z`.
* Limit carried as-is: `7zDec.c` decodes a BCJ2 folder only in its
  four-coder form, so a two-coder BCJ2 archive is refused with "decoder
  doesn't support this archive".

## miniz.h -- miniz 3.0.2

* Upstream: <https://github.com/richgel999/miniz> (Rich Geldreich et al), MIT
  licence, reproduced in `miniz.h` in upstream's own header comment.
* Release zip, sha256
  `ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5`,
  fetched 2026-09-09:
  <https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip>.
  It is upstream's own amalgamation, so `amalgamate_miniz.py` has little to
  do.
* Taken: `miniz.c` and `miniz.h`. `MINIZ_NO_DEFLATE_APIS` and
  `MINIZ_NO_ZLIB_APIS` are set in the header's prologue: the compressor and
  the zip writer go, and so does the zlib compatibility layer, which would
  otherwise `#define crc32` over anything else in the program.
* Why: `lib/archive.c` opens `.zip` (Nerd Fonts, and the Windows downloads
  `lib/build.c` fetches) where XP has no `unzip` and no PowerShell new enough
  for `Expand-Archive`.
* Build note: upstream's large-file I/O path needs `_LARGEFILE64_SOURCE`,
  which strict C89 does not define, so the reader uses plain
  `fopen`/`fseeko` and says so with a `#pragma message` at build time.
  Nothing this tree downloads is a 2 GB zip.

## rar.h -- libarchive 3.8.1 RAR3 + RAR5 readers

* Upstream: <https://github.com/libarchive/libarchive> (Tim Kientzle et al),
  BSD-2-Clause, reproduced at the top of `rar.h`.
* Tarball, sha256
  `bde832a5e3344dc723cfe9cc37f8e54bde04565bfe6f136bc1bd31ab352e9fab`,
  fetched 2026-09-09:
  <https://github.com/libarchive/libarchive/releases/download/v3.8.1/libarchive-3.8.1.tar.gz>.
* Taken: `archive_read_support_format_rar.c` and `..._rar5.c` (the two
  readers) plus what they call: `archive_ppmd7.c`, `archive_blake2s_ref.c`,
  `archive_blake2sp_ref.c` and `archive_time.c`, and libarchive's own
  internal headers that those sources include. The internal headers come
  along verbatim, so `struct archive_read` and the format descriptor the
  readers fill in are upstream's own definitions and a version bump cannot
  drift from them. Nothing else of libarchive is here: no writers, no
  filters, no other formats, no `archive_entry` implementation, no locale
  layer.
* Why: RAR is the one format in `lib/archive.c`'s list with no public-domain
  or MIT decoder to vendor. The reference unrar source is C++ and its licence
  forbids reimplementing the compression, which leaves libarchive's
  clean-room readers as the only option that is both C and redistributable.
* The shim: the two readers expect libarchive's read stack under them, and
  `lib/rar_shim.c` is that stack: a buffered reader over a `FILE *` behind
  `__archive_read_ahead` / `_consume` / `_seek`, a small
  `struct archive_entry` of our own, and the string-conversion object RAR3
  needs to say which encoding a member name arrived in. It also defines the
  osr-facing API (`lib/rar_shim.h`), so no part of libarchive's own API leaks
  past it. One contract worth naming, because getting it wrong corrupts data
  silently: a pointer handed out by `__archive_read_ahead` stays valid across
  `__archive_read_consume`. The RAR3 bit reader keeps `br->next_in` pointing
  into that buffer while it consumes what it has already read, so the shim
  advances a cursor on consume and compacts only inside a read-ahead.
  Deliberately unsupported: multi-volume sets and encrypted archives.
* `archive_platform.h` is not carried (it `#error`s without a generated
  `config.h`), so the script's prologue supplies the few things the sources
  take from it (the `ARCHIVE_ERRNO_*` codes, the `__LA_*` attribute
  spellings). `HAVE_ZLIB_H` stays off, which makes `archive_crc32.h` supply
  its own `crc32()`; the readers need no compression library at all. The one
  C99 spelling upstream uses (`lldiv` in `archive_time.c`) is rewritten to
  plain `int64_t` division, which truncates identically.
* Build note: `lib/rar_shim.c` builds at `-std=c89 -pedantic -Wall` with no
  warnings. Verified against libarchive's own 67 non-encrypted RAR fixtures:
  35 read to completion, and every one of the other 32 is a fixture
  upstream's own tests document as invalid, a multi-volume continuation
  part, or encrypted. Extracted bytes are identical to `7z`'s, and the whole
  corpus runs clean under `-fsanitize=address,undefined`.

## yaml.h -- LibYAML 0.2.5

* Upstream: <https://github.com/yaml/libyaml>, MIT licence, reproduced in
  the header comment of `yaml.h`.
* Tarball: <https://github.com/yaml/libyaml/releases/download/0.2.5/yaml-0.2.5.tar.gz>.
* Taken: the public header and the eight source files.
* Why: `lib/state.c` reads `~/.config/osr/state.yaml` through it.

## zstd.h -- Zstandard 1.5.7 decompressor

* Upstream: <https://github.com/facebook/zstd> (Yann Collet, Meta), BSD-2 /
  GPL-2 dual licence, reproduced in the header comment of `zstd.h`.
* Tarball, sha256
  `eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3`,
  matching upstream's published hash:
  <https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz>.
* Taken: `lib/common/` and `lib/decompress/` (ten sources) plus `zstd.h` and
  `zstd_errors.h`. `ZSTD_DISABLE_ASM` is set in the header's prologue:
  upstream's Huffman decoder ships a hand-written x86-64 assembly path, and
  one amalgamated C header cannot carry a `.S` file.
  `ZSTD_STATIC_LINKING_ONLY` is set there too: the decompressor's own sources
  are built out of types (`ZSTD_customMem`, `ZSTD_FrameHeader`,
  `ZSTD_format_e`) that `zstd.h` only declares under that macro.
* Why: `.tar.zst` is what a growing number of the releases `lib/build.c`
  fetches ship as, and no tier this targets has a `zstd` binary.
* Build note: `lib/common/zstd_deps.h` deliberately carries no include guard
  and hands out a different piece of itself at each `#include`, chosen by
  `ZSTD_DEPS_NEED_*` macros the includer sets first, so the script names it
  in its `repeat` set and re-expands it at every include site the way the
  preprocessor would.
