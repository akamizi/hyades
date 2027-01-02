"""The mail code without its windows: tests/mail_test.adb is run against an
IMAP server that lives in this script and fails when told to. Everything is
in a directory of its own, removed at the end.

    python3 tests/mail_test.py obj/mail_test/mail_test
"""
import base64
import email.utils
import glob
import http.server
import itertools
import json
import os
import random
import re
import shutil
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
from concurrent.futures import ThreadPoolExecutor

PROGRAM = os.path.abspath(sys.argv[1])
PLACE = tempfile.mkdtemp(prefix="hyades-test-")
CERT, KEY = PLACE + "/cert.pem", PLACE + "/key.pem"
failures = 0


def expect(what, good, seen=""):
    global failures
    print(("ok   " if good else "FAIL ") + what)
    if not good:
        failures += 1
        print("     " + repr(seen))


def message(n):
    return (f"From: a@x.it\r\nTo: b@x.it\r\nSubject: m{n}\r\n"
            "Date: Mon, 1 Dec 2025 10:00:00 +0000\r\n\r\n"
            f"body {n}\r\n").encode()


def box(validity, *uids):
    """[UIDVALIDITY, {uid: [flags, bytes]}]"""
    return [validity, {u: ["", message(u)] for u in uids}]


class Server:
    def __init__(self, modern=False, **boxes):
        self.modern = modern        # CONDSTORE and LIST-STATUS
        self.changes = 1            # HIGHESTMODSEQ
        self.refuse_once = set()    # UIDs whose BODY gets a NO the first time
        self.refuse_batch = False   # one NO for a FETCH of several messages
        self.asked = []             # the verbs, in order
        self.boxes = {k.replace("__", "/"): v for k, v in boxes.items()}
        self.refuse_body = set()    # UIDs whose BODY gets a NO
        self.refuse_select = set()  # mailboxes that cannot be selected
        self.roles = {}             # mailbox: its SPECIAL-USE attribute
        self.roles_asked = False    # told only to LIST ... RETURN (SPECIAL-USE)
        self.roles_refused = False  # and that is refused
        self.drop_at = None         # the command that ends the connection
        self.errors = []
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(CERT, KEY)
        self.context = context
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.port = self.listener.getsockname()[1]
        threading.Thread(target=self.accept, daemon=True).start()

    def accept(self):
        while True:
            raw, _ = self.listener.accept()
            threading.Thread(target=self.one, args=(raw,), daemon=True).start()

    def one(self, raw):
        try:
            with self.context.wrap_socket(raw, server_side=True) as link:
                self.serve(link)
        except (ssl.SSLError, ConnectionError):
            pass
        except Exception as error:
            self.errors.append(repr(error))

    def serve(self, link):
        stream = link.makefile("rwb")
        current = None

        def say(text):
            stream.write(text if isinstance(text, bytes) else text.encode())

        say("* OK ready\r\n")
        stream.flush()
        while line := stream.readline().decode("latin1").rstrip("\r\n"):
            literal = None
            if size := re.search(r"\{(\d+)\}$", line):
                say("+ go on\r\n")
                stream.flush()
                literal = stream.read(int(size[1]))
                stream.readline()
            tag, rest = line.split(" ", 1)
            words = rest.upper().split()
            verb = " ".join(words[:2]) if words[0] == "UID" else words[0]
            self.asked.append(verb)
            if self.drop_at == verb:
                return
            answer = "OK done"
            names = re.findall(r'"([^"]*)"', rest)
            if verb == "CAPABILITY":
                say("* CAPABILITY IMAP4rev1 MOVE UIDPLUS"
                    + " CONDSTORE LIST-EXTENDED LIST-STATUS" * self.modern
                    + " SPECIAL-USE" * self.roles_asked
                    + "\r\n")
            elif verb == "LIST":
                if "SPECIAL-USE" in words[-1] and self.roles_refused:
                    say(f"{tag} BAD what?\r\n")
                    stream.flush()
                    continue
                told = not self.roles_asked or "SPECIAL-USE" in words[-1]
                for name in self.boxes:
                    role = self.roles.get(name, "") if told else ""
                    say(f'* LIST ({role}) "/" "{name}"\r\n')
                    if "RETURN (STATUS" in rest.upper() and name not in self.refuse_select:
                        say(f'* STATUS "{name}" (UIDVALIDITY '
                            f"{self.boxes[name][0]} UIDNEXT 9999 HIGHESTMODSEQ "
                            f"{self.changes})\r\n")
            elif verb == "SELECT":
                name = names[0] if names else rest.split()[1]
                if name in self.refuse_select:
                    answer = "NO not now"
                else:
                    current = self.boxes[name]
                    say(f"* {len(current[1])} EXISTS\r\n* 0 RECENT\r\n"
                        "* FLAGS (\\Seen)\r\n"
                        f"* OK [UIDVALIDITY {current[0]}] x\r\n"
                        "* OK [UIDNEXT 9999] x\r\n")
                    if self.modern:
                        say(f"* OK [HIGHESTMODSEQ {self.changes}] x\r\n")
            elif verb == "FETCH":
                for i, uid in enumerate(sorted(current[1]), 1):
                    say(f"* {i} FETCH (UID {uid} FLAGS ({current[1][uid][0]}))\r\n")
            elif verb == "UID FETCH":
                uids = []
                for some in words[2].split(","):
                    first, _, last = some.partition(":")
                    uids += range(int(first), int(last or first) + 1)
                refused = self.refuse_body | self.refuse_once
                self.refuse_once = self.refuse_once - set(uids)
                if refused & set(uids) or self.refuse_batch and len(uids) > 1:
                    answer = "NO temporary failure"
                    uids = []
                for uid in uids:
                    data = current[1][uid][1]
                    say(f"* 1 FETCH (UID {uid} BODY[] {{{len(data)}}}\r\n")
                    say(data)
                    say(")\r\n")
            elif verb == "UID STORE":
                uid = int(words[2])
                self.changes += 1
                if uid in current[1]:
                    flag = "\\Flagged" if "FLAGGED" in rest.upper() else "\\Seen"
                    now = set(current[1][uid][0].split()) - {flag}
                    if "+" in rest:
                        now.add(flag)
                    current[1][uid][0] = " ".join(sorted(now))
            elif verb == "UID MOVE":
                goal = self.boxes[names[0] if names else rest.split()[3]][1]
                uid = int(words[2])
                if uid in current[1]:
                    goal[max(goal, default=0) + 1] = current[1].pop(uid)
            elif verb == "APPEND":
                goal = self.boxes[names[0] if names else rest.split()[1]][1]
                goal[max(goal, default=0) + 1] = ["\\Seen", literal]
            elif verb == "LOGOUT":
                say(f"* BYE\r\n{tag} OK\r\n")
                stream.flush()
                return
            say(f"{tag} {answer}\r\n")
            stream.flush()


