--  Filing by similarity, through a Kohonen map (Mail_Som), in place of filter
--  rules. Each account has one map, under ~/.local/share/GrumpyDove/som,
--  whose classes are the mailboxes mail may be filed into, its In (the read
--  messages there: mail that stays) and its junk mailbox: every message is
--  labelled by where it is. A message to file goes to the mailbox the map
--  gives it when the map is sure enough; In, Junk or unsure, it stays where
--  it is. Junk is moved on arrival instead, by the score Mail_Junk writes.
--
--  Learning follows the mailboxes: a message the map has not learnt yet, or
--  learnt elsewhere (moved by hand: a correction), is a lesson. With many of
--  them, or when the mailboxes taking part change, the map is trained anew.
--
--  Which mailboxes take part is the interface's choice: the subscribed ones
--  of the message's own account, but In, Out, Sent, Drafts, Junk and Trash.
--  Learning and filing run in a task of their own, one request at a time.

with Interfaces.C; use Interfaces.C;
with System;

package Mail_Filing is

   --  Lines, tab-separated, for one or more accounts:
   --    M, 0 or 1               whether messages are filed, or only learnt
   --                            from (first, for the whole request);
   --    A                       an account begins;
   --    F, folder               a mailbox of it that mail is filed into;
   --    I, folder               its In, whose read messages stay there;
   --    J, folder               its junk mailbox;
   --    C, folder, id, path     a message to file, once the account's map
   --                            has learnt what is in its mailboxes;
   --    R, groups, run          instead of filing (first, for the whole
   --                            request): the messages of the F mailboxes
   --                            gathered into that many groups, by the map
   --                            alone. The plan is kept by the run's name:
   --                            the same run asked again gives it back.
   --  The worker must be idle (Poll's Running 0): a request waits otherwise.
   procedure Start (Config : System.Address; Len : int)
   with Export, Convention => C, External_Name => "gd_filing_start";

   --  Whole lines: "= folder id target" to move a message, "? folder id" for
   --  one left where it is, "+ count" messages learnt, "! text" a problem;
   --  for R, "N group name" for each group, then "> folder file group" for
   --  each message that goes into one, the file's name without its flags.
   function Poll (Buf : System.Address; Cap : int; Running : out int) return int
   with Export, Convention => C, External_Name => "gd_filing_poll";

   procedure Cancel
   with Export, Convention => C, External_Name => "gd_filing_cancel";

   --  Where an account's map is kept, by the path of its In.
   function Model_Path (In_Path : String) return String;

end Mail_Filing;
