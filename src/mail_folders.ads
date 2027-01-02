--  The folders under the mail root, read once at start-up. The root holds
--  Local, a Maildir tree with In, Out, Junk and Trash, and one directory per
--  account. A folder keeps its number for as long as the program runs; the
--  order of the tree is apart from it.

with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Interfaces.C; use Interfaces.C;
with System;

package Mail_Folders is

   procedure Scan;

   --  Reads the folders again and returns how many are new.
   function Rescan return int
   with Convention => C;

   --  A name that may become a directory here: it cannot lead out of its place
   --  nor be taken for a part of a Maildir.
   function Safe (Part : String) return Boolean;

   --  1 if something can be made in it on this disk, under Local; 2 if on an
   --  account's server; 0 never.
   function Can_Hold (Folder : int) return int
   with Convention => C;

   --  Makes a mailbox (Mailbox /= 0) or a folder in Parent. 1 done, 0 the name
   --  is taken, -1 the name cannot be used or the disk refused.
   function Make_Folder
     (Parent : int; Name : System.Address; Length, Mailbox : int) return int
   with Convention => C;

   --  1 under Local, but for Local and its standard mailboxes; 2 on a server,
   --  but for the account's own line; else 0.
   function Can_Change (Folder : int) return int
   with Convention => C;

   --  Length > 0 renames it to Name, Target >= 0 moves it into that folder, and
   --  neither removes it with what it holds. 1 done, 0 the name is taken, -1
   --  not allowed or the disk refused.
   function Change_Folder
     (Folder : int; Name : System.Address; Length, Target : int) return int
   with Convention => C;

   --  1 if the folder holds messages of its own, 0 if only other folders.
   function Has_Box (Folder : int) return int
   with Convention => C;

   --  What the last check found the mailbox to be on its account's server:
   --  0 nothing special, 1 the sent mail, 2 the junk, 3 the trash, 4 one of
   --  Roles_Apart.
   function Role_Of (Folder : int) return int
   with Convention => C;

   --  The roles of mailboxes that are not there for what their mail is about.
   type Role_Names is array (Positive range <>) of Unbounded_String;
   Roles_Apart : constant Role_Names :=
     [To_Unbounded_String ("drafts"), To_Unbounded_String ("archive"),
      To_Unbounded_String ("all"), To_Unbounded_String ("flagged"),
      To_Unbounded_String ("important")];

   --  The empty file that marks a mailbox's directory with its role: "sent",
   --  "junk", "trash" or one of Roles_Apart. Mail_Imap keeps it.
   function Role_File (Role : String) return String;

   --  An account's folder as "persona<TAB>place", the place relative to the
   --  account and "" for the account's own line. Returns its length, at most
   --  Cap; 0 for an invalid folder or no room.
   function Place (Folder : int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   --  The number of the folder at this position of the tree, -1 past the end.
   function Shown_At (Position : int) return int
   with Convention => C;

   --  The directory holding all the mail.
   function Root return String;

   --  Writes the display name of folder Index (from 0) and returns its length,
   --  at most Cap, 0 for no room, or -1 past the last folder.
   function Folder_At
     (Index : int; Depth : out int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   --  The directory of its Maildir, or "" if it holds only other folders.
   function Path_Of (Index : int) return String;

end Mail_Folders;
