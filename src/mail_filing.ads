--  Filing by similarity, through bogofilter, in place of filter rules. Each
--  mailbox a message may be filed into has a word list of its own under
--  ~/.local/share/GrumpyDove/filing, learnt from what is in it ("this one",
--  bogofilter's spam) and from what is in the account's other such mailboxes
--  and read in its In ("not this one", bogofilter's ham). A message goes to the
--  one mailbox that claims it while every other refuses it; with too little
--  learnt, or when two claim it or one is unsure, it stays where it is.
--
--  Which mailboxes take part is the interface's choice: the subscribed ones
--  of the message's own account, but In, Out, Sent, Drafts, Junk and Trash.
--  Learning and filing run in a task of their own, one request at a time.

with Interfaces.C; use Interfaces.C;
with System;

package Mail_Filing is

   --  Lines, tab-separated, for one or more accounts:
   --    A                       an account begins;
   --    F, folder               a mailbox of it that mail is filed into;
   --    I, folder               its In, whose read messages are none of those;
   --    C, folder, id, path     a message to file, once the account's word
   --                            lists have learnt what is in its mailboxes.
   --  The worker must be idle (Poll's Running 0): a request waits otherwise.
   procedure Start (Config : System.Address; Len : int)
   with Export, Convention => C, External_Name => "gd_filing_start";

   --  Whole lines: "= folder id target" to move a message, "? folder id" for
   --  one left where it is, "+ count" messages learnt, "! text" a problem.
   function Poll (Buf : System.Address; Cap : int; Running : out int) return int
   with Export, Convention => C, External_Name => "gd_filing_poll";

   procedure Cancel
   with Export, Convention => C, External_Name => "gd_filing_cancel";

end Mail_Filing;
