#!/usr/bin/env python3
"""Exercise the LDAP photo reader with Node, including XPCOM's plain arrays."""

import runpy
from pathlib import Path
import subprocess


patcher = Path(__file__).resolve().parents[1] / "modules/src/thunderbird-ldap-photos.py"
photo_reader = runpy.run_path(str(patcher))["LDAP_PHOTO"]
test = """
const assert = require("node:assert/strict");
Uint8Array.prototype.toBase64 ??= function () {
  return Buffer.from(this).toString("base64");
};
function readPhoto(attributes) {
  let photo = "";
  const newCard = { setProperty(name, value) { photo = value; } };
  const msg = { getBinaryValues(name) {
    if (!(name in attributes)) throw new Error("Missing LDAP attribute");
    return [{ get: () => attributes[name] }];
  }};
""" + photo_reader + """
  return photo;
}
const image = [137, 80, 78, 71, 13, 10, 26, 10];
const expected = "data:image/png;base64,iVBORw0KGgo=";
assert.equal(readPhoto({ thumbnailPhoto: image }), expected);
assert.equal(readPhoto({ jpegPhoto: image }), expected);
assert.equal(readPhoto({ thumbnailPhoto: [0, ...image] }), "");
assert.equal(readPhoto({}), "");
"""
subprocess.run(["node", "-"], input=test, text=True, check=True)
