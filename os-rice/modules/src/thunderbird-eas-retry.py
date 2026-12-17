#!/usr/bin/env python3
"""Build a TbSync Exchange add-on that retries a rejected login once."""

import argparse
import os
import shutil
import zipfile
from pathlib import Path

NETWORK = "modules/network.mjs"

TIMEOUT_KEY = """const CUSTOM_CONNECTION_TIMEOUT_STORAGE_KEY = "timeout";
"""

ERROR_CODES = """
/** Stable error codes"""

RETRY_DELAY = """
// os-rice: on-prem Exchange now and then answers a correct Basic password
// with one stray 401, and TbSync pauses the account on it until the user
// signs in again. Ask once more first; a wrong password still costs only two
// attempts, well under an AD lockout threshold.
const AUTH_RETRY_DELAY_MS = 10_000;
const authRetryDelay = () =>
  new Promise((resolve) => setTimeout(resolve, AUTH_RETRY_DELAY_MS));
"""

OPTIONS_REJECTED = """  const { resp, versions, commands } = await sendOptions({ account });
  if (resp.status === 401 || resp.status === 403) {
"""

OPTIONS_RETRY = """  let { resp, versions, commands } = await sendOptions({ account });
  if (resp.status === 401 || resp.status === 403) {
    await authRetryDelay();
    ({ resp, versions, commands } = await sendOptions({ account }));
  }
  if (resp.status === 401 || resp.status === 403) {
"""

REQUEST_REJECTED = """        return send(fresh, /* retryOnAuth */ false);
      }
      throw new EasHttpError(NET_ERR.AUTH, resp.status);
"""

REQUEST_RETRY = """        return send(fresh, /* retryOnAuth */ false);
      }
      if (retryOnAuth) {
        await authRetryDelay();
        return send(authHeader, /* retryOnAuth */ false);
      }
      throw new EasHttpError(NET_ERR.AUTH, resp.status);
"""

# Each "before" disappears once patched, so a patch from an older os-rice
# fails to match instead of gaining a second copy of the retry.
EDITS = (
    (TIMEOUT_KEY + ERROR_CODES, TIMEOUT_KEY + RETRY_DELAY + ERROR_CODES),
    (OPTIONS_REJECTED, OPTIONS_RETRY),
    (REQUEST_REJECTED, REQUEST_RETRY),
)


def patch_network(contents):
    updated = contents
    for before, after in EDITS:
        if updated.count(after) == 1:
            continue
        if updated.count(before) != 1:
            raise ValueError(f"{NETWORK} has changed")
        updated = updated.replace(before, after, 1)
    return updated


def patch_archive(source, destination):
    with zipfile.ZipFile(source) as original:
        contents = original.read(NETWORK).decode()
        updated = patch_network(contents)
        if updated == contents:
            return

        with destination.open("xb") as output:
            try:
                with zipfile.ZipFile(output, "w") as archive:
                    for entry in original.infolist():
                        if entry.filename == NETWORK:
                            archive.writestr(entry, updated.encode())
                        else:
                            with original.open(entry) as src, archive.open(
                                entry, "w"
                            ) as dst:
                                shutil.copyfileobj(src, dst)
                os.fchmod(output.fileno(), 0o644)
                output.flush()
                # Thunderbird spots a changed add-on by its mtime alone, and
                # then re-reads the manifest: that drops the compatibility the
                # add-on site granted past the add-on's strict_max_version.
                mtime = os.stat(source).st_mtime_ns
                os.utime(output.fileno(), ns=(mtime, mtime))
            except BaseException:
                destination.unlink()
                raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "source", type=Path, help="installed eas4tbsync@jobisoft.de.xpi"
    )
    parser.add_argument(
        "destination", type=Path, help="new add-on, must not already exist"
    )
    args = parser.parse_args()
    try:
        patch_archive(args.source, args.destination)
    except (OSError, KeyError, ValueError, zipfile.BadZipFile) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
