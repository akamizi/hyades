with Ada.Directories;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with GNAT.OS_Lib; use GNAT.OS_Lib;
with GNAT.SHA1;
with Interfaces.C; use Interfaces.C;

with Mail_Filing;
with Mail_Header;
with Mail_Log;
with Mail_Som;

package body Mail_Junk is

   package Dirs renames Ada.Directories;
   use type Dirs.File_Size;

   LF : constant Character := Character'Val (10);
   CR : constant Character := Character'Val (13);

   function Sync (Fd : int) return int
   with Import, Convention => C, External_Name => "fsync";

   function Trimmed (S : String) return String is
     (Ada.Strings.Fixed.Trim (S, Ada.Strings.Both));

   function Clean (S : String) return String is
   begin
      return R : String := S do
         for C of R loop
            if Character'Pos (C) < 32 or else Character'Pos (C) = 127 then
               C := ' ';
            end if;
         end loop;
      end return;
   end Clean;

   --  At most Cap bytes of a file, or "" if it cannot be read.
   function Read_File (Path : String; Cap : Natural := Natural'Last)
      return String
   is
      Fd : constant File_Descriptor := Open_Read (Path, Binary);
   begin
      if Fd = Invalid_FD then
         return "";
      end if;
      declare
         Size : constant Natural :=
           Natural'Min (Natural (File_Length (Fd)), Cap);
         Data : String (1 .. Size);
         Got  : Natural := 0;
         N    : Integer;
      begin
         while Got < Size loop
            N := Read (Fd, Data (Got + 1)'Address, Size - Got);
            exit when N <= 0;
            Got := Got + N;
         end loop;
         Close (Fd);
         return Data (1 .. Got);
      end;
   end Read_File;

   --  The first megabyte of a message is enough to score it; the rest is
   --  copied without being held whole, attachments can be large.
   Scored_Bytes : constant := 1024 * 1024;

   function Score (In_Path, From, Into : String) return Boolean is
      Raw   : constant String := Read_File (From, Scored_Bytes);
      Value : Integer;
      Done  : Boolean;
      Ok    : Boolean := False;
   begin
      if Raw = "" then
         return False;
      end if;
      Value := Mail_Som.Score_File (Mail_Filing.Model_Path (In_Path), Raw);
      if Value < 0 then
         return False;  -- nothing learnt yet: no score to give
      end if;
      declare
         --  The message's own line ends, CRLF or LF.
         First_LF : constant Natural := Ada.Strings.Fixed.Index (Raw, [1 => LF]);
         Ending   : constant String :=
           (if First_LF > Raw'First and then Raw (First_LF - 1) = CR
            then CR & LF else [1 => LF]);
         Line   : constant String := Header & ": " & Trimmed (Value'Image) & Ending;
         Source : constant File_Descriptor := Open_Read (From, Binary);
         Target : constant File_Descriptor := Create_File (Into, Binary);
         Chunk  : String (1 .. 64 * 1024);
         N      : Integer;
      begin
         if Source = Invalid_FD or else Target = Invalid_FD then
            if Source /= Invalid_FD then
               Close (Source);
            end if;
            if Target /= Invalid_FD then
               Close (Target);
            end if;
            Delete_File (Into, Done);
            return False;
         end if;
         Ok := Write (Target, Line'Address, Line'Length) = Line'Length;
         while Ok loop
            N := Read (Source, Chunk'Address, Chunk'Length);
            exit when N <= 0;
            Ok := Write (Target, Chunk'Address, N) = N;
         end loop;
         Ok := Ok and then N = 0 and then Sync (int (Target)) = 0;
         Close (Source);
         Close (Target);
      end;
      if not Ok or else Dirs.Size (Into) < Dirs.Size (From) then
         Delete_File (Into, Done);
         return False;
      end if;
      return True;
   exception
      when Error : others =>
         Mail_Log.Write ("ERR junk: score " & From & ": "
                         & Ada.Exceptions.Exception_Message (Error));
         Delete_File (Into, Done);
         return False;
   end Score;

   --  The Message-ID, or else a digest of what follows the header, which
   --  the junk score never changes.
   function Key_Of (Path : String) return String is
      Head : constant String := Read_File (Path, 64 * 1024);
      Id   : constant String :=
        Clean (Trimmed (Mail_Header.Field (Head, "message-id")));
   begin
      if Id /= "" then
         return Id;
      end if;
      declare
         Whole : constant String := Read_File (Path);
         Cut   : Natural := Ada.Strings.Fixed.Index (Whole, LF & LF);
      begin
         if Cut = 0 then
            Cut := Ada.Strings.Fixed.Index (Whole, CR & LF & CR & LF);
         end if;
         return "sha1:" & GNAT.SHA1.Digest
           (if Cut = 0 then Whole else Whole (Cut .. Whole'Last));
      end;
   end Key_Of;

end Mail_Junk;
