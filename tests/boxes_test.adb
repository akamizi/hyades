--  Standalone tests of Mail_Boxes: Row_Of's index against Sort and the
--  reopen after Forget, Unread's cache of counts and Forget's release of
--  a mailbox.  Uses a scratch mail root, never the user's own.

with Ada.Command_Line;
with Ada.Directories;
with Ada.Environment_Variables;
with Ada.Exceptions;
with Ada.Text_IO; use Ada.Text_IO;
with GNAT.OS_Lib; use GNAT.OS_Lib;
with Interfaces.C; use Interfaces.C;

with Mail_Folders;
with Mail_Boxes;

procedure Boxes_Test is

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
      return Home & "/.cache/gd-test/boxes";
   end Base;

   Root : constant String := Base & "/mail";
   Box  : constant String := Root & "/Local/INBOX";

   procedure Write_File (Path, Text : String) is
      Fd : File_Descriptor := Create_File (Path, Binary);
   begin
      if Fd = Invalid_FD then
         raise Program_Error with "cannot create " & Path;
      end if;
      if Write (Fd, Text'Address, Text'Length) /= Text'Length then
         Close (Fd);
         raise Program_Error with "cannot write " & Path;
      end if;
      Close (Fd);
   end Write_File;

   function Message (Subject : String) return String is
     ("From: Alice <alice@example.com>" & ASCII.LF &
      "Subject: " & Subject & ASCII.LF &
      "Date: Tue, 14 Nov 2023 10:00:00 +0000" & ASCII.LF &
      "Content-Type: text/plain" & ASCII.LF &
      ASCII.LF & "Body" & ASCII.LF);

   function Folder_Of (Suffix : String) return int is
      Pos : int := 0;
   begin
      loop
         declare
            Idx : constant int := Mail_Folders.Shown_At (Pos);
         begin
            exit when Idx < 0;
            declare
               P : constant String := Mail_Folders.Path_Of (Idx);
            begin
               if P'Length >= Suffix'Length
                 and then P (P'Last - Suffix'Length + 1 .. P'Last) = Suffix
               then
                  return Idx;
               end if;
            end;
         end;
         Pos := Pos + 1;
      end loop;
      return -1;
   end Folder_Of;

   Folder : int := -1;

   procedure Prepare is
   begin
      if Dirs.Exists (Base) then
         Dirs.Delete_Tree (Base);
      end if;
      Dirs.Create_Path (Box & "/cur");
      Dirs.Create_Path (Box & "/new");
      Dirs.Create_Path (Box & "/tmp");
      Env.Set ("HYADES_MAIL", Root);
      Write_File (Box & "/cur/1700000001.M1P1Q1.host:2,", Message ("one"));
      Write_File (Box & "/cur/1700000002.M2P2Q2.host:2,S", Message ("two"));
      Write_File (Box & "/new/1700000003.M3P3Q3.host", Message ("three"));
      Mail_Folders.Scan;
      Folder := Folder_Of ("Local/INBOX");
      Check (Folder >= 0, "folder Local/INBOX found");
   end Prepare;

   procedure Check_Rows (Rows : int; What : String) is
      Ok : Boolean := True;
   begin
      for R in 0 .. Rows - 1 loop
         declare
            Id : constant int := Mail_Boxes.Id_Of (Folder, R);
         begin
            if Mail_Boxes.Row_Of (Folder, Id) /= R then
               Ok := False;
            end if;
         end;
      end loop;
      Check (Ok, What);
   end Check_Rows;

   procedure Test_Rows is
      Total_K : long;
      Rows    : int;
   begin
      Rows := Mail_Boxes.Open (Folder, Total_K);
      Check (Rows = 3, "Open returns 3 rows");
      Check_Rows (Rows, "Row_Of agrees with Id_Of on every row");
      Mail_Boxes.Sort (Folder, 8, 0);
      Check_Rows (Rows, "Row_Of still agrees after Sort");
   exception
      when Error : others =>
         Check (False, "rows raised "
                & Ada.Exceptions.Exception_Name (Error) & ": "
                & Ada.Exceptions.Exception_Message (Error));
   end Test_Rows;

   procedure Test_Unread is
      Done : Boolean;
   begin
      Check (Mail_Boxes.Unread (Folder) = 2, "Unread counts 2");
      Check (Mail_Boxes.Unread (Folder) = 2, "Unread cached count still 2");
      Write_File (Box & "/new/1700000004.M4P4Q4.host", Message ("four"));
      Check (Mail_Boxes.Unread (Folder) = 3, "Unread sees a new delivery");
      GNAT.OS_Lib.Rename_File
        (Box & "/cur/1700000001.M1P1Q1.host:2,",
         Box & "/cur/1700000001.M1P1Q1.host:2,S", Done);
      Check (Done, "rename for the read flag");
      Check (Mail_Boxes.Unread (Folder) = 2, "Unread sees the read flag");
   exception
      when Error : others =>
         Check (False, "unread raised "
                & Ada.Exceptions.Exception_Name (Error) & ": "
                & Ada.Exceptions.Exception_Message (Error));
   end Test_Unread;

   procedure Test_Forget is
      Total_K : long;
      Rows    : int;
   begin
      Check (Mail_Boxes.Forget (Folder) = 0, "Forget returns 0");
      Rows := Mail_Boxes.Open (Folder, Total_K);
      Check (Rows = 4, "Open after Forget reads 4 rows from disk");
      Check_Rows (Rows, "Row_Of agrees after Forget and reopen");
      Check (Mail_Boxes.Unread (Folder) = 2, "Unread after reopen still 2");
   exception
      when Error : others =>
         Check (False, "forget raised "
                & Ada.Exceptions.Exception_Name (Error) & ": "
                & Ada.Exceptions.Exception_Message (Error));
   end Test_Forget;

   function Cell_Text (Row, Column : int) return String is
      Buf : aliased String (1 .. 512);
      N   : constant int :=
        Mail_Boxes.Cell (Folder, Row, Column, Buf'Address, Buf'Length);
   begin
      return (if N <= 0 then "" else Buf (1 .. Natural (N)));
   end Cell_Text;

   function Row_Of_Subject (Subject : String) return int is
   begin
      for R in 0 .. 255 loop
         exit when Cell_Text (int (R), 8) = "" and then R > 0;
         if Cell_Text (int (R), 8) = Subject then
            return int (R);
         end if;
      end loop;
      return -1;
   end Row_Of_Subject;

   procedure Test_Star is
      Total_K : long;
      Rows    : int;
      Row     : int;
      Star    : constant String :=
        Character'Val (16#E2#) & Character'Val (16#98#) & Character'Val (16#85#);
   begin
      --  A message arriving with the Flagged flag already in its name.
      Write_File (Box & "/cur/1700000005.M5P5Q5.host:2,FS", Message ("five"));
      Check (Mail_Boxes.Forget (Folder) = 0, "star: Forget before reopen");
      Rows := Mail_Boxes.Open (Folder, Total_K);
      Check (Rows = 5, "star: Open returns 5 rows");
      Row := Row_Of_Subject ("five");
      Check (Row >= 0, "star: the starred message is found");
      Check (Cell_Text (Row, 1) = Star, "star: the Flagged flag shows the star");

      --  The columns around the star keep their meaning (renumbering).
      Row := Row_Of_Subject ("two");
      Check (Row >= 0, "star: message two is found");
      Check (Cell_Text (Row, 1) = "", "star: an unstarred message shows no star");
      Check (Cell_Text (Row, 2) = "3", "columns: Priority is column 2");
      Check (Cell_Text (Row, 4) = "", "columns: Label is column 4");
      Check (Cell_Text (Row, 8) = "two", "columns: Subject is column 8");
      Check (Cell_Text (Row, 9) = "", "columns: Junk is column 9");

      --  Toggling renames the file and the cell follows.
      Mail_Boxes.Set_Starred (Folder, Row, 1);
      Check (Dirs.Exists (Box & "/cur/1700000002.M2P2Q2.host:2,FS"),
             "star: Set_Starred renames the file with the F flag");
      Check (Cell_Text (Row, 1) = Star, "star: the cell shows the star at once");
      Mail_Boxes.Set_Starred (Folder, Row, 0);
      Check (Dirs.Exists (Box & "/cur/1700000002.M2P2Q2.host:2,S"),
             "star: clearing renames the file without the F flag");
      Check (Cell_Text (Row, 1) = "", "star: the cell clears at once");

      --  The flag is read back from the name at the next load.
      Mail_Boxes.Set_Starred (Folder, Row, 1);
      Check (Mail_Boxes.Forget (Folder) = 0, "star: Forget after toggling");
      Rows := Mail_Boxes.Open (Folder, Total_K);
      Row := Row_Of_Subject ("two");
      Check (Row >= 0 and then Cell_Text (Row, 1) = Star,
             "star: the star survives a reopen");
   exception
      when Error : others =>
         Check (False, "star raised "
                & Ada.Exceptions.Exception_Name (Error) & ": "
                & Ada.Exceptions.Exception_Message (Error));
   end Test_Star;

begin
   Prepare;
   if Folder >= 0 then
      Test_Rows;
      Test_Unread;
      Test_Forget;
      Test_Star;
   end if;
   if Dirs.Exists (Base) then
      Dirs.Delete_Tree (Base);
   end if;
   if Failures /= 0 then
      Put_Line (Natural'Image (Failures) & " failure(s)");
      Ada.Command_Line.Set_Exit_Status (Ada.Command_Line.Failure);
   else
      Put_Line ("boxes_test: all passed");
   end if;
end Boxes_Test;
