/* Full conversation: shows the whole chain of any message like Outlook does.
 *
 * Thunderbird's own conversation view (a beta) opens only the last message and
 * shows the others as one-line previews. It needs two messages of the chain in
 * one folder, so your reply in Sent stays hidden until somebody answers, and it
 * never updates. Here every message is open, newest first, with the history it
 * repeats folded, and a message you send or get joins the chain at once.
 * If a new Thunderbird changes the view, its own behaviour comes back. */
"use strict";

var { ExtensionCommon } = ChromeUtils.importESModule(
  "resource://gre/modules/ExtensionCommon.sys.mjs");
var { setTimeout } = ChromeUtils.importESModule(
  "resource://gre/modules/Timer.sys.mjs");
var { ExtensionSupport } = ChromeUtils.importESModule(
  "resource:///modules/ExtensionSupport.sys.mjs");
var { Gloda } = ChromeUtils.importESModule(
  "resource:///modules/gloda/GlodaPublic.sys.mjs");
var { GlodaConstants } = ChromeUtils.importESModule(
  "resource:///modules/gloda/GlodaConstants.sys.mjs");
var { MailServices } = ChromeUtils.importESModule(
  "resource:///modules/MailServices.sys.mjs");

const LISTENER_ID = "full-conversation@os-rice";
const VIEW = "chrome://messenger/content/conversation-view.mjs";
// Space a message holds until it has loaded, so that a long chain loads a few
// messages at a time, on scrolling.
// shortcut: opened messages stay loaded, about 10 MB each, until another
// conversation is opened; unload the far ones if long chains get heavy.
const UNLOADED_HEIGHT = "300px";
// Room for a horizontal scroll bar under a wide message.
const SPARE_PX = 20;
// Where the history under a reply starts. Outlook's own runs to the end of the
// message: Outlook on the web marks it with an id, desktop Outlook with a line
// that has "From:" right below it. Others put it in a quote.
const OUTLOOK_LINE = 'div[style*="border-top:"][style*="solid"]';
const OUTLOOK = `#appendonsend, #divRplyFwdMsg, ${OUTLOOK_LINE}`;
const QUOTE = 'blockquote[type="cite"], .gmail_quote';
// Folders whose messages are not part of a chain (any more, or yet).
const { Drafts, Templates, Queue, Trash, Junk, SentMail } = Ci.nsMsgFolderFlags;
const OUTSIDE = Drafts | Templates | Queue | Trash | Junk;
// How long to wait for the search index before showing what is known without it.
const INDEX_MS = 1000;
// How many messages to remember until the search index has them.
const RECENT = 50;
// How long a filter gets to move a new message before it is looked at.
const FILTER_MS = 100;
// The attributes Thunderbird strips from a mail to make it dark.
const COLORS = ["style", "bgcolor", "color", "text", "link", "vlink", "fill"];

const panes = new Map(); // about:3pane window -> { add, stop }
let recent = []; // headers of the messages added last, oldest first

const isOutside = folder => folder.isSpecialFolder(OUTSIDE, true);
const isForward = message => /^(fwd?|пересл):/i.test(message.mime2DecodedSubject);
const references = message => Array.from(
  { length: message.numReferences }, (_, i) => message.getStringReference(i));
const answers = (message, ids) => references(message).some(id => ids.has(id));

function exists(message) {
  try {
    return message.folder.msgDatabase.containsKey(message.messageKey);
  } catch {
    return false;
  }
}

/* What the search index answers; nothing if it does not react. */
const ask = query => new Promise(resolve => {
  setTimeout(resolve, INDEX_MS, []);
  query({
    onItemsAdded() {},
    onItemsModified() {},
    onItemsRemoved() {},
    onQueryCompleted: ({ items }) => resolve(items),
  });
});

