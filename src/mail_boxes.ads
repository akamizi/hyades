--  The messages of each mailbox, read from its Maildir the first time it is
--  opened. Every change is one rename of one file, or an unlink for Empty, and
--  is logged. Every subprogram called from C++ handles its own exceptions.

with Interfaces.C; use Interfaces.C;
with System;

package Mail_Boxes is

   --  The number of messages, or -1 if the folder holds none of its own.
   function Open (Folder : int; Total_K : out long) return int
   with Convention => C;

   function Cell
     (Folder, Row, Column : int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   function Message_Body
     (Folder, Row : int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   --  PGP's Decrypt Message: a status line, an empty line and the text. The
   --  text is returned to the caller and goes nowhere else.
   function Decrypt (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   --  The same for the message in the file at Path, touching no mailbox:
   --  for a thread of its own, while gpg-agent asks for the passphrase.
   function Decrypt_File
     (Path : System.Address; Len : int; Buf : System.Address; Cap : int)
      return int
   with Export, Convention => C, External_Name => "gd_decrypt_file";

   --  "Name<TAB>address" of the sender.
   function Sender (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   --  A key carried by the message, or nothing.
   function Key_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   --  One decoded header of a message; Name is NUL-terminated and lower case.
   function Header_Of
     (Folder, Id : int; Name : System.Address; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   --  The text of a message, or its sheet if it is a draft or queued.
   function Plain_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   function Html_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   --  The attached files, as Mail_Mime.Attachments.
   function Attachments_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   --  The images the HTML names with cid:, as Mail_Mime.Inline_Images.
   --  The message's file, for a copy of it as it arrived.
   function Path_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   function Images_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   function Sheet_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   --  Writes the message of a composition window into mailbox Out_Box.
   --  Kind: 0 new, 1 reply, 2 forward, 3 redirect. Origin_Folder/Id name the
   --  original when Kind /= 0; Draft is the Id it replaces, or -1. Returns
   --  the new message's Id, or minus the length of Status saying why not.
   --  Html, if any, is the styled version of the sheet's body.
   function Compose
     (Out_Box : int; Sheet : System.Address; Len : int;
      Html : System.Address; Html_Len : int;
      Queue, Encrypt, Sign, Kind, Origin_Folder, Origin_Id, Draft : int;
      Status  : System.Address; Cap : int) return int
   with Convention => C;

   --  The Id the last Move gave its message in Folder.
   function Last_Id (Folder : int) return int
   with Convention => C;

   procedure Sort (Folder, Column, Descending : int)
   with Convention => C;

   --  Read /= 0 sets the Seen flag in the file's name, 0 clears it.
   procedure Mark_Read (Folder, Row, Read : int)
   with Convention => C;

   --  Rewrite one header of the message: tmp/ first, then a rename over it.
   --  Priority 1 (highest) .. 5 (lowest), 3 removes the header; Label 0 .. 7,
   --  0 removes it.
   procedure Set_Priority (Folder, Row, Value : int)
   with Convention => C;

   procedure Set_Label (Folder, Row, Value : int)
   with Convention => C;

   --  Value /= 0 sets the Flagged flag in the file's name (the star),
   --  0 clears it; the flag travels with the file through every move.
   procedure Set_Starred (Folder, Row, Value : int)
   with Convention => C;

   --  Message > Change > Status, as Eudora's: 0 Unread, 1 Read, 2 Replied,
   --  3 Forwarded for a message received; 4 Queued, 5 Unsendable (a draft),
   --  6 Sent for one written here. A message is never moved between the two
   --  kinds (a received one queued would be sent), nor while being sent.
   procedure Set_Status (Folder, Row, Value : int)
   with Convention => C;

   --  Message > Change > Queueing: a queued message goes on or after Value,
   --  in minutes since 1970 (UTC); 0 removes the time, it goes with the next
   --  Send Queued. Kept in the private header X-GrumpyDove-Send-At, which
   --  never goes out.
   procedure Set_Send_At (Folder, Row, Value : int)
   with Convention => C;

   --  The Ids of the queued messages whose time has come, one per line.
   function Due_Queued (Folder : int; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   --  Moves message Id to the Maildir of Target; 1 if it moved. After a run of
   --  moves, Commit updates the rows of both mailboxes.
   function Move (Folder, Id, Target : int) return int
   with Convention => C;

   procedure Commit (Folder : int)
   with Convention => C;

   --  Which mailbox is Trash, and whether a message moved into it is
   --  marked read. Set from C++ when the folders are read and when the
   --  option changes; a folder keeps its number for as long as the
   --  program runs, so the number stays valid.
   procedure Set_Trash (Folder, Mark_Read : int)
   with Convention => C;

   --  Unlinks every message of the mailbox; returns how many went.
   function Empty (Folder : int) return int
   with Convention => C;

   --  Special > Purge Messages: unlinks message Id alone; 1 if it went.
   --  After a run of them, Commit updates the rows.
   function Purge (Folder, Id : int) return int
   with Convention => C;

   function Id_Of (Folder, Row : int) return int
   with Convention => C;

   function Row_Of (Folder, Id : int) return int
   with Convention => C;

   --  Adds the files that arrived since the mailbox was read, keeping the
   --  Ids of the others; returns how many, 0 if the mailbox is not open.
   --  Drops what is held of a folder renamed, moved or removed. Returns 0.
   function Forget (Folder : int) return int
   with Convention => C;

   --  Copies a message just sent to the account's queue for the server's Sent.
   --  1, or 0 if it could not (the reason is reported).
   function Queue_Sent (Folder, Id : int; Persona : System.Address; Len : int)
      return int
   with Convention => C;

   function Absorb (Folder : int) return int
   with Convention => C;

   --  The unread messages of a mailbox, from its file names alone: those of
   --  new and those of cur without the S flag, neither queued nor drafts.
   function Unread (Folder : int) return int
   with Convention => C;

   --  Renames every queued message to "being sent" and writes "id<TAB>path"
   --  lines, returning their length. A message in that state is never sent by
   --  a later Send Queued: if the program dies, whether it left is unknown.
   function Claim_Queued (Folder : int; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   --  Sent /= 0: the server took it. Otherwise it goes back to the queue.
   procedure Send_Done (Folder, Id, Sent : int)
   with Convention => C;

   --  The Id of the message whose file name, flags aside, is Name, or -1.
   function Id_Named (Folder : int; Name : System.Address; Len : int) return int
   with Convention => C;

end Mail_Boxes;
