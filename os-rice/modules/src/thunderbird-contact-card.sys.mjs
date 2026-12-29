/* The card Exchange shows for a person: contact, notes and organization. It
 * opens from their picture, name or address above a message. */
import { getDefaultAddDirectory } from "resource:///modules/AddrBookUtils.sys.mjs";
import { CalAttendee } from "resource:///modules/CalAttendee.sys.mjs";
import { MailServices } from "resource:///modules/MailServices.sys.mjs";
import {
  findExchangePhoto,
  findLdapOrganization,
  findLdapPerson,
} from "resource:///modules/OsrLdapAvatar.sys.mjs";

const ID = "osrContactCard";
const LANGUAGES = {
  en: {
    contact: "Contact", notes: "Notes", organization: "Organization",
    add: "Add", edit: "Edit", write: "Write a message",
    calendar: "Calendar", meet: "Schedule a meeting", mail: "Email",
    telephoneNumber: "Work", mobile: "Mobile", homePhone: "Home",
    facsimileTelephoneNumber: "Fax", "msRTCSIP-PrimaryUserAddress": "Instant messages",
    work: "Work", title: "Job title", department: "Department", company: "Company",
    physicalDeliveryOfficeName: "Office", directory: "Directory", address: "Work address",
    noNotes: "No notes.", loading: "Loading\u2026",
    managers: "Managers", peers: "Same manager", reports: "Direct reports",
    noOrganization: "The directory has nothing about their organization.",
    silent: "The company directory does not answer.",
    refused: "The company directory does not accept the saved password.",
  },
  ru: {
    contact: "Контакт", notes: "Заметки", organization: "Организация",
    add: "Добавить", edit: "Изменить", write: "Написать письмо",
    calendar: "Календарь", meet: "Назначить собрание", mail: "Электронная почта",
    telephoneNumber: "Рабочий", mobile: "Мобильный", homePhone: "Домашний",
    facsimileTelephoneNumber: "Факс", "msRTCSIP-PrimaryUserAddress": "Мгновенные сообщения",
    work: "Рабочий", title: "Должность", department: "Отдел", company: "Организация",
    physicalDeliveryOfficeName: "Комната", directory: "Каталог", address: "Рабочий адрес",
    noNotes: "Заметок нет.", loading: "Загрузка\u2026",
    managers: "Руководители", peers: "Коллеги", reports: "Подчиненные",
    noOrganization: "В каталоге нет сведений об организации.",
    silent: "Каталог организации не отвечает.",
    refused: "Каталог организации не принимает сохраненный пароль.",
  },
};
const TEXT = LANGUAGES[Services.locale.appLocaleAsBCP47.split("-")[0]] ?? LANGUAGES.en;

// Directory attribute -> address book property, for saved contacts.
const PROPERTIES = {
  title: "JobTitle", department: "Department", company: "Company",
  telephoneNumber: "WorkPhone", mobile: "CellularNumber", homePhone: "HomePhone",
  facsimileTelephoneNumber: "FaxNumber", streetAddress: "WorkAddress", l: "WorkCity",
  st: "WorkState", postalCode: "WorkZipCode", co: "WorkCountry",
};
const PHONES = ["telephoneNumber", "mobile", "homePhone", "facsimileTelephoneNumber"];
const WORK = ["title", "department", "company", "physicalDeliveryOfficeName"];
const ADDRESS = ["co", "st", "postalCode", "streetAddress", "l"];

const STYLE = `
#${ID} {
  --accent: var(--osr-accent, var(--color-text-highlight));
  --dim: color-mix(in srgb, currentColor 65%, transparent);

  & > div {
    display: flex;
    flex-direction: column;
    inline-size: 500px;
    block-size: 400px;
    font-size: 13px;
    color: var(--color-text-base);
  }
  & header {
    display: flex;
    gap: 12px;
    padding: 12px;
    background: color-mix(in srgb, currentColor 8%, transparent);
  }
  & header > div { flex: 1; min-inline-size: 0; }
  & contact-avatar { margin: 0; }
  & header contact-avatar { --recipient-avatar-size: 100px; font-size: 40px; }
  & h1 { margin: 0 0 4px; font-size: 20px; font-weight: 400; }
  & h2 { margin: 0 0 4px; font-size: 14px; font-weight: 600; }
  & p, & dl, & dd { margin: 0 0 4px; overflow-wrap: anywhere; user-select: text; }
  & dl { display: grid; grid-template-columns: auto 1fr; column-gap: 10px; }
  & .dim { color: var(--dim); }
  & button {
    appearance: none;
    margin: 0;
    padding: 0;
    min-inline-size: 0;
    min-block-size: 0;
    border: none;
    background: none;
    color: var(--accent);
    font: inherit;
    text-align: start;
    cursor: pointer;
  }
  & button:hover { text-decoration: underline; }
  & .actions { display: flex; align-items: center; gap: 12px; margin-block-start: 12px; }
  & .actions .icon {
    display: grid;
    place-items: center;
    inline-size: 26px;
    block-size: 26px;
    border: 2px solid var(--dim);
    border-radius: 50%;
    color: inherit;
  }
  & .actions img { -moz-context-properties: fill, stroke; fill: transparent; stroke: currentColor; }
  & .save { margin-inline-start: auto; }
  & [role="tablist"] { display: flex; gap: 16px; padding: 8px 12px; }
  & [role="tab"] { color: var(--dim); font-size: 20px; }
  & [role="tab"][aria-selected="true"] { color: var(--accent); }
  & section { flex: 1; overflow: auto; padding: 4px 12px 12px; }
  & .group { margin-block-end: 18px; }
  & section[data-tab="contact"]:not([hidden]) {
    display: grid;
    grid-template-columns: 1fr 1fr;
    align-content: start;
    gap: 0 20px;
  }
  & .notes { white-space: pre-wrap; }
  & .person { display: flex; align-items: center; gap: 8px; padding-block: 4px; color: inherit; }
  & .person contact-avatar { --recipient-avatar-size: 36px; }
}
`;

