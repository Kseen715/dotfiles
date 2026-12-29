/* Exchange quota bar: EWS mailbox usage against the AD mailbox quota, drawn
 * Gmail-style at the bottom of the folder pane in every 3-pane tab.
 * Thunderbird's own quota meter only reads IMAP QUOTA, and Exchange EWS does
 * not return the quota limits, so the limits come from the LDAPS directory. */
"use strict";

var { ExtensionCommon } = ChromeUtils.importESModule(
  "resource://gre/modules/ExtensionCommon.sys.mjs");
var { ExtensionSupport } = ChromeUtils.importESModule(
  "resource:///modules/ExtensionSupport.sys.mjs");
var { MailServices } = ChromeUtils.importESModule("resource:///modules/MailServices.sys.mjs");
var { LDAPClient } = ChromeUtils.importESModule("resource:///modules/LDAPClient.sys.mjs");
var { escapeFilterValue } = ChromeUtils.importESModule(
  "resource:///modules/LDAPService.sys.mjs");
var { setInterval, clearInterval, setTimeout, clearTimeout } = ChromeUtils.importESModule(
  "resource://gre/modules/Timer.sys.mjs");
var { XPCOMUtils } = ChromeUtils.importESModule("resource://gre/modules/XPCOMUtils.sys.mjs");
XPCOMUtils.defineLazyGlobalGetters(this, ["XMLHttpRequest", "TextDecoder"]);

const LISTENER_ID = "ews-quota@os-rice";
const BAR_ID = "osrQuotaBar";
const STYLE_ID = "osrQuotaStyle";
const REFRESH_MS = 10 * 60_000;
const QUOTA_ATTRS = ["mDBUseDefaults", "mDBStorageQuota", "mDBOverQuotaLimit",
                     "mDBOverHardQuotaLimit", "homeMDB"];

// Mailbox size as Exchange counts it: every folder except Recoverable Items,
// which has its own quota. The parent folders' own sizes (a few KB) are left out.
const FIND_SIZES = `<?xml version="1.0" encoding="utf-8"?>
<soap:Envelope xmlns:soap="http://schemas.xmlsoap.org/soap/envelope/"
 xmlns:t="http://schemas.microsoft.com/exchange/services/2006/types"
 xmlns:m="http://schemas.microsoft.com/exchange/services/2006/messages">
<soap:Header><t:RequestServerVersion Version="Exchange2013"/></soap:Header>
<soap:Body><m:FindFolder Traversal="Deep"><m:FolderShape><t:BaseShape>IdOnly</t:BaseShape>
<t:AdditionalProperties><t:ExtendedFieldURI PropertyTag="0x0E08" PropertyType="Long"/></t:AdditionalProperties>
</m:FolderShape><m:ParentFolderIds><t:DistinguishedFolderId Id="root"/>
<t:DistinguishedFolderId Id="recoverableitemsroot"/></m:ParentFolderIds></m:FindFolder>
</soap:Body></soap:Envelope>`;

const STYLE = `
#${BAR_ID} {
  flex-shrink: 0;
  margin-block-start: auto;
  padding: 8px 12px 10px;
  font-size: 0.85em;
  color: color-mix(in srgb, currentColor 75%, transparent);
}
#${BAR_ID} progress {
  appearance: none;
  display: block;
  inline-size: 100%;
  block-size: 4px;
  margin: 0 0 6px;
  border: none;
  border-radius: 2px;
  background: color-mix(in srgb, currentColor 18%, transparent);
}
#${BAR_ID} progress::-moz-progress-bar {
  border-radius: 2px;
  background: var(--color-blue-50, AccentColor);
}
#${BAR_ID}.warning progress::-moz-progress-bar { background: var(--color-yellow-50, #eab308); }
#${BAR_ID}.critical progress::-moz-progress-bar { background: var(--color-red-50, #ef4444); }
`;

let state = null; // { used, limits } from the last successful refresh
// Saved passwords a server rejected. Retrying them every refresh would lock the
// AD account; a password changed in Thunderbird is tried again.
const rejected = new Set();
let timer = null;

/* Sums PR_MESSAGE_SIZE_EXTENDED over the FindFolder response for
 * [root, recoverableitemsroot] and returns the first minus the second. */
