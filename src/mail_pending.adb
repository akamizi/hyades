with Ada.Directories;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with GNAT.OS_Lib;

with Mail_Folders;
with Mail_Log;

package body Mail_Pending is

   package Dirs renames Ada.Directories;
   package Fixed renames Ada.Strings.Fixed;

   Pending : constant String := "/.grumpydove-pending";
   LF      : constant Character := Character'Val (10);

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

   --  The UID in imap.<validity>.<uid>:2,..., the id in jmap.<id>:2,..., or
   --  "" for any other file.
   function Uid_Of (File : String) return String is
      Mark : constant Natural := Fixed.Index (File, ":2,");
      Stop : constant Natural := (if Mark = 0 then File'Last else Mark - 1);
      Dot  : constant Natural :=
        Fixed.Index (File (File'First .. Stop), ".", Ada.Strings.Backward);
   begin
      return (if (Starts (File, "imap.") and then Dot > File'First + 4)
                or else (Starts (File, "jmap.") and then Dot = File'First + 4)
              then File (Dot + 1 .. Stop) else "");
   end Uid_Of;

   --  A file's name without its flags: what stays when it is read or flagged.
   function Base_Of (File : String) return String is
      Mark : constant Natural := Fixed.Index (File, ":2,");
   begin
      return (if Mark = 0 then File else File (File'First .. Mark - 1));
   end Base_Of;

   function Read_Text (Path : String) return String is
      use GNAT.OS_Lib;
      Fd : constant File_Descriptor := Open_Read (Path, Binary);
   begin
      if Fd = Invalid_FD then
         return "";
      end if;
      declare
         Data : String (1 .. Natural (File_Length (Fd)));
         Got  : constant Integer := Read (Fd, Data'Address, Data'Length);
      begin
         Close (Fd);
         return Data (1 .. Natural'Max (Got, 0));
      end;
   end Read_Text;

   --  A message moved here and not yet on the server is still, there, in the
   --  mailbox it came from, under that mailbox's UID: the mailbox of the
   --  account whose pending move names it, or "" if none does.
   function Origin_Of (Account, Base : String) return String is
      Found : Unbounded_String;

      procedure Look (Dir : String) is
         use Dirs;
         Search : Search_Type;
         Item   : Directory_Entry_Type;
      begin
         Start_Search (Search, Dir, "", [Directory => True, others => False]);
         while More_Entries (Search) and then Length (Found) = 0 loop
            Get_Next_Entry (Search, Item);
            declare
               Name : constant String := Simple_Name (Item);
            begin
               if Name = Pending (Pending'First + 1 .. Pending'Last) then
                  declare
                     Moves : Search_Type;
                     Move  : Directory_Entry_Type;
                  begin
                     Start_Search (Moves, Full_Name (Item), "*.move",
                                   [Ordinary_File => True, others => False]);
                     while More_Entries (Moves) loop
                        Get_Next_Entry (Moves, Move);
                        declare
                           Text : constant String := Read_Text (Full_Name (Move));
                           Cut  : constant Natural := Fixed.Index (Text, [1 => LF]);
                        begin
                           if Cut > 0 and then Text (Cut + 1 .. Text'Last) = Base then
                              Found := To_Unbounded_String (Dir);
                           end if;
                        end;
                     end loop;
                     End_Search (Moves);
                  end;
               elsif Name /= "." and then Name /= ".." and then Name /= "cur"
                 and then Name /= "new" and then Name /= "tmp"
               then
                  Look (Full_Name (Item));
               end if;
            end;
         end loop;
         End_Search (Search);
      end Look;
   begin
      Look (Account);
      return To_String (Found);
   end Origin_Of;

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
      if Uid /= "" and then In_Account (Path)
        and then Origin_Of (Account_Of (Path), Base_Of (File_Part (Path))) /= ""
      then
         --  Its UID here is another mailbox's: the flag goes up with the
         --  move, read from this file's name just before it.
         Mail_Log.Write ("pending: " & Path & " is still moving, its flag goes with it");
      elsif Uid /= "" and then In_Account (Path) then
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
      --  Waiting to go up from Was: it goes up from Goal instead.
      Carried : constant Boolean :=
        In_Account (Was) and then Dirs.Exists (Box & Pending & "/" & File & ".append");
   begin
      if Carried then
         Remove (Box, File & ".append");
      elsif Uid /= "" and then In_Account (Was) then
         declare
            Origin : constant String := Origin_Of (Account_Of (Was), Base_Of (File));
            Home   : constant String := (if Origin = "" then Box else Origin);
         begin
            Remove (Home, Uid & ".seen");
            Remove (Home, Uid & ".unseen");
            if Home = Goal then
               Remove (Home, Uid & ".move");  -- back where the server has it
            else
               Write (Home, Uid & ".move", Goal & LF & Base_Of (File));
            end if;
         end;
      end if;
      --  From elsewhere the server has no copy yet: the file goes up from Goal.
      if In_Account (Goal) and then (Carried or else not Same) then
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