/* Fills panel with the card of one person. Everything known at once is shown at
 * once; the directory adds to it when it answers. */
async function show(panel, name, email) {
  const doc = panel.ownerDocument;
  const win = doc.defaultView;
  const make = (tag, properties, ...children) => {
    const node = Object.assign(doc.createElement(tag), properties);
    node.append(...children);
    return node;
  };
  const act = action => () => {
    panel.hidePopup();
    action();
  };
  const note = text => make("p", { className: "dim", textContent: text });
  const group = (title, ...children) =>
    make("div", { className: "group" }, make("h2", { textContent: title }), ...children);

  let person = null;
  const write = act(() => {
    const params = Cc["@mozilla.org/messengercompose/composeparams;1"]
      .createInstance(Ci.nsIMsgComposeParams);
    params.composeFields = Cc["@mozilla.org/messengercompose/composefields;1"]
      .createInstance(Ci.nsIMsgCompFields);
    params.composeFields.to = MailServices.headerParser.makeMimeAddress(name, email);
    if (win.gFolder) {
      params.identity = MailServices.accounts.getFirstIdentityForServer(win.gFolder.server);
    }
    MailServices.compose.OpenComposeWindowWithParams(null, params);
  });
  const meet = act(async () => {
    const attendee = new CalAttendee();
    attendee.id = `mailto:${email}`;
    attendee.commonName = name;
    const main = await win.top.toMessengerWindow();
    main?.createEventWithDialog(null, null, null, null, null, false, [attendee]);
  });
  const save = act(() => {
    const saved = MailServices.ab.cardForEmailAddress(email);
    if (saved) {
      win.top.toAddressBook(["cmd_editContact", saved]);
      return;
    }
    const card = Cc["@mozilla.org/addressbook/cardproperty;1"].createInstance(Ci.nsIAbCard);
    card.displayName = name;
    card.primaryEmail = email;
    for (const [attribute, property] of Object.entries(PROPERTIES)) {
      if (person?.[attribute]) {
        card.setProperty(property, person[attribute]);
      }
    }
    getDefaultAddDirectory().addCard(card);
  });

  const icon = (file, title, onclick) => make("button", { className: "icon", title, onclick },
    make("img", { src: `chrome://messenger/skin/icons/new/compact/${file}.svg`, alt: title }));
  const avatar = doc.createElement("contact-avatar");
  const title = make("h1", { id: `${ID}Name` });
  const about = make("p", { className: "dim" });
  const saveButton = make("button", { className: "save", onclick: save });
  const tabs = make("div", { role: "tablist" });
  const sections = {};
  for (const tab of ["contact", "notes", "organization"]) {
    sections[tab] = make("section", { role: "tabpanel", ariaLabel: TEXT[tab] });
    sections[tab].dataset.tab = tab;
    tabs.append(make("button", {
      role: "tab", textContent: TEXT[tab], onclick: ({ target }) => select(target),
    }));
  }
  const select = button => {
    for (const tab of tabs.children) {
      tab.ariaSelected = String(tab == button);
      tab.tabIndex = tab == button ? 0 : -1;
    }
    const chosen = Object.values(sections)[[...tabs.children].indexOf(button)];
    for (const section of Object.values(sections)) {
      section.hidden = section != chosen;
    }
    if (chosen == sections.organization && person) {
      fillOrganization();
    }
  };
  tabs.addEventListener("keydown", ({ key, target }) => {
    const next = { ArrowLeft: target.previousSibling, ArrowRight: target.nextSibling }[key];
    if (next) {
      select(next);
      next.focus();
    }
  });
  panel.replaceChildren(make("div", {},
    make("header", {}, avatar, make("div", {}, title, about,
      make("div", { className: "actions" },
        icon("mail", TEXT.write, write), icon("calendar", TEXT.meet, meet), saveButton))),
    tabs, ...Object.values(sections)));
  select(tabs.firstChild);
  tabs.firstChild.focus();

  const fill = message => {
    const saved = MailServices.ab.cardForEmailAddress(email);
    const details = saved?.vCardProperties?.toPropertyMap(); // getProperty lacks them
    const read = attribute => person?.[attribute] || details?.get(PROPERTIES[attribute]) || "";
    const link = (text, onclick) => make("p", {}, make("button", { textContent: text, onclick }));
    title.textContent = name;
    about.textContent = ["title", "department", "l"].map(read).filter(Boolean).join(", ");
    saveButton.textContent = saved ? TEXT.edit : TEXT.add;

    const reach = [
      group(TEXT.calendar, link(TEXT.meet, meet)),
      group(TEXT.mail, link(email, write)),
      ...[...PHONES, "msRTCSIP-PrimaryUserAddress"].filter(read).map(
        attribute => group(TEXT[attribute], make("p", { textContent: read(attribute) }))),
    ];
    const work = WORK.filter(read).flatMap(attribute => [
      make("dt", { className: "dim", textContent: `${TEXT[attribute]}:` }),
      make("dd", { textContent: read(attribute) })]);
    const address = ADDRESS.map(read).filter(Boolean).join(", ");
    sections.contact.replaceChildren(
      make("div", {}, ...reach),
      make("div", {},
        ...(work.length ? [group(TEXT.work, make("dl", {}, ...work),
          ...(person ? [note(TEXT.directory)] : []))] : []),
        ...(address ? [group(TEXT.address, make("p", { textContent: address }))] : []),
        ...(message ? [note(message)] : [])));

    const notes = [details?.get("Notes"), person?.info].filter(Boolean);
    sections.notes.replaceChildren(...(notes.length
      ? notes.map(text => make("p", { className: "notes", textContent: text }))
      : [note(TEXT.noNotes)]));
    sections.organization.replaceChildren(note(message || TEXT.noOrganization));
  };

  let organization;
  const fillOrganization = async () => {
    if (organization) {
      return;
    }
    sections.organization.replaceChildren(note(TEXT.loading));
    organization = findLdapOrganization(email, person);
    try {
      const groups = Object.entries(await organization).filter(([, people]) => people.length);
      sections.organization.replaceChildren(...groups.map(([kind, people]) => group(TEXT[kind],
        ...people.map(one => {
          const picture = doc.createElement("contact-avatar");
          picture.dataset.mail = one.mail;
          picture.dataset.name = one.displayName;
          return make("button", {
            className: "person", onclick: () => show(panel, one.displayName, one.mail),
          }, picture, make("span", {}, one.displayName,
            make("div", { className: "dim", textContent: one.title })));
        }))));
      for (const picture of sections.organization.querySelectorAll("contact-avatar")) {
        picture.setMessageData(picture.dataset.mail, picture.dataset.name);
      }
      if (!groups.length) {
        sections.organization.replaceChildren(note(TEXT.noOrganization));
      }
    } catch (error) {
      console.warn(error);
      organization = null; // ask again when the tab is opened again
      sections.organization.replaceChildren(note(TEXT.silent));
    }
  };

  fill(TEXT.loading);
  avatar.setMessageData(email, name);
  let problem = "";
  try {
    person = await findLdapPerson(email);
    name = person?.displayName || name;
  } catch (error) {
    console.warn(error);
    problem = error.refused ? TEXT.refused : TEXT.silent;
  }
  fill(problem);
  if (person && !sections.organization.hidden) {
    fillOrganization();
  }
  // Large enough for the card, unlike the one in the directory. The company's
  // server is not told about people from elsewhere.
  const photoURL = person && await findExchangePhoto(person.mail || email, 240).catch(() => "");
  if (photoURL && avatar.isConnected) {
    avatar.setData({ card: { photoURL, primaryEmail: email } });
  }
}

/* Opens the card of a person in a message header. */
export function openContactCard(anchor) {
  if (!anchor.emailAddress) {
    return;
  }
  const doc = anchor.ownerDocument;
  doc.defaultView.ChromeUtils.importESModule(
    "chrome://messenger/content/contact-avatar.mjs", { global: "current" });
  if (!doc.getElementById(`${ID}Style`)) {
    const style = doc.createElement("style");
    style.id = `${ID}Style`;
    style.textContent = STYLE;
    doc.head.append(style);
  }
  doc.getElementById(ID)?.remove();
  const panel = doc.createXULElement("panel");
  panel.id = ID;
  panel.className = "popup-panel panel-no-padding";
  panel.setAttribute("type", "arrow");
  panel.setAttribute("role", "dialog");
  panel.setAttribute("aria-labelledby", `${ID}Name`);
  panel.addEventListener("popuphidden", ({ target }) => target == panel && panel.remove());
  panel.addEventListener("popupshown", () => panel.querySelector("[role=tab]").focus(),
    { once: true });
  doc.getElementById("mainPopupSet").append(panel);
  show(panel, anchor.displayName || anchor.emailAddress, anchor.emailAddress);
  panel.openPopup(anchor, "after_start");
}