/* The whole conversation of a message, oldest first. */
async function conversationOf(message) {
  try {
    const query = Gloda.newQuery(GlodaConstants.NOUN_MESSAGE);
    query.headerMessageID(message.messageId, ...references(message));
    const found = await ask(listener => query.getCollection(listener));
    const { conversation } = found.find(
      item => item.headerMessageID == message.messageId) ?? found[0] ?? {};
    const indexed = conversation
      ? await ask(listener => conversation.getMessagesCollection(listener)) : [];

    // The index lags behind: add this folder's thread and the latest messages.
    const thread =
      message.folder.msgDatabase.getThreadContainingMsgHdr(message);
    const all = new Map();
    const add = one => all.has(one.messageId) || all.set(one.messageId, one);
    for (let i = 0; i < thread.numChildren; i++) {
      add(thread.getChildHdrAt(i));
    }
    for (const { folderMessage } of indexed) {
      if (folderMessage && !isOutside(folderMessage.folder)) {
        add(folderMessage);
      }
    }
    for (const one of recent) {
      if (exists(one) && answers(one, all)) {
        add(one);
      }
    }
    return [...all.values()].sort((a, b) => a.date - b.date);
  } catch (error) {
    console.error(error);
    return [message];
  }
}

/* Moves the history below a reply into a closed <details>. */
function foldHistory(doc) {
  const start = [...doc.body.querySelectorAll(`${OUTLOOK}, ${QUOTE}`)].find(
    el => !el.matches(OUTLOOK_LINE) || /^\s*[^\s:]+:/.test(el.textContent));
  if (!start) {
    return null;
  }
  const history = doc.createRange();
  history.selectNodeContents(doc.body);
  if (start.matches(QUOTE)) {
    history.setStartAfter(start);
    if (history.toString().trim()) {
      return null; // the answer is written below the quote or between quotes
    }
  }
  history.setStartBefore(start);
  const details = doc.createElement("details");
  const summary = doc.createElement("summary");
  summary.textContent = "\u2022\u2022\u2022";
  summary.title = "Show the earlier messages quoted here";
  summary.style.cssText = "cursor: pointer; list-style: none; margin-block: 8px;";
  details.append(summary, history.extractContents());
  doc.body.append(details);
  // Leave it open when folding would leave nothing to read.
  details.open = doc.body.innerText.trim() == summary.textContent;
  return details;
}

const isDark = win => win.matchMedia("(prefers-color-scheme: dark)").matches &&
  Services.prefs.getBoolPref("mail.dark-reader.enabled", false);

/* Remembers the colors of a mail; the function it returns brings them back. */
function keepColors(doc) {
  const kept = [...doc.querySelectorAll(COLORS.map(name => `[${name}]`))].map(
    element => [element, COLORS.filter(name => element.hasAttribute(name)).map(
      name => [name, element.getAttribute(name)])]);
  return () => {
    for (const [element, attributes] of kept) {
      for (const [name, value] of attributes) {
        element.setAttribute(name, value);
      }
    }
    for (const style of doc.querySelectorAll("style")) {
      style.textContent = `${style.textContent}`; // drops the changes to its rules
    }
  };
}

/* Once the message in article has loaded (again, after a reload), folds its
 * history and keeps the article exactly as tall as the message. */