function usageBytes(xml) {
  const parts = xml.split("</m:FindFolderResponseMessage>");
  if (parts.length < 3) {
    throw new Error(xml.match(/<faultstring[^>]*>([^<]*)/)?.[1] ?? "unexpected EWS response");
  }
  const [all, recoverable] = parts.slice(0, 2).map(part => {
    const code = part.match(/<m:ResponseCode>([^<]*)/)?.[1];
    if (code != "NoError") {
      throw new Error(`EWS FindFolder: ${code}`);
    }
    // shortcut: assumes one page; Exchange caps FindFolder at 1000 folders by default.
    let sum = 0;
    // Search folders only point at mail stored elsewhere.
    const stored = part.replace(/<t:SearchFolder>[\s\S]*?<\/t:SearchFolder>/g, "");
    for (const [, size] of stored.matchAll(/PropertyTag="0xe08"[^>]*\/>\s*<t:Value>(\d+)</gi)) {
      sum += Number(size);
    }
    return sum;
  });
  return all - recoverable;
}

/* AD quota attributes (KB) to bytes; null when the mailbox has no limit. */
function quotaLimits(attrs) {
  const bytes = name => Number(attrs[name.toLowerCase()]) * 1024 || 0;
  const limits = {
    warn: bytes("mDBStorageQuota"),
    send: bytes("mDBOverQuotaLimit"),
    receive: bytes("mDBOverHardQuotaLimit"),
  };
  limits.full = limits.send || limits.receive;
  return limits.full ? limits : null;
}

function gb(bytes) {
  return (bytes / 2 ** 30).toLocaleString(undefined, { maximumFractionDigits: 2 });
}

/* What the bar shows: text, tooltip, fill level and color. */
function describe(used, limits) {
  if (!limits) {
    return { label: `${gb(used)} GB used`, title: "Exchange mailbox: no quota", level: "" };
  }
  const stops = [
    limits.warn && `warning at ${gb(limits.warn)} GB`,
    limits.send && `sending stops at ${gb(limits.send)} GB`,
    limits.receive && `receiving stops at ${gb(limits.receive)} GB`,
  ].filter(Boolean);
  let level = "";
  if (used >= limits.full) {
    level = "critical";
  } else if (limits.warn && used >= limits.warn) {
    level = "warning";
  }
  return {
    label: `${gb(used)} GB of ${gb(limits.full)} GB used`,
    title: `Exchange mailbox: ${stops.join(", ")}`,
    level,
    value: Math.min(used, limits.full),
    max: limits.full,
  };
}

function ewsServer() {
  // shortcut: first Exchange account with a password only; OAuth2 (Office 365)
  // accounts have no NTLM login to reuse. Add a bar per account if needed.
  return MailServices.accounts.allServers.find(
    s => s.type == "ews" && s.authMethod != Ci.nsMsgAuthMethod.OAuth2);
}

async function savedPassword(origin, match) {
  await Services.logins.initializationPromise;
  // Never trigger the primary password prompt from a background refresh.
  if (!Services.logins.isLoggedIn) {
    return "";
  }
  const logins = await Services.logins.searchLoginsAsync({ origin });
  return logins.find(match)?.password ?? "";
}

/* Answers the server's NTLM challenge once. Necko ignores open()'s user and
 * password for NTLM and asks the channel's auth prompt instead; a second ask
 * means the password was rejected, and answering again would retry until the
 * directory locks the account. */
function oneShotLogin(user, password) {
  let asked = false;
  const fill = info => {
    if (asked) {
      return false;
    }
    asked = true;
    info.username = user;
    info.password = password;
    return true;
  };
  const prompt = {
    QueryInterface: ChromeUtils.generateQI(["nsIAuthPrompt2"]),
    promptAuth: (channel, level, info) => fill(info),
    asyncPromptAuth(channel, callback, context, level, info) {
      const ok = fill(info);
      Services.tm.dispatchToMainThread(() => ok
        ? callback.onAuthAvailable(context, info)
        : callback.onAuthCancelled(context, false));
      return { QueryInterface: ChromeUtils.generateQI(["nsICancelable"]), cancel() {} };
    },
  };
  return {
    QueryInterface: ChromeUtils.generateQI(["nsIInterfaceRequestor"]),
    getInterface: iid => prompt.QueryInterface(iid),
  };
}

