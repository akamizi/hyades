--  What the user did to a server's message, waiting for the next check. One
--  file per message and action in the mailbox's .grumpydove-pending, named
--  <uid>.seen, .unseen or .move: no other state.

package Mail_Pending is

   --  Path is a message's file after the change. Does nothing outside accounts.
   procedure Note_Seen (Path : String; Seen : Boolean);

   --  Was is where a message's file stood; Goal is the Maildir it is in now.
   procedure Note_Move (Was, Goal : String);

   --  File was written in Goal by us: the server gets it at the next check.
   procedure Note_Copy (Goal, File : String);

end Mail_Pending;
