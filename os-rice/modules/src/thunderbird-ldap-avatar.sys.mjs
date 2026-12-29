/* Pictures and details of the people in the company directory (LDAPS). Where
 * the directory has no picture, Exchange may: that is the one Outlook shows. */
import { LDAPClient } from "resource:///modules/LDAPClient.sys.mjs";
import { escapeFilterValue } from "resource:///modules/LDAPService.sys.mjs";
import { MailServices } from "resource:///modules/MailServices.sys.mjs";
import { clearTimeout, setTimeout } from "resource://gre/modules/Timer.sys.mjs";

const photoAttributes = ["thumbnailPhoto", "jpegPhoto"];
const personAttributes = [
  "displayName", "mail", "title", "department", "company",
  "physicalDeliveryOfficeName", "streetAddress", "l", "st", "postalCode", "co",
  "telephoneNumber", "mobile", "homePhone", "facsimileTelephoneNumber",
  "msRTCSIP-PrimaryUserAddress", "info", "manager",
];
// How long a server gets to answer, and how long an idle connection stays open.
const ANSWER_MS = 10_000;
// When a server that did not answer is asked again.
const RETRY_MS = 60_000;
const KEEP_MS = 15 * 60_000;
const TEAM_LIMIT = 200;

const photos = new Map(); // address -> { photo, expires }
const pending = new Map(); // address -> promise of its photo
const connections = new Map(); // directory UID -> promise of its search function
// Passwords a server refused. Trying one again and again would lock the
// account; a password changed in Thunderbird is tried again.
const refused = new Set();

export function readLdapPhoto(readAttribute) {
  for (const attr of photoAttributes) {
    try {
      const value = readAttribute(attr);
      const size = value?.byteLength ?? value?.length;
      if (!size || size < 8 || size > 256 * 1024) {
        continue;
      }
      const bytes = value instanceof ArrayBuffer ? new Uint8Array(value) : Uint8Array.from(value);
      let mime;
      if (bytes[0] == 0xff && bytes[1] == 0xd8 && bytes[2] == 0xff) {
        mime = "image/jpeg";
      } else if ([137, 80, 78, 71, 13, 10, 26, 10].every((b, i) => bytes[i] == b)) {
        mime = "image/png";
      } else {
        continue;
      }
      return `data:${mime};base64,${bytes.toBase64()}`;
    } catch {
      // Photos are optional even if the directory returns an unreadable value.
    }
  }
  return "";
}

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

async function savedPassword(origin, isRight) {
  await Services.logins.initializationPromise;
  // Never trigger the primary password prompt from the background.
  const logins = Services.logins.isLoggedIn
    ? await Services.logins.searchLoginsAsync({ origin })
    : [];
  const password = logins.find(isRight)?.password;
  if (!password) {
    throw new Error(`no saved password for ${origin}`);
  }
  return password;
}

// Exchange accounts with a password; OAuth2 (Office 365) has none to reuse.
const exchangeServers = () => MailServices.accounts.allServers.filter(
  ({ type, authMethod }) => type == "ews" && authMethod != Ci.nsMsgAuthMethod.OAuth2);

const exchangePassword = async ({ hostName, username, password }) => password ||
  savedPassword(`ews://${hostName}`, login => login.username == username);

/* The directory has a saved password of its own, which goes stale when you
 * change yours. So the mail password of the same account goes first. */
async function directoryPassword({ authDn, lDAPURL: url }) {
  const account = exchangeServers().find(
    ({ username }) => username.toLowerCase() == authDn.toLowerCase());
  return (account && await exchangePassword(account).catch(() => "")) ||
    savedPassword(url.prePath, login => login.httpRealm == url.spec);
}

/* Signs in to a directory and returns the function that searches it. The
 * connection closes when nobody has searched for a while. */
