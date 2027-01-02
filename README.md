# Hyades

A mail client in the manner of Eudora Pro for Windows, written in Ada and Qt 6.

Hyades is a fork of GrumpyDove by Uriel Fanelli, with thanks to the author
of the original program: https://git.keinpfusch.net/loweel/grumpydove

The fork is at https://github.com/akamizi/hyades. On Void Linux it is
also packaged, signed, in its own repository:
https://akamizi.github.io/void-hyades/current (see *Getting a package*).

![Hyades showing the In mailbox](docs/screenshot.png)

The screenshot shows fictional messages on the reserved example.com,
example.org and example.net domains; no real mail is pictured.

## Hyades changes from GrumpyDove

Hyades is based on GrumpyDove by Uriel Fanelli, with thanks to the
original author. These are the changes since the fork:

- **Identity and packages**: the program, binary, deb/rpm/AppImage
  packages, desktop entry, window and icon are named Hyades; settings and
  data live in `~/.local/share/Hyades`, the log in
  `~/.local/state/Hyades/hyades.log`; environment variables are
  `HYADES_MAIL`, `HYADES_CA_FILE` and `HYADES_IMAP_TRACE`. A new logo is
  shown in the About box, at the foot of the mailboxes column and as the
  desktop/window icon. Existing mailboxes and pending operations keep
  their Maildir metadata and `X-GrumpyDove-*` headers.
- **Faster, more reliable IMAP**: INBOX is checked first; CONDSTORE and
  LIST-STATUS skip unchanged mailboxes; UID FETCH requests are batched
  (up to 10 messages at a time); an optional IMAP trace is available
  through `HYADES_IMAP_TRACE`; and the `CONSTRAINT_ERROR` in
  `Mail_Imap.Mark_Maps.Delete` during Check Mail is fixed.
- **The server's own Trash, Sent and Junk**: an IMAP server that says which
  mailbox is which (SPECIAL-USE, RFC 6154) is believed, whatever they are
  called; the usual names are looked for only when it does not say.
- **Mailboxes**: the folder context menu has **Delete All Messages**,
  which moves the messages to Trash with Undelete support, asking first
  when unread or queued messages are involved.
- **Interface**: message windows remember their position and size and open
  maximized when "Zoom windows when opening" is set; title bars and the
  toolbar are roomier with clearer buttons; minimized windows stay in
  sight above maximized ones, and their restore/unminify buttons work; the
  tool tabs carry Eudora's own icons, the tool's name staying as their
  accessible name and tooltip.
- **HTML privacy filters**: links are cleaned before opening — common
  redirect wrappers (Outlook SafeLinks, Trend Micro, Google, Proofpoint
  urldefense, generic `redirect`/`redirectUrl`) are unwrapped and tracking
  parameters (`utm_*`, `fbclid`, `gclid`, `msclkid`, `mc_cid`, ...) are
  removed — and the confirmation shows the cleaned address alongside the
  original. Tracking pixels (tiny explicit dimensions, 1 px CSS maximum,
  known beacon class, or analytics host) are listed apart from ordinary
  remote images: the image bar shows both counts, **Load** fetches only
  ordinary images and **Load Trackers** is an explicit second step, so
  automatic image loading never fetches trackers.
- **Trash**: messages moved to Trash are marked as read, as an option in
  Options > Viewing Mail, on by default.
- **Safer connections and files**: IMAP verifies the server's certificate
  (GnuTLS, with SNI), JMAP, CardDAV and image fetching are https-only, and
  plain SMTP is accepted only on this machine; folder placement is clamped
  to its buffer, pending records and Sent messages are written atomically,
  and the spool import is transactional, with staging and rollback.
- **Less memory and less work**: forgotten mailboxes are freed instead of
  leaked, unread counts are cached while a mailbox's directories are
  untouched, row lookups use an index instead of scanning the whole list,
  and the log is written through a protected object instead of a file
  shared between tasks with no lock.
- **Files you own, writes that survive a crash**: the umask is set to 077
  before anything creates a file, so mail, pending records, summaries and
  the log come out 0600 and directories 0700, subprocesses included; a
  temporary file is synced before its rename and the directory after it,
  so a power loss loses neither the content nor the name.
- **Proved and checked**: the SPARK contracts in mail decoding, text,
  search and the decisions of the filters are tightened and all 768 checks
  are proved with GNATprove (`make prove`), and contracts are checked at
  runtime too (-gnata), so a broken precondition raises instead of passing
  silently.
