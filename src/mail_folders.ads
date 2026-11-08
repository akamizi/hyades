--  The folders under the mail root, read once at start-up. Only names are
--  read; nothing here writes to the disk.

with Interfaces.C; use Interfaces.C;
with System;

package Mail_Folders is

   procedure Scan;

   --  Writes the display name of folder Index (from 0) and returns its length,
   --  or -1 past the last folder. Parents come before their children.
   function Folder_At
     (Index : int; Depth : out int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   --  The directory of its Maildir, or "" if it holds only other folders.
   function Path_Of (Index : int) return String;

end Mail_Folders;
