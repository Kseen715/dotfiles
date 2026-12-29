#!/usr/bin/env python3
"""Open a long mail chain in a headless Thunderbird; check it is all readable.

Skips when Thunderbird is not installed."""

import thunderbird_live

LINE = '<div><div style="border:none;border-top:solid #E1E1E1 1.0pt">'
OUTLOOK = LINE + "<p><b>From:</b> Ann</p></div></div><p>HISTORY</p>"
# Bodies, oldest first. None is an ordinary Outlook reply.
SPECIAL = {
    0: "<p>TEXT</p>" + OUTLOOK,
    1: "<p>TEXT</p><hr><div id=divRplyFwdMsg>From: Ann</div><p>HISTORY</p>",
    2: "Ann wrote:<blockquote type=cite>HISTORY</blockquote><p>TEXT</p>",
    3: "<p>TEXT</p>" + OUTLOOK,  # a forward
    4: OUTLOOK + "<p>TEXT</p>",
    7: "<p>TEXT</p><p style='height: 900px'></p>" + OUTLOOK,
    # As tall as its window, which must not make the window grow for ever.
    12: "<table height='100%'><tr><td>TEXT</td></tr></table>",
}
COUNT = 14
# In these the history is all there is to read, or the answer is inside it.
UNFOLDED = {0, 2, 3, 4, 12}
# Your own replies: they are not in the folder on screen.
SENT = {6, 13}

