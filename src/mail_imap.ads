--  Check Mail, in a task of its own: every message not yet here is copied from
--  the server into <root>/<persona>/<mailbox>. What is already here is told
--  by the file names, imap.<uidvalidity>.<uid>:2,<flags>: no other state.
--  Only the last messages of a mailbox are kept here, older copies being
--  removed from this disk. Nothing on the server changes.

with Interfaces.C; use Interfaces.C;
with System;

package Mail_Imap is

   --  One line per account, tab-separated:
   --  persona, host, port, security (1 STARTTLS, 2 TLS), messages to keep per
   --  mailbox (0 all), user, password, and optionally the junk cutoff, 1 .. 100
   --  (0 or none: what arrives in INBOX and the junk mailbox is not scored).
   procedure Start (Config : System.Address; Len : int)
   with Convention => C;

   --  First line "@OP<TAB>place<TAB>argument", the place as Mail_Folders.Place
   --  gives it, then one account line. OP: CREATE (argument its name), RENAME
   --  (the new name), MOVE (the place it goes under), DELETE, SUBSCRIBE or
   --  UNSUBSCRIBE. On the server and here; read the outcome with Poll.
   procedure Create (Config : System.Address; Len : int)
   with Convention => C;

   --  A message just sent goes to the server's Sent at the next check.
   --  Program_Error when it cannot be kept for it.
   procedure Queue_Sent (Persona, Wire_Text, Name : String);

   --  Also "~ persona file" for a message just arrived in INBOX.
   --  Whole lines: "+ persona mailbox count" after copying, "* mailbox" for a
   --  mailbox made here, "! text" for a problem. Tab-separated.
   function Poll (Buf : System.Address; Cap : int; Running : out int) return int
   with Convention => C;

   procedure Cancel
   with Convention => C;

end Mail_Imap;
