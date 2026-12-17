#!/usr/bin/env python3
"""Exercise the LDAP photo reader with Node, including XPCOM's plain arrays."""

import subprocess
from pathlib import Path

module = (
    Path(__file__).resolve().parents[1]
    / "modules/src/thunderbird-ldap-avatar.sys.mjs"
)
reader = "\n".join(
    line.removeprefix("export ")
    for line in module.read_text().splitlines()
    if not line.startswith("import ")
)
test = (
    """
const assert = require("node:assert/strict");
Uint8Array.prototype.toBase64 ??= function () {
  return Buffer.from(this).toString("base64");
};
"""
    + reader
    + """
function readPhoto(attributes) {
  return readLdapPhoto(name => {
    if (!(name in attributes)) throw new Error("Missing LDAP attribute");
    return attributes[name];
  });
}
const image = [137, 80, 78, 71, 13, 10, 26, 10];
const expected = "data:image/png;base64,iVBORw0KGgo=";
assert.equal(readPhoto({ thumbnailPhoto: image }), expected);
assert.equal(readPhoto({ jpegPhoto: Uint8Array.from(image).buffer }), expected);
assert.equal(readPhoto({ thumbnailPhoto: [0, ...image] }), "");
assert.equal(readPhoto({}), "");

const Ci = { nsIAbManager: { LDAP_DIRECTORY_TYPE: 0 } };
const directory = {
  UID: "test-directory",
  dirType: 0,
  authDn: "cn=test",
  QueryInterface() { return this; },
  lDAPURL: { dn: "dc=example,dc=invalid", scheme: "ldaps", filter: "" },
};
const Services = {
  io: { offline: false },
  logins: { isLoggedIn: true, searchLoginsAsync: async () => [{ password: "fixture" }] },
};
const MailServices = { ab: { directories: [directory] } };
const escapeFilterValue = value => value;
class SearchResultEntry {
  result = { attributes: { thumbnailPhoto: [Uint8Array.from(image).buffer] } };
}
class SearchResultDone {}
let connections = 0;
class LDAPClient {
  connect() {
    connections++;
    this.onOpen();
  }
  bind(name, password, callback) {
    assert.equal(password, "fixture");
    callback({ result: { resultCode: 0 } });
  }
  search(dn, scope, filter, attrs, timeout, limit, callback) {
    assert.equal(filter, "(mail=test@example.invalid)");
    callback(new SearchResultEntry());
    callback(new SearchResultDone());
  }
}
Promise.all([
  findLdapAvatar("Test@example.invalid"),
  findLdapAvatar("test@example.invalid"),
  findLdapAvatar("external@example.com"),
]).then(results => {
  assert.deepEqual(results, [expected, expected, ""]);
  assert.equal(connections, 1);
});
"""
)
subprocess.run(["node", "-"], input=test, text=True, check=True)
