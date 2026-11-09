--  The folders under the mail root, read once at start-up. The root holds
--  Local, a Maildir tree with In, Out, Junk and Trash, and one directory per
--  account. A folder keeps its number for as long as the program runs; the
--  order of the tree is apart from it.

with Interfaces.C; use Interfaces.C;
with System;

package Mail_Folders is

   procedure Scan;

   --  Reads the folders again and returns how many are new.
   function Rescan return int
   with Convention => C;

   --  The number of the folder at this position of the tree, -1 past the end.
   function Shown_At (Position : int) return int
   with Convention => C;

   --  The directory holding all the mail.
   function Root return String;

   --  Writes the display name of folder Index (from 0) and returns its length,
   --  or -1 past the last folder.
   function Folder_At
     (Index : int; Depth : out int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   --  The directory of its Maildir, or "" if it holds only other folders.
   function Path_Of (Index : int) return String;

end Mail_Folders;
