--  Standalone tests of the Ada fixes: folder places, pending records and
--  the spool import. Uses a scratch mail root, never the user's own.

with Ada.Command_Line;
with Ada.Directories;
with Ada.Environment_Variables;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.Text_IO; use Ada.Text_IO;
with GNAT.OS_Lib; use GNAT.OS_Lib;
with Interfaces.C; use Interfaces.C;

with Mail_Folders;
with Mail_Import;
with Mail_Pending;

procedure Ada_Fixes_Test is

   package Dirs renames Ada.Directories;
   package Env renames Ada.Environment_Variables;

   Failures : Natural := 0;

   procedure Check (Cond : Boolean; What : String) is
   begin
      if Cond then
         Put_Line ("ok   " & What);
      else
         Put_Line ("FAIL " & What);
         Failures := Failures + 1;
      end if;
   end Check;

   function Base return String is
      Home : constant String :=
        Env.Value ("HOME", "/tmp");
   begin
      return Home & "/.cache/gd-test/ada-fixes";
   end Base;

   Root : constant String := Base & "/mail";

   procedure Write_File (Path, Text : String) is
      Fd : File_Descriptor := Create_File (Path, Binary);
      Ok : Boolean := False;
   begin
      if Fd = Invalid_FD then
         raise Program_Error with "cannot create " & Path;
      end if;
      if Write (Fd, Text'Address, Text'Length) /= Text'Length then
         Close (Fd);
         raise Program_Error with "cannot write " & Path;
      end if;
      Close (Fd);
      pragma Unreferenced (Ok);
   end Write_File;

   function Read_File (Path : String) return String is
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
   end Read_File;

   function Count_Files (Dir : String) return Natural is
      Search : Dirs.Search_Type;
      Item   : Dirs.Directory_Entry_Type;
      N      : Natural := 0;
   begin
      if not Dirs.Exists (Dir) then
         return 0;
      end if;
      Dirs.Start_Search (Search, Dir, "",
                         [Dirs.Ordinary_File => True, others => False]);
      while Dirs.More_Entries (Search) loop
         Dirs.Get_Next_Entry (Search, Item);
         N := N + 1;
      end loop;
      Dirs.End_Search (Search);
      return N;
   end Count_Files;

   function Has_Temp (Dir : String) return Boolean is
      Search : Dirs.Search_Type;
      Item   : Dirs.Directory_Entry_Type;
      Found  : Boolean := False;
   begin
      if not Dirs.Exists (Dir) then
         return False;
      end if;
      Dirs.Start_Search (Search, Dir, "*.tmp",
                         [Dirs.Ordinary_File => True, others => False]);
      Found := Dirs.More_Entries (Search);
      Dirs.End_Search (Search);
      return Found;
   end Has_Temp;

   function Folder_Named (Name : String) return int is
      Buf   : aliased String (1 .. 256) := [others => ' '];
      Depth : int;
   begin
      for I in int range 0 .. 100 loop
         declare
            N : constant int :=
              Mail_Folders.Folder_At (I, Depth, Buf'Address, Buf'Length);
         begin
            exit when N < 0;
            if Buf (1 .. Natural (N)) = Name then
               return I;
            end if;
         end;
      end loop;
      return -1;
   end Folder_Named;

   procedure Prepare is
   begin
      if Dirs.Exists (Base) then
         Dirs.Delete_Tree (Base);
      end if;
      Dirs.Create_Path (Root & "/Local/INBOX/cur");
      Dirs.Create_Path (Root & "/Local/INBOX/new");
      Dirs.Create_Path (Root & "/Local/INBOX/tmp");
      Dirs.Create_Path (Root & "/acct/INBOX/cur");
      Dirs.Create_Path (Root & "/acct/INBOX/new");
      Dirs.Create_Path (Root & "/acct/INBOX/tmp");
      Dirs.Create_Path (Root & "/acct/Box/cur");
      Dirs.Create_Path (Root & "/acct/Box/new");
      Dirs.Create_Path (Root & "/acct/Box/tmp");
      Env.Set ("HYADES_MAIL", Root);
      Mail_Folders.Scan;
   end Prepare;

   procedure Test_Place is
      Id    : constant int := Folder_Named ("Box");
      Buf   : aliased String (1 .. 64) := [others => ' '];
      N     : int;
      Got   : Unbounded_String;
   begin
      Check (Id >= 0, "Place: account folder found");
      if Id < 0 then
         return;
      end if;

      N := Mail_Folders.Place (Id, Buf'Address, 4);
      Got := To_Unbounded_String (Buf (1 .. Natural (int'Max (N, 0))));
      Check (N = 4 and then To_String (Got) = "acct",
             "Place: clamps to capacity instead of raising");

      Buf := [others => ' '];
      N := Mail_Folders.Place (Id, Buf'Address, 0);
      Check (N = 0, "Place: zero capacity writes nothing");

      N := Mail_Folders.Place (-1, Buf'Address, Buf'Length);
      Check (N = 0, "Place: invalid folder returns 0");

      N := Mail_Folders.Place (Id, Buf'Address, Buf'Length);
      Check (N > 0
             and then Buf (1 .. Natural (N))
               = "acct" & Character'Val (9) & "Box",
             "Place: full result is persona and folder");
   exception
      when Error : others =>
         Check (False, "Place raised " & Ada.Exceptions.Exception_Name (Error));
   end Test_Place;

   procedure Test_Pending is
      Box     : constant String := Root & "/acct";
      Pending : constant String := Box & "/.grumpydove-pending";
      Name    : constant String := "record.append";
      Temp    : constant String := Pending & "/" & Name & ".tmp";
      Big     : String (1 .. 200_000);
   begin
      for I in Big'Range loop
         Big (I) := Character'Val (Character'Pos ('a') + (I mod 26));
      end loop;
      Mail_Pending.Write_Record (Box, Name, Big (1 .. 1000));
      Check (Read_File (Pending & "/" & Name) = Big (1 .. 1000)
             and then not Has_Temp (Pending),
             "pending: record written atomically without temp left");

      --  A temp path that cannot be made must not replace the old record.
      if not Dirs.Exists (Temp) then
         Dirs.Create_Path (Temp);
      end if;
      declare
         Raised : Boolean := False;
      begin
         begin
            Mail_Pending.Write_Record (Box, Name, "new");
         exception
            when others =>
               Raised := True;
         end;
         Check (Raised
                and then Read_File (Pending & "/" & Name) = Big (1 .. 1000),
                "pending: failed write keeps the previous record");
      end;
      if Dirs.Exists (Temp) then
         Dirs.Delete_Tree (Temp);
      end if;
   exception
      when Error : others =>
         Check (False,
                "pending raised " & Ada.Exceptions.Exception_Name (Error));
   end Test_Pending;

   procedure Test_Star_Pending is
      Box     : constant String := Root & "/acct";
      Pending : constant String := Box & "/.grumpydove-pending";
   begin
      Mail_Pending.Note_Starred (Box & "/cur/imap.1.12345:2,S", True);
      Check (Dirs.Exists (Pending & "/12345.starred")
             and then not Dirs.Exists (Pending & "/12345.unstarred"),
             "star pending: .starred record written");
      Mail_Pending.Note_Starred (Box & "/cur/imap.1.12345:2,FS", False);
      Check (Dirs.Exists (Pending & "/12345.unstarred")
             and then not Dirs.Exists (Pending & "/12345.starred"),
             "star pending: the opposite record replaces it");
      Mail_Pending.Note_Starred
        (Root & "/Local/INBOX/cur/imap.1.999:2,S", True);
      Check (not Dirs.Exists
               (Root & "/Local/INBOX/.grumpydove-pending/999.starred"),
             "star pending: nothing is written outside accounts");
   exception
      when Error : others =>
         Check (False, "star pending raised "
                & Ada.Exceptions.Exception_Name (Error) & ": "
                & Ada.Exceptions.Exception_Message (Error));
   end Test_Star_Pending;

   procedure Spool (Text : String) is
   begin
      Write_File (Base & "/spool", Text);
   end Spool;

   procedure Test_Spool is
      Path    : aliased constant String := Base & "/spool";
      In_Cur  : constant String := Root & "/Local/INBOX/cur";
      Before  : Natural;
      N       : int;
      Good    : constant String :=
        "From alice@example.com Thu Jan  1 00:00:00 2026" & Character'Val (10)
        & "From: alice@example.com" & Character'Val (10)
        & "Subject: hello" & Character'Val (10)
        & Character'Val (10)
        & "body" & Character'Val (10);
      Bad     : constant String := "not an mbox message" & Character'Val (10);
   begin
      --  Malformed spool: nothing placed, so nothing may be emptied.
      Before := Count_Files (In_Cur);
      Spool (Bad);
      N := Mail_Import.Take_Spool (Path'Address, Path'Length);
      Check (N = -1
             and then Dirs.Exists (Path)
             and then Natural (Dirs.Size (Path)) = Bad'Length
             and then Count_Files (In_Cur) = Before,
             "spool: malformed spool is left untouched");

      --  A good message is placed and then the spool is emptied.
      Spool (Good);
      N := Mail_Import.Take_Spool (Path'Address, Path'Length);
      Check (N = 1
             and then Dirs.Exists (Path)
             and then Natural (Dirs.Size (Path)) = 0
             and then Count_Files (In_Cur) = Before + 1
             and then not Dirs.Exists (Path & ".lock"),
             "spool: good message placed and spool emptied");
   exception
      when Error : others =>
         Check (False, "spool raised " & Ada.Exceptions.Exception_Name (Error) & ": " & Ada.Exceptions.Exception_Message (Error));
   end Test_Spool;

begin
   Prepare;
   Test_Place;
   Test_Pending;
   Test_Star_Pending;
   Test_Spool;
   if Dirs.Exists (Base) then
      Dirs.Delete_Tree (Base);
   end if;
   if Failures /= 0 then
      Put_Line (Natural'Image (Failures) & " failure(s)");
      Ada.Command_Line.Set_Exit_Status (Ada.Command_Line.Failure);
   else
      Put_Line ("ada_fixes_test: all passed");
   end if;
end Ada_Fixes_Test;