function showWhole(article, fold) {
  const browser = article.querySelector("browser");
  let observer;
  let reload; // Thunderbird's own
  article.style.flex = "none";
  browser.addEventListener("MsgLoaded", () => {
    const win = browser.contentWindow;
    const content = win.document.getElementById("messagepane");
    const doc = content.contentDocument;
    const all = win.document.getElementById("messagepanebox");
    win.document.getElementById("singleMessage").classList.add("in-conversation");
    const fit = () => {
      if (!win.msgLoaded) {
        return; // it is being loaded again and keeps its place
      }
      // Measured in a flat window: mail that is as tall as its window would
      // otherwise grow with it for ever.
      content.style.maxHeight = "1px";
      content.getBoundingClientRect(); // hands the new size on to the mail
      const height = doc.scrollingElement.scrollHeight + SPARE_PX;
      content.style.maxHeight = "";
      article.style.minHeight = ""; // ours until loaded, or Thunderbird's guess
      // Not the window's own height: it can still be lower than the header.
      browser.style.blockSize =
        `${all.scrollHeight - content.clientHeight + height}px`;
    };
    if (fold) {
      foldHistory(doc)?.addEventListener("toggle", fit);
    }
    observer?.disconnect();
    observer = new win.ResizeObserver(() => win.requestAnimationFrame(fit));
    observer.observe(content);
    observer.observe(doc.body);
    fit();

    // For the light or dark look Thunderbird loads a mail again, here the whole
    // chain at once, which would lose your place. Its colors are all that differs.
    const restoreColors = keepColors(doc);
    let dark = isDark(win);
    reload ??= win.timeoutReload;
    win.timeoutReload = () => {
      if (isDark(win) == dark) {
        reload();
        return;
      }
      dark = !dark;
      // As soon as all of Thunderbird knows the setting, before it draws again.
      win.queueMicrotask(
        dark ? () => win.adaptMessageForDarkMode(content) : restoreColors);
    };
  }, true);
}

/* Runs action now, or once win has been brought to the front. */
function whenInFront(win, action) {
  if (Services.focus.activeWindow == win) {
    action();
  } else {
    win.addEventListener("activate", action, { once: true });
  }
}

/* The buttons above a message mean that message. Thunderbird hands these to the
 * thread list, where the whole conversation is selected and would be deleted. */
function actOnOneMessage(win, onGone) {
  const { commandController, goDoCommand, MailUtils, MessageArchiver } = win;
  const { deleteMsg, deleteNoTrash } = Ci.nsMsgViewCommandType;
  const remove = (permanently, command) => {
    if (MailUtils.confirmDelete(permanently, win.gDBView, win.gFolder)) {
      win.gDBView.doCommand(command);
      onGone();
    }
  };
  Object.assign(commandController._callbackCommands, {
    cmd_deleteMessage: () => remove(false, deleteMsg),
    cmd_shiftDeleteMessage: () => remove(true, deleteNoTrash),
    cmd_archive() {
      const archiver = new MessageArchiver();
      archiver.interactive = true; // so that it can be undone
      archiver.archiveMessages([win.gMessage]);
      onGone();
    },
  });
  win.goDoCommand = command => commandController.supportsCommand(command)
    ? commandController.doCommand(command) : goDoCommand(command);
}

/* Puts the whole message in the place of what is shown for it now. */
function openMessage(pane, place, message, fold, onGone) {
  const article = pane.document.getElementById("conversationViewMessageBrowserTemplate")
    .content.cloneNode(true).firstElementChild;
  article.dataset.messageId = message.messageId;
  article.style.minHeight = UNLOADED_HEIGHT;
  const browser = article.querySelector("browser");
  browser.addEventListener("load", () => {
    const win = browser.contentWindow;
    // Mail that comes in while you are elsewhere stays unread until you are back.
    const { autoMarkAsRead } = win;
    win.autoMarkAsRead = () => whenInFront(
      pane.browsingContext.topChromeWindow,
      () => article.isConnected && autoMarkAsRead());
    // Reply, Delete and so on act on a list that has the message. The one on
    // screen lacks your own replies (they are in Sent) and what a filter hides;
    // without a list Thunderbird opens the message's own folder.
    const list = pane.gViewWrapper;
    const listed =
      list.displayedFolder == message.folder && !list.search.hasSearchTerms;
    actOnOneMessage(win, () => {
      article.style.display = "none";
      onGone();
    });
    win.displayMessage(message.folder.getUriForMsg(message), listed ? list : null);
    browser.hidden = false;
  }, { capture: true, once: true });
  showWhole(article, fold);
  place.replaceWith(article);
  browser.docShell.allowDNSPrefetch = false;
  return article;
}