VIEW = """
  const { Gloda } = ChromeUtils.importESModule(
    "resource:///modules/gloda/GlodaPublic.sys.mjs");
  const win = Services.wm.getMostRecentWindow("mail:3pane");
  const pane = await until("opening the mail tab", () => {
    const found = win.document.getElementById("tabmail").currentAbout3Pane;
    return found?.threadTree && found;
  });
  pane.displayFolder(folders[0].URI);
  await until("indexing", () => folders.every(folder =>
    [...folder.messages].every(message => Gloda.isMessageIndexed(message))));
  const scroller = pane.document.getElementById("messagePane");
  // The chain on screen, not one that is still loading.
  const chain = () => scroller.conversationView?.isConnected &&
    scroller.conversationView.shadowRoot;

  // Click an older message of the unfolded thread.
  pane.goDoCommand("cmd_expandAllThreads");
  const rows = [...Array(pane.gDBView.rowCount).keys()];
  pane.threadTree.selectedIndex = rows.find(i =>
    pane.gDBView.getMsgHdrAt(i).messageId == "m5@example.com");
  const shown = await until("opening the clicked message", chain);
  await sleep(1000);
  const clickedAt = shown.querySelector('[data-message-id="m5@example.com"]')
    .getBoundingClientRect().top -
    shown.querySelector("header").getBoundingClientRect().bottom;
  const newestIsRead = [...folders[0].messages].find(message =>
    message.messageId == "m12@example.com").isRead;
  pane.threadTree.selectedIndex = -1;
  await until("closing the conversation", () => !chain());

  pane.goDoCommand("cmd_collapseAllThreads");
  pane.threadTree.selectedIndex = 0;
  const main = (await until("opening the conversation", chain))
    .getElementById("mainConversation");
  const open = () => [...main.querySelectorAll("browser")];
  const content = browser =>
    browser.contentDocument.getElementById("messagepane");
  const loaded = () => main.children.length > 1 && open().length > 1 &&
    open().every(browser => browser.contentWindow.msgLoaded);
  const height = browser => browser.clientHeight;

  await until("loading the first messages", loaded);
  await sleep(700);
  const openAtFirst = open().length;
  const [newest] = open();

  const after = async change => {
    const before = height(newest);
    change();
    await until("resizing the window", () => height(newest) != before);
    await sleep(300);
    return height(newest);
  };
  const doc = content(newest).contentDocument;
  const details = doc.querySelector("details");
  const late = doc.createElement("div");
  late.style.height = "500px"; // an image that arrives late
  const heights = [
    height(newest),
    await after(() => (details.open = true)),
    await after(() => (details.open = false)),
    await after(() => doc.body.append(late)),
  ];

  const { x, y } = newest.getBoundingClientRect();
  pane.windowUtils.sendWheelEvent(x + 60, y + 250, 0, 200, 0,
    pane.WheelEvent.DOM_DELTA_PIXEL, 0, 0, 0, 0);
  const wheelScrolls = await until("scrolling with the mouse wheel", () =>
    scroller.scrollTop > 0);

  await until("opening every message on the way down", () => {
    scroller.scrollTop += 400;
    return open().length == main.children.length && loaded();
  });
  await sleep(700);
  const messages = open().map(browser => {
    const pane = content(browser);
    const doc = pane.contentDocument;
    return {
      id: browser.parentNode.dataset.messageId,
      buttonsActOn: browser.contentWindow.gDBView.getSelectedMsgHdrs().map(
        header => header.messageId),
      folded: Boolean(doc.querySelector("details:not([open])")),
      visible: doc.body.innerText,
      cutOff: doc.scrollingElement.scrollHeight - pane.clientHeight,
      height: height(browser),
      gap: browser.parentNode.offsetHeight - height(browser),
    };
  });
  await sleep(500);
  const grown = open().filter((browser, i) =>
    height(browser) != messages[i].height).length;

  // Switch the background of the mails from dark to light and back.
  late.remove();
  await sleep(300);
  const place = open().at(-2);
  place.scrollIntoView();
  const placeAt = () => place.getBoundingClientRect().top;
  const colors = () => JSON.stringify(open().map(browser => {
    const doc = content(browser).contentDocument;
    return [...doc.querySelectorAll("html, body, body *")].map(element => {
      const style = doc.defaultView.getComputedStyle(element);
      return [style.color, style.backgroundColor];
    });
  }));
  const switches = [];
  for (const look of ["light", "dark"]) {
    const start = placeAt();
    const docs = open().map(browser => content(browser).contentDocument);
    place.contentDocument.getElementById("disableDarkReader").click();
    await sleep(300);
    const switched = colors();
    const moved = placeAt() - start;
    const loadedAgain = open().filter((browser, i) =>
      content(browser).contentDocument != docs[i]).length;
    open().forEach(browser => browser.contentWindow.ReloadMessage());
    await until("loading the mails again", loaded);
    await sleep(500);
    switches.push({
      look, moved, loadedAgain, asIfLoadedAgain: switched == colors(),
      blackText: switched.includes('"rgb(0, 0, 0)"'),
      movedByLoading: placeAt() - start,
    });
  }

  const press = (place, button) =>
    open()[place].contentDocument.getElementById(button).click();
  const ids = headers => headers.map(header => header.messageId);
  const left = () => [...folders[0].messages];
  const onScreen = () => ids(open().filter(browser => browser.clientHeight)
    .map(browser => browser.contentWindow.gMessage));
  const before = left().length;
  press(1, "hdrTrashButton");
  press(2, "hdrArchiveButton");
  press(3, "hdrJunkButton");
  await until("deleting and archiving", () => left().length <= before - 2);

  // The right-click menu of a message, and Undo.
  const place9 = open()[4];
  place9.scrollIntoView();
  await sleep(300);
  const popup = new Promise(resolve => [pane, place9.contentWindow].forEach(
    one => one.addEventListener("popupshown", resolve, { once: true })));
  const page = content(place9).contentWindow;
  const { left: textX, top: textY } =
    page.document.querySelector("p").getBoundingClientRect();
  page.synthesizeMouseEvent("contextmenu", textX + 5, textY + 5,
    { button: 2, clickCount: 1 });
  const { target: menu } = await popup;
  const menuActsOn =
    ids(menu.ownerDocument.defaultView.gDBView.getSelectedMsgHdrs());
  menu.activateItem(menu.querySelector("#navContext-delete"));
  await until("deleting with the menu", () => left().length <= before - 3);
  await sleep(500);
  const withoutOne = onScreen();
  MailServices.txns.transactionManager.undoTransaction();
  await until("undoing that", () => left().length == before - 2);
  await until("bringing it back", () => onScreen().length > withoutOne.length);
  return {
    clickedAt, newestIsRead, openAtFirst, heights, wheelScrolls, messages, grown,
    switches, menuActsOn, withoutOne,
    left: ids(left()),
    spam: ids(left().filter(header =>
      header.getStringProperty("junkscore") == "100")),
    stillShown: onScreen(),
  };
"""