function postSoap(url, user, password, body) {
  return new Promise((resolve, reject) => {
    // Outside a window an XHR is anonymous by default and never authenticates.
    const xhr = new XMLHttpRequest({ mozAnon: false });
    xhr.mozBackgroundRequest = true; // no auth or certificate dialogs
    xhr.open("POST", url, true);
    xhr.channel.notificationCallbacks = oneShotLogin(user, password);
    xhr.setRequestHeader("Content-Type", "text/xml; charset=utf-8");
    xhr.timeout = 30_000;
    xhr.onload = () => xhr.status == 200
      ? resolve(xhr.responseText)
      : reject(Object.assign(new Error(`EWS HTTP ${xhr.status}`), { status: xhr.status }));
    xhr.onerror = xhr.ontimeout = () => reject(new Error("EWS request failed"));
    xhr.send(body);
  });
}

const ewsPassword = async server => server.password || savedPassword(
  `ews://${server.hostName}`, login => login.username == server.username);

/* The directory has a saved password of its own, which goes stale when you
 * change yours. So the mail password of the same account goes first. */
async function directoryPassword({ authDn, lDAPURL: url }) {
  const server = ewsServer();
  return (server?.username.toLowerCase() == authDn.toLowerCase() && await ewsPassword(server)) ||
    savedPassword(url.prePath, login => login.httpRealm == url.spec);
}

async function ewsUsage(server) {
  const password = await ewsPassword(server);
  if (!password) {
    throw new Error("no saved Exchange password");
  }
  const key = `ews ${server.key} ${password}`;
  if (rejected.has(key)) {
    throw new Error("Exchange rejected the saved password; not retrying it");
  }
  const url = server.getStringValue("ews_url");
  try {
    return usageBytes(await postSoap(url, server.username, password, FIND_SIZES));
  } catch (error) {
    if (error.status == 401) {
      rejected.add(key);
    }
    throw error;
  }
}

/* The LDAPS directory whose base DN (dc=...) covers the address's domain. */
function directoryFor(email) {
  const domain = email.split("@").at(-1);
  for (const book of MailServices.ab.directories) {
    if (book.dirType != Ci.nsIAbManager.LDAP_DIRECTORY_TYPE) {
      continue;
    }
    const directory = book.QueryInterface(Ci.nsIAbLDAPDirectory);
    const url = directory.lDAPURL;
    if (url.scheme != "ldaps" || directory.saslMechanism == "GSSAPI") {
      continue;
    }
    const base = url.dn.match(/(?:^|,)\s*((?:dc=[\w-]+,\s*)*dc=[\w-]+)$/i);
    const suffix = base?.[1].toLowerCase().replaceAll(/(?:^|,)\s*dc=/g, ".").slice(1);
    if (suffix && (domain == suffix || domain.endsWith("." + suffix))) {
      return directory;
    }
  }
  return null;
}

/* The user's quota, or the mailbox database's when the user takes its defaults. */
async function ldapLimits(email) {
  const directory = directoryFor(email);
  if (!directory) {
    return null;
  }
  const url = directory.lDAPURL;
  let password = "";
  if (directory.authDn) {
    password = await directoryPassword(directory);
    if (!password) {
      throw new Error("no saved directory password");
    }
  }
  const key = `ldap ${directory.UID} ${password}`;
  if (rejected.has(key)) {
    throw new Error("the directory rejected the saved password; not retrying it");
  }
  return new Promise((resolve, reject) => {
    const client = new LDAPClient(url.host, url.port == -1 ? 636 : url.port, true);
    let finished = false;
    const timeout = setTimeout(() => done(new Error("LDAP timeout")), 15_000);
    function done(error, limits) {
      if (finished) {
        return;
      }
      finished = true;
      clearTimeout(timeout);
      try {
        client._socket?.close();
      } finally {
        if (error) {
          reject(error);
        } else {
          resolve(limits);
        }
      }
    }
    function search(dn, scope, filter, then) {
      let attrs = null;
      client.search(dn, scope, filter, QUOTA_ATTRS.join(","), 10, 1, entry => {
        if (entry.constructor.name == "SearchResultEntry") {
          attrs ??= Object.fromEntries(Object.entries(entry.result.attributes).map(
            ([name, values]) => [name.toLowerCase(), new TextDecoder().decode(values[0])]));
        } else if (entry.constructor.name == "SearchResultDone") {
          then(attrs);
        }
      });
    }
    client.onError = () => done(new Error("LDAP connection failed"));
    client.onOpen = () => client.bind(directory.authDn, password, response => {
      if (response.result.resultCode != 0) {
        if (response.result.resultCode == 49) { // invalidCredentials
          rejected.add(key);
        }
        done(new Error(`LDAP bind failed (${response.result.resultCode})`));
        return;
      }
      const who = escapeFilterValue(email);
      const filter = `(&(objectClass=user)(|(mail=${who})(userPrincipalName=${who})))`;
      search(url.dn, Ci.nsILDAPURL.SCOPE_SUBTREE, filter, user => {
        if (user?.mdbusedefaults != "TRUE") {
          done(null, user && quotaLimits(user));
        } else if (user.homemdb) {
          search(user.homemdb, Ci.nsILDAPURL.SCOPE_BASE, "(objectClass=*)",
                 db => done(null, db && quotaLimits(db)));
        } else {
          done(null, null);
        }
      });
    });
    try {
      client.connect();
    } catch (error) {
      done(error);
    }
  });
}

