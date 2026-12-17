"""Write a minimal Thunderbird archive with the release's LDAP patch sites."""

import runpy
import sys
import zipfile
from pathlib import Path

patcher = (
    Path(__file__).resolve().parents[3]
    / "modules/src/thunderbird-ldap-photos.py"
)
patch = runpy.run_path(str(patcher))
with zipfile.ZipFile(sys.argv[1], "w") as archive:
    for name, edits in patch["EDITS"].items():
        if name == patch["LDAP_QUERY"] and sys.argv[2] == "163.0":
            archive.writestr(name, "// Changed upstream code.\n")
        else:
            archive.writestr(name, "\n".join(before for before, _ in edits))
