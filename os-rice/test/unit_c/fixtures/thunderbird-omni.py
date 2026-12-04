"""Write a minimal Thunderbird archive with the release's LDAP patch sites."""

import sys
import zipfile


with zipfile.ZipFile(sys.argv[1], "w") as archive:
    if sys.argv[2] == "163.0":
        archive.writestr("modules/LDAPDirectoryQuery.sys.mjs", "// Changed upstream code.\n")
    else:
        archive.writestr(
            "modules/LDAPDirectoryQuery.sys.mjs",
            "      ldapUrl.attributes,\n    newCard.directoryUID = this._directory.UID;\n",
        )
    archive.writestr(
        "chrome/messenger/content/messenger/contact-avatar.mjs",
        "    const photoURL = card?.photoURL;\n",
    )
    archive.writestr(
        "chrome/messenger/content/messenger/addressbook/aboutAddressBook.js",
        '      card.photoURL || "chrome://messenger/skin/icons/new/compact/user.svg";\n',
    )
