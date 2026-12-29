#!/usr/bin/env python3
"""Exercise the Exchange quota bar's EWS parsing and display logic with Node."""

import json
import subprocess
from pathlib import Path

addon = (
    Path(__file__).resolve().parents[2]
    / "config/thunderbird/ews-quota/implementation.js"
)
test = (
    """
const assert = require("node:assert/strict");
const vm = require("node:vm");
// Any Gecko module member: callable, constructible, extendable.
const Stub = new Proxy(function () {}, { get: (f, key) => key == "prototype" ? f.prototype : Stub });
const server = { type: "ews", username: "me@mail", password: "mail password" };
const MailServices = { accounts: { allServers: [server] } };
const stubs = new Proxy({}, {
  get: (o, key) => key == "MailServices" ? MailServices : Stub,
});
const Services = { logins: { isLoggedIn: true, searchLoginsAsync: async () => [
  { httpRealm: "directory", password: "saved password" }] } };
const context = {
  ChromeUtils: { importESModule: () => stubs }, Services,
  Ci: { nsMsgAuthMethod: { OAuth2: 10 } },
};
vm.runInNewContext("""
    + json.dumps(addon.read_text())
    + """, context);
const { usageBytes, quotaLimits, describe } = context;

const folder = size =>
  `<t:Folder><t:ExtendedProperty><t:ExtendedFieldURI PropertyTag="0xe08" ` +
  `PropertyType="Long"/><t:Value>${size}</t:Value></t:ExtendedProperty></t:Folder>`;
const response = (code, sizes) =>
  `<m:FindFolderResponseMessage ResponseClass="Success"><m:ResponseCode>${code}` +
  `</m:ResponseCode>${sizes.map(folder).join("")}</m:FindFolderResponseMessage>`;
const envelope = (...messages) => `<s:Envelope><m:ResponseMessages>${messages.join("")}` +
  `</m:ResponseMessages></s:Envelope>`;

assert.equal(usageBytes(envelope(response("NoError", [100, 50, 30]),
                                 response("NoError", [30]))), 150);
const search = `<t:SearchFolder>${folder(70).slice(10, -11)}</t:SearchFolder>`;
const end = "</m:FindFolderResponseMessage>";
const withSearch = response("NoError", [100]).replace(end, search + end);
assert.equal(usageBytes(envelope(withSearch, response("NoError", []))), 100);
assert.throws(() => usageBytes(envelope(response("NoError", [1]),
                                        response("ErrorFolderNotFound", []))),
              /ErrorFolderNotFound/);
assert.throws(() => usageBytes("<faultstring>Bad request</faultstring>"), /Bad request/);

// 100-MDB-06 defaults, as AD returned them (KB).
const limits = quotaLimits({ mdbstoragequota: "1782580", mdboverquotalimit: "2097152",
                             mdboverhardquotalimit: "2306868" });
assert.equal(limits.full, 2 * 2 ** 30);
assert.equal(quotaLimits({ mdbusedefaults: "FALSE" }), null);

const GiB = 2 ** 30;
let view = describe(0.78 * GiB, limits);
assert.equal(view.label, "0.78 GB of 2 GB used");
assert.equal(view.level, "");
assert.match(view.title, /sending stops at 2 GB/);
assert.equal(describe(1.8 * GiB, limits).level, "warning");
view = describe(2.1 * GiB, limits);
assert.equal(view.level, "critical");
assert.equal(view.value, view.max);
assert.equal(describe(GiB, null).label, "1 GB used");

// The directory follows the mail password when both are one account.
const password = authDn => context.directoryPassword(
  { authDn, lDAPURL: { spec: "directory", prePath: "" } });
password("Me@mail").then(async mine => {
  assert.equal(mine, "mail password");
  assert.equal(await password("other@mail"), "saved password");
});
"""
)
subprocess.run(["node", "-"], input=test, text=True, check=True)
