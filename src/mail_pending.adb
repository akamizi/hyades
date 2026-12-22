with Ada.Containers.Indefinite_Hashed_Maps;
with Ada.Directories;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with Ada.Strings.Hash;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with GNAT.OS_Lib;
with Interfaces.C; use Interfaces.C;

with Mail_Folders;
with Mail_Log;

package body Mail_Pending is

   package Dirs renames Ada.Directories;
   package Fixed renames Ada.Strings.Fixed;

   Pending : constant String := "/.grumpydove-pending";
   LF      : constant Character := Character'Val (10);

   function Sync (Fd : int) return int
   with Import, Convention => C, External_Name => "fsync";

   --  The directory synced as well, so a rename survives a crash: without
   --  it the file is safe but its new name may be lost.
   function Synced (Dir : String) return Boolean is
      use GNAT.OS_Lib;
      Fd : constant File_Descriptor := Open_Read (Dir, Binary);
      Ok : Boolean;
   begin
      if Fd = Invalid_FD then
         return False;
      end if;
      Ok := Sync (int (Fd)) = 0;
      Close (Fd);
      return Ok;
   end Synced;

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
      Fd   : constant File_Descriptor := Open_Read (Path, Binary);
      Size : Long_Integer;
   begin
      if Fd = Invalid_FD then
         return "";
      end if;
      Size := File_Length (Fd);
      if Size <= 0 then
         Close (Fd);
         return "";
      end if;
      declare
         Data : String (1 .. Natural (Size));
         Got  : Natural := 0;
         N    : Integer;
      begin
         while Got < Data'Length loop
            N := Read (Fd, Data (Data'First + Got)'Address,
                       Data'Length - Got);
            exit when N <= 0;
            Got := Got + N;
         end loop;
         Close (Fd);
         return Data (1 .. Got);
      end;
   end Read_Text;

   --  Every pending move of an account, by the moved file's name without
   --  flags: the .move file and the mailbox it waits in. The tree is walked
   --  once per account; after that only Note_Move writes .move files, and it
   --  keeps this up to date. The check's worker removes them once done, so a
   --  hit is read again from its file before it is believed.
   type Move_Note is record
      File, Dir : Unbounded_String;
   end record;
   package Move_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (Key_Type => String, Element_Type => Move_Note, Hash => Ada.Strings.Hash,
      Equivalent_Keys => "=");
   package Account_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (Key_Type => String, Element_Type => Move_Maps.Map,
      Hash => Ada.Strings.Hash, Equivalent_Keys => "=", "=" => Move_Maps."=");
   Moves_Of : Account_Maps.Map;

   --  The base a .move file names on its second line, or "".
   function Moved_Base (File : String) return String is
      Text : constant String := Read_Text (File);
      Cut  : constant Natural := Fixed.Index (Text, [1 => LF]);
   begin
      return (if Cut > 0 then Text (Cut + 1 .. Text'Last) else "");
   end Moved_Base;

   procedure Walk (Account : String) is
      Found : Move_Maps.Map;

      procedure Look (Dir : String) is
         use Dirs;
         Search : Search_Type;
         Item   : Directory_Entry_Type;
      begin
         Start_Search (Search, Dir, "", [Directory => True, others => False]);
         while More_Entries (Search) loop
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
                           Base : constant String := Moved_Base (Full_Name (Move));
                        begin
                           if Base /= "" then
                              Found.Include
                                (Base, (To_Unbounded_String (Full_Name (Move)),
                                        To_Unbounded_String (Dir)));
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
      Moves_Of.Include (Account, Found);
   end Walk;

   --  A message moved here and not yet on the server is still, there, in the
   --  mailbox it came from, under that mailbox's UID: the mailbox of the
   --  account whose pending move names it, or "" if none does.
   function Origin_Of (Account, Base : String) return String is
   begin
      if not Moves_Of.Contains (Account) then
         Walk (Account);
      end if;
      for Pass in 1 .. 2 loop
         declare
            Known : Move_Maps.Map renames Moves_Of.Reference (Account);
         begin
            if not Known.Contains (Base) then
               return "";
            end if;
            declare
               Note : constant Move_Note := Known.Element (Base);
            begin
               if Moved_Base (To_String (Note.File)) = Base then
                  return To_String (Note.Dir);
               end if;
               Known.Delete (Base);
            end;
         end;
         --  Done by the check meanwhile, or a mailbox renamed: once more from
         --  the disk, in case it waits somewhere else.
         if Pass = 1 then
            Walk (Account);
         end if;
      end loop;
      return "";
   end Origin_Of;

   procedure Remember (Home, File, Base : String) is
      Account : constant String := Account_Of (Home & "/");
   begin
      if Moves_Of.Contains (Account) then
         Moves_Of.Reference (Account).Include
           (Base, (To_Unbounded_String (Home & Pending & "/" & File),
                   To_Unbounded_String (Home)));
      end if;
   end Remember;

   procedure Write_Record (Box, Name, Text : String) is
      use GNAT.OS_Lib;
      Dir    : constant String := Box & Pending;
      Final  : constant String := Dir & "/" & Name;
      Temp   : constant String := Final & ".tmp";
      Fd     : File_Descriptor := Invalid_FD;
      Written : Natural := 0;
      N      : Integer;
      Done   : Boolean;
   begin
      Dirs.Create_Path (Dir);
      Fd := Create_File (Temp, Binary);
      if Fd = Invalid_FD then
         raise Program_Error with "cannot write " & Name;
      end if;
      while Written < Text'Length loop
         N := Write (Fd, Text (Text'First + Written)'Address,
                     Text'Length - Written);
         if N <= 0 then
            raise Program_Error with "cannot write " & Name;
         end if;
         Written := Written + N;
      end loop;
      if Sync (int (Fd)) /= 0 then
         raise Program_Error with "cannot sync " & Name;
      end if;
      Close (Fd);
      Fd := Invalid_FD;
      Rename_File (Temp, Final, Done);
      if not Done then
         raise Program_Error with "cannot place " & Name;
      end if;
      if not Synced (Dir) then
         raise Program_Error with "cannot sync " & Dir;
      end if;
   exception
      when others =>
         if Fd /= Invalid_FD then
            Close (Fd);
            Fd := Invalid_FD;
         end if;
         Delete_File (Temp, Done);
         --  Ada.Directories' own errors too, for the callers' one handler.
         raise Program_Error with "cannot write " & Name;
   end Write_Record;

   procedure Remove (Box, Name : String) is
   begin
      if Dirs.Exists (Box & Pending & "/" & Name) then
         Dirs.Delete_File (Box & Pending & "/" & Name);
      end if;
   end Remove;

   --  The note that a message of Box waits to go up, whatever flags the file
   --  had then (older versions put them in the note's name), or "".
   function Append_Note (Box, File : String) return String is
      use Dirs;
      Base   : constant String := Base_Of (File);
      Search : Search_Type;
      Item   : Directory_Entry_Type;
   begin
      if Exists (Box & Pending & "/" & Base & ".append") then
         return Base & ".append";
      elsif not Exists (Box & Pending) then
         return "";
      end if;
      Start_Search (Search, Box & Pending, "*.append",
                    [Ordinary_File => True, others => False]);
      while More_Entries (Search) loop
         Get_Next_Entry (Search, Item);
         if Starts (Simple_Name (Item), Base & ":2,") then
            return Name : constant String := Simple_Name (Item) do
               End_Search (Search);
            end return;
         end if;
      end loop;
      End_Search (Search);
      return "";
   end Append_Note;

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
         Write_Record (Box, Uid & (if Seen then ".seen" else ".unseen"),
                       Base_Of (File_Part (Path)));
      end if;
   exception
      when Error : others =>
         Mail_Log.Write ("ERR pending: " & Ada.Exceptions.Exception_Message (Error));
   end Note_Seen;

   procedure Note_Starred (Path : String; Starred : Boolean) is
      Uid : constant String := Uid_Of (File_Part (Path));
      Box : constant String := Box_Of (Path);
   begin
      if Uid /= "" and then In_Account (Path)
        and then Origin_Of (Account_Of (Path), Base_Of (File_Part (Path))) /= ""
      then
         --  Its UID here is another mailbox's: the star goes up with the
         --  move, read from this file's name just before it.
         Mail_Log.Write ("pending: " & Path & " is still moving, its star goes with it");
      elsif Uid /= "" and then In_Account (Path) then
         Remove (Box, Uid & (if Starred then ".unstarred" else ".starred"));
         Write_Record
           (Box, Uid & (if Starred then ".starred" else ".unstarred"),
            Base_Of (File_Part (Path)));
      end if;
   exception
      when Error : others =>
         Mail_Log.Write ("ERR pending: " & Ada.Exceptions.Exception_Message (Error));
   end Note_Starred;

   procedure Note_Move (Was, Goal : String) is
      File : constant String := File_Part (Was);
      Uid  : constant String := Uid_Of (File);
      Box  : constant String := Box_Of (Was);
      Same : constant Boolean :=
        In_Account (Was) and then In_Account (Goal)
        and then Account_Of (Was) = Account_Of (Goal);
      --  Waiting to go up from Was: it goes up from Goal instead.
      Note    : constant String :=
        (if In_Account (Was) then Append_Note (Box, File) else "");
      Carried : constant Boolean := Note /= "";
   begin
      --  From elsewhere the server has no copy yet: the file goes up from
      --  Goal. Noted there before the note here goes.
      if In_Account (Goal) and then (Carried or else not Same) then
         Write_Record (Goal, Base_Of (File) & ".append", File);
      end if;
      if Carried then
         if Box /= Goal then
            Remove (Box, Note);
         end if;
      elsif Uid /= "" and then In_Account (Was) then
         declare
            Origin : constant String := Origin_Of (Account_Of (Was), Base_Of (File));
            Home   : constant String := (if Origin = "" then Box else Origin);
         begin
            Remove (Home, Uid & ".seen");
            Remove (Home, Uid & ".unseen");
            if Home = Goal then
               Remove (Home, Uid & ".move");  -- back where the server has it
               if Moves_Of.Contains (Account_Of (Was)) then
                  Moves_Of.Reference (Account_Of (Was)).Exclude (Base_Of (File));
               end if;
            else
               Write_Record (Home, Uid & ".move", Goal & LF & Base_Of (File));
               Remember (Home, Uid & ".move", Base_Of (File));
            end if;
         end;
      end if;
   exception
      when Error : others =>
         Mail_Log.Write ("ERR pending: " & Ada.Exceptions.Exception_Message (Error));
   end Note_Move;

   procedure Note_Copy (Goal, File : String) is
   begin
      if In_Account (Goal) then
         Write_Record (Goal, Base_Of (File) & ".append", File);
      end if;
   exception
      when Error : others =>
         Mail_Log.Write ("ERR pending: " & Ada.Exceptions.Exception_Message (Error));
   end Note_Copy;

end Mail_Pending;
