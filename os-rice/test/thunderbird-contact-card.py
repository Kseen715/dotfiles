"""Click people above a message in a real Thunderbird, patched like the
installed one but with a pretend directory, and use their cards."""

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import thunderbird_live

SOURCES = Path(__file__).resolve().parents[1] / "modules/src"
DIRECTORY = """
const people = Object.fromEntries([
  { mail: "ann@example.com", displayName: "Ann Lee", title: "Analyst",
    department: "Research", l: "Oslo", telephoneNumber: "70101",
    company: "Example", info: "Away on Fridays." },
  { mail: "boss@example.com", displayName: "The Boss", title: "Director" },
].map(person => [person.mail, person]));
export const readLdapPhoto = () => "";
export const findLdapAvatar = async () => "";
export const findExchangePhoto = async () => "";
export async function findLdapPerson(address) {
  if (address == "silent@example.com") throw new Error("no answer");
  return people[address] ?? null;
}
export const findLdapOrganization = async () => (
  { managers: [people["boss@example.com"]], peers: [], reports: [] });
"""
MAIL = "".join(
    f"""From - Tue Dec 29 10:00:00 2026
Message-ID: <{name}@example.com>
{"In-Reply-To: <first@example.com>" if name == "second" else "X-First: 1"}
Date: Tue, 29 Dec 2026 10:0{minute}:00 +0000
From: Ann <ann@example.com>
To: Guest <guest@example.org>, Silent <silent@example.com>
Subject: Cards
Content-Type: text/plain

Hello.

"""
    for minute, name in enumerate(("first", "second"))
)
SCRIPT = """
  const win = Services.wm.getMostRecentWindow("mail:3pane");
  const pane = await until("the mail tab", () => {
    const tab = win.document.getElementById("tabmail").currentAbout3Pane;
    return tab?.threadTree && tab;
  });
  pane.displayFolder(folders[0].URI);
  pane.goDoCommand("cmd_collapseAllThreads");
  await sleep(500);
  pane.threadTree.selectedIndex = 0;
  // The older mail of the chain: every mail in it has working cards.
  const message = await until("the chain", () => {
    const frames = pane.document.querySelector("conversation-view")
      ?.shadowRoot.querySelectorAll("#mainConversation browser") ?? [];
    return frames.length == 2 && [...frames].every(
      frame => frame.contentWindow.msgLoaded) && frames[1].contentWindow;
  });
  const { document } = message;
  const people = name => [...document.querySelectorAll(
    `#expanded${name}Box .header-recipient`)];
  const card = () => document.getElementById("osrContactCard");
  const text = node => node.innerText.split(/\\s*\\n\\s*/).join(" | ");
  const all = () => text(card().firstElementChild);
  const section = () => card().querySelector("section:not([hidden])");
  const tab = name => [...card().querySelectorAll("[role=tab]")].find(
    button => button.textContent == name);
  const open = async (person, ready, click = () => person.click()) => {
    click();
    await until("a card", () => card()?.state == "open" && ready.test(all()));
  };
  const close = async () => {
    card().hidePopup();
    await until("the card to close", () => !card());
  };
  const input = Cc["@mozilla.org/text-input-processor;1"]
    .createInstance(Ci.nsITextInputProcessor);
  const press = (key, keyCode) => {
    input.beginInputTransactionForTests(message);
    const event = new message.KeyboardEvent("", { key, keyCode });
    input.keydown(event);
    input.keyup(event);
  };
  const newWindow = (what, name) => until(what, () =>
    [...Services.wm.getEnumerator(null)].find(
      other => other.location.href.includes(name)));

  const [ann] = people("from");
  const result = {};
  await open(ann, /Analyst/, () => ann.querySelector(".recipient-avatar").click());
  result.header = text(card().querySelector("header"));
  result.contact = text(section());
  press("ArrowRight", 39);
  result.notes = text(section());
  tab("Organization").click();
  await until("the organization", () => section().querySelector(".person"));
  result.organization = text(section());
  section().querySelector(".person").click();
  await until("the next card", () => /Director/.test(all()));
  result.next = text(card().querySelector("header"));
  await close();

  ann.focus();
  await open(ann, /Analyst/, () => press("Enter", 13));
  press("Escape", 27);
  await until("Escape to close the card", () => !card());
  result.focus = document.activeElement == ann;

  await open(ann, /Analyst/);
  card().querySelector("header button").click();
  const compose = await newWindow("a new message", "messengercompose.xhtml");
  await until("its recipient", () => compose.composeEditorReady);
  result.to = compose.document.querySelector("mail-address-pill").fullAddress;
  compose.close();

  // A new profile's only calendar is switched off.
  win.cal.manager.getCalendars()[0].setProperty("disabled", false);
  await open(ann, /Analyst/);
  [...section().querySelectorAll("button")].find(
    button => button.textContent == "Schedule a meeting").click();
  const meeting = await newWindow("a new meeting", "calendar-event-dialog.xhtml");
  result.attendees = meeting.arguments[0].calendarEvent.getAttendees().map(
    attendee => `${attendee.commonName} ${attendee.id}`);
  meeting.close();

  await open(ann, /Analyst/);
  card().querySelector(".save").click();
  const saved = await until("a saved contact", () =>
    MailServices.ab.cardForEmailAddress("ann@example.com"));
  const details = saved.vCardProperties.toPropertyMap();
  result.saved = ["DisplayName", "JobTitle", "WorkPhone", "WorkCity"].map(
    name => details.get(name));
  await until("the card to close", () => !card());
  await open(ann, /Analyst/);
  result.again = card().querySelector(".save").textContent;
  await close();

  // Nobody knows this person but the address book.
  const { VCardUtils } = ChromeUtils.importESModule(
    "resource:///modules/VCardUtils.sys.mjs");
  MailServices.ab.directories[0].addCard(VCardUtils.vCardToAbCard([
    "BEGIN:VCARD", "VERSION:4.0", "FN:Guest", "EMAIL:guest@example.org",
    "TITLE:Supplier", "NOTE:Met in May.", "END:VCARD"].join("\\r\\n")));
  const [guest, silent] = people("to");
  await open(guest, /guest@example.org/);
  await until("an answer", () => !/Loading/.test(all()));
  result.guest = all();
  tab("Notes").click();
  result.guestNotes = text(section());
  await close();
  await open(silent, /does not answer/);
  await close();
  const menu = document.getElementById("emailAddressPopup");
  guest.dispatchEvent(new message.MouseEvent("contextmenu", { bubbles: true }));
  await until("the menu", () => menu.state == "open");
  result.menuOnly = !card();
  menu.hidePopup();

  await open(ann, /Edit/);
  card().querySelector(".save").click();
  await until("the address book", () => win.document.getElementById("tabmail")
    .currentTabInfo.mode.name == "addressBookTab");
  return result;
"""