- **Releases on GitHub**: every push and every pull request is built,
  tested and proved on GitHub Actions, every push and tag is mirrored to
  Codefloe, every tag publishes an AppImage tried on Ubuntu, Fedora and
  Arch, and the Void package is built and signed by the void-hyades
  repository.

Mailboxes are Maildir folders under `~/Mail`. It reads and writes IMAP
or JMAP, sends with SMTP or JMAP, keeps CardDAV address books, signs and encrypts with
OpenPGP or S/MIME (through `gpgsm`), checks spelling with Hunspell, and
shows HTML mail without scripts or remote styles, remote images only when
asked.

This is a release candidate: version 1.0.0-rc34.

## Getting a package

On Void Linux there is a signed package repository, with `hyades` and the
`gprbuild` it needs to build:

```sh
echo 'repository=https://akamizi.github.io/void-hyades/current' \
  | sudo tee /etc/xbps.d/20-hyades.conf
sudo xbps-install -S hyades
```

On any other Linux on x86_64 as new as Debian 12, take the AppImage from
the [releases](https://github.com/akamizi/hyades/releases), make it
executable and run it; GnuPG is the system's own:

```sh
chmod +x hyades-*-x86_64.AppImage
./hyades-*-x86_64.AppImage
```

Or build a package on the machine that will use it with `make deb`,
`make rpm` or `make appimage`, or build and run it from the source tree
with `make` and `bin/hyades`.

## Building

### What building needs

On Debian and Ubuntu:

```sh
sudo apt install gnat gprbuild g++ make dpkg-dev binutils qt6-base-dev \
    libetpan-dev libgpgme-dev libcurl4-gnutls-dev libgnutls28-dev \
    libxml2-dev libhunspell-dev libjansson-dev
```

On Fedora:

```sh
sudo dnf install gcc-gnat gprbuild gcc-c++ make rpm-build binutils \
    qt6-qtbase-devel libetpan-devel gpgme-devel libcurl-devel \
    gnutls-devel libxml2-devel hunspell-devel jansson-devel
```

That is: the GNAT Ada compiler with gprbuild, a C++ compiler, Qt 6 (Core, DBus,
Gui, Widgets, PrintSupport), libetpan for IMAP, gpgme for OpenPGP and
S/MIME, libcurl with GnuTLS for SMTP, JMAP and CardDAV, GnuTLS, libxml2,
Hunspell and jansson for JMAP's JSON. litehtml, which shows HTML mail, comes with the sources in
`third_party`, at the upstream commit its `VERSION` file names, with the one fix
that file lists; it moves only with a release of Hyades. With these installed, `make` builds `bin/hyades`,
which runs from where it is.

At run time it also wants `gnupg`, required, and, if you want them, `pinentry-qt`, `gpgsm`
(S/MIME), a Hunspell dictionary and, on Wayland, `qt6-wayland`
(`qt6-qtwayland` on Fedora); the packages pull them in.

`make deb` and `make rpm` install the packages above by themselves with
`apt` or `dnf`, asking for your password through `sudo`.

### Debian and Ubuntu

```sh
sudo apt install git make
make deb
sudo apt install ./bin/hyades_*.deb
```

### Fedora

```sh
sudo dnf install git make
make rpm
sudo dnf install ./bin/hyades-*.rpm
```

A package made once can be copied to other machines running the same
release and installed there with the same last command.

### The AppImage

`make appimage`, on Debian 12, makes `bin/hyades-<version>-x86_64.AppImage`
with linuxdeploy and appimagetool, which it downloads at fixed versions
and checks. Built on a newer system, it runs only on systems as new.

### Void Linux

The program builds and runs there, and the repository above also carries
`gprbuild`, which Void does not package. With the repository added:

```sh
sudo xbps-install -S gcc-ada gprbuild make git qt6-base-devel \
    libetpan-devel gpgme-devel libcurl-devel gnutls-devel libxml2-devel \
    hunspell-devel jansson-devel gnupg
make
make desktop
```

`bin/hyades` runs from where it is; `make desktop` puts it in your
applications menu.

## Running

Start Hyades from the applications menu, or with `hyades` in a
terminal.

Account passwords are kept in a file encrypted to your own PGP key, the
one for your own address, so you need it before adding an account. If you
have none, make it with PGP > Generate Key Pair... or with:

```sh
gpg --full-generate-key
```

Mail lives in `~/Mail`, the log in `~/.local/state/Hyades/hyades.log`.

File > Import copies the mail of Thunderbird, found by itself, or of mbox
files, Maildirs and Eudora folders into new mailboxes under Local >
Imported, and vCard files into the Address Book; the originals stay as
they are.

The mailboxes open when you exit open again at the next start, each
where it was and at its size, maximized if it was, the one on top on top;
the main window too comes back where it was.

Local mail, the system's mailbox for you (`/var/mail/` and your user
name, where programs on this machine deliver), comes into Local > In at
each Check Mail, with or without a personality: it is locked as mail
programs lock it, its messages placed in `~/Mail`, then emptied.