# Turns the mail that follows into one with an attachment.
ATTACHMENT = """Content-Type: multipart/mixed; boundary=part

--part
Content-Type: application/octet-stream
Content-Disposition: attachment; filename=plan.bin

1
--part
"""


def chain():
    mail = {"Chain": "", "Sent": ""}
    for i in range(COUNT):
        body = SPECIAL.get(i, "<p>TEXT</p>" + OUTLOOK)
        body = body.replace("TEXT", f"TEXT{i}.").replace("HISTORY", f"OLD{i}.")
        prefix = "" if i == 0 else "FW: " if i == 3 else "RE: "
        parents = " ".join(f"<m{parent}@example.com>" for parent in range(i))
        thread = f"References: {parents}\n" if i else ""
        mail["Sent" if i in SENT else "Chain"] += (
            "From - Tue Dec 29 10:00:00 2026\n"
            f"Message-ID: <m{i}@example.com>\n"
            f"Date: Tue, 29 Dec 2026 10:{i:02}:00 +0000\n"
            "From: Ann <ann@example.com>\nTo: Me <me@example.com>\n"
            f"Subject: {prefix}status\n{thread}MIME-Version: 1.0\n"
            + (ATTACHMENT if i == 9 else "")
            + "Content-Type: text/html; charset=utf-8\n\n"
            "<html><head><style>td { background: white }</style></head>"
            f"<body bgcolor=white text=black>{body}"
            "<p style='color: black'>Bye</p></body></html>\n\n"
        )
    return mail


def main():
    dark = {"ui.systemUsesDarkTheme": 1}
    result = thunderbird_live.run("full-conversation", chain(), VIEW, dark)
    assert abs(result["clickedAt"]) < 2, "a clicked message is below the title"
    assert not result["newestIsRead"], "what you have not seen stays unread"
    messages = result["messages"]
    order = [f"m{i}@example.com" for i in reversed(range(COUNT))]
    assert [message["id"] for message in messages] == order, "newest first"
    assert result["openAtFirst"] < COUNT, "a long chain loads on scrolling"
    for i, message in zip(reversed(range(COUNT)), messages, strict=True):
        assert f"TEXT{i}." in message["visible"], (i, message)
        assert message["buttonsActOn"] == [message["id"]], (i, message)
        assert message["folded"] == (i not in UNFOLDED), (i, message)
        assert (f"OLD{i}." in message["visible"]) == (i in UNFOLDED - {12}), (
            i,
            message,
        )
        assert message["cutOff"] <= 0, ("needs its own scroll bar", i, message)
        assert message["gap"] < 15, ("empty space below", i, message)
    first, unfolded, folded, late = result["heights"]
    assert unfolded > first == folded, "the window follows the folding"
    assert late >= first + 500, "the window follows late images"
    assert result["grown"] == 0, "a window keeps growing"
    for switch in result["switches"]:
        assert switch["loadedAgain"] == 0, ("no mail is loaded again", switch)
        assert switch["moved"] == 0, ("your place in the chain stays", switch)
        assert switch["asIfLoadedAgain"], ("the colors are right", switch)
        assert switch["blackText"] == (switch["look"] == "light"), switch
        assert switch["movedByLoading"] == 0, switch
    # Delete on m12, Archive on m11 and Spam on m10 leave the others alone, and
    # so does Delete in the menu of m9, which is undone.
    still = [i for i in order if i not in order[1:3]]
    assert result["menuActsOn"] == ["m9@example.com"]
    assert result["withoutOne"] == [i for i in still if i != "m9@example.com"]
    assert result["stillShown"] == still, "Undo brings it back to its place"
    in_folder = [i for i in range(COUNT) if i not in SENT | {11, 12}]
    assert sorted(result["left"]) == sorted(
        f"m{i}@example.com" for i in in_folder
    )
    assert result["spam"] == ["m10@example.com"]


if __name__ == "__main__":
    main()