/* Takes over what the message pane of a mail tab shows. */
function watch(pane) {
  const { document } = pane;
  const messagePane = document?.getElementById("messagePane");
  if (pane.location?.href != "about:3pane" || panes.has(pane) ||
      !messagePane?.displayMessage) {
    return;
  }
  // Thunderbird makes its one view when it first needs it, or uses this one.
  pane.ChromeUtils.importESModule(VIEW, { global: "current" });
  const view = document.createElement("conversation-view");
  view.hidden = true;
  messagePane.append(view);
  const main = view.shadowRoot.getElementById("mainConversation");
  const total = view.shadowRoot.querySelector(".total");

  let latest = 0;
  /* The conversation of the selected message, or null if you went on to another
   * one meanwhile. */
  const load = async message => {
    const request = ++latest;
    const uri = message.folder.getUriForMsg(message);
    const messages = await conversationOf(message);
    const { gDBView } = pane;
    return request == latest && gDBView?.selection?.count == 1 &&
      gDBView.URIForFirstSelectedMessage == uri ? messages : null;
  };
  const setMessages = messages => {
    view.messages = messages;
    document.l10n.setAttributes(
      total, "total-message-count", { count: messages.length });
  };
  const open = place => {
    const message = view.messages.find(
      ({ messageId }) => messageId == place.dataset.messageId);
    // The oldest message's history is shown nowhere else; a forward's is its
    // text.
    return openMessage(
      pane, place, message, message != view.messages[0] && !isForward(message),
      () => setMessages(view.messages.filter(one => one != message)));
  };
  const nearby = new pane.IntersectionObserver(entries => {
    for (const { isIntersecting, target } of entries) {
      if (isIntersecting) {
        nearby.unobserve(target);
        open(target);
      }
    }
  }, { root: messagePane, rootMargin: "50% 0px" });
  const openWhenNear = place => nearby.observe(place);
  const placeFor = ({ messageId }) => {
    const place = document.createElement("article");
    place.dataset.messageId = messageId;
    place.style.minHeight = UNLOADED_HEIGHT;
    return place;
  };

  view.clear = () => {
    // Its own way fails when the first message has not loaded yet.
    nearby.disconnect();
    main.replaceChildren();
    Object.getPrototypeOf(view).clear.call(view);
  };

  let ready = null; // a conversation that is known already
  view.show = async message => {
    const messages = ready ?? await load(message);
    if (!messages) {
      return;
    }
    // The view shows what the index answers. This is that answer, complete.
    const items = messages.map(
      one => ({ folderMessage: one, headerMessageID: one.messageId }));
    const conversation = {
      getMessagesCollection: listener => listener.onQueryCompleted({ items }),
    };
    view.hidden = false;
    view.onQueryCompleted({ items: [{ conversation }] });

    // It lists previews, oldest first, and then the newest message, opened. Turn
    // that around and open each message when it comes near the screen.
    const places = [...main.children].reverse();
    places[0] = placeFor(messages.at(-1));
    for (const place of places) {
      place.style.minHeight = UNLOADED_HEIGHT;
    }
    main.replaceChildren(...places);
    messagePane.scrollTop = 0;

    const clicked = places.findIndex(
      ({ dataset }) => dataset.messageId == message.messageId);
    const newer = messages.slice(messages.length - clicked);
    if (pane.gDBView.numSelected > 1 ||
        !newer.some(one => one.folder == message.folder)) {
      places.forEach(openWhenNear);
      return;
    }
    // An older message of an unfolded thread was clicked: go there. The others
    // wait until it has its size, or they would push it off the screen.
    const [place] = places.splice(clicked, 1);
    const article = open(place);
    article.scrollIntoView();
    article.querySelector("browser").addEventListener("MsgLoaded", () => {
      article.scrollIntoView();
      places.forEach(openWhenNear);
    }, { capture: true, once: true });
    setTimeout(() => places.forEach(openWhenNear), INDEX_MS); // if it never loads
  };

  const displayAlone = messagePane.displayMessage;
  messagePane.displayMessage = async uri => {
    latest++;
    const message = uri && pane.gDBView.hdrForFirstSelectedMessage;
    if (message && messagePane.isConversationView && !isOutside(message.folder)) {
      const messages = await load(message);
      if (!messages) {
        return;
      }
      if (messages.length > 1) {
        try {
          ready = messages;
          messagePane.displayMessages([message]);
        } finally {
          ready = null;
        }
        return;
      }
    }
    displayAlone.call(messagePane, uri);
  };

  /* Adds a new message if it answers what is on screen. */
  const add = message => {
    const { gDBView } = pane;
    const alone = view.hidden && messagePane.isMessageBrowserVisible() &&
      gDBView?.numSelected && gDBView.hdrForFirstSelectedMessage;
    const shown = new Set((alone ? [alone] : view.hidden ? [] : view.messages)
      .map(one => one.messageId));
    if (shown.has(message.messageId) || !answers(message, shown)) {
      return;
    }
    if (alone) {
      messagePane.displayMessage(gDBView.URIForFirstSelectedMessage);
      return;
    }
    // Show it, unless you are reading further down and somebody else sent it.
    const show = message.folder.isSpecialFolder(SentMail, true) ||
      main.getBoundingClientRect().top >= messagePane.getBoundingClientRect().top;
    setMessages([...view.messages, message]);
    const place = placeFor(message);
    main.prepend(place);
    openWhenNear(place);
    if (show) {
      messagePane.scrollTop = 0;
    }
  };

  const stop = () => {
    nearby.disconnect();
    delete messagePane.displayMessage;
    view.remove();
  };
  panes.set(pane, { add, stop });
  pane.addEventListener("unload", () => panes.delete(pane), { once: true });
}

