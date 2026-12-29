#!/usr/bin/env python3
"""Build a patched omni.ja for Thunderbird with LDAP photos and contact cards."""

import argparse
import os
import shutil
import zipfile
from pathlib import Path

LDAP_QUERY = "modules/LDAPDirectoryQuery.sys.mjs"
CHROME = "chrome/messenger/content/messenger/"
# Added to the archive -> their source next to this script.
MODULES = {
    "modules/OsrLdapAvatar.sys.mjs": "thunderbird-ldap-avatar.sys.mjs",
    "modules/OsrContactCard.sys.mjs": "thunderbird-contact-card.sys.mjs",
}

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

CONTACT_PHOTO = """    const photo = readLdapPhoto(attr => msg.getBinaryValues(attr)?.[0]?.get());
    if (photo) {
      newCard.setProperty("LdapPhotoURL", photo);
    }
"""

MESSAGE_AVATAR = """
  async setMessageData(email, recipient) {
    const request = this.messageAvatarRequest = {};
    const card = MailServices.ab.cardForEmailAddress(email);
    this.setData({ card, recipient });
    if (!email || card?.photoURL) {
      return;
    }
    const photoURL = await findLdapAvatar(email);
    if (photoURL && this.messageAvatarRequest == request && this.isConnected) {
      this.setData({ card: { photoURL, primaryEmail: email }, recipient });
    }
  }
"""

HEADER_AVATAR = """      const photoURL = this.cardDetails.card?.photoURL;
      if (photoURL) {
        this._showAvatar(photoURL);
        return;
      }

      this._createAvatarPlaceholder();
      const placeholder = this.avatar.firstElementChild;
      lazy.findLdapAvatar(this.emailAddress).then(photo => {
        if (photo && this.isConnected && this.avatar.firstElementChild == placeholder) {
          this._showAvatar(photo);
        }
      });
    }

    _showAvatar(photoURL) {
      const img = document.createElement("img");
      document.l10n.setAttributes(img, "message-header-recipient-avatar", {
        address: this.emailAddress,
      });
      img.src = photoURL;
      this.avatar.replaceChildren(img);
      this.avatar.classList.add("has-avatar");
    }

"""

STOCK_HEADER_AVATAR = """      if (!this.cardDetails.card) {
        this._createAvatarPlaceholder();
        return;
      }

      // We have a card, so let's try to fetch the image.
      const card = this.cardDetails.card;
      const photoURL = card.photoURL;
      if (photoURL) {
        const img = document.createElement("img");
        document.l10n.setAttributes(img, "message-header-recipient-avatar", {
          address: this.emailAddress,
        });
        // TODO: We should fetch a dynamically generated smaller version of the
        // uploaded picture to avoid loading large images that will only be used
        // in smaller format.
        img.src = photoURL;
        this.avatar.appendChild(img);
        this.avatar.classList.add("has-avatar");
      } else {
        this._createAvatarPlaceholder();
      }
    }

"""

CARD_AVATAR = """    this.senderAvatar.hidden = false;
    const message = this.view.getMsgHdrAt(this._index);
    const recipient = window.threadPane.cardColumns[1] == "recipientCol";
    const address = recipient ? message?.mime2DecodedRecipients : message?.mime2DecodedAuthor;
    const [person] = MailServices.headerParser.parseDecodedHeader(address ?? "");
    void this.senderAvatar.setMessageData(person?.email ?? "", data.sender);
"""

