# Code style

Code should be pristine, look-first: human-readable, human-editable,
human-expandable.

- Lines are at most 80 columns. The one exception is a string literal of 20
  characters or more: the formatter never splits it, so its text stays one
  grep away. Wrap a prose string by hand at a natural break.
- A function fits in 40 lines. Longer is an exception (up to 120-150 lines,
  more only when it must be) and says why in a comment at the top of its body:
  `/* Over 40 lines: <reason> */` in C, `# Over 40 lines: <reason>` in sh and
  Python.
- Separate the logical blocks of a function with an empty line, e.g.
  detecting the facts → empty line → installing the packages → empty line →
  copying the layers → empty line → enabling the service.
- A block used in several files moves into its own module in `lib/` (a
  helper in `lib/module.h` or `lib/common.h`), called by each.
- Comments say why the code is written this way, only where it does something
  unusual for common code; never what the code does, and never its history
  (what a file used to be, which port it came from: git keeps that). The code
  itself is self-explanatory. Keep it DRY.
- Constants and shared variables go at the top of the file, under the
  includes, where possible.
- No em dashes and no middle dots (U+00B7) anywhere: code, comments, program
  output, docs, commits. Use a comma, colon or period; a regular hyphen (-)
  is allowed where needed.

## C89

`lib/`, `modules/` and `osr.c` are C89 + POSIX, and C89 + Win32 for the
Windows XP tier. `CODE_STYLE.md` has the rules: declarations at the top of a
block, `/* */` comments only, no C99 syntax, the options-struct pattern in
place of named arguments, the macro policy. `nob.c` is build tooling and may
use C99; `nob89.h` is its C89 fallback.

The default compiler (tcc) prints no warnings. Check a change with gcc too:
`CC=gcc ./build/nob test` builds with `-std=c89 -pedantic -Wall -Wextra`,
and a new warning outside `thirdparty/` is a finding.

## Formatters and linters

Configured to the rules above; `sh test/lint.sh` fails on unformatted code.

- C: clang-format 23 with `.clang-format` (80 columns, 4 spaces, braces on
  the same line, includes never reordered: feature macros come before system
  headers). `clang-format -i <files>`. `.clang-format-ignore` lists the
  vendored and upstream-shaped files, which keep their own style. Other
  clang-format versions lay out some constructs differently. It does not
  reflow comments or split strings: wrap those by hand.
- Python: ruff with `ruff.toml` (80 columns, target py38: `modules/src/*.py`
  runs on the riced machine's Python). `ruff format .`, `ruff check --fix .`.
  E501 is off: the long lines are patch text matched byte for byte.
- Shell: POSIX sh, checked by `dash -n` and shellcheck; `test/lint.sh` lists
  the excluded codes and why. No formatter: wrap by hand.
- `test/lint.sh` also checks the 80 columns of C and sh, ASCII-only program
  output and the em dash ban.

## Changing code

- Behavior stays exactly as it was unless the task says otherwise: run
  `./build/nob test` and `sh test/lint.sh` after changes.
- Tests are the record of behavior: when refactoring, change only their
  formatting and references to code that moved, not what they check.
- A file os-rice owns is compared whole on the next run (`osr_install_file`
  in `lib/module.h`, `modules/swap.c`): changing its text, even a
  `# managed by os-rice` header, rewrites it once on every machine already
  riced.

## Project map

- `README.md`: what os-rice does, `osr` and its commands, rices and themes.
- `DESIGN.md`: the rationale, cited as `§N` in comments. `CODE_STYLE.md`:
  the C89 rules.
- `osr`: the POSIX sh front end and barebone bootstrap; `osr.ps1`/`osr.bat`
  the same on Windows. `osr.c`: the command table of the C core.
- `nob.c`: the build system (`./build/nob`, `./build/nob test`); everything it
  builds lands in `build/`. The `Makefile` only forwards to it.
- `lib/`: the core. `lib/module.h` is the API a module calls;
  `lib/pkgmap/` and `lib/servicemap/` translate package and service names
  per manager and init.
- `modules/<name>.c`: one module each, `int osrm_<name>(void)`, registered
  in `lib/modules.c`. `modules/src/`: payloads built on the target machine.
  `modules/WINDOWS.md`: the `win-` modules.
- `rices/<name>/rice.list`: what a rice installs. `themes/<name>/`: its
  palette, wallpapers and theme-owned config layers.
- `test/unit_c/`: the C unit tests, run by `./build/nob test`.
  `test/lint.sh`: the checks above. `test/matrix.sh`: the install run in
  distro containers. `test/xp.sh`: the Windows XP import check.
- `thirdparty/`: vendored single-header libraries and the scripts that
  amalgamate them; `thirdparty/VENDOR.md` says why each is there.