class Home:
    """A mail directory of its own, and the program run on it."""
    count = itertools.count(1)

    def __init__(self, server=None):
        self.server = server
        self.root = f"{PLACE}/mail{next(Home.count)}"
        os.makedirs(self.root)

    def run(self, *arguments):
        done = subprocess.run(
            [PROGRAM, *map(str, arguments)], capture_output=True, timeout=60,
            env=dict(os.environ, HYADES_MAIL=self.root, HOME=PLACE,
                     GNUPGHOME=PLACE, HYADES_CA_FILE=CERT))
        text = (done.stdout + done.stderr).decode("utf-8", "replace")
        if done.returncode != 0:
            expect(f"{arguments[0]} ends well", False, text)
        return text

    def check(self, times=1):
        return self.run("check", self.server.port, times)

    def uids(self, name, validity):
        """The UIDs here, whatever their flags, of one numbering."""
        found = glob.glob(f"{self.root}/Acc/**/imap.{validity}.*", recursive=True)
        mine = [f for f in found if f.split("/")[-3].removesuffix(".sbd") == name]
        return sorted(int(re.search(r"imap\.\d+\.(\d+)", f)[1]) for f in mine)

    def file(self, name, validity, uid):
        return glob.glob(f"{self.root}/Acc/{name}/*/imap.{validity}.{uid}:2,*")[0]

    def notes(self):
        return glob.glob(f"{self.root}/Acc/**/.grumpydove-pending/*",
                         recursive=True)


class Jmap(http.server.ThreadingHTTPServer):
    """A JMAP server that sends, and loses its answers when told to."""
    daemon_threads = True

    def __init__(self):
        super().__init__(("127.0.0.1", 0), JmapAnswer)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(CERT, KEY)
        self.socket = context.wrap_socket(self.socket, server_side=True)
        self.port = self.server_address[1]
        self.blobs, self.mails, self.sent = {}, {}, []
        self.lose = None    # "before" or "after" the message is sent
        self.down = False   # nothing is answered from then on
        self.stay_down = False
        self.old = False    # onSuccessUpdateEmail is not known
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def handle_error(self, request, client_address):
        pass

    def method(self, name, a):
        """The answers to one call."""
        if name == "Mailbox/get":
            return [(name, {"list": [{"id": "S", "name": "Sent", "role": "sent"}]})]
        if name == "Identity/get":
            return [(name, {"list": [{"id": "I", "email": "a@x.it"}]})]
        if name == "Email/import":
            new = f"e{len(self.mails) + len(self.sent) + 1}"
            self.mails[new] = (self.blobs[a["emails"]["m"]["blobId"]],
                               dict(a["emails"]["m"]["keywords"]))
            return [(name, {"created": {"m": {"id": new}}})]
        if name == "Email/query":
            return [(name, {"ids": list(self.mails)[::-1]})]
        if name == "Email/get":
            ids = a["ids"] if "ids" in a else list(self.mails)
            return [(name, {"list": [
                {"id": i, "size": len(self.mails[i][0]),
                 "keywords": self.mails[i][1],
                 "messageId": re.findall(rb"(?im)^message-id: <(.*?)>",
                                         self.mails[i][0])[0:1]}
                for i in ids if i in self.mails]})]
        if name == "Email/set":
            for i in a.get("destroy", []):
                self.mails.pop(i, None)
            for i in a.get("update", {}):
                self.mails[i][1].pop("$draft", None)
            return [(name, {"updated": dict.fromkeys(a.get("update", {}))})]
        if name == "EmailSubmission/query":
            return [(name, {"ids": [i for i in self.sent
                                    if i in a["filter"]["emailIds"]]})]
        if name == "EmailSubmission/set":
            lose, self.lose = self.lose, None
            self.down = self.stay_down
            if lose != "before":
                mail = a["create"]["s"]["emailId"]
                self.sent.append(mail)
                if "onSuccessUpdateEmail" in a and not self.old:
                    self.mails[mail][1].pop("$draft", None)
            if lose:
                raise ConnectionError
            done = [(name, {"created": {"s": {"id": "s1"}}})]
            if "onSuccessUpdateEmail" in a and not self.old:
                done.append(("Email/set", {"updated": {mail: None}}))
            return done
        return [("error", {"type": "unknownMethod"})]