A personality's incoming server is IMAP or JMAP (its Configuration, in
Tools > Personalities). For JMAP the server is a host name, or the https
address of the server's JMAP session, and mail goes out through that
server too, with no SMTP. Leave the login name empty to use the password
as an API token, as Fastmail's.

A personality may have no incoming server: it only sends, Check Mail
passes it by. Its outgoing server's Encryption may then be None (this
machine only), plain SMTP to a server on `127.0.0.1`, `::1` or
`localhost`, such as a local relay or [mordor](https://git.keinpfusch.net/loweel/mordor)'s
`127.0.0.1:2525`; any other server is refused, so nothing goes in the clear
over a network.

Filters have no rules to write: they learn by watching you (Tools >
Filters > Active, on at first). Each account has a map of its own, a
Kohonen map (a self-organizing map, refined with LVQ), written in Ada
inside Hyades, with nothing else to install. Every message the account
holds teaches it, labelled by the mailbox it is in: the mailboxes you file
into, the messages read in In (mail that stays there), and the junk
mailbox. The map lays out what your mail is about, who sends it and which
lists it comes from, and each part of it takes the mailbox most of the
messages there come from. New mail goes where the messages most like it
are, by itself, as you would have moved it.

At first you file your mail by hand, moving messages from In into your
mailboxes as you always did. A mailbox takes part once it holds ten
messages. The map moves a message only when it is sure enough: how sure,
it measures on one message in five that it keeps out of its training and
then asks about. It needs twenty of those before it moves anything, so
about a hundred messages in all the mailboxes taking part, the read ones
in In and the junk included. Then new mail like them goes there. Mail unlike anything it
has learnt it does not judge: the junk score is 50. When it is unsure, or
takes a message for one that stays in In, the message stays in In.

When it is wrong, correct it: move the message where it belongs. A move by
hand is a lesson, learnt a few seconds after the last move, and the map is
taught again with that message until it would put it there itself. New
messages in a mailbox are learnt the same way, more lightly; when many
have come since the last training, or a mailbox joins or leaves, the map
is trained anew on everything, which takes from a second to half a minute
for a few thousand messages, in the background.

When the mailboxes you have grown into do not hold together, the map can
make them anew: Tools > Filters > Reorganize at Next Start asks for an
account and a number of mailboxes, 7 at first. At the next start, by
itself, Hyades fetches the whole of the account's mailboxes from the
server (not only the last messages of each), lets the map gather their
mail into that many groups by what it is about and who sends it, the
mailboxes it is in left aside, and names each group after the words most
its own: a sender's domain, a list, words of the subjects. It then makes a
mailbox for each group at the top of the account, moves the messages into
them, the newest last, so that they are the ones kept here afterwards,
carries the moves to the server and deletes the old mailboxes. In, Sent,
Drafts, Junk and Trash are not touched, nor is an archive, by its name or
by what the server says of it, with all it holds. An old mailbox is deleted
only if the server says it is empty and nothing of Hyades' own still
waits for it; otherwise it stays, with what it holds, and the end of the
reorganization says so. Filing waits until it is over; a stop midway
resumes at the next start, and the same menu item stops it. Where each
message went is in `~/.local/share/Hyades/som/reorg-<date>.log`.

Junk mail is the same map's work (Tools > Options > Junk Mail, off at
first): the junk mailbox is one of its classes. What arrives in an
account's In gets a junk score, shown in the Junk column: over 50 when the
map takes it for junk, the surer the higher. A score at or over the
threshold (90 at first) sends it to the account's junk mailbox on the
server. Message > Junk and Not Junk move messages in and out of it, and
teach the map as any move does.

It files only into the subscribed mailboxes of the account the message
came to, on the same server, never into In, Out, Sent, Drafts, Junk or
Trash. Tools > Filter Report shows each move, with Undo; Special > Filter
Messages, or a mailbox's context menu, files messages already there. The
maps, and what each has learnt, are in `~/.local/share/Hyades/som`.

