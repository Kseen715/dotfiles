"""Write a minimal TbSync Exchange add-on, or read back its network code.

tbsync-xpi.py XPI stock|changed   write one with or without the patch sites
tbsync-xpi.py XPI older           write one patched by an older os-rice
tbsync-xpi.py XPI read OUT        copy its network code to OUT
"""

import runpy
import sys
import zipfile
from pathlib import Path

patcher = (
    Path(__file__).resolve().parents[3] / "modules/src/thunderbird-eas-retry.py"
)
patch = runpy.run_path(str(patcher))
if sys.argv[2] == "read":
    with zipfile.ZipFile(sys.argv[1]) as archive:
        Path(sys.argv[3]).write_bytes(archive.read(patch["NETWORK"]))
    sys.exit()

network = "\n".join(before for before, _ in patch["EDITS"])
if sys.argv[2] == "changed":
    network = "// Changed upstream code.\n"
if sys.argv[2] == "older":
    network = patch["patch_network"](network).replace("10_000", "5_000")
with zipfile.ZipFile(sys.argv[1], "w") as archive:
    archive.writestr("manifest.json", "{}\n")
    archive.writestr(patch["NETWORK"], network)