async function open(directory, onClosed) {
  const { authDn, lDAPURL: url } = directory;
  const password = authDn ? await directoryPassword(directory) : "";
  const key = `${url.spec} ${password}`;
  const refusal = Object.assign(new Error("the directory refused the password"), { refused: true });
  if (refused.has(key)) {
    throw refusal;
  }
  const client = new LDAPClient(url.host, url.port == -1 ? 636 : url.port, true);
  const { promise: closed, reject } = Promise.withResolvers();
  closed.catch(() => {}); // an idle connection closes with nobody waiting
  let timer;
  const close = reason => {
    clearTimeout(timer);
    onClosed();
    reject(new Error(reason));
    client._socket?.close();
  };
  const ask = send => {
    clearTimeout(timer);
    timer = setTimeout(close, ANSWER_MS, "the directory does not answer");
    return Promise.race([new Promise(send), closed]);
  };

  client.onError = () => close("the connection to the directory failed");
  await ask(resolve => {
    client.onOpen = resolve;
    client.connect();
  });
  const { result } = await ask(resolve => client.bind(authDn, password, resolve));
  if (result.resultCode != 0) {
    close(`the login to the directory failed (${result.resultCode})`);
    if (result.resultCode == 49) { // invalidCredentials
      refused.add(key);
      throw refusal;
    }
    await closed;
  }

  let last = Promise.resolve();
  return (dn, scope, filter, attributes, limit) => {
    const search = () => ask((resolve, fail) => {
      const found = [];
      client.search(dn, scope, filter, attributes.join(","), 8, limit, answer => {
        if (answer.constructor.name == "SearchResultEntry") {
          found.push(answer.result);
        } else if (answer.constructor.name == "SearchResultDone") {
          // Success, size limit, a pointer to another server, no such entry.
          const { resultCode } = answer.result;
          if ([0, 4, 10, 32].includes(resultCode)) {
            resolve(found);
          } else {
            fail(new Error(`the directory search failed (${resultCode})`));
          }
        }
      });
    });
    last = last.then(search, search); // one at a time, to go easy on the server
    return last;
  };
}

/* One connection for everybody who searches within a few seconds. With one for
 * each person, a list full of people overloads the server, and only the first
 * pictures arrive. */
function connect(directory) {
  const { UID } = directory;
  if (!connections.has(UID)) {
    const forget = () => connections.get(UID) == connection && connections.delete(UID);
    const connection = open(directory, forget);
    connections.set(UID, connection);
    // A server that is down does not hold up everybody who asks after this.
    connection.catch(() => {
      connections.set(UID, connection);
      setTimeout(forget, RETRY_MS / 2);
    });
  }
  return connections.get(UID);
}

async function findEntries(directory, email, attributes, limit) {
  const { dn, scope, filter } = directory.lDAPURL;
  const who = escapeFilterValue(email);
  // Exchange keeps a person's other and former addresses in proxyAddresses.
  const match = `(|(mail=${who})(proxyAddresses=smtp:${who}))`;
  const configured = filter && !filter.startsWith("(") ? `(${filter})` : filter;
  const search = await connect(directory);
  return search(dn, scope, configured ? `(&${configured}${match})` : match, attributes, limit);
}

const reader = ({ attributes }) => name => Object.entries(attributes).find(
  ([key]) => key.toLowerCase() == name.toLowerCase())?.[1][0];

async function directoryPhoto(directory, email) {
  const entries = await findEntries(directory, email, photoAttributes, 5);
  return entries.map(entry => readLdapPhoto(reader(entry))).find(Boolean) ?? "";
}

/* Answers the server's login challenge once. Asking again means the password
 * was refused, and answering again would go on until the account is locked. */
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

/* The picture Outlook shows for an address, at least size pixels wide; "" if
 * there is none or no Exchange account with a password. */
