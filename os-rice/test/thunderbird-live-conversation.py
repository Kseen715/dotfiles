#!/usr/bin/env python3
"""Reply to a mail and get an answer; check both join the open conversation.

Uses a headless Thunderbird and a mail server on this machine that throws
everything away. Skips when Thunderbird is not installed."""

import socketserver
import threading

import thunderbird_live

STEPS = """
  const { Gloda } = ChromeUtils.importESModule(
    "resource:///modules/gloda/GlodaPublic.sys.mjs");
  const [inbox] = folders;
  inbox.QueryInterface(Ci.nsIMsgLocalMailFolder);
  const win = Services.wm.getMostRecentWindow("mail:3pane");
  const pane = await until("opening the mail tab", () => {
    const found = win.document.getElementById("tabmail").currentAbout3Pane;
    return found?.threadTree && found;
  });
  pane.displayFolder(inbox.URI);
  await until("indexing", () => folders.every(folder =>
    [...folder.messages].every(message => Gloda.isMessageIndexed(message))));

  const row = id => {
    const { gDBView } = pane;
    return [...Array(gDBView.rowCount).keys()].find(
      i => gDBView.getMsgHdrAt(i).messageId == id);
  };
  const select = id => (pane.threadTree.selectedIndex = row(id));
  // What the message pane shows, top to bottom; "alone" without a conversation.
  const text = browser =>
    browser?.contentWindow?.msgLoaded && browser.contentDocument
      .getElementById("messagepane").contentDocument.body?.innerText.trim();
  const shown = () => {
    if (!pane.messagePane.messageBrowser.hidden) {
      return ["alone", text(pane.messagePane.messageBrowser)];
    }
    const view = pane.document.querySelector("conversation-view");
    return view?.hidden === false ? [...view.shadowRoot.querySelectorAll(
      "#mainConversation > article")].filter(article => article.clientHeight)
      .map(article => text(article.querySelector("browser"))) : [];
  };
  const step = {};
  const see = async (name, wanted) => {
    const matches = () => {
      const now = shown();
      return now.length == wanted.length &&
        wanted.every((word, i) => now[i] && now[i].startsWith(word));
    };
    for (let i = 0; i < 40 && !matches(); i++) {
      await sleep(100);
    }
    step[name] = matches() ? "ok" : `wanted ${wanted}, got ${
      JSON.stringify(shown())}`;
  };
  const receive = (id, parents, body, other = "") => inbox.addMessage(
    `From - Tue Dec 29 11:00:00 2026\\nMessage-ID: <${id}>\\n` +
    `Date: ${new Date(Date.now() + 5000).toUTCString()}\\n${other}` +
    "From: Ann <ann@example.com>\\nTo: Me <me@example.com>\\n" +
    `Subject: Re: status\\nReferences: ${parents}\\nMIME-Version: 1.0\\n` +
    `Content-Type: text/html\\n\\n<html><body><p>${body}</p></body></html>\\n`);
  const header = id =>
    [...inbox.messages].find(message => message.messageId == id);
  const compose = async () => {
    const question = header("question@example.com");
    MailServices.compose.OpenComposeWindow(null, question,
      inbox.getUriForMsg(question), Ci.nsIMsgCompType.ReplyToSender,
      Ci.nsIMsgCompFormat.HTML, MailServices.accounts.allIdentities[0], null,
      null);
    return until("opening the editor", () => {
      const found = Services.wm.getMostRecentWindow("msgcompose");
      return found?.composeEditorReady && found;
    });
  };
  const closed = () => until("closing the editor", () =>
    !Services.wm.getMostRecentWindow("msgcompose"));

  select("other@example.com");
  await see("a mail without a conversation", ["alone", "OTHER"]);
  select("question@example.com");
  await see("a mail nobody has answered", ["alone", "QUESTION"]);

  const editor = await compose();
  editor.GetCurrentEditor().insertText("MY REPLY");
  editor.SaveAsDraft();
  await until("saving a draft", () => !editor.gWindowLocked &&
    !editor.gSaveOperationInProgress &&
    root.getChildNamed("Drafts")?.getTotalMessages(false));
  await sleep(500);
  await see("a draft is not part of it", ["alone", "QUESTION"]);
  editor.goDoCommand("cmd_sendNow");
  await closed();
  await see("my reply, right after sending", ["MY REPLY", "QUESTION"]);

  const [reply] = [...folders[1].messages].filter(
    message => message.numReferences);
  const parents = `<question@example.com> <${reply?.messageId}>`;
  receive("answer@example.com", parents, "ANSWER");
  await see("an answer while it is open", ["ANSWER", "MY REPLY", "QUESTION"]);
  step.count = pane.document.querySelector("conversation-view")?.shadowRoot
    .querySelector(".total").textContent;

  select("other@example.com");
  await see("another mail", ["alone", "OTHER"]);
  select("question@example.com");
  await see("coming back", ["ANSWER", "MY REPLY", "QUESTION"]);

  for (const id of ["other", "question", "other", "question", "other"]) {
    select(`${id}@example.com`);
    await sleep(30);
  }
  await see("clicking through quickly", ["alone", "OTHER"]);
  for (const id of ["question", "other", "question", "other", "question"]) {
    select(`${id}@example.com`);
    await sleep(30);
  }
  await see("clicking back quickly", ["ANSWER", "MY REPLY", "QUESTION"]);

  pane.goDoCommand("cmd_expandAllThreads");
  await sleep(300);
  select("other@example.com");
  await see("another mail again", ["alone", "OTHER"]);
  select("question@example.com");
  await see("one mail of an unfolded thread",
    ["ANSWER", "MY REPLY", "QUESTION"]);
  await sleep(500);
  const pages = pane.document.getElementById("messagePane");
  const clicked = pane.document.querySelector("conversation-view").shadowRoot
    .querySelector("article:last-child");
  const top = clicked?.getBoundingClientRect().top;
  step.clickedMailIsInView = top >= 0 && top < pages.clientHeight;

  // Mail that comes in while you do something else shows up, but stays unread.
  select("answer@example.com");
  await see("the last mail of an unfolded thread",
    ["ANSWER", "MY REPLY", "QUESTION"]);
  const front = await compose();
  await until("bringing the editor to the front", () =>
    Services.focus.activeWindow == front);
  receive("later@example.com", parents, "LATER");
  await see("mail in the background",
    ["LATER", "ANSWER", "MY REPLY", "QUESTION"]);
  await sleep(700);
  step.unreadInTheBackground = !header("later@example.com").isRead;
  step.newMailIsInView = pages.scrollTop == 0;
  front.gContentChanged = false;
  front.GetCurrentEditor().resetModificationCount();
  front.close();
  await closed();
  win.focus();
  await until("marking it as read", () => header("later@example.com").isRead);
  step.errors = Services.console.getMessageArray().map(String).filter(
    line => /JavaScript Error.*implementation\\.js/.test(line)).slice(0, 3);
  return step;
"""


