with Ada.Directories;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with GNAT.OS_Lib;

with Mail_Folders;
with Mail_Log;

package body Mail_Pending is

   package Dirs renames Ada.Directories;
   package Fixed renames Ada.Strings.Fixed;

   Pending : constant String := "/.grumpydove-pending";

   function Starts (S, Head : String) return Boolean is
     (S'Length >= Head'Length
      and then S (S'First .. S'First + Head'Length - 1) = Head);

   function In_Account (Path : String) return Boolean is
     (Starts (Path, Mail_Folders.Root & "/")
      and then not Starts (Path, Mail_Folders.Root & "/Local/"));

   --  The account's directory of a path inside it.
   function Account_Of (Path : String) return String is
      Root  : constant String := Mail_Folders.Root;
      Slash : constant Natural :=
        Fixed.Index (Path (Path'First + Root'Length + 1 .. Path'Last), "/");
   begin
      return (if Slash = 0 then Path else Path (Path'First .. Slash - 1));
   end Account_Of;

   function File_Part (Path : String) return String is
     (Path (Fixed.Index (Path, "/", Ada.Strings.Backward) + 1 .. Path'Last));

   function Box_Of (Path : String) return String is
      Dir : constant String :=
        Path (Path'First .. Fixed.Index (Path, "/", Ada.Strings.Backward) - 1);
   begin
      return Dir (Dir'First .. Fixed.Index (Dir, "/", Ada.Strings.Backward) - 1);
   end Box_Of;

   --  The UID in imap.<validity>.<uid>:2,..., or "" for any other file.
   function Uid_Of (File : String) return String is
      Mark : constant Natural := Fixed.Index (File, ":2,");
      Stop : constant Natural := (if Mark = 0 then File'Last else Mark - 1);
      Dot  : constant Natural :=
        Fixed.Index (File (File'First .. Stop), ".", Ada.Strings.Backward);
   begin
      return (if Starts (File, "imap.") and then Dot > File'First + 4
              then File (Dot + 1 .. Stop) else "");
   end Uid_Of;

   procedure Write (Box, Name, Text : String) is
      use GNAT.OS_Lib;
      Fd   : File_Descriptor;
      Size : Integer;
   begin
      Dirs.Create_Path (Box & Pending);
      Fd := Create_File (Box & Pending & "/" & Name, Binary);
      if Fd = Invalid_FD then
         raise Program_Error with "cannot write " & Name;
      end if;
      Size := Write (Fd, Text'Address, Text'Length);
      Close (Fd);
      if Size /= Text'Length then
         raise Program_Error with "cannot write " & Name;
      end if;
   end Write;

   procedure Remove (Box, Name : String) is
   begin
      if Dirs.Exists (Box & Pending & "/" & Name) then
         Dirs.Delete_File (Box & Pending & "/" & Name);
      end if;
   end Remove;

   procedure Note_Seen (Path : String; Seen : Boolean) is
      Uid : constant String := Uid_Of (File_Part (Path));
      Box : constant String := Box_Of (Path);
   begin
      if Uid /= "" and then In_Account (Path) then
         Remove (Box, Uid & (if Seen then ".unseen" else ".seen"));
         Write (Box, Uid & (if Seen then ".seen" else ".unseen"), "");
      end if;
   exception
      when Error : others =>
         Mail_Log.Write ("ERR pending: " & Ada.Exceptions.Exception_Message (Error));
   end Note_Seen;

   procedure Note_Move (Was, Goal : String) is
      File : constant String := File_Part (Was);
      Uid  : constant String := Uid_Of (File);
      Box  : constant String := Box_Of (Was);
      Same : constant Boolean :=
        In_Account (Was) and then In_Account (Goal)
        and then Account_Of (Was) = Account_Of (Goal);
   begin
      if Uid /= "" and then In_Account (Was) then
         Remove (Box, Uid & ".seen");
         Remove (Box, Uid & ".unseen");
         Write (Box, Uid & ".move", Goal);
      end if;
      --  From elsewhere the server has no copy yet: the file goes up from Goal.
      if In_Account (Goal) and then not Same then
         Write (Goal, File & ".append", File);
      end if;
   exception
      when Error : others =>
         Mail_Log.Write ("ERR pending: " & Ada.Exceptions.Exception_Message (Error));
   end Note_Move;

   procedure Note_Copy (Goal, File : String) is
   begin
      if In_Account (Goal) then
         Write (Goal, File & ".append", File);
      end if;
   exception
      when Error : others =>
         Mail_Log.Write ("ERR pending: " & Ada.Exceptions.Exception_Message (Error));
   end Note_Copy;

end Mail_Pending;
