#!/usr/bin/env python3
"""Look people and their pictures up in a pretend directory, with Node."""

import subprocess
from pathlib import Path

module = (
    Path(__file__).resolve().parents[1]
    / "modules/src/thunderbird-ldap-avatar.sys.mjs"
)
source = module.read_text().replace("RETRY_MS = 60_000", "RETRY_MS = 20")
reader = "\n".join(
    line.removeprefix("export ")
    for line in source.splitlines()
    if not line.startswith("import ")
)
test = (
    """
const assert = require("node:assert/strict");
console.debug = () => {};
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

const Ci = {
  nsIAbManager: { LDAP_DIRECTORY_TYPE: 0 },
  nsILDAPURL: { SCOPE_BASE: 0 },
  nsMsgAuthMethod: { OAuth2: 10 },
};
const directory = {
  UID: "test-directory",
  dirType: 0,
  authDn: "cn=test",
  QueryInterface() { return this; },
  lDAPURL: { dn: "dc=example,dc=invalid", scheme: "ldaps", filter: "",
             spec: "open" },
};
const locked = {
  ...directory,
  UID: "refuses-the-password",
  authDn: "cn=locked",
  lDAPURL: { ...directory.lDAPURL, dn: "dc=locked,dc=invalid", spec: "locked" },
};
const mine = {
  ...directory,
  UID: "same-account-as-the-mail",
  authDn: "Me@mail",
  lDAPURL: { ...directory.lDAPURL, dn: "dc=mine,dc=invalid", spec: "mine" },
};
const server = {
  type: "ews", hostName: "mail", username: "me@mail", password: "fixture",
  getStringValue: () => "https://mail/EWS/Exchange.asmx",
};
const Services = {
  logins: { isLoggedIn: true, searchLoginsAsync: async () => ["open", "locked", "mine"].map(
    httpRealm => ({ httpRealm, password: httpRealm == "mine" ? "stale" : "fixture" })) },
};
const MailServices = {
  ab: { directories: [directory, locked, mine] }, accounts: { allServers: [server] },
};
const ChromeUtils = { generateQI: () => {} };
const escapeFilterValue = value => value;

const photo = Uint8Array.from(image).buffer;
// Who is in the directory, by address: attributes, other addresses, photo.
const people = {
  boss: { displayName: "Boss" },
  head: { displayName: "Head", manager: "boss" },
  test: { displayName: "Test", manager: "head", thumbnailPhoto: photo,
          other: "former" },
  ann: { displayName: "Ann", manager: "head" },
  bob: { displayName: "Bob", manager: "test" },
};
class SearchResultEntry {
  constructor(name) {
    const { other, ...attributes } = people[name];
    this.result = { objectName: name, attributes: Object.fromEntries(
      Object.entries({ mail: `${name}@example.invalid`, ...attributes }).map(
        ([key, value]) => [key.toUpperCase(),
          [value == photo ? photo : new TextEncoder().encode(value).buffer]])) };
  }
}
class SearchResultDone { result = { resultCode: 0 }; }
let opened = 0;
let broken = 1; // connections that fail before the first one works
let refusals = 0;
class LDAPClient {
  connect() {
    opened++;
    setTimeout(broken-- > 0 ? this.onError : this.onOpen);
  }
  bind(name, password, callback) {
    assert.equal(password, "fixture");
    const wrong = name == "cn=locked";
    refusals += wrong;
    callback({ result: { resultCode: wrong ? 49 : 0 } });
  }
  search(dn, scope, filter, attrs, timeout, limit, callback) {
    const [, manager] = filter.match(/manager=(\\w+)/) ?? [];
    const [, address] = filter.match(/smtp:(\\w+)@/) ?? [];
    const found = Object.keys(people).filter(name => scope === 0
      ? name == dn
      : manager ? people[name].manager == manager
        : name == address || people[name].other == address);
    for (const name of found) callback(new SearchResultEntry(name));
    callback(new SearchResultDone());
  }
}
const asked = [];
class XMLHttpRequest {
  channel = {};
  open(method, url) { this.address = new URL(url).searchParams.get("email"); }
  send() {
    asked.push(this.address);
    this.status = this.address.startsWith("ann") ? 200 : 404;
    this.response = photo;
    setTimeout(this.onload);
  }
}

(async () => {
  const find = name => findLdapAvatar(`${name}@example.invalid`);
  // The first connection fails: everybody still gets an answer.
  const found = await Promise.all([
    find("Test"), find("test"), find("former"), find("ann"), find("bob"),
    findLdapAvatar("external@example.com"),
  ]);
  assert.deepEqual(found, [expected, expected, expected, expected, "", ""]);
  assert.equal(opened, 2, "one that failed, and one for everybody");
  assert.deepEqual(new Set(asked), new Set(["test", "former", "ann", "bob"].map(
    name => `${name}@example.invalid`)), "Exchange fills the gaps");
  await find("test");
  assert.equal(opened, 2, "an answer is remembered");

  const person = await findLdapPerson("former@example.invalid");
  assert.equal(person.displayName, "Test");
  assert.equal(await findLdapPerson("external@example.com"), null);
  const { managers, peers, reports } = await findLdapOrganization(
    "former@example.invalid", person);
  const names = group => group.map(one => one.displayName);
  assert.deepEqual([managers, peers, reports].map(names),
    [["Boss", "Head"], ["Ann"], ["Bob"]]);

  for (let i = 0; i < 3; i++) {
    await assert.rejects(findLdapPerson("x@locked.invalid"), /refused/);
    await new Promise(resolve => setTimeout(resolve, 20));
  }
  assert.equal(refusals, 1, "a refused password is not tried again");
  // bind() fails the test when it gets the stale password.
  assert.equal(await findLdapPerson("x@mine.invalid"), null);
})().then(() => process.exit(0));
"""
)
subprocess.run(["node", "-"], input=test, text=True, check=True)
