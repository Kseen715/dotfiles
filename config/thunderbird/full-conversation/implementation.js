/* Full conversation: shows the whole chain of any message like Outlook does.
 *
 * Thunderbird's own conversation view (a beta) opens only the last message and
 * shows the others as one-line previews. It needs two messages of the chain in
 * one folder, so your reply in Sent stays hidden until somebody answers, and it
 * never updates. Here every message is open, newest first, with the history it
 * repeats folded, and a message you send or get joins the chain at once. A chain
 * loads out of sight and then takes the place of what was shown in one go.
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
// Height a message has until it has loaded, so that a long chain loads a few
// messages at a time, on scrolling.
// shortcut: opened messages stay loaded, about 10 MB each, until another
// conversation is opened; unload the far ones if long chains get heavy.
const UNLOADED_PX = 300;
// Windows for messages that are loaded ahead, about what a screen shows: loading
// one takes longer than loading a message into it.
const SPARE_WINDOWS = 3;
// For what is still loading: it has a layout, and so a size, but is not seen.
const UNSEEN = "position: absolute; inset-inline: 0; visibility: hidden;";
// Room for a horizontal scroll bar under a wide message.
const SCROLL_BAR_PX = 20;
// Where the history under a reply starts. Outlook's own runs to the end of the
// message: Outlook on the web marks it with an id, desktop Outlook with a line
// that has "From:" right below it. Others put it in a quote.
const OUTLOOK_LINE = 'div[style*="border-top:"][style*="solid"]';
const OUTLOOK = `#appendonsend, #divRplyFwdMsg, ${OUTLOOK_LINE}`;
const QUOTE = 'blockquote[type="cite"], .gmail_quote';
// Folders whose messages are not part of a chain (any more, or yet).
const { Drafts, Templates, Queue, Trash, Junk, SentMail } = Ci.nsMsgFolderFlags;
const OUTSIDE = Drafts | Templates | Queue | Trash | Junk;
// How long to wait for the search index, a message or its pictures before going
// on without them.
const WAIT_MS = 1000;
// How many messages to remember until the search index has them.
const RECENT = 50;
// How long a filter gets to move a new message before it is looked at.
const FILTER_MS = 100;
// What "Move to" and "Copy to" offer to do again.
const LAST_FOLDER = "mail.last_msg_movecopy_target_uri";
const LAST_WAS_MOVE = "mail.last_msg_movecopy_was_move";
// The attributes Thunderbird strips from a mail to make it dark.
const COLORS = ["style", "bgcolor", "color", "text", "link", "vlink", "fill"];

const panes = new Map(); // about:3pane window -> { add, stop }
let recent = []; // headers of the messages added last, oldest first

const isOutside = folder => folder.isSpecialFolder(OUTSIDE, true);
const isForward = message => /^(fwd?|пересл):/i.test(message.mime2DecodedSubject);
const references = message => Array.from(
  { length: message.numReferences }, (_, i) => message.getStringReference(i));
const answers = (message, ids) => references(message).some(id => ids.has(id));
const byDate = (a, b) => a.date - b.date;

function exists(message) {
  try {
    return message.folder.msgDatabase.containsKey(message.messageKey);
  } catch {
    return false;
  }
}

/* What promise resolves to, or nothing if that takes too long. */
const inTime = promise => Promise.race([
  promise, new Promise(resolve => setTimeout(resolve, WAIT_MS))]);

/* What the search index answers; nothing if it does not react. */
const ask = async query => await inTime(new Promise(resolve => query({
  onItemsAdded() {},
  onItemsModified() {},
  onItemsRemoved() {},
  onQueryCompleted: ({ items }) => resolve(items),
}))) ?? [];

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
    return [...all.values()].sort(byDate);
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

/* Resolves when doc has its style sheet and its pictures, and Thunderbird, which
 * waits for the same event, has made the wide ones fit. */
const complete = doc => new Promise(resolve => {
  if (doc.readyState == "complete") {
    resolve();
  } else {
    doc.defaultView.addEventListener(
      "load", () => setTimeout(resolve, 0), { once: true });
  }
});

/* Once the message in article has loaded (again, after a reload), folds its
 * history and keeps the article exactly as tall as the message. Resolves when it
 * has that height for the first time. */