EDITS = {
    LDAP_QUERY: (
        (
            "import { LDAPListenerBase }",
            'import { readLdapPhoto } from "resource:///modules/OsrLdapAvatar.sys.mjs";\n'
            "import { LDAPListenerBase }",
        ),
        (
            "      ldapUrl.attributes,",
            '      `${ldapUrl.attributes || "*"},thumbnailPhoto,jpegPhoto`,',
        ),
        (
            "    newCard.directoryUID = this._directory.UID;",
            CONTACT_PHOTO + "    newCard.directoryUID = this._directory.UID;",
        ),
    ),
    CHROME + "contact-avatar.mjs": (
        (
            "\n/**\n * Create a circular avatar",
            "\nconst { findLdapAvatar } = ChromeUtils.importESModule(\n"
            '  "resource:///modules/OsrLdapAvatar.sys.mjs"\n'
            ");\n"
            "const { MailServices } = ChromeUtils.importESModule(\n"
            '  "resource:///modules/MailServices.sys.mjs"\n'
            ");\n"
            "\n/**\n * Create a circular avatar",
        ),
        # Recycled thread cards: a stale visible <img src=""> shows its old
        # alt text.
        (
            '    this.#image.src = "";\n    this.#image.removeAttribute("data-l10n-id");',
            '    this.#image.src = "";\n    this.#image.hidden = true;\n'
            '    this.#image.removeAttribute("data-l10n-id");\n'
            '    this.#image.removeAttribute("alt");',
        ),
        (
            '    this.removeAttribute("class");',
            '    this.classList.remove("is-mail-list");',
        ),
        (
            "    const photoURL = card?.photoURL;",
            '    const photoURL = card?.photoURL || card?.getProperty?.("LdapPhotoURL", "");',
        ),
        (
            '}\ncustomElements.define("contact-avatar", ContactAvatar);',
            MESSAGE_AVATAR
            + '}\ncustomElements.define("contact-avatar", ContactAvatar);',
        ),
    ),
    CHROME + "addressbook/aboutAddressBook.js": (
        (
            '      card.photoURL || "chrome://messenger/skin/icons/new/compact/user.svg";',
            "      card.photoURL ||\n"
            '      card.getProperty("LdapPhotoURL", "") ||\n'
            '      "chrome://messenger/skin/icons/new/compact/user.svg";',
        ),
    ),
    CHROME + "header-fields.js": (
        (
            '    AddrBookUtils: "resource:///modules/AddrBookUtils.sys.mjs",',
            '    findLdapAvatar: "resource:///modules/OsrLdapAvatar.sys.mjs",\n'
            '    AddrBookUtils: "resource:///modules/AddrBookUtils.sys.mjs",',
        ),
        (STOCK_HEADER_AVATAR, HEADER_AVATAR),
        (
            '    DisplayNameUtils: "resource:///modules/DisplayNameUtils.sys.mjs",',
            '    openContactCard: "resource:///modules/OsrContactCard.sys.mjs",\n'
            '    DisplayNameUtils: "resource:///modules/DisplayNameUtils.sys.mjs",',
        ),
        # A click on a person opens their card; the menu stays on right-click.
        (
            'this.setAttribute("aria-haspopup", "menu");',
            'this.setAttribute("aria-haspopup", "dialog");',
        ),
        (
            """      this.addEventListener("click", event => {
        gMessageHeader.openEmailAddressPopup(event, this);
      });
""",
            '      this.addEventListener("click", () => lazy.openContactCard(this));\n',
        ),
        (
            "          event.preventDefault();\n"
            "          gMessageHeader.openEmailAddressPopup(event, this);",
            "          event.preventDefault();\n"
            "          lazy.openContactCard(this);",
        ),
    ),
    CHROME + "thread-card.mjs": (
        (
            "import { TreeViewTableRow }",
            'import "chrome://messenger/content/contact-avatar.mjs";\n'
            "import { TreeViewTableRow }",
        ),
        (
            'import "chrome://messenger/content/thread-card-tags.mjs";',
            'import "chrome://messenger/content/thread-card-tags.mjs";\n\n'
            "const { MailServices } = ChromeUtils.importESModule(\n"
            '  "resource:///modules/MailServices.sys.mjs"\n'
            ");",
        ),
        (
            '    this.senderLine = this.querySelector(".sender");',
            '    this.senderLine = this.querySelector(".sender");\n'
            '    this.senderAvatar = this.querySelector(".thread-card-avatar");',
        ),
        (
            '    if (propertiesSet.has("dummy")) {',
            '    if (propertiesSet.has("dummy")) {\n      this.senderAvatar.hidden = true;',
        ),
        (
            "    this.senderLine.textContent = data.sender;",
            CARD_AVATAR + "    this.senderLine.textContent = data.sender;",
        ),
    ),
    CHROME + "about3Pane.xhtml": (
        (
            '            <img class="read-status" src="" alt="" />\n          </div>',
            '            <img class="read-status" src="" alt="" />\n          </div>\n'
            '          <contact-avatar class="thread-card-avatar" hidden="hidden" '
            'aria-hidden="true"></contact-avatar>',
        ),
    ),
    "chrome/classic/skin/classic/messenger/shared/threadCard.css": (
        (
            "        & .read-status-column {",
            """        &:has(> .thread-card-avatar:not([hidden])) {
          grid-template-columns: auto auto minmax(0, 1fr);
        }

        & .thread-card-avatar {
          --recipient-avatar-size: 24px;
          align-self: center;
          margin-inline: 0 6px;
        }

        & .thread-card-avatar[hidden] {
          display: none;
        }

        & .read-status-column {""",
        ),
    ),
}


def patch_archive(source, destination):
    with zipfile.ZipFile(source) as original:
        patched = {}
        for name, edits in EDITS.items():
            contents = original.read(name).decode()
            updated = contents
            if name == LDAP_QUERY:
                # Upgrade archives made by either version of the address
                # book patch.
                legacy_photo = LDAP_PHOTO.replace(
                    PHOTO_READ, LEGACY_PHOTO_READ, 1
                )
                updated = updated.replace(legacy_photo, CONTACT_PHOTO, 1)
                updated = updated.replace(LDAP_PHOTO, CONTACT_PHOTO, 1)
            for before, after in edits:
                if updated.count(after) == 1:
                    continue
                if updated.count(before) != 1:
                    raise ValueError(f"{name} has changed")
                updated = updated.replace(before, after, 1)
            if updated != contents:
                patched[name] = updated.encode()
        for name, source_name in MODULES.items():
            module = Path(__file__).with_name(source_name).read_bytes()
            if name not in original.namelist() or original.read(name) != module:
                patched[name] = module
        if not patched:
            return

        with destination.open("xb") as output:
            try:
                with zipfile.ZipFile(output, "w") as archive:
                    for entry in original.infolist():
                        if entry.filename in patched:
                            archive.writestr(entry, patched[entry.filename])
                        else:
                            with original.open(entry) as src, archive.open(
                                entry, "w"
                            ) as dst:
                                shutil.copyfileobj(src, dst)
                    for name in patched.keys() - set(original.namelist()):
                        archive.writestr(name, patched[name])
                os.fchmod(output.fileno(), 0o644)
            except BaseException:
                destination.unlink()
                raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "source", type=Path, help="original Thunderbird omni.ja"
    )
    parser.add_argument(
        "destination", type=Path, help="new archive, must not already exist"
    )
    args = parser.parse_args()
    try:
        patch_archive(args.source, args.destination)
    except (OSError, KeyError, ValueError, zipfile.BadZipFile) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