function onFolderChanged(event) {
  watch(event.target.documentGlobal ?? event.target);
}

function onAdded(message) {
  if (!exists(message) || isOutside(message.folder)) {
    return;
  }
  recent = [
    ...recent.filter(({ messageId }) => messageId != message.messageId), message,
  ].slice(-RECENT);
  for (const { add } of panes.values()) {
    add(message);
  }
}

// The only signal that also comes for a reply that Exchange has saved in Sent.
const folderListener = {
  QueryInterface: ChromeUtils.generateQI(["nsIFolderListener"]),
  onFolderAdded() {},
  onMessageAdded: (_folder, message) => setTimeout(onAdded, FILTER_MS, message),
};

this.fullConversation = class extends ExtensionCommon.ExtensionAPI {
  onStartup() {
    MailServices.mailSession.AddFolderListener(
      folderListener, Ci.nsIFolderListener.added);
    ExtensionSupport.registerWindowListener(LISTENER_ID, {
      chromeURLs: ["chrome://messenger/content/messenger.xhtml"],
      onLoadWindow(win) {
        win.addEventListener("folderURIChanged", onFolderChanged);
        // At startup the first folder can be open before the add-on is.
        for (const tab of win.document.getElementById("tabmail")?.tabInfo ?? []) {
          if (tab.chromeBrowser) {
            watch(tab.chromeBrowser.contentWindow);
          }
        }
      },
    });
  }

  onShutdown(isAppShutdown) {
    if (isAppShutdown) {
      return;
    }
    MailServices.mailSession.RemoveFolderListener(folderListener);
    ExtensionSupport.unregisterWindowListener(LISTENER_ID);
    for (const win of Services.wm.getEnumerator("mail:3pane")) {
      win.removeEventListener("folderURIChanged", onFolderChanged);
    }
    for (const { stop } of panes.values()) {
      stop();
    }
    panes.clear();
  }

  getAPI() {
    return { fullConversation: {} };
  }
};
