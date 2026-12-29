#!/usr/bin/env python3
"""Film a headless Thunderbird; check a mail chain appears in one go.

Compares the frames that really reach the screen, from the click until long
after it. Skips when Thunderbird is not installed."""

import thunderbird_live

FILMS = """
  const { Gloda } = ChromeUtils.importESModule(
    "resource:///modules/gloda/GlodaPublic.sys.mjs");
  const { MailE10SUtils } = ChromeUtils.importESModule(
    "resource:///modules/MailE10SUtils.sys.mjs");
  const [inbox] = folders;
  inbox.QueryInterface(Ci.nsIMsgLocalMailFolder);
  const win = Services.wm.getMostRecentWindow("mail:3pane");
  const tabmail = win.document.getElementById("tabmail");
  const pane = await until("opening the mail tab", () => {
    const found = tabmail.currentAbout3Pane;
    return found?.threadTree && found;
  });
  pane.displayFolder(inbox.URI);
  await until("indexing", () => [...inbox.messages].every(
    message => Gloda.isMessageIndexed(message)));
  pane.goDoCommand("cmd_collapseAllThreads");
  const select = chain => {
    const { gDBView } = pane;
    pane.threadTree.selectedIndex = [...Array(gDBView.rowCount).keys()].find(
      i => gDBView.getMsgHdrAt(i).messageId.startsWith(chain));
  };

  // A frame is only recorded when a web page has changed: this one always does.
  const ticker = win.document.createXULElement("browser");
  ticker.setAttribute("type", "content");
  ticker.setAttribute("remote", "true");
  ticker.setAttribute("maychangeremoteness", "true");
  ticker.style.cssText =
    "position: fixed; right: 0; bottom: 0; width: 4px; height: 4px;";
  win.document.body.append(ticker);
  MailE10SUtils.loadURI(ticker, "data:text/html,<style>" +
    "@keyframes tick { from { width: 0 } to { width: 4px } }" +
    "div { height: 4px; background: red; animation: tick 1s infinite }" +
    "</style><div>");

  const outer =
    tabmail.currentTabInfo.chromeBrowser.getBoundingClientRect();
  const box =
    pane.document.getElementById("messagePane").getBoundingClientRect();
  // Without the scroll bar, which fades in and out. Half the size is faster.
  const canvas =
    new win.OffscreenCanvas((box.width - 14) / 2, box.height / 2);
  const context = canvas.getContext("2d", { willReadFrequently: true });
  context.scale(0.5, 0.5);

  /* What share of the message pane each new picture after act changes. */
  const film = async act => {
    await win.windowUtils.startCompositionRecording();
    await sleep(50);
    act();
    await sleep(1200);
    const { frames } =
      await win.windowUtils.stopCompositionRecording(false);
    const changes = [];
    let shown;
    for (const { dataUri } of frames) {
      const image = new win.Image();
      image.src = dataUri;
      await image.decode();
      context.drawImage(image, -outer.x - box.x, -outer.y - box.y);
      const { data } =
        context.getImageData(0, 0, canvas.width, canvas.height);
      const pixels = new Uint32Array(data.buffer);
      let changed = 0;
      for (let i = 0; shown && i < pixels.length; i++) {
        changed += pixels[i] != shown[i];
      }
      if (changed) {
        changes.push(changed / pixels.length);
      }
      shown = pixels;
    }
    const mails = [...pane.document.querySelector("conversation-view")
      .shadowRoot.querySelectorAll("browser")].filter(
        browser => browser.contentWindow.msgLoaded).length;
    return { frames: frames.length, changes, mails };
  };

  select("first");
  await sleep(2500);
  // Leave it while reading further down: it must not move until it is gone.
  pane.messagePane.scrollBy(0, 400);
  await sleep(500);
  return {
    another: await film(() => select("second")),
    back: await film(() => select("first")),
    joining: await film(() => inbox.addMessage(NEW)),
  };
"""
WIDE = (
    '<img width=3000 height=600 style="background: teal" src="data:image/gif;'
    'base64,R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7">'
)
HISTORY = (
    '<div><div style="border:none;border-top:solid #E1E1E1 1.0pt">'
    "<p><b>From:</b> Ann</p></div></div><p>What was written before</p>"
)
ATTACHMENT = """--part
Content-Type: application/octet-stream
Content-Disposition: attachment; filename=plan.bin

1
--part--
"""


def mail(chain, number):
    parents = "".join(f" <{chain}{i}@example.com>" for i in range(number))
    lines = f"<p>Mail {number} of the {chain} chain</p>" * (2 + number % 3)
    picture = WIDE if number == 4 else ""
    return (
        "From - Tue Dec 29 10:00:00 2026\n"
        f"Message-ID: <{chain}{number}@example.com>\n"
        f"Date: Tue, 29 Dec 2026 10:{number:02}:00 +0000\n"
        "From: Ann <ann@example.com>\nTo: Me <me@example.com>\n"
        f"Subject: {'RE: ' if number else ''}the {chain} chain\n"
        + (f"References:{parents}\n" if number else "")
        + "MIME-Version: 1.0\nContent-Type: multipart/mixed; boundary=part\n\n"
        "--part\nContent-Type: text/html; charset=utf-8\n\n"
        "<html><head><style>p { margin: 9px }</style></head>"
        f"<body bgcolor=white text=black>{picture}{lines}{HISTORY}</body>"
        f"</html>\n\n{ATTACHMENT}\n"
    )


def main():
    mails = [mail(chain, i) for chain in ("first", "second") for i in range(6)]
    # Dark, so that a mail without its style is a white flash. Frames are drawn
    # whole: the recorder leaves black what has not changed.
    prefs = {
        "ui.systemUsesDarkTheme": 1,
        "gfx.webrender.debug.force-picture-invalidation": True,
    }
    script = FILMS.replace("NEW", thunderbird_live.json.dumps(mail("first", 6)))
    films = thunderbird_live.run(
        "full-conversation", {"Chain": "".join(mails)}, script, prefs
    )
    for name, film in films.items():
        assert film["frames"] > 20, ("the recorder works", name, film)
        assert film["mails"] > 1, ("the chain is open", name, film)
        # An icon may still get smoother: nobody sees that.
        seen = [share for share in film["changes"] if share > 0.001]
        assert len(seen) == 1, ("one change, and it is complete", name, film)


if __name__ == "__main__":
    main()
