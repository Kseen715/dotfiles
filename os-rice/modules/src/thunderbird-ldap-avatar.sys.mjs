import { LDAPClient } from "resource:///modules/LDAPClient.sys.mjs";
import { escapeFilterValue } from "resource:///modules/LDAPService.sys.mjs";
import { MailServices } from "resource:///modules/MailServices.sys.mjs";
import { clearTimeout, setTimeout } from "resource://gre/modules/Timer.sys.mjs";

const photoAttributes = ["thumbnailPhoto", "jpegPhoto"];
const photos = new Map();
const pending = new Map();
const retryAfter = new Map();
let queue = Promise.resolve();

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
    if (url.scheme != "ldaps") {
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

async function lookup(directory, email) {
  if (Services.io.offline || Date.now() < (retryAfter.get(directory.UID) ?? 0)) {
    return "";
  }
  if (directory.saslMechanism == "GSSAPI") {
    return "";
  }

  const url = directory.lDAPURL;
  const bindName = directory.authDn;
  let password = "";
  if (bindName) {
    await Services.logins.initializationPromise;
    if (!Services.logins.isLoggedIn) {
      return "";
    }
    const [login] = await Services.logins.searchLoginsAsync({
      origin: url.prePath,
      httpRealm: url.spec,
    });
    if (!login?.password) {
      return "";
    }
    password = login.password;
  }

  const match = `(mail=${escapeFilterValue(email)})`;
  const configuredFilter = url.filter && !url.filter.startsWith("(")
    ? `(${url.filter})`
    : url.filter;
  const filter = configuredFilter ? `(&${configuredFilter}${match})` : match;
  return new Promise(resolve => {
    const client = new LDAPClient(url.host, url.port == -1 ? 636 : url.port, true);
    let active = true;
    let photo = "";
    const timer = setTimeout(onError, 5000);
    function finish() {
      if (!active) {
        return;
      }
      active = false;
      clearTimeout(timer);
      try {
        client._socket?.close();
      } finally {
        resolve(photo);
      }
    }
    function onError() {
      if (active) {
        retryAfter.set(directory.UID, Date.now() + 60_000);
        finish();
      }
    }
    client.onError = onError;
    client.onOpen = () => client.bind(bindName, password, response => {
      if (response.result.resultCode != 0) {
        // Avoid retrying a rejected saved password for every message.
        retryAfter.set(directory.UID, Infinity);
        finish();
        return;
      }
      client.search(url.dn, url.scope, filter, photoAttributes.join(","), 4, 1, entry => {
        if (entry.constructor.name == "SearchResultEntry") {
          const attrs = entry.result.attributes;
          photo ||= readLdapPhoto(name => {
            const key = Object.keys(attrs).find(attr => attr.toLowerCase() == name.toLowerCase());
            return attrs[key]?.[0];
          });
        } else if (entry.constructor.name == "SearchResultDone") {
          finish();
        }
      });
    });
    try {
      client.connect();
    } catch {
      onError();
    }
  });
}

export function findLdapAvatar(address) {
  const email = address.trim().toLowerCase();
  if (Services.io.offline || !/^[^\s@]+@[^\s@]+$/.test(email)) {
    return Promise.resolve("");
  }
  const directory = directoryFor(email);
  if (!directory) {
    return Promise.resolve("");
  }
  const key = `${directory.UID}:${email}`;
  const cached = photos.get(key);
  if (cached?.expires > Date.now()) {
    return Promise.resolve(cached.photo);
  }
  if (pending.has(key)) {
    return pending.get(key);
  }
  if (pending.size >= 64) {
    return Promise.resolve("");
  }
  const result = queue.then(() => lookup(directory, email)).catch(() => "").then(photo => {
    pending.delete(key);
    photos.delete(key);
    photos.set(key, { photo, expires: Date.now() + (photo ? 900_000 : 60_000) });
    if (photos.size > 128) {
      photos.delete(photos.keys().next().value);
    }
    return photo;
  });
  pending.set(key, result);
  queue = result;
  return result;
}
