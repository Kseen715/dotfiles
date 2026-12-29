// thunderbird/reply-chain/chain.js -- runs in the compose editor. Edits the
// DOM in place: rewriting the body would lose inline images still loading.
// Styles go in as attributes: Gecko rewrites element.style into longhands that
// Outlook may not read.
"use strict";

function outlookParagraph(...content) {
  const p = document.createElement("p");
  p.className = "MsoNormal";
  p.setAttribute(
    "style",
    "margin:0cm;font-size:11.0pt;font-family:Calibri,sans-serif"
  );
  p.append(...content);
  return p;
}

function headerBlock(rows) {
  const p = outlookParagraph();
  for (const [label, value] of rows) {
    const name = document.createElement("b");
    name.textContent = label;
    if (p.hasChildNodes()) {
      p.append(document.createElement("br"));
    }
    p.append(name, ` ${value}`);
  }
  const box = document.createElement("div");
  box.setAttribute(
    "style",
    "border:none;border-top:solid #E1E1E1 1.0pt;padding:3.0pt 0cm 0cm 0cm"
  );
  box.append(p);
  const block = document.createElement("div");
  // Thunderbird places cloud attachment links by this class.
  block.className = "moz-cite-prefix";
  block.append(box);
  return block;
}

// The original message as a plain <div>, without what Thunderbird puts around
// it: "On ... wrote:" and a quote, or a "Forwarded Message" header table.
function unwrapOriginal() {
  const quote = document.querySelector(
    "body > .moz-cite-prefix + blockquote[type=cite]"
  );
  if (quote) {
    const original = document.createElement("div");
    original.append(...quote.childNodes);
    quote.previousElementSibling.remove();
    quote.replaceWith(original);
    return original;
  }
  const forward = document.querySelector("body > .moz-forward-container");
  const table = forward?.querySelector(":scope > .moz-email-headers-table");
  if (!table) {
    return null;
  }
  const heading = document.createRange();
  heading.setStart(forward, 0);
  heading.setEndAfter(table);
  heading.deleteContents();
  // The blank lines after the table: only line breaks and white space.
  while (
    ["BR", "#text"].includes(forward.firstChild?.nodeName) &&
    !forward.firstChild.textContent.trim()
  ) {
    forward.firstChild.remove();
  }
  return forward;
}

function continueChain(rows) {
  const original = unwrapOriginal();
  if (!original) {
    return;
  }
  original.before(
    outlookParagraph("\u00a0"),
    headerBlock(rows),
    outlookParagraph("\u00a0")
  );
  // Where typing starts. Without a font Outlook shows Times New Roman.
  const typed = document.querySelector("body > p:first-child");
  if (typed && !typed.textContent) {
    const { className, attributes } = outlookParagraph();
    typed.className = className;
    typed.setAttribute("style", attributes.style.value);
    if (typed.nextElementSibling.matches(".moz-signature")) {
      typed.after(outlookParagraph("\u00a0"));
    }
  }
}