export async function findExchangePhoto(email, size) {
  const [server] = exchangeServers();
  if (!server) {
    return "";
  }
  const password = await exchangePassword(server);
  const key = `${server.hostName} ${password}`;
  if (refused.has(key)) {
    return "";
  }
  return new Promise((resolve, reject) => {
    const xhr = new XMLHttpRequest({ mozAnon: false });
    xhr.mozBackgroundRequest = true; // no login or certificate dialogs
    xhr.open("GET", `${server.getStringValue("ews_url")}/s/GetUserPhoto` +
      `?email=${encodeURIComponent(email)}&size=HR${size}x${size}`);
    xhr.channel.notificationCallbacks = oneShotLogin(server.username, password);
    xhr.responseType = "arraybuffer";
    xhr.timeout = ANSWER_MS;
    xhr.onload = () => {
      if (xhr.status == 401) {
        refused.add(key);
      }
      resolve(xhr.status == 200 ? readLdapPhoto(() => xhr.response) : "");
    };
    xhr.onerror = xhr.ontimeout = () => reject(new Error("Exchange does not answer"));
    xhr.send();
  });
}

/* The first picture any of the sources has. Those that do not answer are asked
 * again until they do, so this can take a while. */
async function firstPhoto(sources) {
  for (;;) {
    const silent = [];
    for (const source of sources) {
      try {
        const photo = await source();
        if (photo) {
          return photo;
        }
      } catch (error) {
        console.debug("No picture yet:", error);
        silent.push(source);
      }
    }
    if (!silent.length) {
      return "";
    }
    sources = silent;
    await new Promise(resolve => setTimeout(resolve, RETRY_MS));
  }
}

export function findLdapAvatar(address) {
  const email = address.trim().toLowerCase();
  const directory = /^[^\s@]+@[^\s@]+$/.test(email) && directoryFor(email);
  if (!directory) {
    return Promise.resolve("");
  }
  const known = photos.get(email);
  if (known?.expires > Date.now()) {
    return Promise.resolve(known.photo);
  }
  if (!pending.has(email)) {
    pending.set(email, firstPhoto([
      () => directoryPhoto(directory, email),
      () => findExchangePhoto(email, 96),
    ]).then(photo => {
      pending.delete(email);
      photos.delete(email);
      photos.set(email, { photo, expires: Date.now() + KEEP_MS });
      if (photos.size > 256) {
        photos.delete(photos.keys().next().value);
      }
      return photo;
    }));
  }
  return pending.get(email);
}

function toPerson(entry) {
  const read = reader(entry);
  const text = name => new TextDecoder().decode(read(name)).trim();
  return {
    dn: entry.objectName,
    ...Object.fromEntries(personAttributes.map(name => [name, text(name)])),
  };
}

/* What the directory says about the person with this address: its attributes by
 * name, or null if they are not in it. */
export async function findLdapPerson(address) {
  const email = address.trim().toLowerCase();
  const directory = directoryFor(email);
  const [entry] = directory
    ? await findEntries(directory, email, personAttributes, 1)
    : [];
  return entry ? toPerson(entry) : null;
}

/* The people above (highest first), next to and below the person findLdapPerson
 * found for this address. */
export async function findLdapOrganization(address, person) {
  const directory = directoryFor(address.trim().toLowerCase());
  const { dn, scope } = directory.lDAPURL;
  const search = await connect(directory);
  const team = async manager => {
    const filter = `(&(manager=${escapeFilterValue(manager)})(mail=*)` +
      "(!(msExchHideFromAddressLists=TRUE)))";
    const entries = await search(dn, scope, filter, personAttributes, TEAM_LIMIT);
    return entries.map(toPerson).filter(one => one.dn != person.dn).sort(
      (a, b) => a.displayName.localeCompare(b.displayName));
  };
  const managers = [];
  const seen = new Set([person.dn]);
  for (let next = person.manager; next && !seen.has(next); next = managers[0].manager) {
    seen.add(next);
    const [entry] = await search(
      next, Ci.nsILDAPURL.SCOPE_BASE, "(objectClass=*)", personAttributes, 1);
    if (!entry) {
      break;
    }
    managers.unshift(toPerson(entry));
  }
  return {
    managers,
    peers: person.manager ? await team(person.manager) : [],
    reports: await team(person.dn),
  };
}
