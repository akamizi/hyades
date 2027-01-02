"""The reorganization of an account's mailboxes from end to end: the real
program, offscreen, against an IMAP server in this file.
   reorg_test.py <hyades> [scenario...]
Every scenario runs by itself in namespaces of its own (no network but its
own, no mail spool, no other process), all at the same time. Needs unshare
with user namespaces, gpg and openssl."""
import concurrent.futures, glob, os, random, re, shutil, socket, ssl, subprocess, sys, tempfile, threading, time

SCENARIOS = {  # the longest each may take, seconds
    "plain": 150, "modern": 150, "newest": 200, "accents": 150, "subs": 150,
    "late": 200, "loop": 150, "partial": 180, "kills": 420, "drops": 330,
    "faildel": 200, "torn": 150}
APP = os.path.abspath(sys.argv[1])
if len(sys.argv) < 4 or sys.argv[2] != "--inside":
    def scenario(name):
        with tempfile.TemporaryDirectory(dir=os.path.dirname(APP)) as home:
            done = subprocess.run(
                ["timeout", str(SCENARIOS[name] + 180), "unshare", "-Urnmpf", "--mount-proc", "--kill-child", "sh", "-c",
                 'ip link set lo up; mount -t tmpfs none /var/mail; exec "$@"', "sh",
                 sys.executable, os.path.abspath(__file__), APP, "--inside", name, home],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        return name, done.returncode, done.stdout
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(max(2, (os.cpu_count() or 2) * 3 // 4)) as pool:
        for name, code, text in pool.map(scenario, sys.argv[2:] or SCENARIOS):
            print(f"{'FAIL' if code else 'ok  '} {name}")
            if code:
                bad += 1
                print("     " + text.replace("\n", "\n     "))
    print(f"reorg_test: {bad} failed" if bad else "reorg_test: all passed")
    sys.exit(bad != 0)

name, H = sys.argv[3], sys.argv[4]
rnd = random.Random(7)
T0 = time.time()
failed = []
def note(*a): print(f"{time.time()-T0:6.1f}", *a, flush=True)
def expect(what, good, *seen):
    if not good: failed.append(what); print("NOT SO:", what, *seen)

class Srv:
    def __init__(s, modern, subs):
        s.modern, s.lock, s.seq = modern, threading.RLock(), 100
        s.boxes, s.deleted, s.moves, s.events, s.logins = {}, [], 0, [], 0
        s.subs = set() if subs else None
        s.drop_moves = set(); s.roles = {}; s.on_event = None; s.mod = 1
        c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); c.load_cert_chain(H+"/c.pem", H+"/k.pem")
        s.ctx = c; s.l = socket.create_server(("127.0.0.1", 993))
        threading.Thread(target=s.accept, daemon=True).start()
    def make(s, box, msgs=()):
        s.seq += 1
        s.boxes[box] = [s.seq, {i: ["\\Seen", m] for i, m in enumerate(msgs, 1)}, len(msgs)+1]
        if s.subs is not None: s.subs.add(box)
    def put(s, box, m, fl=""):
        b = s.boxes[box]; b[1][b[2]] = [fl, m]; b[2] += 1; s.mod += 1
    def accept(s):
        while True:
            r, _ = s.l.accept(); threading.Thread(target=s.one, args=(r,), daemon=True).start()
    def one(s, r):
        try:
            with s.ctx.wrap_socket(r, server_side=True) as k: s.serve(k)
        except (ssl.SSLError, OSError): pass
        except Exception as e:
            import traceback; note("SERVER BUG", repr(e)); traceback.print_exc()
    def serve(s, k):
        f = k.makefile("rwb"); cur = None
        say = lambda t: f.write(t if isinstance(t, bytes) else t.encode("latin1"))
        say("* OK ready\r\n"); f.flush()
        while True:
            line = f.readline()
            if not line: return
            line = line.decode("latin1").rstrip("\r\n"); lit = None
            while (m := re.search(r"\{(\d+)\+?\}$", line)):
                say("+ go\r\n"); f.flush(); lit = f.read(int(m[1]))
                rest = f.readline().decode("latin1").rstrip("\r\n")
                line = line[:m.start()] + ("" if "APPEND" in line.upper() else '"'+lit.decode("latin1")+'"') + rest
            tag, rest = line.split(" ", 1); w = rest.upper().split()
            v = " ".join(w[:2]) if w[0] == "UID" else w[0]
            q = re.findall(r'"([^"]*)"', rest); raw = rest.split()
            arg = lambda i: q[0] if q else raw[i]
            a = "OK done"
            with s.lock:
                if v == "CAPABILITY":
                    say("* CAPABILITY IMAP4rev1 MOVE UIDPLUS" + " CONDSTORE LIST-EXTENDED LIST-STATUS"*s.modern + "\r\n")
                elif v == "LOGIN": s.logins += 1
                elif v in ("LIST", "LSUB"):
                    for n in s.boxes:
                        if v == "LSUB" and (s.subs is None or n not in s.subs): continue
                        say(f'* {v} ({s.roles.get(n, "")}) "/" "{n}"\r\n')
                        if "RETURN (STATUS" in rest.upper():
                            b = s.boxes[n]; say(f'* STATUS "{n}" (UIDVALIDITY {b[0]} UIDNEXT {b[2]} HIGHESTMODSEQ {s.mod})\r\n')
                elif v == "STATUS":
                    n = arg(1)
                    if n in s.boxes: say(f'* STATUS "{n}" (MESSAGES {len(s.boxes[n][1])})\r\n')
                    else: a = "NO no such mailbox"
                elif v in ("SUBSCRIBE", "UNSUBSCRIBE"):
                    if s.subs is not None: (s.subs.add if v[0]=="S" else s.subs.discard)(arg(1))
                elif v == "CREATE":
                    n = arg(1); s.events.append(("CREATE", n))
                    if any(ord(c) > 126 for c in n): a = "NO Character not allowed in mailbox name: not mUTF-7"
                    elif n in s.boxes: a = "NO exists"
                    else:
                        sub = s.subs; s.subs = None; s.make(n); s.subs = sub
                elif v == "DELETE":
                    n = arg(1)
                    if n in s.boxes:
                        s.deleted.append((n, len(s.boxes[n][1]))); s.events.append(("DELETE", n, len(s.boxes[n][1]))); del s.boxes[n]
                    else: a = "NO none"
                elif v in ("SELECT", "EXAMINE"):
                    n = arg(1)
                    if n not in s.boxes: a = "NO no such mailbox"
                    else:
                        cur = s.boxes[n]
                        say(f"* {len(cur[1])} EXISTS\r\n* 0 RECENT\r\n* FLAGS (\\Seen)\r\n* OK [UIDVALIDITY {cur[0]}] x\r\n* OK [UIDNEXT {cur[2]}] x\r\n")
                        if s.modern: say(f"* OK [HIGHESTMODSEQ {s.mod}] x\r\n")
                elif v == "FETCH":
                    lo = int(w[1].split(":")[0])
                    for i, u in enumerate(sorted(cur[1]), 1):
                        if i >= lo: say(f"* {i} FETCH (UID {u} FLAGS ({cur[1][u][0]}))\r\n")
                elif v == "UID FETCH":
                    for part in w[2].split(","):
                        x, _, y = part.partition(":"); x = int(x); y = max(cur[1], default=0) if y == "*" else int(y or x)
                        for u in range(x, y+1):
                            if u in cur[1]:
                                d = cur[1][u][1]; say(f"* 1 FETCH (UID {u} BODY[] {{{len(d)}}}\r\n"); say(d); say(")\r\n")
                elif v == "UID STORE":
                    u = int(w[2]); s.mod += 1
                    if u in cur[1]:
                        fl = "\\Flagged" if "FLAGGED" in rest.upper() else "\\Seen"; now = set(cur[1][u][0].split()) - {fl}
                        if "+" in rest: now.add(fl)
                        cur[1][u][0] = " ".join(sorted(now))
                elif v == "UID MOVE":
                    s.moves += 1; n = q[0] if q else raw[3]
                    if s.moves in s.drop_moves: note("server drops the link at move", s.moves); return
                    if n not in s.boxes: a = "NO [TRYCREATE] none"
                    else:
                        for part in w[2].split(","):
                            x, _, y = part.partition(":")
                            for u in range(int(x), int(y or x)+1):
                                if u in cur[1]: g = cur[1].pop(u); s.put(n, g[1], g[0])
                elif v == "APPEND":
                    n = arg(1); s.events.append(("APPEND", n)); s.put(n, lit, "\\Seen") if n in s.boxes else None
                elif v == "LOGOUT": say(f"* BYE\r\n{tag} OK\r\n"); f.flush(); return
                if s.on_event: s.on_event(v, rest)
            say(f"{tag} {a}\r\n"); f.flush()

TOPICS = {
 "kernel": ("devel@lists.kernelweb.org", "patch review mailing commit", "kernel patch build release mailing review commit driver"),
 "shop":   ("offers@bigshop.example.com", "discount offer coupon", "discount offer price sale order shipping coupon basket"),
 "family": ("mum@homenet.example.net", "dinner sunday garden", "dinner sunday garden holiday photos birthday love cake")}
if name == "accents":
    TOPICS = {
     "citta": ("info@cittaverde.it", "Città più verità", "città verità comune giardino più sera piazza"),
     "perche": ("posta@scuola.it", "Perché università", "perché università lezione esame aula docente"),
     "caffe": ("bar@torrefazione.it", "Caffè tostatura", "caffè tostatura miscela tazza aroma chicchi")}
# A message's number is its date; no mailbox is older than another.
numbers = list(range(1, 400))
rnd.shuffle(numbers)
def mail(t):
    count = numbers.pop(0); s, sub, body = TOPICS[t]; ws = body.split(); rnd.shuffle(ws)
    d = time.strftime("%a, %d %b %Y %H:%M:%S +0000", time.gmtime(1700000000 + count*3600))
    return (f"From: {s}\r\nTo: me@x.it\r\nMessage-ID: <n{count}@t>\r\nSubject: {sub} {count}\r\nDate: {d}\r\n"
            "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Transfer-Encoding: 8bit\r\n\r\n"
            f"{body}\r\n{' '.join(ws)}\r\n").encode()

env = dict(PATH=os.environ["PATH"], HOME=H, GNUPGHOME=H+"/g", QT_QPA_PLATFORM="offscreen", LANG="C.UTF-8",
           XDG_CONFIG_HOME=H+"/.config", XDG_RUNTIME_DIR=H+"/rt", XDG_DATA_HOME=H+"/.local/share",
           HYADES_MAIL=H+"/Mail", HYADES_CA_FILE=H+"/c.pem",
           DBUS_SESSION_BUS_ADDRESS="disabled:")
for d in ("g", "rt", "Mail", ".config/Hyades", ".local/share/Hyades/som"):
    os.makedirs(f"{H}/{d}", mode=0o700, exist_ok=True)
sh = lambda *a, **k: subprocess.run(a, check=True, capture_output=True, env=env, **k)
sh("openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", H+"/k.pem", "-out", H+"/c.pem", "-days", "2",
   "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost")
sh("gpg", "--batch", "--passphrase", "", "--quick-gen-key", "probe@invalid", "default", "default", "never")
every = 1 if name == "newest" else 0
acct = f"name=\nfrom=me <me@x.it>\nhost=localhost\nimap=localhost\nimapsec=2\ncheck=1\nlast=20\nevery={every}\nuser=u\npassword=p\n"
enc = subprocess.run(["gpg", "--batch", "--trust-model", "always", "-e", "-r", "probe@invalid"], input=acct.encode(), capture_output=True, env=env, check=True).stdout
open(f"{H}/.local/share/Hyades/accounts.gpg", "wb").write(enc)
CONF = H + "/.config/Hyades/Hyades.conf"
def state():
    m = re.search(r"^state=(.*)$", open(CONF).read(), re.M) if os.path.exists(CONF) else None
    return m[1] if m else ""
def ask(): open(CONF, "w").write("[reorg]\naccount=Dominant\ncount=3\nrun=20270102-120000\nstate=fetch\n")

srv = Srv(modern=name in ("modern", "kills", "drops"), subs=name == "subs")
ts = list(TOPICS)
mix = lambda n: [mail(ts[i % 3]) for i in range(n)]
srv.make("INBOX", mix(9)); srv.make("Sent", mix(3)); srv.make("Junk"); srv.make("Trash")
OLD = ["Alpha", "Beta", "Lists", "Lists/Ada"]
def fill():
    srv.make("Beta", mix(45)); srv.make("Lists", mix(6)); srv.make("Lists/Ada", mix(30))
    srv.make("Lists/Archivio", mix(4)); special["Lists/Archivio"] = sorted(srv.boxes["Lists/Archivio"][1])
srv.make("Alpha", mix(60)); srv.make("Archive", mix(15)); srv.make("Archive/2025", mix(5))
# A mailbox that only its role tells apart.
srv.make("Kept", mix(6)); srv.roles["Kept"] = "\\Archive"
APART = ["INBOX", "Sent", "Archive", "Archive/2025", "Kept"]
special = {b: sorted(srv.boxes[b][1]) for b in APART}
APART.append("Lists/Archivio")
if name != "partial": fill()
number = lambda m: int(re.search(rb"<n(\d+)@t>", m)[1])
ids = lambda: sorted(number(m[1]) for b in srv.boxes.values() for m in b[1].values())
if name == "late":
    def ev(v, rest, done=[0]):
        if v == "UID MOVE" and not done[0]:
            done[0] = 1; srv.put("Alpha", mail("shop")); note("a new message arrives in Alpha during the moves")
    srv.on_event = ev
if name == "faildel":
    def ev(v, rest, done=[0]):
        if v == "STATUS" and "Beta" in rest and not done[0]:
            done[0] = 1; note("server drops the link while asked about Beta"); raise OSError("dropped")
    srv.on_event = ev
if name == "drops": srv.drop_moves = {5, 60}

def here(box):
    """The numbers of the messages of a mailbox that are on this disk."""
    return {number(open(f, "rb").read()) for f in
            glob.glob(f"{H}/Mail/*/**/{box}/*/imap.{srv.boxes[box][0]}.*", recursive=True)}

log = open(H + "/app.log", "ab")
def launch(): return subprocess.Popen([APP], env=env, stdout=log, stderr=log, cwd=H)
if name == "partial":  # the account as known here has fewer mailboxes than by now
    ask(); p = launch()
    while state() == "fetch" and not glob.glob(f"{H}/Mail/*/**/Alpha/*/imap.*", recursive=True):
        time.sleep(0.05)
    p.kill(); p.wait(); note("a check of Alpha only, state", state())
    shutil.rmtree(H + "/.local/share/Hyades/som"); fill()
before = ids(); ask()
p = launch(); last = None; kills = 0; limit = SCENARIOS[name]; plans = 0
end = time.time() + limit; next_kill = time.time() + rnd.uniform(6, 12); forced = False
while time.time() < end:
    st = state()
    if st != last: note("state", st or "(none)"); last = st; plans += st == "plan"
    if not st: break
    if p.poll() is not None: note("PROGRAM ENDED", p.returncode); p = launch()
    if name == "kills" and time.time() > next_kill and kills < 12:
        p.kill(); p.wait(); kills += 1; note("kill -9 number", kills, "at", st); p = launch(); next_kill = time.time() + rnd.uniform(6, 14)
    if name == "loop" and st == "flush" and not forced:
        p.kill(); p.wait(); forced = True
        t = open(CONF).read(); open(CONF, "w").write(t.replace("state=flush", "state=move")); note("on disk as if stopped just before 'flush' was noted"); p = launch()
    if name == "torn" and st == "flush" and not forced:
        # As if killed between a message's move here and its note for the server.
        p.kill(); p.wait(); forced = True
        was = sorted(glob.glob(f"{H}/Mail/*/**/Beta/cur/imap.*", recursive=True))[0]
        box = os.path.dirname(os.path.dirname(was))
        goal = next(d for d in glob.glob(os.path.dirname(box) + "/*/cur") if "Coupon" in d)
        os.rename(was, goal + "/" + os.path.basename(was))
        os.makedirs(box + "/.grumpydove-pending", exist_ok=True)
        uid = os.path.basename(was).split(":")[0].split(".")[2]
        open(f"{box}/.grumpydove-pending/{uid}.move.tmp", "w").close()
        note("a move torn in two, message", uid, "of Beta"); p = launch()
    time.sleep(0.1 if name not in ("loop", "torn") else 0.01)
note("ended at state", repr(state()), "kills", kills)
if name == "newest":
    checks = srv.logins; wait = time.time() + 130
    while srv.logins < checks + 1 and time.time() < wait: time.sleep(0.5)
    expect("an ordinary check comes after", srv.logins > checks); note("one ordinary check later")
time.sleep(3); p.terminate()
try: p.wait(10)
except subprocess.TimeoutExpired: p.kill()

after = ids(); new = [b for b in srv.boxes if b not in OLD + APART + ["Junk", "Trash"]]
print("on the server:", {b: len(v[1]) for b, v in srv.boxes.items()})
expect("it comes to an end", state() == "", state())
expect("no message is lost", not set(before) - set(after), set(before) - set(after))
expect("none is there twice", len(after) == len(set(after)))
expect("only empty mailboxes are deleted", all(n == 0 for _, n in srv.deleted), srv.deleted)
expect("what is not about a subject is left alone",
       all(b in srv.boxes and sorted(srv.boxes[b][1]) == special[b] for b in APART))
expect("three new mailboxes", len(new) == 3, new)
waiting = glob.glob(f"{H}/Mail/**/.*pending/.*", recursive=True) + glob.glob(f"{H}/Mail/**/.*pending/*", recursive=True)
if name not in ("kills", "torn"): expect("nothing waits here", not waiting, [(f, os.path.getsize(f)) for f in waiting])
kept = [b for b in OLD if b in srv.boxes]
if name == "late":
    expect("the mailbox mail came into stays", kept == ["Alpha"] and len(srv.boxes["Alpha"][1]) == 1, kept)
elif name == "torn":  # not lost: it stays where the server has it
    expect("only its mailbox stays, with it", kept == ["Beta"] and len(srv.boxes["Beta"][1]) == 1, kept)
elif name == "faildel": expect("no more than the one not answered about stays", set(kept) <= {"Beta"}, kept)
elif name == "kills":  # a deletion cut short is not tried again
    expect("most old mailboxes are gone", len(kept) < len(OLD), kept)
else: expect("the old mailboxes are gone", not kept, kept)
if name in ("plain", "loop", "newest"): expect("the plan is asked for no more than it takes", plans <= 3, plans)
if srv.subs is not None:
    expect("the new mailboxes are subscribed", set(new) <= srv.subs, set(new) - srv.subs)
for b in new:
    kinds = {next(k for k, v in TOPICS.items() if v[0].encode() in m[1]) for m in srv.boxes[b][1].values()}
    print("   ", b, kinds)
    expect("a mailbox is of one kind of mail", len(kinds) == 1, b, kinds)
    held = [number(m[1]) for _, m in sorted(srv.boxes[b][1].items())]
    newest = set(sorted(held)[-20:])
    if name not in ("kills", "torn") or not kept:  # one that stayed was perhaps of them
        expect("the newest 20 came last to the server", newest == set(held[-20:]), b, held)
    if name == "newest":  # not with CONDSTORE: what did not change is not pruned
        expect("the newest 20 of a mailbox are those here", newest == here(b), b, sorted(newest ^ here(b)))
if name == "accents":
    expect("names keep their accents", all(any(w in b.lower() for b in new) for w in ("&aoa-", "&aok-", "&aog-")), new)
if name == "torn": print("waiting:", [os.path.basename(f) for f in waiting])
if failed: print(open(H + "/app.log", errors="replace").read()[-3000:])
sys.exit(bool(failed))
