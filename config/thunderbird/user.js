// thunderbird/user.js — dotfiles-owned Thunderbird prefs (os-rice §5),
// installed into every profile by modules/thunderbird.c.

// Required for chrome/userChrome.css (the rice's colors) to be read at all.
user_pref("toolkit.legacyUserProfileCustomizations.stylesheets", true);

// Follow the desktop's dark preference; i3 draws the border, so drop the
// client-side title bar.
user_pref("mail.uidensity", 0);
user_pref("browser.theme.content-theme", 0);
user_pref("browser.theme.toolbar-theme", 0);
user_pref("mail.tabs.drawInTitlebar", false);

// Portal file picker, so attachments see gvfs mounts (modules/xdg.sh).
user_pref("widget.use-xdg-desktop-portal.file-picker", 1);

// Message display: plain text preferred, remote content blocked. Both are
// memory and privacy wins on a small machine.
user_pref("mailnews.display.prefer_plaintext", false);
user_pref("mailnews.message_display.disable_remote_image", true);

// No "Welcome to freedom"/donation start page in the message pane, no
// post-update "what's new" tab, no in-app donation appeals.
user_pref("mailnews.start_page.enabled", false);
user_pref("mailnews.start_page.override_url", "");
user_pref("mail.inappnotifications.enabled", false);

// The message pane shows conversations (the built-in beta view; it needs the
// global search index, on by default). The full-conversation add-on opens them
// for every message, in full instead of previews, and keeps them up to date.
user_pref("mail.thread.conversation.enabled", true);

// Reply like Outlook: my text, then my signature, then the earlier chain,
// which the reply-chain add-on turns from a quote into plain message text.
// Defaults only, so a choice made in an account's settings still wins.
user_pref("mail.identity.default.reply_on_top", 1);
user_pref("mail.identity.default.sig_bottom", false);

// The dotfiles' own add-ons (thunderbird/ews-quota, full-conversation and
// reply-chain) are copied into each profile's extensions/ folder by
// modules/thunderbird.c.
// Stock 15 would install them disabled behind a prompt; 14 trusts the profile folder (scope 1) only,
// which anything able to write there could already abuse through prefs.js.
user_pref("extensions.autoDisableScopes", 14);

// --- Exchange / Office 365 ---------------------------------------------------
// Thunderbird 140+ speaks EWS natively — no add-on. Account Setup then offers
// "Exchange" beside IMAP/POP, and Office 365 signs in through OAuth2 (the
// built-in client ID), so a work account needs nothing but the address.
//
// Both prefs default to true on current builds; they are pinned here because
// mail.ews.enabled is what actually makes the Exchange option appear, and an
// on-prem server is only found at all through the AutoDiscover probe.
user_pref("mail.ews.enabled", true);
user_pref("mailnews.auto_config.fetchFromExchange.enabled", true);

// On-prem Exchange behind Kerberos/NTLM SSO: uncomment and list the domain, or
// the login prompt loops. Left off by default — it hands credentials to every
// host in the list.
// user_pref("network.negotiate-auth.trusted-uris", "mail.example.com");
