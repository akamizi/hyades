--  File > Import, in a task of its own: mail of other programs copied into
--  new mailboxes under Local. The sources are only read, never changed.

with Interfaces.C; use Interfaces.C;
with System;

package Mail_Import is

   --  One job per line, tab-separated: kind, source path, destination.
   --  Kinds: T a Thunderbird account directory (mbox files, X.sbd folders),
   --  M one mbox file, D a Maildir (with Maildir++ subfolders), E an Eudora
   --  mail directory (.mbx files, .fol folders, descmap.pce names).
   --  The destination is a path of names under Local, "/"-separated, as
   --  "Imported/Thunderbird/Local Folders"; its last name gets " 2", " 3"...
   --  when it is taken.
   procedure Start (Config : System.Address; Len : int)
   with Export, Convention => C, External_Name => "gd_import_start";

   --  Whole lines, tab-separated: "# messages mailbox" now and then, "+
   --  mailbox messages" for each mailbox done, "! text" for a problem, "=
   --  messages skipped" at the end of a job.
   function Poll (Buf : System.Address; Cap : int; Running : out int) return int
   with Export, Convention => C, External_Name => "gd_import_poll";

   procedure Cancel
   with Export, Convention => C, External_Name => "gd_import_cancel";

   --  Local mail: the spool, /var/mail/<user>, taken into Local's In as mail
   --  programs take it: locked (a dot lock and fcntl, src/spool_lock.c),
   --  read, placed, on the disk, then emptied. How many messages came: 0
   --  for none, -1 for not now (locked, an import running, a message not
   --  placed: the spool is then left as it was). In the caller's thread.
   function Take_Spool (Spool : System.Address; Len : int) return int
   with Export, Convention => C, External_Name => "gd_spool_take";

end Mail_Import;
