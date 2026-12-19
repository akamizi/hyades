#!/usr/bin/env python3
# SPDX-License-Identifier: EUPL-1.2
"""Publishes a tag's release on Forgejo: its text from changelog/<tag>.md
with the list of packages after it, every file of a directory as its assets,
then downloads them back and checks them against SHA256SUMS.

    publish_release.py <tag> <directory>

FORGEJO_TOKEN holds an access token that may write the repository, or
else FORGEJO_USER and FORGEJO_PASSWORD a login; neither is ever printed. A release the tag already has is kept and its text replaced,
and its files replaced by this run's, so that a run may be repeated: a
build run again makes packages that differ byte for byte (they hold the
time they were built), so files left from a run before would not match
this run's SHA256SUMS."""

import base64
import hashlib
import time
import http.client
import json
import os
import sys
import urllib.parse
import urllib.request

API = "https://git.keinpfusch.net/api/v1/repos/loweel/grumpydove/releases"
DOWNLOAD = "https://git.keinpfusch.net/loweel/grumpydove/releases/download"


def fail(text):
    print("publish_release: " + text, file=sys.stderr)
    sys.exit(1)


def call(url, token, data=None, method="GET", kind="application/json"):
    head = {"Authorization": token, "Accept": "application/json"}
    if data is not None:
        head["Content-Type"] = kind
    request = urllib.request.Request(url, data=data, headers=head, method=method)
    try:
        with urllib.request.urlopen(request, timeout=300) as answer:
            text = answer.read()
            return json.loads(text) if text else None
    except urllib.error.HTTPError as error:
        if error.code == 404 and method == "GET":
            return None
        fail("%s %s: HTTP %d %s" % (method, url, error.code, error.read()[:300]))


def footer(version, rpm):
    return """
Packages, built and tried on a clean system of each:
- Debian 13: `grumpydove_{v}_debian13_amd64.deb` (`sudo apt install ./grumpydove_{v}_debian13_amd64.deb`)
- Ubuntu 24.04: `grumpydove_{v}_ubuntu24.04_amd64.deb`
- Fedora {f}: `{r}` (`sudo dnf install ./{r}`)
- Any other Linux on x86_64 as new as Debian 12 (2023): `grumpydove-{v}-x86_64.AppImage`, with Qt and bogofilter inside; it needs GnuPG installed (`chmod +x grumpydove-{v}-x86_64.AppImage` and run it).

`SHA256SUMS` lists the files' checksums. {stage}
""".format(v=version, r=rpm, f=rpm.split(".fc")[-1].split(".")[0],
           stage="This is a release candidate: bug reports are welcome." if "rc" in version
           else "This is a beta: bug reports are welcome." if "beta" in version
           else "Bug reports are welcome.")


def main():
    if len(sys.argv) != 3:
        fail("usage: publish_release.py <tag> <directory>")
    tag, directory = sys.argv[1], sys.argv[2]
    if os.environ.get("FORGEJO_TOKEN"):
        token = "token " + os.environ["FORGEJO_TOKEN"]
    elif os.environ.get("FORGEJO_USER") and os.environ.get("FORGEJO_PASSWORD"):
        token = "Basic " + base64.b64encode(
            (os.environ["FORGEJO_USER"] + ":" + os.environ["FORGEJO_PASSWORD"]).encode()).decode()
    else:
        fail("FORGEJO_TOKEN, or FORGEJO_USER and FORGEJO_PASSWORD, is not set")
    notes = os.path.join("changelog", tag + ".md")
    if not os.path.isfile(notes):
        fail(notes + " is missing: no release without its text")
    version = tag[1:] if tag.startswith("v") else tag
    files = sorted(f for f in os.listdir(directory)
                   if os.path.isfile(os.path.join(directory, f)))
    if "SHA256SUMS" not in files:
        fail("no SHA256SUMS in " + directory)
    rpms = [f for f in files if f.endswith(".x86_64.rpm") and ".fc" in f]
    if len(rpms) != 1:
        fail("there should be one Fedora package in " + directory)
    body = open(notes, encoding="utf-8").read().rstrip() + "\n" + footer(version, rpms[0])

    release = call(API + "/tags/" + urllib.parse.quote(tag), token)
    fields = {"tag_name": tag, "name": "GrumpyDove " + version, "body": body,
              "prerelease": "beta" in version or "rc" in version, "draft": False}
    if release is None:
        release = call(API, token, json.dumps(fields).encode(), "POST")
        print("release %d created: %s" % (release["id"], release["html_url"]))
    else:
        release = call(API + "/%d" % release["id"], token,
                       json.dumps(fields).encode(), "PATCH")
        print("release %d kept, its text replaced" % release["id"])
    for asset in release.get("assets", []):
        if asset["name"] in files:
            call(API + "/%d/assets/%d" % (release["id"], asset["id"]), token, method="DELETE")
            print("asset %s of a run before removed" % asset["name"])

    for name in files:
        data = open(os.path.join(directory, name), "rb").read()
        bound = "----grumpydove" + hashlib.sha1(data).hexdigest()[:16]
        payload = (("--%s\r\nContent-Disposition: form-data; name=\"attachment\"; "
                    "filename=\"%s\"\r\nContent-Type: application/octet-stream"
                    "\r\n\r\n") % (bound, name)).encode() + data + \
            ("\r\n--%s--\r\n" % bound).encode()
        asset = call(API + "/%d/assets?name=%s" % (release["id"], urllib.parse.quote(name)),
                     token, payload, "POST", "multipart/form-data; boundary=" + bound)
        print("asset %s uploaded, %d bytes" % (asset["name"], asset["size"]))

    # What can be downloaded is what was built.
    sums = {}
    for line in open(os.path.join(directory, "SHA256SUMS"), encoding="utf-8"):
        digest, _, name = line.strip().partition("  ")
        sums[name] = digest
    for name, digest in sorted(sums.items()):
        url = "%s/%s/%s" % (DOWNLOAD, urllib.parse.quote(tag), urllib.parse.quote(name))
        for attempt in range(3):
            try:
                with urllib.request.urlopen(url, timeout=300) as answer:
                    got = hashlib.sha256(answer.read()).hexdigest()
                break
            except (OSError, http.client.HTTPException) as error:
                # A download cut short (IncompleteRead) is tried again too.
                if attempt == 2:
                    fail("cannot download %s: %s" % (name, error))
                time.sleep(10 * (attempt + 1))
        if got != digest:
            fail("%s downloaded does not match SHA256SUMS" % name)
        print("%s: OK" % name)


if __name__ == "__main__":
    main()
