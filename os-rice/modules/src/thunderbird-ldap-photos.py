#!/usr/bin/env python3
"""Build a patched omni.ja for Thunderbird's live LDAP address book."""

import argparse
import os
from pathlib import Path
import shutil
import zipfile


LDAP_QUERY = "modules/LDAPDirectoryQuery.sys.mjs"

PHOTO_READ = """      let bytes;
      try {
        const value = msg.getBinaryValues(attr)?.[0]?.get();
        if (!value || value.length < 8 || value.length > 256 * 1024) {
          continue;
        }
        bytes = Uint8Array.from(value);
      } catch {
        continue;
      }
"""

LEGACY_PHOTO_READ = """      const bytes = msg.getBinaryValues(attr)?.[0]?.get();
      if (!bytes || bytes.length < 8 || bytes.length > 256 * 1024) {
        continue;
      }
"""

LDAP_PHOTO = (
    """    // Keep directory photos on the search result card for the address book UI.
    for (const attr of ["thumbnailPhoto", "jpegPhoto"]) {
"""
    + PHOTO_READ
    + """
      let mime;
      if (bytes[0] == 0xff && bytes[1] == 0xd8 && bytes[2] == 0xff) {
        mime = "image/jpeg";
      } else if ([137, 80, 78, 71, 13, 10, 26, 10].every((b, i) => bytes[i] == b)) {
        mime = "image/png";
      } else {
        continue;
      }

      newCard.setProperty("LdapPhotoURL", `data:${mime};base64,${bytes.toBase64()}`);
      break;
    }
"""
)

EDITS = {
    LDAP_QUERY: (
        ("      ldapUrl.attributes,",
         '      `${ldapUrl.attributes || "*"},thumbnailPhoto,jpegPhoto`,'),
        ("    newCard.directoryUID = this._directory.UID;",
         LDAP_PHOTO + "    newCard.directoryUID = this._directory.UID;"),
    ),
    "chrome/messenger/content/messenger/contact-avatar.mjs": (
        ("    const photoURL = card?.photoURL;",
         '    const photoURL = card?.photoURL || card?.getProperty?.("LdapPhotoURL", "");'),
    ),
    "chrome/messenger/content/messenger/addressbook/aboutAddressBook.js": (
        ('      card.photoURL || "chrome://messenger/skin/icons/new/compact/user.svg";',
         '      card.photoURL ||\n'
         '      card.getProperty("LdapPhotoURL", "") ||\n'
         '      "chrome://messenger/skin/icons/new/compact/user.svg";'),
    ),
}


def patch_archive(source, destination):
    with zipfile.ZipFile(source) as original:
        patched = {}
        for name, edits in EDITS.items():
            contents = original.read(name).decode()
            updated = contents
            if name == LDAP_QUERY:
                # Repair an installation made by the first version of the patch.
                legacy_photo = LDAP_PHOTO.replace(PHOTO_READ, LEGACY_PHOTO_READ, 1)
                updated = updated.replace(legacy_photo, LDAP_PHOTO, 1)
            for before, after in edits:
                if updated.count(after) == 1:
                    continue
                if updated.count(before) != 1:
                    raise ValueError(f"{name} has changed")
                updated = updated.replace(before, after, 1)
            if updated != contents:
                patched[name] = updated.encode()
        if not patched:
            return

        with destination.open("xb") as output:
            try:
                with zipfile.ZipFile(output, "w") as archive:
                    for entry in original.infolist():
                        if entry.filename in patched:
                            archive.writestr(entry, patched[entry.filename])
                        else:
                            with original.open(entry) as src, archive.open(entry, "w") as dst:
                                shutil.copyfileobj(src, dst)
                os.fchmod(output.fileno(), 0o644)
            except BaseException:
                destination.unlink()
                raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="original Thunderbird omni.ja")
    parser.add_argument("destination", type=Path, help="new archive, must not already exist")
    args = parser.parse_args()
    try:
        patch_archive(args.source, args.destination)
    except (OSError, KeyError, ValueError, zipfile.BadZipFile) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
