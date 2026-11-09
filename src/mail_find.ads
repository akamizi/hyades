--  Find Messages, in a task of its own so that no gesture waits for it. It
--  reads .grumpydove-text of each mailbox, one line per message with its fields
--  decoded, and appends the messages not yet there: a message's name always
--  means the same text, so a line never goes stale. Derived data: delete the
--  file and the next search writes it again. It only reads the mail.

with Interfaces.C; use Interfaces.C;
with System;

package Mail_Find is

   --  Query, tab-separated: folder numbers joined by commas, field, match,
   --  needle, join (0 alone, 1 and, 2 or), field, match, needle, rebuild (0/1).
   --  Fields: 0 anywhere, 1 from, 2 to, 3 cc, 4 subject, 5 body. Matches are
   --  those of Mail_Search, in order. Rebuild throws the files away first and
   --  looks for nothing. A search still running is stopped.
   procedure Start (Query : System.Address; Len : int)
   with Convention => C;

   --  Writes whole lines, returning their length, and sets Running to 0 once
   --  the search is over and every line was taken. Lines:
   --  "+ folder base who date subject" (tab-separated) for a message found,
   --  "! text" for a problem, "=" when the limit on results was reached.
   function Poll (Buf : System.Address; Cap : int; Running : out int) return int
   with Convention => C;

   procedure Cancel
   with Convention => C;

end Mail_Find;
