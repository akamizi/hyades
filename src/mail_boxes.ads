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

   --  "Name<TAB>address" of the sender.
   function Sender (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   with Convention => C;

   --  A key carried by the message, or nothing.
   function Key_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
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

   --  Moves message Id to the Maildir of Target; 1 if it moved. After a run of
   --  moves, Commit updates the rows of both mailboxes.
   function Move (Folder, Id, Target : int) return int
   with Convention => C;

   procedure Commit (Folder : int)
   with Convention => C;

   --  Unlinks every message of the mailbox; returns how many went.
   function Empty (Folder : int) return int
   with Convention => C;

   function Id_Of (Folder, Row : int) return int
   with Convention => C;

   function Row_Of (Folder, Id : int) return int
   with Convention => C;

end Mail_Boxes;