function showWhole(article, fold) {
  const { promise, resolve } = Promise.withResolvers();
  const browser = article.querySelector("browser");
  let observer;
  let reload; // Thunderbird's own
  article.style.flex = "none";
  browser.addEventListener("MsgLoaded", async () => {
    const win = browser.contentWindow;
    const content = win.document.getElementById("messagepane");
    const doc = content.contentDocument;
    const all = win.document.getElementById("messagepanebox");
    win.document.getElementById("singleMessage").classList.add("in-conversation");
    // The attachments would give way in a low window and be measured too low.
    win.document.getElementById("attachmentView").style.flexShrink = "0";
    observer?.disconnect();
    const history = fold && foldHistory(doc);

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

    // Looking at its layout any earlier would draw it without its style: white,
    // and with another height.
    await inTime(complete(doc));
    const fit = () => {
      if (!win.msgLoaded || content.contentDocument != doc) {
        return; // it is being loaded again and keeps its place
      }
      // Measured in a flat window: mail that is as tall as its window would
      // otherwise grow with it for ever.
      content.style.maxHeight = "1px";
      content.getBoundingClientRect(); // hands the new size on to the mail
      const height = doc.scrollingElement.scrollHeight + SCROLL_BAR_PX;
      content.style.maxHeight = "";
      article.style.minHeight = ""; // ours until loaded, or Thunderbird's guess
      // Not the window's own height: it can still be lower than the header.
      browser.style.blockSize =
        `${all.scrollHeight - content.clientHeight + height}px`;
    };
    if (content.contentDocument != doc) {
      return;
    }
    if (history) {
      // Leave it open when folding would leave nothing to read.
      history.open =
        doc.body.innerText.trim() == history.firstElementChild.textContent;
      history.addEventListener("toggle", fit);
    }
    observer = new win.ResizeObserver(() => win.requestAnimationFrame(fit));
    observer.observe(content);
    observer.observe(doc.body);
    fit();
    resolve();
  }, true);
  return promise;
}

/* Runs action now, or once win has been brought to the front. */
function whenInFront(win, action) {
  if (Services.focus.activeWindow == win) {
    action();
  } else {
    win.addEventListener("activate", action, { once: true });
  }
}

/* The buttons above a message and its menu mean that message. Thunderbird hands
 * these to the thread list, where the whole conversation is selected and would be
 * deleted. */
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
    cmd_moveMessage(folder) {
      if (folder != win.gFolder) {
        MailServices.copy.copyMessages(win.gFolder, [win.gMessage], folder, true,
          null, true, true); // so that it can be undone
        Services.prefs.setStringPref(LAST_FOLDER, folder.URI);
        Services.prefs.setBoolPref(LAST_WAS_MOVE, true);
        onGone();
      }
    },
    cmd_moveToFolderAgain() {
      commandController.doCommand(
        Services.prefs.getBoolPref(LAST_WAS_MOVE) ? "cmd_moveMessage"
          : "cmd_copyMessage",
        MailUtils.getOrCreateFolder(Services.prefs.getStringPref(LAST_FOLDER)));
    },
  });
  win.goDoCommand = command => commandController.supportsCommand(command)
    ? commandController.doCommand(command) : goDoCommand(command);
}

/* Adds an article with a window for a message to the spare ones. */
function addSpare(spares) {
  const article = spares.ownerDocument
    .getElementById("conversationViewMessageBrowserTemplate")
    .content.cloneNode(true).firstElementChild;
  const browser = article.querySelector("browser");
  article.windowLoaded = new Promise(resolve => browser.addEventListener(
    "load", resolve, { capture: true, once: true }));
  spares.append(article);
  browser.docShell.allowDNSPrefetch = false;
  return article;
}

/* Fills up the spare ones while there is nothing else to do. */
function refill(pane, spares) {
  pane.requestIdleCallback(() => {
    if (spares.isConnected && spares.childElementCount < SPARE_WINDOWS) {
      addSpare(spares);
      refill(pane, spares);
    }
  });
}

/* Loads message into article. Resolves when it has its height. */
async function openMessage(pane, article, message, fold, onScreen, onGone) {
  const browser = article.querySelector("browser");
  const whole = showWhole(article, fold);
  await article.windowLoaded;
  const win = browser.contentWindow;
  // Mail that comes in while you are elsewhere stays unread until you are back,
  // and so does a chain that you left before it came on screen.
  const { autoMarkAsRead } = win;
  win.autoMarkAsRead = async () => {
    await onScreen;
    whenInFront(pane.browsingContext.topChromeWindow,
      () => article.isConnected && autoMarkAsRead());
  };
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
  // A bar above the text, for blocked pictures for example, would slide in and
  // push the text down.
  Object.defineProperty(win.gMessageNotificationBar.msgNotificationBar,
    "_allowAnimation", { value: false });
  win.displayMessage(message.folder.getUriForMsg(message), listed ? list : null);
  browser.hidden = false;
  await inTime(whole);
}

/* A view of its own for these messages, oldest first. It gets ready out of sight
 * and comes on screen when Thunderbird calls its show(). */
