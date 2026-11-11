--  Junk mail through bogofilter, with a word list of our own in
--  ~/.local/share/GrumpyDove/bogofilter. A message is scored as it arrives
--  from the server, bogofilter writing its X-Bogosity header into our copy;
--  training runs in a task of its own, every message learnt once, as spam or
--  as ham, as told by its Message-ID.

with Interfaces.C; use Interfaces.C;
with System;

package Mail_Junk is

   --  1 if bogofilter is installed.
   function Available return int
   with Export, Convention => C, External_Name => "gd_junk_available";

   --  Copies the message in From to Into with an X-Bogosity header, Cutoff
   --  (1 .. 100) parting Spam from Ham. False, and nothing in Into, when there
   --  is no word list yet or bogofilter fails.
   function Score (From, Into : String; Cutoff : Positive) return Boolean;

   --  What a message is known by while it moves: its Message-ID, or else a
   --  digest of what follows its header. Mail_Filing learns by it too.
   function Key_Of (Path : String) return String;

   --  One line per mailbox, tab-separated: S and a folder number, all its
   --  messages spam; H and a folder number, its messages read, or learnt as
   --  spam before, ham.
   procedure Train (Config : System.Address; Len : int)
   with Export, Convention => C, External_Name => "gd_junk_train";

   --  Whole lines: "+ spam ham" with how many were learnt, "! text" for a
   --  problem.
   function Poll (Buf : System.Address; Cap : int; Running : out int) return int
   with Export, Convention => C, External_Name => "gd_junk_poll";

   procedure Cancel
   with Export, Convention => C, External_Name => "gd_junk_cancel";

end Mail_Junk;