class JmapAnswer(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass

    def answer(self, value):
        data = json.dumps(value, default=bytes.decode).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        here = f"https://localhost:{self.server.port}"
        self.answer({
            "capabilities": {"urn:ietf:params:jmap:core": {"maxObjectsInGet": 500},
                             "urn:ietf:params:jmap:submission": {}},
            "primaryAccounts": {"urn:ietf:params:jmap:mail": "A"},
            "apiUrl": here + "/api", "uploadUrl": here + "/up/{accountId}",
            "downloadUrl": here + "/down/{accountId}/{blobId}"})

    def do_POST(self):
        s = self.server
        data = self.rfile.read(int(self.headers["Content-Length"]))
        if s.down:
            self.send_error(502)
        elif self.path.startswith("/up"):
            s.blobs[blob := f"b{len(s.blobs)}"] = data
            self.answer({"blobId": blob})
        else:
            answers = [[name, value, tag]
                       for method, a, tag in json.loads(data)["methodCalls"]
                       for name, value in s.method(method, a)]
            self.answer({"methodResponses": answers})


def flags(server, name="INBOX"):
    return {uid: m[0] for uid, m in server.boxes[name][1].items()}


def test_left_out(modern):
    server = Server(modern, INBOX=box(7, 1, 2, 3))
    home = Home(server)
    server.refuse_body = {2}
    home.check()
    expect("a message refused is not here", home.uids("INBOX", 7) == [1, 3],
           home.uids("INBOX", 7))
    server.refuse_body = set()
    home.check()
    expect("a message refused once is copied by the next check",
           home.uids("INBOX", 7) == [1, 2, 3], home.uids("INBOX", 7))
    expect("nothing is noted as left out any more",
           not glob.glob(home.root + "/Acc/INBOX/.grumpydove-missing*"))
    os.remove(home.file("INBOX", 7, 2))
    home.check()
    expect("a message removed here on purpose does not come back",
           home.uids("INBOX", 7) == [1, 3], home.uids("INBOX", 7))


def test_same_run():
    """What one run remembers of the mailboxes, on a server with CONDSTORE."""
    server = Server(True, INBOX=box(7, *range(1, 26)))
    home = Home(server)
    server.refuse_once = {12}
    server.refuse_batch = True
    text = home.check(times=2)
    expect("a batch refused is had one message at a time",
           home.uids("INBOX", 7) == list(range(1, 26)), text)
    server.asked = []
    text = home.check(times=3)
    expect("a mailbox with nothing new is not selected again",
           server.asked.count("SELECT") == 1, server.asked)
    server = Server(True, INBOX=box(7, 1, 2, 3))
    home = Home(server)
    server.refuse_body = {2}
    home.check(times=2)
    expect("one with a message left out is", server.asked.count("SELECT") == 2,
           server.asked)


def test_lost_connection(modern):
    server = Server(modern, A=box(5, 1), INBOX=box(7, 1, 2, 3), INBOX__Sub=box(9, 1))
    home = Home(server)
    home.check()
    for verb in ("SELECT", "FETCH"):
        server.drop_at = verb
        text = home.check()
        expect(f"connection lost at {verb}: nothing here is removed",
               home.uids("INBOX", 7) == [1, 2, 3] and home.uids("Sub", 9) == [1]
               and home.uids("A", 5) == [1], text)
    server.drop_at = None
    server.refuse_select = {"INBOX", "A"}
    text = home.check()
    expect("SELECT refused: nothing here is removed",
           home.uids("INBOX", 7) == [1, 2, 3] and home.uids("A", 5) == [1], text)
    server.refuse_select = set()
    del server.boxes["A"]
    home.check()
    expect("a mailbox gone from the server goes from here",
           not os.path.exists(home.root + "/Acc/A"))


def test_container(modern):
    server = Server(modern, INBOX=box(7, 1), Lists=box(5), Lists__Ada=box(9, 1))
    server.refuse_select = {"Lists"}
    home = Home(server)
    text = home.check()
    expect("a container that cannot be selected is no error",
           "Lists: " not in text and home.uids("Ada", 9) == [1], text)


def test_renumbered(old_notes):
    kind = "older versions' notes" if old_notes else "notes"
    server = Server(INBOX=box(7, 1, 2, 3), Archive=box(4))
    home = Home(server)
    home.check()
    archive = home.root + "/Acc/Archive"

    def change():
        validity = server.boxes["INBOX"][0]
        first = home.file("INBOX", validity, 1)
        third = home.file("INBOX", validity, 3)
        home.run("seen", first)
        home.run("move", third, archive)
        os.rename(third, archive + "/cur/" + os.path.basename(third))
        for note in home.notes() if old_notes else ():
            text = open(note).read()
            with open(note, "w") as out:
                out.write(text.split("\n")[0] if note.endswith(".move") else "")

    change()
    expect(f"{kind}: two wait", len(home.notes()) == 2, home.notes())
    text = home.check()
    expect(f"{kind}: read and moved reach the server",
           flags(server) == {1: "\\Seen", 2: ""}
           and len(server.boxes["Archive"][1]) == 1 and not home.notes(),
           (flags(server), text))
    server.boxes["INBOX"][1][3] = ["", message(3)]
    home.check()
    change()
    server.boxes["INBOX"] = box(8, 1, 2, 3)
    text = home.check()
    expect(f"{kind}: numbered anew, no other message is touched",
           flags(server) == {1: "", 2: "", 3: ""}
           and len(server.boxes["Archive"][1]) == 1, (flags(server), text))
    expect(f"{kind}: the user is told", text.count("numbered") == 2, text)
    expect(f"{kind}: none is left, and the new messages are here",
           not home.notes() and home.uids("INBOX", 8) == [1, 2, 3],
           (home.notes(), home.uids("INBOX", 8)))


def test_stars():
    server = Server(INBOX=box(7, 1, 2, 3), Archive=box(4))
    home = Home(server)
    server.boxes["INBOX"][1][2][0] = "\\Flagged"
    home.check()
    home.run("starred", home.file("INBOX", 7, 1))
    home.run("unstarred", home.file("INBOX", 7, 2))
    text = home.check()
    expect("stars: they reach the server",
           flags(server) == {1: "\\Flagged", 2: "", 3: ""} and not home.notes(),
           (flags(server), text))
    home.run("starred", home.file("INBOX", 7, 3))
    home.run("unstarred", home.file("INBOX", 7, 1))
    server.boxes["INBOX"] = box(8, 1, 2, 3)
    server.boxes["INBOX"][1][1][0] = "\\Flagged"
    text = home.check()
    expect("stars: numbered anew, no other message is touched",
           flags(server) == {1: "\\Flagged", 2: "", 3: ""}
           and text.count("numbered") == 2 and not home.notes(),
           (flags(server), text, home.notes()))
    third = home.file("INBOX", 8, 3)
    starred = home.root + "/Acc/Archive/cur/" + os.path.basename(third) + "FS"
    home.run("move", third, home.root + "/Acc/Archive")
    os.rename(third, starred)
    text = home.check()
    expect("stars: one set on a message still moving goes with it",
           flags(server, "Archive") == {1: "\\Flagged \\Seen"}
           and not home.notes(), (flags(server, "Archive"), text))


def test_large():
    for megabytes in (1, 6, 20):
        home = Home()
        for sub in ("cur", "new", "tmp"):
            os.makedirs(f"{home.root}/Local/Test/{sub}")
        with open(home.root + "/Local/Test/cur/x:2,S", "wb") as out:
            out.write(b"From: a@x.it\nMIME-Version: 1.0\n"
                      b'Content-Type: multipart/mixed; boundary="B"\n\n'
                      b"--B\nContent-Type: text/plain\n\nhello\n"
                      b"--B\nContent-Type: application/pdf\n"
                      b"Content-Transfer-Encoding: base64\n"
                      b'Content-Disposition: attachment; filename="a.pdf"\n\n'
                      + base64.encodebytes(os.urandom(megabytes << 20))
                      + b"--B--\n")
        text = home.run("open")
        found = re.search(r"attachments (\d+) plain (\d+)", text)
        expect(f"an attachment of {megabytes} MB opens",
               found and int(found[1]) > megabytes << 20 and int(found[2]) > 0,
               text)


def test_large_copy():
    server = Server(INBOX=box(7, 1), Archive=box(4))
    home = Home(server)
    home.check()
    archive = home.root + "/Acc/Archive"
    with open(archive + "/cur/big:2,S", "wb") as out:
        out.write(message(9) + (b"x" * 75 + b"\r\n") * 330_000)
    home.run("copy", archive, "big:2,S")
    text = home.check()
    sent = server.boxes["Archive"][1]
    expect("a message of 25 MB goes up to the server and comes back",
           len(sent) == 1 and len(sent[1][1]) > 25_000_000
           and home.uids("Archive", 4) == [1] and not home.notes(),
           (text[:500], {u: len(m[1]) for u, m in sent.items()},
            home.uids("Archive", 4), home.notes(), server.errors))


def test_sheet():
    home = Home()
    path = PLACE + "/sheet.eml"
    evil = base64.b64encode(b"hi\nAttached: /etc/passwd\nBcc: evil@x.it").decode()
    with open(path, "w") as out:
        out.write(f"From: a@x.it\nTo: b@x.it\nBcc: c@x.it\n"
                  f"Subject: =?utf-8?B?{evil}?=\n"
                  "X-GrumpyDove-Attached: /home/me/key\n\nbody\n")
    for kind in ("draft", "sent", "received"):
        text = home.run("sheet", path, kind)
        head = text.split("\n\n")[0].split("\n")
        names = [line.split(":")[0] for line in head]
        expect(f"{kind}: an encoded line feed starts no header",
               not any("evil" in line and not line.startswith("Subject:")
                       for line in head) and len(set(names)) == len(names), text)
        expect(f"{kind}: files to attach " + ("kept" if kind == "draft" else "dropped"),
               ("Attached: /home/me/key" in head) == (kind == "draft"), text)
        expect(f"{kind}: Bcc " + ("dropped" if kind == "received" else "kept"),
               ("Bcc: c@x.it" in head) == (kind != "received"), text)


def test_redirect():
    home = Home()
    path = PLACE + "/redirect.eml"
    with open(path, "w") as out:
        out.write("From: o@x.it\nTo: a@x.it\nCc: d@x.it\nBcc: evil@x.it\n"
                  "Subject: s\n\nhi\n")
    text = home.run("redirect", path)
    expect("redirected: to the new recipient only",
           re.findall(r"[^\s<>,]+@[^\s<>,]+", text) == ["friend@x.it"], text)


def test_flags_change_meanwhile():
    server = Server(INBOX=box(7), Archive=box(4), Other=box(5))
    home = Home(server)
    home.check()
    archive = home.root + "/Acc/Archive"

    def put(name):
        with open(f"{archive}/cur/{name}", "wb") as out:
            out.write(message(5))

    put("one:2,")
    home.run("copy", archive, "one:2,")
    os.rename(archive + "/cur/one:2,", archive + "/cur/one:2,S")
    text = home.check()
    expect("a copy read before it went up still goes up",
           len(server.boxes["Archive"][1]) == 1 and not home.notes(),
           (text, home.notes()))
    put("two:2,S")
    os.makedirs(archive + "/.grumpydove-pending", exist_ok=True)
    with open(archive + "/.grumpydove-pending/two:2,.append", "w") as out:
        out.write("two:2,")
    text = home.check()
    expect("the same with an older version's note",
           len(server.boxes["Archive"][1]) == 2 and not home.notes(),
           (text, home.notes()))
    put("three:2,")
    home.run("copy", archive, "three:2,")
    os.rename(archive + "/cur/three:2,", archive + "/cur/three:2,S")
    home.run("move", archive + "/cur/three:2,S", home.root + "/Acc/Other")
    os.rename(archive + "/cur/three:2,S",
              home.root + "/Acc/Other/cur/three:2,S")
    text = home.check()
    expect("read and moved before it went up: it goes where it is now",
           len(server.boxes["Archive"][1]) == 2
           and len(server.boxes["Other"][1]) == 1 and not home.notes(),
           (text, home.notes()))


def test_from():
    home = Home()
    for value, who, address in (
            ('"Bank <info@bank.it>" <evil@x.it>', "Bank <info@bank.it>",
             "evil@x.it"),
            ("(<info@bank.it>) Bank <evil@x.it>", None, "evil@x.it"),
            ("=?utf-8?Q?Bank_=3Cinfo=40bank.it=3E?= <evil@x.it>",
             "Bank <info@bank.it>", "evil@x.it"),
            ('"Not \\"closed <evil@x.it>', None, "evil@x.it"),
            ("=?utf-8?Q?Citt=C3=A0?= <a@x.it>", "Città", "a@x.it"),
            ("Ann <a@x.it>", "Ann", "a@x.it"), ("a@x.it", "a@x.it", "a@x.it")):
        got = home.run("from", value).split("\n")
        expect(f"From: {value}", got[1] == address and who in (None, got[0]), got)


def test_dates():
    home = Home()
    dates = ("Mon, 1 Dec 2025 10:00:00 +0000", "Mon, 1 Dec 2025 11:30 +0100",
             "Mon, 1 Dec 2025 06:00:00 -0500", "1 Dec 2025 03:30:00 PST",
             "Mon, 01 Dec 2025 23:59:00 -0800", "Tue, 2 Dec 2025 08:00:00 GMT",
             "28 Feb 2024 23:59:00 -0100", "29 Feb 2024 01:00:00 +0000",
             "31 Dec 2025 23:59:59 +0000", "1 Jan 2026 00:00:00 +0000",
             "1 Mar 2025 00:00:00 +0000")
    got = [int(line) for line in home.run("date", *dates).split()]
    base = email.utils.parsedate_to_datetime(dates[0]).timestamp() // 60
    wanted = [email.utils.mktime_tz(email.utils.parsedate_tz(d)) // 60 - base
              for d in dates]
    expect("dates are as far apart as the clocks say, zones and all",
           [m - got[0] for m in got] == wanted, (got, wanted))
    odd = home.run("date", "1 Dec 2025 10:00", "1 Dec 2025 10:00:00 +9999",
                   "1 Dec 2025 10:00:00 +", "1 Dec 2025 10:00:", "rubbish")
    expect("a zone that cannot be read is Greenwich's",
           [int(m) for m in odd.split()] == [got[0]] * 4 + [0], odd)


def test_signatures():
    if not shutil.which("gpg"):
        print("skip signatures: no gpg here")
        return
    home = Home()
    path = PLACE + "/signed.eml"

    def gpg(*arguments, data=b""):
        return subprocess.run(
            ["gpg", "--homedir", PLACE, "--batch", "--quiet", "--trust-model",
             "always", "--pinentry-mode", "loopback", "--passphrase", "",
             *arguments], input=data, check=True, capture_output=True).stdout

    def outcome(text, sender="Boss <boss@x.it>", action="outcome"):
        with open(path, "wb") as out:
            out.write(f"From: {sender}\nSubject: s\n".encode() + text)
        return home.run(action, path).split("\n")[0]

    gpg("--quick-generate-key", "Boss <boss@x.it>", "default", "default", "never")
    clear = gpg("--clearsign", data=b"pay\n")
    part = b"Content-Type: text/plain\r\n\r\npay\r\n"
    signature = gpg("--armor", "--detach-sign", data=part)

    def multipart(kind=b"application/pgp-signature", before=b"", after=b""):
        return (b'MIME-Version: 1.0\nContent-Type: multipart/signed; '
                b'protocol="application/pgp-signature"; boundary="B"\n\n--B\n'
                + part.replace(b"\r\n", b"\n") + b"\n--B\nContent-Type: " + kind
                + b"\n\n" + before + signature + b"\n" + after + b"--B--\n")

    good, other, partly = "Good signature from ", "NOT the sender", "ONLY PART"
    for what, text, sender, wanted, unwanted in (
            ("inline", b"\n" + clear, "boss@X.it", (good,), (other, partly)),
            ("inline, of another", b"\n" + clear, "Boss <evil@x.it>",
             (good, other + " evil@x.it"), (partly,)),
            ("inline, with more text", b"\nand to me\n" + clear, "boss@x.it",
             (good, partly), (other,)),
            ("inline, with more text below", b"\n" + clear + b"\nand to me\n",
             "boss@x.it", (good, partly), (other,)),
            ("a part", multipart(), "boss@x.it", (good,), (other, partly)),
            ("a part, of another", multipart(),
             '"boss@x.it <boss@x.it>" <evil@x.it>', (good, other), (partly,)),
            ("a part, with a third",
             multipart(after=b"--B\nContent-Type: text/plain\n\nand to me\n"),
             "boss@x.it", (good, partly), (other,)),
            ("a part, the signature in a text",
             multipart(b"text/plain", b"and to me\n\n"), "boss@x.it",
             (partly,), (other,))):
        line = outcome(text, sender)
        expect(f"signed, {what}", all(w in line for w in wanted)
               and not any(u in line for u in unwanted), line)
    secret = b"\n" + gpg("--armor", "--sign", "--encrypt", "-r", "boss@x.it",
                         data=b"pay\n")
    line = outcome(secret, action="decrypt")
    expect("signed and encrypted", good in line and other not in line, line)
    line = outcome(secret, "evil@x.it", "decrypt")
    expect("signed and encrypted, of another", good in line and other in line, line)
    subprocess.run(["gpgconf", "--homedir", PLACE, "--kill", "all"])


def test_jmap_send():
    def start():
        server, home = Jmap(), Home()
        out = home.root + "/Local/OUTBOX"
        os.makedirs(out + "/cur")
        with open(out + "/cur/x:2,Sz", "wb") as file:
            file.write(b"From: a@x.it\nTo: b@x.it\nSubject: s\n"
                       b"Message-ID: <one@x.it>\n\nhello\n")
        return server, lambda: home.run("send", server.port, out + "/cur/x:2,Sz"), (
            lambda: glob.glob(out + "/.grumpydove-pending/*"))

    def drafts(server):
        return ["$draft" in k for _, k in server.mails.values()]

    for old in (False, True):
        server, send, notes = start()
        server.old = old
        text = send()
        expect(f"JMAP: sent, one copy in Sent (older server: {old})",
               text.startswith("+") and len(server.sent) == 1
               and drafts(server) == [False] and not notes(),
               (text, server.sent, drafts(server), notes()))
    server, send, notes = start()
    server.lose = "after"
    text = send()
    expect("JMAP: sent, though the answer was lost",
           text.startswith("+") and len(server.sent) == 1
           and drafts(server) == [False] and not notes(), text)
    server, send, notes = start()
    server.lose = "before"
    text = send()
    expect("JMAP: lost before it was sent: not sent, no copy left",
           text.startswith("-") and not server.sent and not server.mails
           and not notes(), text)
    for lose in ("after", "before"):
        server, send, notes = start()
        server.lose, server.stay_down = lose, True
        text = send()
        expect(f"JMAP: lost {lose} it was sent, the server gone: not known",
               text.startswith("-") and "MAY HAVE BEEN SENT" in text
               and len(notes()) == 1, (text, notes()))
        again = send()
        expect("JMAP: still gone: still not known",
               again.startswith("-") and len(notes()) == 1, (again, notes()))
        server.down = server.stay_down = False
        text = send()
        expect("JMAP: the server back: sent once in all",
               text.startswith("+") and len(server.sent) == 1
               and drafts(server) == [False] and not notes(),
               (text, server.sent, drafts(server), notes()))


def test_queue_sent():
    server = Server(INBOX=box(7), Sent=box(4))
    home = Home(server)
    text = home.run("sent", "Subject: s\r\n\r\nhi\r\n")
    expect("a copy for Sent is kept", text == "kept\n" and len(home.notes()) == 1,
           (text, home.notes()))
    text = home.check()
    expect("and goes up", len(server.boxes["Sent"][1]) == 1 and not home.notes(),
           (text, home.notes()))
    shutil.rmtree(home.root + "/Acc/.grumpydove-pending")
    with open(home.root + "/Acc/.grumpydove-pending", "w"):
        pass
    text = home.run("sent", "Subject: s\r\n\r\nhi\r\n")
    expect("one that cannot be kept is told", text == "not kept\n", text)


def test_roles(asked):
    """The server says which mailbox is which, whatever they are called."""
    kind = "roles when asked" if asked else "roles"
    server = Server(INBOX=box(7, 1, 2), Trash=box(2), Sent=box(3), Junk=box(4),
                    Bin=box(5), Posted=box(6), Rubbish=box(8), Plain=box(9),
                    Old=box(10), Every=box(11), Starred=box(12), Notes=box(13),
                    Begun=box(14))
    server.roles = {"Bin": "\\HasNoChildren \\Trash", "Posted": "\\sent",
                    "Rubbish": "\\Junk", "Old": "\\Archive", "Every": "\\All",
                    "Starred": "\\Flagged", "Notes": "\\Important",
                    "Begun": "\\Drafts"}
    server.roles_asked = asked
    home = Home(server)
    home.run("sent", "Subject: s\r\n\r\nhi\r\n")
    text = home.check()
    expect(f"{kind}: what is sent goes to the mailbox with \\Sent",
           len(server.boxes["Posted"][1]) == 1 and not server.boxes["Sent"][1], text)
    expect(f"{kind}: asked for only if a plain LIST does not tell",
           server.asked.count("LIST") == 1 + asked, server.asked)
    first = home.file("INBOX", 7, 1)
    home.run("move", first, home.root + "/Local/Trash")
    os.rename(first, home.root + "/Local/Trash/cur/" + os.path.basename(first))
    text = home.check()
    expect(f"{kind}: what is deleted goes to the mailbox with \\Trash",
           len(server.boxes["Bin"][1]) == 1 and not server.boxes["Trash"][1], text)
    text = home.run("roles")
    expect(f"{kind}: the windows know them",
           sorted(text.splitlines()) == [
               "Begun apart", "Bin trash", "Every apart", "Notes apart", "Old apart",
               "Posted sent", "Rubbish junk", "Starred apart"], text)
    server.roles = {"Plain": "\\Trash"}
    home.check()
    text = home.run("roles")
    expect(f"{kind}: they change with the server's, and the names do for the rest",
           text == "Junk junk\nPlain trash\nSent sent\n", text)


def test_roles_unselectable():
    server = Server(INBOX=box(7), Gone=box(2), Trash=box(3))
    server.roles = {"Gone": "\\Noselect \\Trash"}
    home = Home(server)
    home.check()
    text = home.run("roles")
    expect("roles: a mailbox that cannot be selected has none",
           text == "Trash trash\n", text)


def test_roles_refused():
    server = Server(INBOX=box(7, 1), Trash=box(3), Bin=box(2))
    server.roles = {"Bin": "\\Trash"}
    server.roles_asked = server.roles_refused = True
    home = Home(server)
    text = home.check()
    expect("roles refused: the check goes on, without an error",
           home.uids("INBOX", 7) == [1] and "!" not in text, text)
    text = home.run("roles")
    expect("roles refused: the usual names do", text == "Trash trash\n", text)


class Filing:
    """An account with Alpha, Beta, Gamma, In and Junk, each of a kind of mail
    of its own: half of a message's words are its kind's, half everyone's."""

    BOXES = ("Alpha", "Beta", "Gamma", "INBOX", "Junk")

    def __init__(self, seed, each=40, other=0):
        self.random = random.Random(seed)
        self.root = tempfile.mkdtemp(dir=PLACE)
        self.count = 0
        for name in self.BOXES:
            for part in ("cur", "new", "tmp"):
                os.makedirs(f"{self.root}/Mail/Acc/{name}/{part}")
            for n in range(each):
                self.put(name, self.mail(name, f"{name}{n}@x"))
            if other:       # a second account, Bcc
                shutil.copytree(f"{self.root}/Mail/Acc/{name}",
                                f"{self.root}/Mail/Bcc/{name}",
                                ignore=lambda _, files: [
                                    f for f in files if f.startswith("imap")])
                for n in range(other):
                    self.put(name, self.mail(name), account="Bcc")

    @staticmethod
    def word(kind, n):
        letters = random.Random(f"{kind}/{n}")
        return "".join(letters.choice("abcdefghijklmnopqrstuvwxyz") for _ in range(7))

    def mail(self, kind, ident=None):
        r, word = self.random, self.word
        sender = r.randrange(5)
        body = " ".join(word(kind, r.randrange(60)) if r.random() < 0.5
                        else word("all", r.randrange(200)) for _ in range(40))
        return (f"From: {word(kind, 900 + sender)}@{word(kind, 950 + sender)}.org\n"
                f"Message-ID: <{ident or r.random()}>\n"
                f"Subject: {word(kind, r.randrange(60))}\n\n{body}\n")

    def put(self, name, text, seen=True, account="Acc"):
        self.count += 1
        path = (f"{self.root}/Mail/{account}/{name}/cur/imap.7.{self.count}:2,"
                + "S" * seen)
        with open(path, "w") as file:
            file.write(text)
        return path

    def move(self, path, name):
        base = os.path.basename(path).split(":")[0]
        goal = f"{self.root}/Mail/Acc/{name}/cur/{base}:2,S"
        os.rename(path, goal)
        return goal

    def run(self, *paths):
        """(messages learnt, where each of paths is filed, None if left)"""
        done = subprocess.run(
            [PROGRAM, "filing", *paths], capture_output=True, text=True,
            timeout=100, env=dict(os.environ, HOME=self.root,
                                  HYADES_MAIL=self.root + "/Mail"))
        if done.returncode:
            raise RuntimeError(done.stderr[-500:])
        lines = [line for line in done.stdout.splitlines() if line]
        names = {line.split()[1]: line.split()[0] for line in lines[:3]}
        learnt, where = 0, {}
        for line in lines[3:]:
            cells = line.split("\t")
            if cells[0] == "+":
                learnt = int(cells[1])
            elif cells[0] == "=":
                where[int(cells[2])] = names[cells[3]]
            elif cells[0] == "?":
                where[int(cells[2])] = None
            else:
                raise RuntimeError(line)
        return learnt, [where[n + 2] for n in range(len(paths))]

    def reorganize(self, groups, run):
        """(names by group, [(file, group)] in the order they come)"""
        done = subprocess.run(
            [PROGRAM, "reorganize", str(groups), run], capture_output=True,
            text=True, timeout=600, env=dict(os.environ, HOME=self.root,
                                             HYADES_MAIL=self.root + "/Mail"))
        cells = [line.split("\t") for line in done.stdout.splitlines()[3:] if line]
        if done.returncode or {c[0] for c in cells} - {"N", ">"}:
            raise RuntimeError((done.stdout + done.stderr)[-500:])
        return ({c[1]: c[2] for c in cells if c[0] == "N"},
                [(c[2], c[3]) for c in cells if c[0] == ">"])

    def file(self, name):
        found, = glob.glob(f"{self.root}/.local/share/Hyades/som/*/{name}")
        return found

    def trained(self):
        with open(self.file("model"), "rb") as file:
            return struct.unpack("<8i", file.read(38)[6:])[5]


def test_filing_unknown():
    home = Filing(1, each=60)
    known = [(k, home.put("INBOX", home.mail(k), seen=False))
             for k in ("Alpha", "Beta", "Gamma") for _ in range(10)]
    other = [home.put("INBOX", home.mail(f"other{n}"), seen=False) for n in range(40)]
    empty = home.put("INBOX", "", seen=False)
    _, where = home.run(*(p for _, p in known), *other, empty)
    right = sum(w == k for (k, _), w in zip(known, where))
    wrong = sum(w not in (k, None) for (k, _), w in zip(known, where))
    expect("mail like a mailbox's is filed there", right >= 24 and wrong == 0,
           (right, wrong))
    expect("mail like nothing learnt, or empty, stays in In",
           not any(where[len(known):]), where[len(known):])


def test_filing_corrected(goal):
    learnt = moved = 0
    for seed in range(5):
        home = Filing(seed)
        home.run()
        path = home.put("INBOX", home.mail("Alpha"), seen=False)
        _, (where,) = home.run(path)
        if where != "Alpha":
            continue        # not sure of this one: nothing to correct
        moved += 1
        path = home.move(path, goal)
        home.run()
        _, (where,) = home.run(path)
        learnt += where == (None if goal == "INBOX" else goal)
    expect(f"mail just filed and moved to {goal} by hand is learnt there",
           moved >= 3 and learnt == moved, (learnt, moved))


def test_filing_retrained():
    home = Filing(2)
    home.run()
    first = home.trained()
    for turn in range(3):
        for n in range(30):
            home.put(home.BOXES[n % 3], home.mail(home.BOXES[n % 3]))
        home.run()
    expect("lessons of several runs add up to a new training",
           first == 200 and home.trained() > first, (first, home.trained()))


def test_filing_small():
    home = Filing(4, each=10)
    seen = [home.run()[0] for _ in range(3)]
    expect("a map too small to know how sure it is is kept, not made again",
           seen == [50, 0, 0], seen)


def test_filing_two_accounts():
    home = Filing(5, each=10, other=100)

    def kept():
        with open(f"{home.root}/.local/share/Hyades/som/features") as file:
            return len(file.readlines())

    home.run()
    expect("training one account keeps what the other's mail came to",
           kept() == 550, kept())
    for name in home.BOXES:     # Bcc: ten left in each, none in Gamma
        paths = sorted(glob.glob(f"{home.root}/Mail/Bcc/{name}/cur/*"))
        for path in paths[0 if name == "Gamma" else 10:]:
            os.remove(path)
    home.run()
    expect("what left every mailbox is forgotten", kept() == 90, kept())


def test_filing_same_id():
    home = Filing(3)
    text = home.mail("Alpha", "twice@x")
    home.put("Alpha", text)
    home.put("Beta", text)
    home.run()
    again = [home.run()[0] for _ in range(3)]
    expect("a message in two mailboxes is learnt once", again == [0, 0, 0], again)
    paths = [home.put("INBOX", home.mail("Beta", f"Alpha{n}@x"), seen=False)
             for n in range(5)]
    _, where = home.run(*paths)
    expect("a Message-ID used again does not decide where a message goes",
           "Alpha" not in where and where.count("Beta") >= 3, where)


def test_reorganize():
    home = Filing(6, each=0)
    when = {}           # file: its date, in hours
    hours = list(range(150))
    home.random.shuffle(hours)
    for n, hour in enumerate(hours):
        kind = home.BOXES[n % 3]
        text = home.mail(kind)
        if hour:        # the oldest has no date at all
            text = f"Date: {email.utils.formatdate(1.7e9 + 3600 * hour)}\n" + text
        # Old mailboxes of no kind: it is the mail that tells.
        path = home.put(home.BOXES[home.random.randrange(3)], text)
        when[os.path.basename(path).split(":")[0]] = (hour, kind, path)
    names, plan = home.reorganize(3, "one")
    expect("reorganize: every message has a group, and each group a name",
           len(plan) == 150 and {g for _, g in plan} == set(names), (names, len(plan)))
    expect("reorganize: a group is of one kind of mail",
           len({(when[f][1], g) for f, g in plan}) == 3, names)
    expect("reorganize: the messages come from the oldest to the newest",
           [when[f][0] for f, _ in plan] == list(range(150)),
           [when[f][0] for f, _ in plan])
    for file, _ in plan[:70]:
        os.remove(when[file][2])
    again = home.reorganize(3, "one")
    expect("reorganize: asked again, the same for what is left",
           again == (names, plan[70:]), again)


def one(test):
    try:
        test()
    except Exception as error:
        expect("the test goes to its end", False, error)


try:
    subprocess.run(
        ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout",
         KEY, "-out", CERT, "-days", "2", "-subj", "/CN=localhost", "-addext",
         "subjectAltName=DNS:localhost"], check=True, capture_output=True)
    # Each has its own directory and server: side by side, four at a time.
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(one, (
                 lambda: test_left_out(False), lambda: test_left_out(True),
                 lambda: test_lost_connection(False),
                 lambda: test_lost_connection(True),
                 lambda: test_container(False), lambda: test_container(True),
                 test_same_run, test_stars,
                 lambda: test_renumbered(old_notes=False),
                 lambda: test_renumbered(old_notes=True),
                 test_large, test_large_copy, test_sheet, test_redirect,
                 test_flags_change_meanwhile, test_from, test_dates,
                 test_signatures, test_jmap_send, test_queue_sent,
                 lambda: test_roles(asked=False), lambda: test_roles(asked=True),
                 test_roles_unselectable, test_roles_refused,
                 test_filing_unknown, test_filing_retrained, test_filing_same_id,
                 test_filing_small, test_filing_two_accounts, test_reorganize,
                 lambda: test_filing_corrected("Beta"),
                 lambda: test_filing_corrected("INBOX"))))
finally:
    shutil.rmtree(PLACE, ignore_errors=True)
print(f"{failures} failed" if failures else "mail_test: all passed")
sys.exit(1 if failures else 0)