function makeChain(pane, spares, messages) {
  const { document } = pane;
  const messagePane = document.getElementById("messagePane");
  const onScreen = Promise.withResolvers();
  const view = document.createElement("conversation-view");
  // Before it is added: it must never push down what you are reading.
  view.style.cssText = `${UNSEEN} overflow: hidden; block-size: 100%;` +
    `inset-block-start: ${messagePane.scrollTop}px;`;
  messagePane.prepend(view); // Thunderbird shows the first one that it finds
  view.hidden = false;
  const find = selector => view.shadowRoot.querySelector(selector);
  const main = find("#mainConversation");
  find(".title").textContent = messages[0].mime2DecodedSubject;

  const describe = async () => {
    const counts = Object.entries({
      total: messages.length,
      new: messages.filter(({ isNew }) => isNew).length,
      unread: messages.filter(({ isRead }) => !isRead).length,
    }).filter(([, count]) => count);
    const [total, ...details] = await view.l10n.formatValues(counts.map(
      ([what, count]) => ({ id: `${what}-message-count`, args: { count } })));
    find(".total").textContent = total;
    find(".details").textContent = new Intl.ListFormat(
      Services.locale.appLocalesAsBCP47, { style: "narrow" }).format(details);
  };
  /* Puts the whole message in the place of what stands for it now. Resolves to
   * its article once that can be seen. */
  const open = async place => {
    const article = spares.firstElementChild ?? addSpare(spares);
    place.parentNode.moveBefore(article, place); // its window stays loaded
    place.remove();
    Object.assign(article.dataset, place.dataset);
    article.style.cssText = place.style.cssText;

    const message = messages.find(
      ({ messageId }) => messageId == place.dataset.messageId);
    // The oldest message's history is shown nowhere else; a forward's is its
    // text.
    const fold = message != messages[0] && !isForward(message);
    await openMessage(pane, article, message, fold, onScreen.promise, () => {
      messages = messages.filter(one => one != message);
      describe();
    });
    article.style.visibility = "";
    return article;
  };
  const nearby = new pane.IntersectionObserver(entries => {
    for (const { isIntersecting, target } of entries) {
      if (isIntersecting) {
        nearby.unobserve(target);
        open(target).then(() => refill(pane, spares));
      }
    }
  }, { root: messagePane, rootMargin: "100% 0px" });
  const placeFor = ({ messageId, date }) => {
    const place = document.createElement("article");
    Object.assign(place.dataset, { messageId, date });
    place.style.cssText = `visibility: hidden; min-height: ${UNLOADED_PX}px;`;
    return place;
  };
  const places = messages.map(placeFor).reverse();
  main.append(...places);

  let start = 0;
  let unopened = places;
  /* Loads what the first screen will show. */
  const getReady = async selected => {
    const described = describe();
    // Go to an older message if you clicked that one in an unfolded thread.
    const clicked = places.findIndex(
      ({ dataset }) => dataset.messageId == selected.messageId);
    const newer = messages.slice(messages.length - clicked);
    if (pane.gDBView.numSelected == 1 &&
        newer.some(({ folder }) => folder == selected.folder)) {
      start = clicked;
    }
    unopened = [...places.slice(start), ...places.slice(0, start).reverse()];
    let room = messagePane.clientHeight;
    while (room > 0 && unopened.length) {
      const articles = await Promise.all(
        unopened.splice(0, Math.ceil(room / UNLOADED_PX)).map(open));
      room -= articles.reduce((sum, { offsetHeight }) => sum + offsetHeight, 0);
    }
    await described;
  };

  // Thunderbird calls these two.
  view.show = () => {
    view.style.cssText = "";
    messagePane.scrollTop = 0;
    if (start) {
      const { style } = main.children[start];
      style.scrollMarginBlockStart = `${find("header").offsetHeight}px`;
      main.children[start].scrollIntoView();
    }
    unopened.splice(0).forEach(place => nearby.observe(place));
    onScreen.resolve();
  };
  view.clear = () => {
    nearby.disconnect();
    unopened = [];
    view.remove();
  };

  // Where each one is or was: one that you archived arrives in another folder and
  // stays away, one that you deleted returns to its own when you undo that.
  const homes = new Map(messages.map(one => [one.messageId, one.folder]));
  /* Adds a new message if it answers one of these. */
  const add = async message => {
    const { messageId, folder } = message;
    if (messages.some(one => one.messageId == messageId) ||
        (homes.get(messageId) ?? folder) != folder || !answers(message, homes)) {
      return;
    }
    homes.set(messageId, folder);
    messages = [...messages, message].sort(byDate);
    const place = placeFor(message);
    const unseen = document.createElement("div");
    unseen.style.cssText = UNSEEN;
    unseen.append(place);
    main.prepend(unseen);
    const article = await open(place);
    main.moveBefore(article, [...main.children].find(
      ({ dataset }) => dataset.date <= message.date) ?? null);
    unseen.remove();
    describe();
    // Show it, unless you are reading further down and somebody else sent it.
    const atTop = main.getBoundingClientRect().top >=
      messagePane.getBoundingClientRect().top;
    if (article == main.firstElementChild &&
        (atTop || folder.isSpecialFolder(SentMail, true))) {
      messagePane.scrollTop = 0;
    }
  };
  return { view, getReady, add };
}