The Address Book takes nicknames and groups, as Eudora's did: a nickname
written in To, Cc or Bcc becomes its addresses when the message is
queued, and the entries on the Recipient List are at hand in Message >
New Message To, Forward To, Redirect To and Edit > Insert Recipient.

The tool windows, Mailboxes, Personalities, Task Status, Filter Report and
the Address Book, are Wazoo windows as Eudora's were. They live in
groups: a group is one window of tabs, one per tool, and it is the group
that is docked on a side of the main window, floats, or is an ordinary
window inside the main one. Right-click a title bar or a tab for
Eudora's menu: Docked, Floating, MDI Child and Hide act on the whole
group, Tab Location chooses where its tabs go, and Show Single Tab
whether a group of one tool shows its tab. Drag a tab onto another
group's tab or window and the tool joins it; along its own tabs, it
moves among them; onto the free part of the main window's area or onto
the status bar, it becomes a window of its own. A group left with no
tool goes. Closing a group hides all its tools; the Tools menu brings
each back where it was. The groups are kept from one run to the next.
The first arrangement is Eudora 7's: Mailboxes, File Browser, Stationery, Signatures
and Personalities docked on the left, Task Status and Task Errors docked
at the bottom with their tabs on the left, the Address Book, Filter
Report and Link History as tabs of one window inside the main one.

Message > Change > Status sets a message's status by hand, as Eudora's:
Unread, Read, Replied or Forwarded for a message received; Queued,
Unsendable (kept as a draft) or Sent for one written here, in Out. The two
kinds never mix: a message received cannot be queued, so it can never be
sent by mistake, and a message being sent is left as it is. Read and
Unread reach the server too; Replied and Forwarded stay here.

Content Concentrator, as Eudora's (Tools > Options > Viewing Mail), shows
in the preview pane only what the writer added: the quotation with its
"wrote:" line, and the signature, each become one line telling how many
lines were there. The message itself is not changed, and its window shows
it whole.

MoodWatch is Eudora's too (Tools > Options > MoodWatch): before a message
is queued it reads how it may be read, from calm to a flame (0 to 3),
from words that wound, in English and Italian, and from shouting in
capitals or with runs of `!`; from the level you choose it asks first.
Quoted lines and the signature are not yours and do not count. Message >
Mood tells the reading of any message, written or received.

Tools > Options > BossWatch is Eudora's: before a message is queued, it
asks when the message goes to an address on your BossWatch list, outside
the domains you name, inside the ones you watch, to more recipients than
you allow, or is a Reply to All, as you choose. Tools > Statistics counts
by day what came, went, was replied to, forwarded, redirected and
deleted, for today, the last week, the month, the year and since the
start; the counts stay in `~/.local/share/Hyades/statistics.ini`.

Mailbox > New... and Transfer > New... make a mailbox (or, from Mailbox, a
folder) wherever you choose; from Transfer, the messages chosen go into
it. Message > Reply to All With replies to everyone with a stationery.
Window has Eudora's Tile Horizontal and Tile Vertical, Arrange Icons for
the minimized windows and Send to Back. Help has Tip of the Day (also at
start, until you turn it off), Report a Bug and Insert System
Configuration, which writes Hyades's version, Qt's and the system's
into the message being written.

Link History (Tools > Link History, a tab beside the Address Book) keeps
the web addresses you opened from Hyades, newest first, at most 500:
double-click one to open it again, after the same question as any link;
right-click for Copy Address, Delete and Clear All. It stays on this
machine, in `~/.local/share/Hyades/link-history.tsv`.

The File Browser (Tools > File Browser, a tab beside Mailboxes) shows the
files of your home folder: double-click a text file to open it in a text
window, any other to open it with the desktop's program once you agree;
right-click one to attach it to the message being written. File > New
Text File and Open File make the same text windows, which File > Save
writes back, asking before a window with changes closes. File > Print
Setup chooses the printer and the page for Print and for Print One, which
prints at once, without asking.

Edit > Find > Find Messages looks through the mailboxes, a folder taking
in every mailbox inside it, with one or two conditions on From, To, Cc,
Subject, the body or anywhere. Its Save Search keeps the conditions and
the place by a name, and Edit > Find > Find Messages Using runs one again
(or deletes it). Search Mailbox and Search Mailfolder look for the text
chosen in the mailbox in front, or in the folder that holds it; Search
Web looks for it on the web, once you agree to the address.