class Sink(socketserver.StreamRequestHandler):
    """The least of SMTP that Thunderbird needs to send a mail."""

    def handle(self):
        self.wfile.write(b"220 test\r\n")
        for line in self.rfile:
            command = line[:4].upper()
            if command == b"DATA":
                self.wfile.write(b"354 go on\r\n")
                while self.rfile.readline() not in (b".\r\n", b""):
                    pass
            bye = command == b"QUIT"
            self.wfile.write(b"221 bye\r\n" if bye else b"250 ok\r\n")


def mail(name):
    return (
        "From - Tue Dec 29 10:00:00 2026\n"
        f"Message-ID: <{name}@example.com>\n"
        "Date: Tue, 29 Dec 2026 10:00:00 +0000\n"
        "From: Ann <ann@example.com>\nTo: Me <me@example.com>\n"
        f"Subject: {name}\nMIME-Version: 1.0\nContent-Type: text/html\n\n"
        f"<html><body><p>{name.upper()}</p></body></html>\n\n"
    )


def main():
    server = socketserver.ThreadingTCPServer(("127.0.0.1", 0), Sink)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    prefs = {
        "mail.smtpservers": "smtp1",
        "mail.smtpserver.smtp1.type": "smtp",
        "mail.smtpserver.smtp1.hostname": "127.0.0.1",
        "mail.smtpserver.smtp1.port": server.server_address[1],
        "mail.smtpserver.smtp1.try_ssl": 0,
        "mail.smtpserver.smtp1.authMethod": 1,
        "mail.identity.id1.smtpServer": "smtp1",
        "mail.identity.id1.fcc": True,
        "mail.identity.id1.fcc_folder": (
            "mailbox://nobody@Local%20Folders/Sent"
        ),
    }
    folders = {"Inbox": mail("question") + mail("other"), "Sent": mail("old")}
    steps = thunderbird_live.run("full-conversation", folders, STEPS, prefs)
    assert steps.pop("count") == "3 messages"
    assert steps.pop("clickedMailIsInView")
    assert steps.pop("unreadInTheBackground")
    assert steps.pop("newMailIsInView")
    assert steps.pop("errors") == []
    assert set(steps.values()) == {"ok"}, steps


if __name__ == "__main__":
    main()