function* threePanes() {
  for (const win of Services.wm.getEnumerator("mail:3pane")) {
    for (const tab of win.document.getElementById("tabmail")?.tabInfo ?? []) {
      const pane = tab.mode?.name == "mail3PaneTab" && tab.chromeBrowser?.contentWindow;
      if (pane?.document.getElementById("folderPane")) {
        yield pane;
      }
    }
  }
}

function render(pane) {
  const doc = pane.document;
  let bar = doc.getElementById(BAR_ID);
  if (!state) {
    bar?.remove();
    return;
  }
  if (!bar) {
    if (!doc.getElementById(STYLE_ID)) {
      const style = doc.createElement("style");
      style.id = STYLE_ID;
      style.textContent = STYLE;
      doc.head.append(style);
    }
    bar = doc.createElement("div");
    bar.id = BAR_ID;
    bar.append(doc.createElement("progress"), doc.createElement("div"));
    doc.getElementById("folderPane").append(bar);
  }
  const view = describe(state.used, state.limits);
  const [meter, text] = bar.children;
  bar.className = view.level;
  bar.title = view.title;
  meter.hidden = !view.max;
  meter.max = view.max ?? 1;
  meter.value = view.value ?? 0;
  meter.setAttribute("aria-label", view.label);
  text.textContent = view.label;
}

function onFolderChanged(event) {
  const pane = event.target.documentGlobal ?? event.target;
  if (pane.location?.href == "about:3pane" && pane.document.getElementById("folderPane")) {
    render(pane);
  }
}

async function refresh() {
  const server = ewsServer();
  if (Services.io.offline || !server) {
    return;
  }
  try {
    const email = MailServices.accounts.findAccountForServer(server)?.defaultIdentity?.email ||
      server.username;
    // Without the directory limit the bar still shows usage.
    const limit = ldapLimits(email).catch(error => {
      console.warn("Exchange quota bar: no limit:", error);
      return null;
    });
    const [used, limits] = await Promise.all([ewsUsage(server), limit]);
    state = { used, limits };
  } catch (error) {
    // Keep the last good numbers on screen; the Error Console says why.
    console.warn("Exchange quota bar:", error);
    return;
  }
  for (const pane of threePanes()) {
    render(pane);
  }
}

this.ewsQuota = class extends ExtensionCommon.ExtensionAPI {
  onStartup() {
    ExtensionSupport.registerWindowListener(LISTENER_ID, {
      chromeURLs: ["chrome://messenger/content/messenger.xhtml"],
      onLoadWindow(win) {
        win.addEventListener("folderURIChanged", onFolderChanged);
      },
    });
    timer = setInterval(refresh, REFRESH_MS);
    refresh();
  }

  onShutdown(isAppShutdown) {
    if (isAppShutdown) {
      return;
    }
    clearInterval(timer);
    ExtensionSupport.unregisterWindowListener(LISTENER_ID);
    for (const win of Services.wm.getEnumerator("mail:3pane")) {
      win.removeEventListener("folderURIChanged", onFolderChanged);
    }
    for (const pane of threePanes()) {
      pane.document.getElementById(BAR_ID)?.remove();
      pane.document.getElementById(STYLE_ID)?.remove();
    }
    state = null;
  }

  getAPI() {
    return { ewsQuota: {} };
  }
};
