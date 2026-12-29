#!/usr/bin/env python3
"""Reply and forward in a headless Thunderbird; check it looks like Outlook.

Skips when Thunderbird is not installed."""

import thunderbird_live

FONT = "margin:0cm;font-size:11.0pt;font-family:Calibri,sans-serif"
BORDER = "border:none;border-top:solid #E1E1E1 1.0pt"
PREFS = {"mail.identity.id1.htmlSigText": "MY SIGNATURE"}
MAIL = """From - Tue Dec 29 13:30:00 2026
Message-ID: <last@example.com>
Date: Tue, 29 Dec 2026 13:30:00 +0000
From: Boss <boss@example.com>
To: Me <me@example.com>, Ann <ann@example.com>
Cc: Bob <bob@example.com>
Importance: high
Subject: Re: =?utf-8?B?0YHRgtCw0YLRg9GB0Ys=?= <b>
MIME-Version: 1.0
Content-Type: text/html; charset=utf-8

<html><body><p>LAST MESSAGE</p>
<div style="border-top:solid #E1E1E1 1.0pt"><p><b>From:</b> Ann</p></div>
<p>FIRST MESSAGE</p></body></html>

"""
# Opens a reply and a forward, waits for the add-on, types two lines, saves the
# draft and returns what the editor and the saved message hold.
COMPOSE = """
  const [folder] = folders;
  const [header] = folder.messages;
  const results = {};
  for (const type of ["ReplyAll", "ForwardInline"]) {
    MailServices.compose.OpenComposeWindow(null, header,
      folder.getUriForMsg(header), Ci.nsIMsgCompType[type],
      Ci.nsIMsgCompFormat.HTML, MailServices.accounts.allIdentities[0], null,
      null);
    const win = await until("opening the editor", () => {
      const found = Services.wm.getMostRecentWindow("msgcompose");
      return found?.composeEditorReady && found;
    });
    const subject = win.document.getElementById("msgSubject");
    await until("the add-on's changes", () => /^(RE|FW): /.test(subject.value));
    const editor = win.GetCurrentEditor();
    const { body } = editor.document;
    const result = { subject: subject.value, html: body.innerHTML,
                     text: body.innerText,
                     modified: editor.documentModified || win.gContentChanged };
    editor.insertText("FIRST LINE");
    // Enter, sent to the editor itself: a forward starts with To focused.
    editor.document.execCommand("insertParagraph");
    editor.insertText("SECOND LINE");
    result.typed = [...body.querySelectorAll(":scope > p")].filter(
      p => p.textContent.endsWith(" LINE")).map(p => p.outerHTML);
    result.sentAsHtml =
      win.gMsgCompose.bodyConvertible() == Ci.nsIMsgCompConvertible.No;
    win.SaveAsDraft();
    const draft = await until("saving the draft", () => {
      try {
        return !win.gWindowLocked && !win.gSaveOperationInProgress &&
          [...root.getChildNamed("Drafts").messages].at(-1);
      } catch {
        return null;
      }
    });
    result.draft = await IOUtils.readUTF8(draft.folder.filePath.path);
    results[type] = result;
    win.gContentChanged = false;
    editor.resetModificationCount();
    win.close();
    await until("closing the editor", () =>
      !Services.wm.getMostRecentWindow("msgcompose"));
  }
  return results;
"""


def check(result, subject, signature):
    html, text = result["html"], result["text"]
    assert result["subject"] == subject, result["subject"]
    for leftover in ("<blockquote", "wrote:", "Forwarded Message", "<table"):
        assert leftover not in html, (leftover, html)
    order = signature + [
        "From: Boss <boss@example.com>",
        "Sent: Tuesday, December 29, 2026 1:30 PM",
        "To: Me <me@example.com>; Ann <ann@example.com>",
        "Cc: Bob <bob@example.com>",
        "Subject: Re: статусы <b>",
        "Importance: High",
        "LAST MESSAGE",
        "FIRST MESSAGE",
    ]
    places = [text.find(part) for part in order]
    assert -1 not in places and places == sorted(places), (places, text)
    assert not result["modified"], "untouched mail must close without asking"
    # Enter keeps the font, and the exact styles reach the saved message.
    assert len(result["typed"]) == 2, result["typed"]
    assert all(FONT in line for line in result["typed"]), result["typed"]
    assert result["sentAsHtml"], "Thunderbird would send this as plain text"
    draft = result["draft"].split("\nFrom - ")[-1]
    assert BORDER in draft, draft
    blank = html.partition("LAST MESSAGE")[0].rpartition("</div>")[2]
    assert "<br>" not in blank, "extra blank lines above the original"


def main():
    results = thunderbird_live.run(
        "reply-chain", {"Chain": MAIL}, COMPOSE, PREFS
    )
    check(results["ReplyAll"], "RE: статусы <b>", ["MY SIGNATURE"])
    check(results["ForwardInline"], "FW: статусы <b>", [])
    above = results["ReplyAll"]["html"].partition("moz-signature")[0]
    assert "&nbsp;</p>" in above, "no blank line above the signature"
    draft = results["ReplyAll"]["draft"]
    assert "In-Reply-To: <last@example.com>" in draft, draft


if __name__ == "__main__":
    main()
