"""A throwaway headless Thunderbird for the add-on tests.

Its profile holds one local account, the dotfiles' user.js, one add-on and
folders of test mail, and never touches a real profile or a server."""

import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2] / "config/thunderbird"
PREFS = {
    "mail.provider.suppress_dialog_on_startup": True,
    "mail.spotlight.firstRunDone": True,
    "app.donation.eoy.version.viewed": 999,
    "mail.accountmanager.accounts": "account1",
    "mail.accountmanager.defaultaccount": "account1",
    "mail.accountmanager.localfoldersserver": "server1",
    "mail.account.account1.server": "server1",
    "mail.account.account1.identities": "id1",
    "mail.server.server1.type": "none",
    "mail.server.server1.hostname": "Local Folders",
    "mail.server.server1.userName": "nobody",
    "mail.identity.id1.useremail": "me@example.com",
    "mail.identity.id1.fullName": "Me",
    "mail.identity.id1.valid": True,
    "mail.identity.id1.draft_folder": "mailbox://nobody@Local%20Folders/Drafts",
}
# Runs a test's script once the test mail is indexed and the add-on is active,
# with `until`, `sleep`, `root` and `folders` at hand; its return value is the
# test's result.
WRAPPER = """
const done = arguments[arguments.length - 1];
(async () => {
  const { MailServices } = ChromeUtils.importESModule(
    "resource:///modules/MailServices.sys.mjs");
  const { setTimeout } = ChromeUtils.importESModule(
    "resource://gre/modules/Timer.sys.mjs");
  const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
  const until = async (what, test) => {
    for (let i = 0; i < 250; i++) {
      const value = await test();
      if (value) return value;
      await sleep(100);
    }
    throw new Error(`timed out: ${what}`);
  };
  const root = MailServices.accounts.localFoldersServer.rootFolder;
  const folders = FOLDERS.map(name => root.getChildNamed(name));
  await until("reading the test mail", () => folders.every(folder => {
    try {
      return [...folder.messages].length;
    } catch {
      folder.updateFolder(null);
      return 0;
    }
  }));
  await until("starting the add-on", () =>
    WebExtensionPolicy.getByID("ADDON@os-rice")?.active);
  await sleep(1500);
  SCRIPT
})().then(done, error => done({ error: `${error}\\n${error.stack}` }));
"""


def _receive(stream):
    size = b""
    while (char := stream.read(1)) != b":":
        if not char:
            raise ConnectionError("Thunderbird closed the connection")
        size += char
    return json.loads(stream.read(int(size)))


def _command(sock, stream, name, params):
    data = json.dumps([0, 1, name, params]).encode()
    sock.sendall(str(len(data)).encode() + b":" + data)
    _, _, error, result = _receive(stream)
    if error:
        raise RuntimeError(error)
    return result


def _make_profile(profile, addon, mail, prefs):
    folders = profile / "Mail/Local Folders"
    folders.mkdir(parents=True)
    for name, messages in mail.items():
        (folders / name).write_text(messages)
    prefs = PREFS | {"mail.server.server1.directory": str(folders)} | prefs
    lines = [
        f"user_pref({json.dumps(k)}, {json.dumps(v)});\n"
        for k, v in prefs.items()
    ]
    shipped = (ROOT / "user.js").read_text()
    (profile / "user.js").write_text(shipped + "".join(lines))
    (profile / "extensions").mkdir()
    xpi = profile / f"extensions/{addon}@os-rice.xpi"
    with zipfile.ZipFile(xpi, "w") as archive:
        for path in (ROOT / addon).iterdir():
            archive.write(path, path.name)


def _execute(binary, profile, port, script):
    env = os.environ | {
        "MOZ_HEADLESS": "1",
        "MOZ_HEADLESS_WIDTH": "1500",
        "MOZ_HEADLESS_HEIGHT": "1000",
        "MOZ_REMOTE_ALLOW_SYSTEM_ACCESS": "1",
        "TZ": "UTC",
    }
    args = [binary, "--no-remote", "--profile", str(profile), "--marionette"]
    with (profile / "log").open("w") as log:
        process = subprocess.Popen(args, env=env, stdout=log, stderr=log)
    try:
        for _ in range(60):
            try:
                sock = socket.create_connection(("127.0.0.1", port), 60)
                break
            except OSError:
                time.sleep(0.5)
        else:
            raise RuntimeError((profile / "log").read_text())
        with sock, sock.makefile("rb") as stream:
            _receive(stream)
            for name, params in (
                ("WebDriver:NewSession", {}),
                ("WebDriver:SetTimeouts", {"script": 50000}),
                ("Marionette:SetContext", {"value": "chrome"}),
            ):
                _command(sock, stream, name, params)
            params = {"script": script, "args": [], "sandbox": "system"}
            name = "WebDriver:ExecuteAsyncScript"
            return _command(sock, stream, name, params)["value"]
    finally:
        process.terminate()
        process.wait(20)


def run(addon, mail, script, prefs, binary=None):
    """Return what script returns, or exit when there is no Thunderbird.

    mail maps folder names to mbox text."""
    binary = binary or shutil.which("thunderbird")
    if not binary:
        print("skipped: Thunderbird is not installed")
        sys.exit()
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    wrapper = WRAPPER.replace("FOLDERS", json.dumps(list(mail)))
    script = wrapper.replace("ADDON", addon).replace("SCRIPT", script)
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        prefs = prefs | {"marionette.port": port}
        _make_profile(Path(tmp), addon, mail, prefs)
        result = _execute(binary, Path(tmp), port, script)
        if "-v" in sys.argv:
            print(json.dumps(result, indent=2, ensure_ascii=False))
        assert "error" not in result, result["error"]
    return result
