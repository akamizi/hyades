--  What the user did to a server's message, waiting for the next check. One
--  file per message and action in the mailbox's .grumpydove-pending, named
--  <uid>.seen, .unseen or .move: no other state. A .move holds the goal and,
--  on a second line, the file's name without flags, and stays in the mailbox
--  where the server has the message, however often it moves here meanwhile.

package Mail_Pending is

   --  Path is a message's file after the change. Does nothing outside accounts.
   procedure Note_Seen (Path : String; Seen : Boolean);

   --  The same for the star: the Flagged flag goes up at the next check.
   procedure Note_Starred (Path : String; Starred : Boolean);

   --  Was is where a message's file stood; Goal is the Maildir it is in now.
   procedure Note_Move (Was, Goal : String);

   --  File was written in Goal by us: the server gets it at the next check.
   procedure Note_Copy (Goal, File : String);

   --  Writes Name in Box's pending directory, replacing it atomically: the
   --  record appears whole or not at all, and a failed write leaves any
   --  previous one as it was. For Mail_Imap's Sent queue as well.
   procedure Write_Record (Box, Name, Text : String);

end Mail_Pending;