/* Takes over what the message pane of a mail tab shows. */
function watch(pane) {
  const messagePane = pane.document?.getElementById("messagePane");
  if (pane.location?.href != "about:3pane" || panes.has(pane) ||
      !messagePane?.displayMessages) {
    return;
  }
  pane.ChromeUtils.importESModule(VIEW, { global: "current" });
  const { displayMessage, displayMessages } = messagePane;
  const { openContextMenu } = pane;
  const spares = pane.document.createElement("div");
  spares.hidden = true;
  messagePane.append(spares);
  refill(pane, spares);

  let chain = null; // the one shown last
  let next = null; // the one that is getting ready
  let latest = null; // stands for the request it is for
  const endRequest = () => {
    latest = null;
    next?.view.clear();
    next = null;
    messagePane.style.pointerEvents = "";
  };
  /* Shows the conversation of the selected message. If it has fewer messages
   * than that, or if this fails, Thunderbird shows it its own way. */
  const show = async (message, least, showOwn) => {
    endRequest();
    const request = {};
    latest = request;
    const uri = message.folder.getUriForMsg(message);
    const isWanted = () => request == latest &&
      pane.gDBView?.selection?.count == 1 &&
      pane.gDBView.URIForFirstSelectedMessage == uri;
    // What is on screen stays there meanwhile, but its Delete button could
    // already mean the new selection.
    messagePane.style.pointerEvents = "none";
    try {
      const messages = await conversationOf(message);
      if (!isWanted()) {
        return;
      }
      if (messages.length < least) {
        showOwn();
        return;
      }
      next = makeChain(pane, spares, messages);
      await inTime(next.getReady(message));
      if (!isWanted()) {
        return;
      }
      displayMessages.call(messagePane, [message]);
      if (messagePane.conversationView == next.view) {
        chain = next;
        next = null;
        recent.filter(exists).forEach(one => chain.add(one));
      }
    } catch (error) {
      console.error(error);
      if (isWanted()) {
        next?.view.clear();
        showOwn();
      }
    } finally {
      if (request == latest) {
        endRequest();
        refill(pane, spares);
      }
    }
  };

  messagePane.displayMessage = uri => {
    const message = uri && pane.gDBView.hdrForFirstSelectedMessage;
    const showOwn = () => displayMessage.call(messagePane, uri);
    if (message && messagePane.isConversationView && !isOutside(message.folder)) {
      show(message, 2, showOwn);
    } else {
      endRequest();
      showOwn();
    }
  };
  messagePane.displayMessages = (messages = []) => {
    const showOwn = () => displayMessages.call(messagePane, messages);
    if (messages.length && messagePane.isConversationView &&
        pane.gDBView?.selection.count == 1) {
      show(pane.gDBView.hdrForFirstSelectedMessage, 1, showOwn);
    } else {
      endRequest();
      showOwn();
    }
  };

  // Right-clicked in a chain, a message opens its own menu. The one of this window
  // means what is selected in the list: the whole chain.
  pane.openContextMenu = (event, browser) => {
    if (browser.id != "messagepane" || !chain?.view.isConnected) {
      return openContextMenu(event, browser);
    }
    const { mailContextMenu, document, devicePixelRatio } = browser.documentGlobal;
    const { screenXDevPx, screenYDevPx } = event.data.context;
    mailContextMenu.setAsMessagePaneContextMenu(
      event.data, event.target.browsingContext);
    document.getElementById("mailContext").openPopupAtScreen(
      screenXDevPx / devicePixelRatio, screenYDevPx / devicePixelRatio, true);
    return true;
  };

  /* Adds a new message if it answers what is on screen. */
  const add = message => {
    const { gDBView } = pane;
    if (chain?.view.isConnected) {
      chain.add(message);
    } else if (messagePane.isMessageBrowserVisible() && gDBView?.numSelected) {
      const { messageId } = gDBView.hdrForFirstSelectedMessage;
      if (message.messageId != messageId &&
          answers(message, new Set([messageId]))) {
        messagePane.displayMessage(gDBView.URIForFirstSelectedMessage);
      }
    }
  };

  const stop = () => {
    endRequest();
    delete messagePane.displayMessage;
    delete messagePane.displayMessages;
    pane.openContextMenu = openContextMenu;
    chain?.view.clear();
    spares.remove();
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