def patched_thunderbird(folder):
    """Return a copy of the installed Thunderbird with the pretend directory:
    links to its files, except for the programs and the patched archive."""
    installed = Path(shutil.which("thunderbird") or "").resolve().parent
    if not (installed / "omni.ja").exists():
        print("skipped: Thunderbird is not installed")
        sys.exit()
    sources, copy = folder / "sources", folder / "copy"
    shutil.copytree(SOURCES, sources)
    (sources / "thunderbird-ldap-avatar.sys.mjs").write_text(DIRECTORY)
    copy.mkdir()
    for path in installed.iterdir():
        if path.name in ("thunderbird", "thunderbird-bin"):
            shutil.copy2(path, copy)
        elif path.name != "omni.ja":
            (copy / path.name).symlink_to(path)
    patcher = sources / "thunderbird-ldap-photos.py"
    archives = [installed / "omni.ja", copy / "omni.ja"]
    subprocess.run([sys.executable, patcher, *archives], check=True)
    return str(copy / "thunderbird")


with tempfile.TemporaryDirectory() as tmp:
    result = thunderbird_live.run(
        "full-conversation",
        {"Cards": MAIL},
        SCRIPT,
        {"mail.pane_config.dynamic": 2},
        patched_thunderbird(Path(tmp)),
    )
assert result == {
    "header": "Ann Lee | Analyst, Research, Oslo | Add",
    "contact": "Calendar | Schedule a meeting | Email | ann@example.com"
    " | Work | 70101 | Work | Job title: | Analyst | Department: | Research"
    " | Company: | Example | Directory | Work address | Oslo",
    "notes": "Away on Fridays.",
    "organization": "Managers | The Boss | Director",
    "next": "The Boss | Director | Add",
    "focus": True,
    "to": "Ann Lee <ann@example.com>",
    "attendees": ["Ann Lee mailto:ann@example.com"],
    "saved": ["Ann Lee", "Analyst", "70101", "Oslo"],
    "again": "Edit",
    "guest": "Guest | Supplier | Edit | Contact | Notes | Organization"
    " | Calendar | Schedule a meeting | Email | guest@example.org"
    " | Work | Job title: | Supplier",
    "guestNotes": "Met in May.",
    "menuOnly": True,
}, result