Deleting moves a message to Trash, and Hyades notes where it came
from: Message > Undelete puts the messages chosen in Trash back there.
Special > Purge Messages removes the ones chosen in Trash for good, as
Empty Trash removes them all. Special > Compact Mailboxes is Eudora's, for
Maildir: there are no gaps to close, so it removes what a program that
died left half-written in a mailbox's `tmp/` for more than 36 hours.
Special > Forget Passwords takes the personalities' passwords out of
memory and makes gpg-agent forget the passphrase of the accounts file:
the next task that needs them asks for it again.

Message > Change > Queueing chooses when queued messages go, as Eudora's:
with the next Send Queued, or on or after a date and time. A message
queued for later stays in Out through every Send Queued until its time;
then, while Hyades is open and online, it goes by itself, alone,
within the minute. The time is kept in a private header that never goes
out.

Task Errors (Tools > Task Errors) keeps what went wrong in the
background, checking mail, sending, the address books: when, in which
task, about what, and why, until you delete it (right-click: Copy,
Delete, Clear All). It comes to the front when something fails, unless
Tools > Options > Background Tasks says otherwise.

A message may be written with styles, from the formatting toolbar or Edit
> Text: fonts, sizes, colours, alignment, indents, bulleted lists, links
and horizontal lines. A styled message goes out as plain text and HTML
together, or as one of them (Tools > Options > Styled Text); one without
styles goes as plain text, as always. A reply to a styled message quotes it
as an excerpt with a bar, as Eudora did. Images never come in, neither
pasted nor quoted, and none go out. The Alternate signature may have
styles too.

Edit > Text also has Eudora's Strikeout, Plain (the styles of the text
chosen go), Last Text Color, Margins > Normal, Add and Remove Quote Level
(the `>` of a quotation, one level at a time) and Format Painter: the
first time it takes the styles where the cursor is, the second gives them
to the text chosen. Edit > Insert > Emoticon puts in a face, as a Unicode
character every program shows. Edit > Clear removes the text chosen
without the clipboard. Edit > Finish Address Book Entry (Ctrl+,), on a
To, Cc or Bcc line, completes the name begun there into its address book
entry, or tells the entries it could be. Eudora's Insert Picture is not
here: Hyades sends no images.

Signatures are as many as you like, each with its name, in the Signatures
window (Tools > Signatures, a tab beside Mailboxes): double-click one to
write it, right-click for New, Rename and Delete. Standard and Alternate
are always there; the others may have styles, as Alternate. A message
being written chooses among all of them, and so does Tools > Options >
Composing Mail for new ones.

Stationery is a message kept to start others from: File > Save As
Stationery keeps the one being written, styles and all. The Stationery
window (Tools > Stationery, a tab beside Mailboxes) lists them:
double-click one for a new message with it; right-click for Reply With,
New, Edit (File > Save As Stationery keeps the changes, its name already
there), Rename and Delete. Message > New Message With and Reply With list
them too, and Tools > Options > Composing Mail may make one the default
for every new message.

The Themes menu chooses the Qt style (Windows, Fusion...). Themes > Style
Sheets lays a Qt style sheet over it: any `.qss` file under
`~/.local/share/Hyades/themes/`, its subfolders as submenus; None
takes it away. Hyades ships none: collections of `.qss` files made
for Qt or PyQt applications work as they are. The preview
pane takes the theme's colours, unless its text could not be read in them;
in its own window, mail is read black on a white page, as it is written for
one.

Tools > Options holds the settings, as Eudora's did. S/MIME needs `gpgsm`
and your certificate imported through PGP > Keys > Import (a `.p12`
file); spelling needs a Hunspell dictionary, such as `hunspell-it` or
`hunspell-en-us`.

## Removing

```sh
sudo apt remove hyades      # Debian
sudo dnf remove hyades      # Fedora
```

Your mail in `~/Mail` and your settings in `~/.local/share/Hyades`
stay where they are.

## Licence

Hyades, a fork of GrumpyDove by Uriel Fanelli, is licensed under the
EUPL 1.2 (`LICENSE.md`), except:

- `icons/`, the classic bitmaps and icons from the released Eudora sources:
  BSD 3-Clause, © Computer History Museum (`icons/LICENSE`);
- `icons/Gear.png`, the Options button: from one of the 1990s newsstand CD-ROMs
  full of free software for Linux and Windows, author and licence unknown;
- `third_party/litehtml`: BSD 3-Clause, with gumbo under the Apache
  License 2.0 (their `LICENSE` files).
