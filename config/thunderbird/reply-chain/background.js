// thunderbird/reply-chain/background.js -- when a reply or forward opens, have
// chain.js continue the mail chain under the header block Outlook writes.
// Exchange works out Thread-Index and Thread-Topic itself from In-Reply-To.
"use strict";

// English whatever the interface language, as Outlook writes it in the chains
// this continues: "Tuesday, December 29, 2026 1:30 PM".
function sentTime(date) {
  const day = date.toLocaleDateString("en-US", { dateStyle: "full" });
  const time = date.toLocaleTimeString("en-US", { timeStyle: "short" });
  return `${day} ${time}`.replaceAll("\u202f", " ");
}

function headerRows(message, headers) {
  const importance = headers.importance?.[0].toLowerCase();
  return [
    ["From:", message.author],
    ["Sent:", sentTime(message.date)],
    ["To:", message.recipients.join("; ")],
    ["Cc:", message.ccList.join("; ")],
    // message.subject has lost its "Re:"; the full headers still have it.
    ["Subject:", headers.subject?.[0] ?? message.subject],
    ["Importance:", { high: "High", low: "Low" }[importance]],
  ].filter(([, value]) => value);
}

messenger.tabs.onCreated.addListener(async tab => {
  if (tab.type != "messageCompose") {
    return;
  }
  // Resolves only once Thunderbird has put the original into the editor.
  const details = await messenger.compose.getComposeDetails(tab.id);
  if (
    !["reply", "forward"].includes(details.type) ||
    details.isPlainText ||
    !details.relatedMessageId
  ) {
    return;
  }
  const message = await messenger.messages.get(details.relatedMessageId);
  // Only the subject prefix and importance need these, so carry on without.
  const { headers } = await messenger.messages
    .getFull(message.id)
    .catch(() => ({ headers: {} }));
  const rows = headerRows(message, headers);
  await messenger.tabs.executeScript(tab.id, { file: "chain.js" });
  await messenger.tabs.executeScript(tab.id, {
    code: `continueChain(${JSON.stringify(rows)});`,
  });
  await messenger.compose.setComposeDetails(tab.id, {
    subject: details.subject.replace(/^Re: /, "RE: ").replace(/^Fwd: /, "FW: "),
    isModified: false,
  });
});
