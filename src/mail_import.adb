with Ada.Calendar;
with Ada.Containers.Indefinite_Hashed_Maps;
with Ada.Containers.Indefinite_Vectors;
with Ada.Directories;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with Ada.Strings.Hash;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.Unchecked_Deallocation;
with Interfaces.C.Strings; use Interfaces.C.Strings;
with GNAT.OS_Lib; use GNAT.OS_Lib;

with Mail_Folders;
with Mail_Log;

package body Mail_Import is

   package Dirs renames Ada.Directories;
   use type Dirs.File_Kind;

   LF  : constant Character := Character'Val (10);
   CR  : constant Character := Character'Val (13);
   Tab : constant Character := Character'Val (9);

   --  One import job or one spool take at a time: both use the package's
   --  Count, Skipped and Fresh_Name. The interface thread never waits on
   --  this; a busy gate turns a request away instead.
   protected Gate is
      procedure Try_Import (Got : out Boolean);
      procedure Try_Spool (Got : out Boolean);
      procedure Release;
   private
      Busy : Boolean := False;
   end Gate;

   protected body Gate is
      procedure Try_Import (Got : out Boolean) is
      begin
         Got := not Busy;
         if Got then
            Busy := True;
         end if;
      end Try_Import;

      procedure Try_Spool (Got : out Boolean) is
      begin
         Got := not Busy;
         if Got then
            Busy := True;
         end if;
      end Try_Spool;

      procedure Release is
      begin
         Busy := False;
      end Release;
   end Gate;

   --  True only while the spool holds the gate: its errors go to the log,
   --  not into the import window's lines.
   Spool_Mode : Boolean := False;

   protected Channel is
      procedure Open;
      procedure Close;
      procedure Put (Line : String);
      procedure Take (Cap : Natural; Text : out Unbounded_String;
                      Busy : out Boolean);
      procedure Stop;
      function Stopped return Boolean;
   private
      Lines    : Unbounded_String;
      Running  : Boolean := False;
      Stopping : Boolean := False;
   end Channel;

   protected body Channel is
      procedure Open is
      begin
         Lines := Null_Unbounded_String;
         Running := True;
         Stopping := False;
      end Open;

      procedure Close is
      begin
         Running := False;
      end Close;

      procedure Put (Line : String) is
      begin
         Append (Lines, Line & LF);
      end Put;

      procedure Take (Cap : Natural; Text : out Unbounded_String;
                      Busy : out Boolean)
      is
         Cut : Natural := Natural'Min (Length (Lines), Cap);
      begin
         while Cut > 0 and then Element (Lines, Cut) /= LF loop
            Cut := Cut - 1;
         end loop;
         Text := Unbounded_Slice (Lines, 1, Cut);
         Delete (Lines, 1, Cut);
         Busy := Running or else Length (Lines) > 0;
      end Take;

      procedure Stop is
      begin
         Stopping := True;
      end Stop;

      function Stopped return Boolean is (Stopping);
   end Channel;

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

   procedure Problem (What : String) is
   begin
      Mail_Log.Write ("ERR import: " & What);
      if not Spool_Mode then
         Channel.Put ("!" & Tab & Clean (What));
      end if;
   end Problem;

   function Trimmed (S : String) return String is
     (Ada.Strings.Fixed.Trim (S, Ada.Strings.Both));

   function Starts_With (S, Head : String) return Boolean is
     (S'Length >= Head'Length
      and then S (S'First .. S'First + Head'Length - 1) = Head);

   function Ends_With (S, Tail : String) return Boolean is
     (S'Length >= Tail'Length
      and then S (S'Last - Tail'Length + 1 .. S'Last) = Tail);

   function Lower (S : String) return String is
   begin
      return R : String := S do
         for C of R loop
            if C in 'A' .. 'Z' then
               C := Character'Val (Character'Pos (C) + 32);
            end if;
         end loop;
      end return;
   end Lower;

   --  A name that may be a mailbox or folder here, as Mail_Folders.Safe wants.
   function Sane (Part : String) return String is
      R : String := (if Part'Length > 200
                     then Part (Part'First .. Part'First + 199) else Part);
   begin
      for C of R loop
         if C = '/' or else Character'Pos (C) < 32
           or else Character'Pos (C) = 127
         then
            C := '_';
         end if;
      end loop;
      if R'Length = 0 then
         return "Unnamed";
      elsif Mail_Folders.Safe (R) then
         return R;
      elsif R (R'First) = '.' then
         return Sane ("_" & R (R'First + 1 .. R'Last));
      else
         return Sane (R (R'First .. R'Last - 1) & "_");
      end if;
   end Sane;

   function Taken (Parent, Name : String) return Boolean is
     (Dirs.Exists (Parent & "/" & Name)
      or else Dirs.Exists (Parent & "/" & Name & ".sbd"));

   --  Name, or Name 2, Name 3... the first one free in Parent.
   function Free_Name (Parent, Name : String) return String is
      N : Positive := 2;
   begin
      if not Taken (Parent, Name) then
         return Name;
      end if;
      while Taken (Parent, Name & " " & Trimmed (N'Image)) loop
         N := N + 1;
      end loop;
      return Name & " " & Trimmed (N'Image);
   end Free_Name;

   --  cur last: a directory counts as a mailbox once it has that.
   procedure Make_Box (Dir : String) is
   begin
      Dirs.Create_Path (Dir & "/tmp");
      Dirs.Create_Path (Dir & "/new");
      Dirs.Create_Path (Dir & "/cur");
   end Make_Box;

   Sequence : Natural := 0;  -- only the worker uses it

   function Fresh_Name return String is
      use Ada.Calendar;
   begin
      Sequence := Sequence + 1;
      return "import."
        & Trimmed (Long_Long_Integer'Image
                     (Long_Long_Integer (Clock - Time_Of (2000, 1, 1, 0.0))))
        & "." & Trimmed (Integer'Image (Pid_To_Integer (Current_Process_Id)))
        & "." & Trimmed (Sequence'Image);
   end Fresh_Name;

   Count, Skipped : Natural := 0;  -- of the job running

   procedure Progress (Box_Name : String) is
   begin
      Count := Count + 1;
      if not Spool_Mode and then Count mod 500 = 0 then
         Channel.Put ("#" & Tab & Trimmed (Count'Image) & Tab & Clean (Box_Name));
      end if;
   end Progress;

   --  Maildir wants the flags in ASCII order.
   function Flags (Flagged, Replied, Seen : Boolean) return String is
     ((if Flagged then "F" else "") & (if Replied then "R" else "")
      & (if Seen then "S" else ""));

   ----------------------------------------------------------------- mbox

   --  Writes all of Data, for as long as the system takes short writes.
   function Write_All (Fd : File_Descriptor; Data : String) return Boolean is
      Sent : Natural := 0;
      N    : Integer;
   begin
      while Sent < Data'Length loop
         N := Write (Fd, Data (Data'First + Sent)'Address,
                     Data'Length - Sent);
         if N <= 0 then
            return False;
         end if;
         Sent := Sent + N;
      end loop;
      return True;
   end Write_All;

   --  One message going from an mbox to tmp/, then to cur/ with its flags.
   type Writer is record
      Fd        : File_Descriptor := Invalid_FD;
      Temp      : Unbounded_String;
      Header    : Boolean := True;
      Seen      : Boolean := False;
      Replied   : Boolean := False;
      Flagged   : Boolean := False;
      Gone      : Boolean := False;  -- deleted in Thunderbird, not compacted
      Failed    : Boolean := False;
      Has_State : Boolean := False;
   end record;

   procedure Begin_Message (W : out Writer; Box : String) is
      Temp : constant String := Box & "/tmp/" & Fresh_Name;
   begin
      W := (Temp => To_Unbounded_String (Temp), others => <>);
      W.Fd := Create_File (Temp, Binary);
      if W.Fd = Invalid_FD then
         W.Failed := True;
      end if;
   end Begin_Message;

   function Hex (S : String) return Natural is
      V : Natural := 0;
   begin
      for C of S loop
         case C is
            when '0' .. '9' =>
               V := V * 16 + Character'Pos (C) - Character'Pos ('0');
            when 'a' .. 'f' =>
               V := V * 16 + Character'Pos (C) - Character'Pos ('a') + 10;
            when 'A' .. 'F' =>
               V := V * 16 + Character'Pos (C) - Character'Pos ('A') + 10;
            when others =>
               exit;
         end case;
         exit when V > 16#FFFF#;
      end loop;
      return V;
   end Hex;

   procedure Header_State (W : in out Writer; Line : String) is
      Colon : constant Natural := Ada.Strings.Fixed.Index (Line, ":");
   begin
      if Colon = 0 then
         return;
      end if;
      declare
         Name  : constant String := Lower (Line (Line'First .. Colon - 1));
         Value : constant String := Trimmed (Line (Colon + 1 .. Line'Last));
      begin
         if Name = "x-mozilla-status" then
            declare
               Bits : constant Natural := Hex (Value);
            begin
               W.Has_State := True;
               W.Seen := Bits mod 2 = 1;
               W.Replied := Bits / 2 mod 2 = 1;
               W.Flagged := Bits / 4 mod 2 = 1;
               W.Gone := Bits / 8 mod 2 = 1;
            end;
         elsif Name = "status" then
            W.Has_State := True;
            W.Seen := W.Seen or else Ada.Strings.Fixed.Index (Value, "R") > 0;
         elsif Name = "x-status" then
            W.Replied := W.Replied or else Ada.Strings.Fixed.Index (Value, "A") > 0;
            W.Flagged := W.Flagged or else Ada.Strings.Fixed.Index (Value, "F") > 0;
         end if;
      end;
   end Header_State;

   procedure Put_Line (W : in out Writer; Line : String) is
      Full : constant String := Line & LF;
   begin
      if W.Header then
         if Line'Length = 0 then
            W.Header := False;
         else
            Header_State (W, Line);
         end if;
      end if;
      if not W.Failed and then not Write_All (W.Fd, Full) then
         W.Failed := True;
      end if;
   end Put_Line;

   procedure Finish (W : in out Writer; Box, Box_Name : String;
                     Default_Seen : Boolean)
   is
      Temp : constant String := To_String (W.Temp);
      Done : Boolean;
   begin
      if W.Fd /= Invalid_FD then
         Close (W.Fd);
         W.Fd := Invalid_FD;
      end if;
      if W.Gone then
         Delete_File (Temp, Done);
         return;
      end if;
      if W.Failed then
         Delete_File (Temp, Done);
         Skipped := Skipped + 1;
         Problem ("cannot write a message of " & Box_Name & " in " & Box);
         return;
      end if;
      declare
         Name : constant String :=
           Temp (Temp'First + Box'Length + 5 .. Temp'Last) & ":2,"
           & Flags (W.Flagged, W.Replied,
                    (if W.Has_State then W.Seen else Default_Seen));
      begin
         Rename_File (Temp, Box & "/cur/" & Name, Done);
         if Done then
            Progress (Box_Name);
         else
            Delete_File (Temp, Done);
            Skipped := Skipped + 1;
            Problem ("cannot place a message in " & Box);
         end if;
      end;
   end Finish;

   --  Drops a message that was being read when reading stopped or failed.
   procedure Abort_Writer (W : in out Writer) is
      Temp : constant String := To_String (W.Temp);
      Done : Boolean;
   begin
      if W.Fd /= Invalid_FD then
         Close (W.Fd);
         W.Fd := Invalid_FD;
      end if;
      if Temp'Length > 0 and then Dirs.Exists (Temp) then
         Delete_File (Temp, Done);
      end if;
      W.Temp := Null_Unbounded_String;
      W.Header := True;
      W.Seen := False;
      W.Replied := False;
      W.Flagged := False;
      W.Gone := False;
      W.Failed := False;
      W.Has_State := False;
   end Abort_Writer;

   --  A "From " line as mbox writers put before each message, with a time.
   function Separator (Line : String) return Boolean is
     (Line'Length > 5
      and then Line (Line'First .. Line'First + 4) = "From "
      and then Ada.Strings.Fixed.Index (Line, ":") > 0);

   type Chunk is access String;
   procedure Free is new Ada.Unchecked_Deallocation (String, Chunk);

   --  Default_Seen: for messages with no Status nor X-Mozilla-Status.
   --  Ok is False on a read error or a cancelled read. Input_Fd lets the
   --  spool read through its already locked descriptor; it is not closed.
   procedure Read_Mbox
     (Path, Box, Box_Name : String; Default_Seen : Boolean;
      Ok : out Boolean;
      Input_Fd : File_Descriptor := Invalid_FD)
   is
      Owns_Fd : constant Boolean := Input_Fd = Invalid_FD;
      Fd      : File_Descriptor :=
        (if Owns_Fd then Open_Read (Path, Binary) else Input_Fd);
      Buf        : Chunk := null;
      Carry      : Unbounded_String;
      Prev_Blank : Boolean := True;
      Started    : Boolean := False;
      Stop       : Boolean := False;
      Read_Error : Boolean := False;
      W          : Writer;

      function Cancelled return Boolean is
        (not Spool_Mode and then Channel.Stopped);

      procedure Handle (Raw : String) is
         Line : constant String :=
           (if Raw'Length > 0 and then Raw (Raw'Last) = CR
            then Raw (Raw'First .. Raw'Last - 1) else Raw);
      begin
         if Separator (Line) and then (Prev_Blank or else not Started) then
            if Started then
               Finish (W, Box, Box_Name, Default_Seen);
               Started := False;
            end if;
            Begin_Message (W, Box);
            Started := True;
         elsif Started then
            --  mboxrd: ">From " in a body was "From ", ">>From " was ">From ".
            declare
               At_From : Natural := Line'First;
            begin
               while At_From <= Line'Last and then Line (At_From) = '>' loop
                  At_From := At_From + 1;
               end loop;
               if At_From > Line'First
                 and then Starts_With (Line (At_From .. Line'Last), "From ")
               then
                  Put_Line (W, Line (Line'First + 1 .. Line'Last));
               else
                  Put_Line (W, Line);
               end if;
            end;
         end if;
         Prev_Blank := Line'Length = 0;
      end Handle;

      N : Integer;
   begin
      Ok := False;
      if Fd = Invalid_FD then
         Skipped := Skipped + 1;
         Problem ("cannot read " & Path);
         return;
      end if;
      Buf := new String (1 .. 1_048_576);
      loop
         if Cancelled then
            Stop := True;
            exit;
         end if;
         N := Read (Fd, Buf.all'Address, Buf'Length);
         if N < 0 then
            Read_Error := True;
            exit;
         end if;
         exit when N = 0;
         declare
            I : Positive := 1;
         begin
            for J in 1 .. N loop
               if Cancelled then
                  Stop := True;
                  exit;
               end if;
               if Buf (J) = LF then
                  if Length (Carry) > 0 then
                     Append (Carry, Buf (I .. J - 1));
                     Handle (To_String (Carry));
                     Carry := Null_Unbounded_String;
                  else
                     Handle (Buf (I .. J - 1));
                  end if;
                  I := J + 1;
               end if;
            end loop;
            if I <= N and then not Stop then
               Append (Carry, Buf (I .. N));
            end if;
         end;
         exit when Stop;
      end loop;

      if Stop or else Read_Error then
         if Started then
            Abort_Writer (W);
            Started := False;
         end if;
         if Read_Error then
            Skipped := Skipped + 1;
            Problem ("cannot read " & Path);
         end if;
         Ok := False;
      else
         if Length (Carry) > 0 then
            Handle (To_String (Carry));
         end if;
         if Started then
            Finish (W, Box, Box_Name, Default_Seen);
            Started := False;
         end if;
         Ok := True;
      end if;
      if Owns_Fd and then Fd /= Invalid_FD then
         Close (Fd);
      end if;
      Fd := Invalid_FD;
      if Buf /= null then
         Free (Buf);
         Buf := null;
      end if;
   exception
      when Error : others =>
         Ok := False;
         if Started then
            Abort_Writer (W);
         end if;
         if Owns_Fd and then Fd /= Invalid_FD then
            Close (Fd);
         end if;
         Fd := Invalid_FD;
         if Buf /= null then
            Free (Buf);
            Buf := null;
         end if;
         Skipped := Skipped + 1;
         Problem (Path & ": " & Ada.Exceptions.Exception_Message (Error));
   end Read_Mbox;

   function Looks_Mbox (Path : String) return Boolean is
      Fd   : constant File_Descriptor := Open_Read (Path, Binary);
      Head : String (1 .. 5) := [others => ' '];
      N    : Integer;
   begin
      if Fd = Invalid_FD then
         return False;
      end if;
      N := Read (Fd, Head'Address, Head'Length);
      Close (Fd);
      return N = 0 or else (N = 5 and then Head = "From ");
   end Looks_Mbox;

   procedure Mbox_Box (Source, Parent, Name : String; Default_Seen : Boolean)
   is
      Free_As : constant String := Free_Name (Parent, Sane (Name));
      Box     : constant String := Parent & "/" & Free_As;
      Before  : constant Natural := Count;
   begin
      Make_Box (Box);
      declare
         Ok : Boolean;
      begin
         Read_Mbox (Source, Box, Free_As, Default_Seen, Ok);
      end;
      Channel.Put ("+" & Tab & Clean (Free_As) & Tab
                   & Trimmed (Natural'Image (Count - Before)));
   end Mbox_Box;

   package Name_Lists is new Ada.Containers.Indefinite_Vectors (Positive, String);
   package Name_Sorting is new Name_Lists.Generic_Sorting;

   function Entries (Dir : String; Kind : Dirs.File_Kind) return Name_Lists.Vector is
      Found  : Name_Lists.Vector;
      Search : Dirs.Search_Type;
      Item   : Dirs.Directory_Entry_Type;
   begin
      Dirs.Start_Search
        (Search, Dir, "",
         [Dirs.Directory     => Kind = Dirs.Directory,
          Dirs.Ordinary_File => Kind = Dirs.Ordinary_File,
          Dirs.Special_File  => False]);
      while Dirs.More_Entries (Search) loop
         Dirs.Get_Next_Entry (Search, Item);
         declare
            Simple : constant String := Dirs.Simple_Name (Item);
         begin
            if Simple /= "." and then Simple /= ".." then
               Found.Append (Simple);
            end if;
         end;
      end loop;
      Dirs.End_Search (Search);
      Name_Sorting.Sort (Found);
      return Found;
   end Entries;

   ------------------------------------------------------------ Thunderbird

   function Not_Mail (Name : String) return Boolean is
     (Name (Name'First) = '.'
      or else Ends_With (Lower (Name), ".msf")
      or else Ends_With (Lower (Name), ".dat")
      or else Ends_With (Lower (Name), ".html")
      or else Ends_With (Lower (Name), ".json")
      or else Ends_With (Lower (Name), ".sqlite")
      or else Ends_With (Lower (Name), ".js")
      or else Ends_With (Lower (Name), ".txt")
      or else Ends_With (Lower (Name), ".mab")
      or else Ends_With (Lower (Name), ".log"));

   --  Into is the directory the mailboxes go in, a folder's X.sbd.
   procedure Thunderbird (Source, Into : String) is
      Files : constant Name_Lists.Vector := Entries (Source, Dirs.Ordinary_File);
      Trees : constant Name_Lists.Vector := Entries (Source, Dirs.Directory);
   begin
      for File of Files loop
         exit when Channel.Stopped;
         if not Not_Mail (File) and then Looks_Mbox (Source & "/" & File) then
            declare
               As : constant String := Free_Name (Into, Sane (File));
            begin
               Make_Box (Into & "/" & As);
               declare
                  Before : constant Natural := Count;
               begin
                  declare
                     Ok : Boolean;
                  begin
                     Read_Mbox (Source & "/" & File, Into & "/" & As, As,
                                False, Ok);
                  end;
                  Channel.Put ("+" & Tab & Clean (As) & Tab
                               & Trimmed (Natural'Image (Count - Before)));
               end;
               if Dirs.Exists (Source & "/" & File & ".sbd") then
                  Dirs.Create_Path (Into & "/" & As & ".sbd");
                  Thunderbird (Source & "/" & File & ".sbd",
                               Into & "/" & As & ".sbd");
               end if;
            end;
         end if;
      end loop;
      --  A folder with no mailbox of the same name: only a folder here too.
      for Tree of Trees loop
         exit when Channel.Stopped;
         if Ends_With (Tree, ".sbd") and then Tree'Length > 4 then
            declare
               Stem : constant String := Tree (Tree'First .. Tree'Last - 4);
            begin
               if not Files.Contains (Stem) then
                  declare
                     As : constant String := Free_Name (Into, Sane (Stem));
                  begin
                     Dirs.Create_Path (Into & "/" & As & ".sbd");
                     Thunderbird (Source & "/" & Tree, Into & "/" & As & ".sbd");
                  end;
               end if;
            end;
         end if;
      end loop;
   end Thunderbird;

   ---------------------------------------------------------------- Eudora

   package Name_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (String, String, Ada.Strings.Hash, "=");

   --  descmap.pce: "Shown name,file name,type,flag" per line.
   function Eudora_Names (Dir : String) return Name_Maps.Map is
      Names : Name_Maps.Map;
      Path  : constant String := Dir & "/descmap.pce";
   begin
      if not Dirs.Exists (Path) then
         return Names;
      end if;
      declare
         Fd   : constant File_Descriptor := Open_Read (Path, Binary);
         Size : constant Natural :=
           (if Fd = Invalid_FD then 0
            else Natural'Min (Natural (File_Length (Fd)), 4_000_000));
         Text : String (1 .. Size);
         N    : Integer := 0;
         I    : Positive := 1;
      begin
         if Fd = Invalid_FD then
            return Names;
         end if;
         N := Read (Fd, Text'Address, Size);
         Close (Fd);
         if N < Size then
            Problem ("cannot read " & Path & ": mailboxes keep their file names");
         end if;
         while I <= N loop
            declare
               Stop  : Natural := Ada.Strings.Fixed.Index (Text (I .. N), [1 => LF]);
               Last  : Natural;
            begin
               if Stop = 0 then
                  Stop := N + 1;
               end if;
               Last := Stop - 1;
               if Last >= I and then Text (Last) = CR then
                  Last := Last - 1;
               end if;
               declare
                  Line  : constant String := Text (I .. Last);
                  One   : constant Natural := Ada.Strings.Fixed.Index (Line, ",");
                  Two   : constant Natural :=
                    (if One = 0 then 0
                     else Ada.Strings.Fixed.Index (Line (One + 1 .. Line'Last), ","));
               begin
                  if One > Line'First and then Two > One + 1 then
                     Names.Include (Lower (Line (One + 1 .. Two - 1)),
                                    Line (Line'First .. One - 1));
                  end if;
               end;
               I := Stop + 1;
            end;
         end loop;
      end;
      return Names;
   end Eudora_Names;

   procedure Eudora (Source, Into : String) is
      Names : constant Name_Maps.Map := Eudora_Names (Source);

      function Shown (File, Stem : String) return String is
        (if Names.Contains (Lower (File)) then Names.Element (Lower (File))
         else Stem);
   begin
      for File of Entries (Source, Dirs.Ordinary_File) loop
         exit when Channel.Stopped;
         if Ends_With (Lower (File), ".mbx") and then File'Length > 4 then
            --  Eudora kept the read state in its .toc, not in the mailbox.
            Mbox_Box (Source & "/" & File, Into,
                      Shown (File, File (File'First .. File'Last - 4)), True);
         end if;
      end loop;
      for Tree of Entries (Source, Dirs.Directory) loop
         exit when Channel.Stopped;
         if Ends_With (Lower (Tree), ".fol") and then Tree'Length > 4 then
            declare
               As : constant String :=
                 Free_Name (Into, Sane (Shown (Tree, Tree (Tree'First .. Tree'Last - 4))));
            begin
               Dirs.Create_Path (Into & "/" & As & ".sbd");
               Eudora (Source & "/" & Tree, Into & "/" & As & ".sbd");
            end;
         end if;
      end loop;
   end Eudora;

   --------------------------------------------------------------- Maildir

   procedure Copy_File (From, Box, Box_Name, Flag_Text : String) is
      Src  : constant File_Descriptor := Open_Read (From, Binary);
      Temp : constant String := Box & "/tmp/" & Fresh_Name;
      Dst  : File_Descriptor;
      Buf  : Chunk;
      N    : Integer;
      Ok   : Boolean := True;
      Done : Boolean;
   begin
      if Src = Invalid_FD then
         Skipped := Skipped + 1;
         Problem ("cannot read " & From);
         return;
      end if;
      Dst := Create_File (Temp, Binary);
      if Dst = Invalid_FD then
         Close (Src);
         Skipped := Skipped + 1;
         Problem ("cannot create " & Temp);
         return;
      end if;
      Buf := new String (1 .. 1_048_576);
      loop
         N := Read (Src, Buf.all'Address, Buf'Length);
         if N < 0 then
            Ok := False;
            exit;
         end if;
         exit when N = 0;
         if not Write_All (Dst, Buf (1 .. N)) then
            Ok := False;
            exit;
         end if;
      end loop;
      Free (Buf);
      Close (Src);
      Close (Dst);
      if Ok then
         Rename_File
           (Temp, Box & "/cur/" & Temp (Temp'First + Box'Length + 5 .. Temp'Last)
                  & ":2," & Flag_Text, Ok);
      end if;
      if Ok then
         Progress (Box_Name);
      else
         Delete_File (Temp, Done);
         Skipped := Skipped + 1;
         Problem ("cannot copy " & From);
      end if;
   end Copy_File;

   --  Only the flags we know, in order.
   function Kept_Flags (File : String) return String is
      Mark : constant Natural := Ada.Strings.Fixed.Index (File, ":2,");
      Old  : constant String :=
        (if Mark = 0 then "" else File (Mark + 3 .. File'Last));
   begin
      return Flags (Ada.Strings.Fixed.Index (Old, "F") > 0,
                    Ada.Strings.Fixed.Index (Old, "R") > 0,
                    Ada.Strings.Fixed.Index (Old, "S") > 0);
   end Kept_Flags;

   --  One Maildir, then its Maildir++ subfolders (.Name) or plain ones.
   procedure Maildir (Source, Parent, Name : String) is
      As     : constant String := Free_Name (Parent, Sane (Name));
      Box    : constant String := Parent & "/" & As;
      Before : constant Natural := Count;
      Tree   : constant String := Box & ".sbd";
   begin
      if Dirs.Exists (Source & "/cur") then
         Make_Box (Box);
         for File of Entries (Source & "/cur", Dirs.Ordinary_File) loop
            exit when Channel.Stopped;
            Copy_File (Source & "/cur/" & File, Box, As, Kept_Flags (File));
         end loop;
         if Dirs.Exists (Source & "/new") then
            for File of Entries (Source & "/new", Dirs.Ordinary_File) loop
               exit when Channel.Stopped;
               Copy_File (Source & "/new/" & File, Box, As, "");
            end loop;
         end if;
         Channel.Put ("+" & Tab & Clean (As) & Tab
                      & Trimmed (Natural'Image (Count - Before)));
      end if;
      for Sub of Entries (Source, Dirs.Directory) loop
         exit when Channel.Stopped;
         if Sub /= "cur" and then Sub /= "new" and then Sub /= "tmp"
           and then Dirs.Exists (Source & "/" & Sub & "/cur")
         then
            Dirs.Create_Path (Tree);
            Maildir (Source & "/" & Sub, Tree,
                     (if Sub (Sub'First) = '.' and then Sub'Length > 1
                      then Sub (Sub'First + 1 .. Sub'Last) else Sub));
         end if;
      end loop;
   end Maildir;

   ----------------------------------------------------------------- jobs

   procedure Job (Kind : Character; Source, Destination : String) is
      Base : Unbounded_String := To_Unbounded_String (Mail_Folders.Root & "/Local");
      I    : Positive := Destination'First;
      Last : Unbounded_String;
   begin
      Count := 0;
      Skipped := 0;
      --  Every name but the last is a folder on the way.
      loop
         declare
            Slash : constant Natural :=
              Ada.Strings.Fixed.Index (Destination (I .. Destination'Last), "/");
         begin
            if Slash = 0 then
               Last := To_Unbounded_String (Sane (Destination (I .. Destination'Last)));
               exit;
            end if;
            Append (Base, "/" & Sane (Destination (I .. Slash - 1)) & ".sbd");
            I := Slash + 1;
         end;
      end loop;
      Dirs.Create_Path (To_String (Base));
      declare
         Parent : constant String := To_String (Base);
         Name   : constant String := To_String (Last);
      begin
         Mail_Log.Write ("import " & Kind & " " & Source & " -> " & Parent & "/" & Name);
         case Kind is
            when 'T' | 'E' =>
               declare
                  Top : constant String :=
                    Parent & "/" & Free_Name (Parent, Name) & ".sbd";
               begin
                  Dirs.Create_Path (Top);
                  if Kind = 'T' then
                     Thunderbird (Source, Top);
                  else
                     Eudora (Source, Top);
                  end if;
               end;
            when 'M' =>
               Mbox_Box (Source, Parent, Name, False);
            when 'D' =>
               Maildir (Source, Parent, Name);
            when others =>
               Problem ("unknown kind of import " & Kind);
         end case;
      end;
      Mail_Log.Write ("import done: " & Trimmed (Count'Image) & " messages, "
                      & Trimmed (Skipped'Image) & " skipped");
      Channel.Put ("=" & Tab & Trimmed (Count'Image) & Tab & Trimmed (Skipped'Image));
   exception
      when Error : others =>
         Problem (Source & ": " & Ada.Exceptions.Exception_Message (Error));
         Channel.Put ("=" & Tab & Trimmed (Count'Image) & Tab & Trimmed (Skipped'Image));
   end Job;

   --  Lines as long as a mail's may be held while read.
   task Worker with Storage_Size => 64 * 1024 * 1024 is
      entry Run (Config : String);
   end Worker;

   task body Worker is
      Current : Unbounded_String;
   begin
      loop
         select
            accept Run (Config : String) do
               Current := To_Unbounded_String (Config);
               Channel.Open;
            end Run;
         or
            terminate;
         end select;
         declare
            Work : constant String := To_String (Current);
            I    : Positive := Work'First;
         begin
            Current := Null_Unbounded_String;
            while I <= Work'Last and then not Channel.Stopped loop
               declare
                  Stop : constant Natural :=
                    Ada.Strings.Fixed.Index (Work (I .. Work'Last), [1 => LF]);
                  Last : constant Natural := (if Stop = 0 then Work'Last else Stop - 1);
                  Line : constant String := Work (I .. Last);
                  One  : constant Natural := Ada.Strings.Fixed.Index (Line, [1 => Tab]);
                  Two  : constant Natural :=
                    (if One = 0 then 0
                     else Ada.Strings.Fixed.Index (Line (One + 1 .. Line'Last), [1 => Tab]));
               begin
                  if One = Line'First + 1 and then Two > One + 1 and then Two < Line'Last then
                     Job (Line (Line'First), Line (One + 1 .. Two - 1),
                          Line (Two + 1 .. Line'Last));
                  elsif Line'Length > 0 then
                     Problem ("bad import line");
                  end if;
                  I := Last + 2;
               end;
            end loop;
         exception
            when Error : others =>
               Problem (Ada.Exceptions.Exception_Information (Error));
         end;
         Channel.Close;
         Gate.Release;
      end loop;
   exception
      when Error : others =>
         Mail_Log.Write ("ERR import: " & Ada.Exceptions.Exception_Information (Error));
         Channel.Close;
         Gate.Release;
   end Worker;

   ----------------------------------------------------------------- spool

   function Spool_Lock (Spool : chars_ptr; Dotlock : access int) return int
   with Import, Convention => C, External_Name => "gd_spool_lock";
   function Spool_Unlock (Spool : chars_ptr; Fd, Dotlock, Empty : int) return int
   with Import, Convention => C, External_Name => "gd_spool_unlock";
   function Spool_Size (Spool : chars_ptr) return Long_Long_Integer
   with Import, Convention => C, External_Name => "gd_spool_size";
   function Sync_Under (Dir : chars_ptr) return int
   with Import, Convention => C, External_Name => "gd_sync_under";

   function Take_Spool (Spool : System.Address; Len : int) return int is
      use type System.Address;
      function Path_Text return String is
      begin
         if Len <= 0 or else Spool = System.Null_Address then
            return "";
         else
            declare
               S : String (1 .. Natural (Len)) with Import, Address => Spool;
            begin
               return S;
            end;
         end if;
      end Path_Text;
      Path       : constant String := Path_Text;
      Box        : constant String := Mail_Folders.Root & "/Local/INBOX";
      Stage      : Unbounded_String := Null_Unbounded_String;
      C_Path     : chars_ptr := Null_Ptr;
      C_Box      : chars_ptr := Null_Ptr;
      Lock       : aliased int := 0;
      Fd         : int := -1;
      Done       : int;
      Got        : Boolean := False;
      Ok         : Boolean := False;
      Owns_Gate  : Boolean := False;
      Keep       : Boolean := False;  -- the spool is empty: files stay
      Placement_Ok : Boolean := True;
      Taken      : int := 0;
      Moved      : Name_Lists.Vector;  -- files now in Box/cur

      procedure Rollback is
         Done_B : Boolean;
      begin
         if not Moved.Is_Empty then
            for I in reverse Moved.First_Index .. Moved.Last_Index loop
               declare
                  File : constant String := Moved.Element (I);
                  Src  : constant String := To_String (Stage) & "/cur/" & File;
                  Dst  : constant String := Box & "/cur/" & File;
               begin
                  Rename_File (Dst, Src, Done_B);
                  if not Done_B then
                     Mail_Log.Write ("ERR spool: cannot put back " & File);
                  end if;
               end;
            end loop;
            Moved.Clear;
         end if;
      end Rollback;

      procedure Clean_Up is
      begin
         if Length (Stage) > 0 and then Dirs.Exists (To_String (Stage)) then
            begin
               Dirs.Delete_Tree (To_String (Stage));
            exception
               when Error : others =>
                  Mail_Log.Write ("ERR spool: staging: "
                                  & Ada.Exceptions.Exception_Message (Error));
            end;
         end if;
         if C_Path /= Null_Ptr then
            Free (C_Path);
            C_Path := Null_Ptr;
         end if;
         if C_Box /= Null_Ptr then
            Free (C_Box);
            C_Box := Null_Ptr;
         end if;
         if Owns_Gate then
            Spool_Mode := False;
            Gate.Release;
            Owns_Gate := False;
         end if;
      end Clean_Up;
   begin
      if Path'Length = 0 then
         return 0;
      end if;
      C_Path := New_String (Path);
      if Spool_Size (C_Path) <= 0 then  -- none, or empty: nothing to lock
         Free (C_Path);
         C_Path := Null_Ptr;
         return 0;
      end if;
      Gate.Try_Spool (Got);
      if not Got then  -- an import is running: next time
         Free (C_Path);
         C_Path := Null_Ptr;
         return -1;
      end if;
      Owns_Gate := True;
      Spool_Mode := True;
      C_Box := New_String (Box);
      Fd := Spool_Lock (C_Path, Lock'Access);
      if Fd < 0 then
         Mail_Log.Write ("spool: " & Path & " is locked, or cannot be opened");
         Fd := -1;
         Clean_Up;
         return -1;
      end if;
      if Spool_Size (C_Path) <= 0 then  -- emptied before we got the lock
         Done := Spool_Unlock (C_Path, Fd, Lock, 0);
         Fd := -1;
         Clean_Up;
         return 0;
      end if;
      Count := 0;
      Skipped := 0;
      loop
         declare
            Candidate : constant String :=
              Mail_Folders.Root & "/Local/.import-spool-" & Fresh_Name;
         begin
            if not Dirs.Exists (Candidate) then
               Stage := To_Unbounded_String (Candidate);
               exit;
            end if;
         end;
      end loop;
      Make_Box (To_String (Stage));
      Read_Mbox (Path, To_String (Stage), "In", False, Ok,
                 File_Descriptor (Fd));
      if Ok and then Skipped = 0 and then Count > 0 then
         Make_Box (Box);
         for File of Entries (To_String (Stage) & "/cur",
                              Dirs.Ordinary_File)
         loop
            declare
               Src    : constant String :=
                 To_String (Stage) & "/cur/" & File;
               Dst    : constant String := Box & "/cur/" & File;
               Done_B : Boolean;
            begin
               if Dirs.Exists (Dst) then
                  Mail_Log.Write ("ERR spool: " & Dst & " already exists");
                  Placement_Ok := False;
                  exit;
               end if;
               Rename_File (Src, Dst, Done_B);
               if not Done_B then
                  Mail_Log.Write ("ERR spool: cannot place " & File);
                  Placement_Ok := False;
                  exit;
               end if;
               Moved.Append (File);
            end;
         end loop;
         if Placement_Ok and then Sync_Under (C_Box) = 0 then
            Mail_Log.Write ("ERR spool: cannot sync " & Box);
            Placement_Ok := False;
         end if;
      else
         Mail_Log.Write ("ERR spool: " & Trimmed (Skipped'Image)
                         & " messages not placed; " & Path
                         & " left as it was");
         Placement_Ok := False;
      end if;

      if Placement_Ok then
         Done := Spool_Unlock (C_Path, Fd, Lock, 1);
         Fd := -1;
         if Done < 0 then
            Mail_Log.Write ("ERR spool: " & Path & " could not be emptied");
            Rollback;
            Taken := -1;
         else
            Keep := True;  -- the spool is empty; the placed files stay
            Taken := int (Count);
            if Done = 0 then
               Mail_Log.Write ("ERR spool: " & Path
                               & " emptied but not flushed");
            else
               Mail_Log.Write ("spool: " & Trimmed (Count'Image)
                               & " messages from " & Path);
            end if;
         end if;
      else
         if not Moved.Is_Empty then
            Rollback;
         end if;
         Done := Spool_Unlock (C_Path, Fd, Lock, 0);  -- let go, as it was
         Fd := -1;
         Taken := -1;
      end if;
      Clean_Up;
      return Taken;
   exception
      when Error : others =>
         Mail_Log.Write ("ERR spool: " & Ada.Exceptions.Exception_Message (Error));
         if not Keep and then not Moved.Is_Empty then
            Rollback;
         end if;
         if Fd >= 0 then
            Done := Spool_Unlock (C_Path, Fd, Lock, 0);  -- left as it was
            Fd := -1;
         end if;
         Clean_Up;
         return -1;
   end Take_Spool;

   procedure Start (Config : System.Address; Len : int) is
      C     : String (1 .. Natural (Len)) with Import, Address => Config;
      Got   : Boolean;
      Owned : Boolean := False;
   begin
      Gate.Try_Import (Got);
      if not Got then
         Channel.Put ("!" & Tab & "an import is already running");
         return;
      end if;
      Owned := True;
      Worker.Run (C);
      Owned := False;
   exception
      when others =>
         if Owned then
            Gate.Release;
         end if;
         Channel.Put ("!" & Tab & "the import could not start");
   end Start;

   function Poll (Buf : System.Address; Cap : int; Running : out int) return int
   is
      Out_Text : String (1 .. Natural (Cap)) with Import, Address => Buf;
      Text     : Unbounded_String;
      Busy     : Boolean;
   begin
      Channel.Take (Natural (Cap), Text, Busy);
      Running := (if Busy then 1 else 0);
      Out_Text (1 .. Length (Text)) := To_String (Text);
      return int (Length (Text));
   exception
      when others =>
         Running := 0;
         return 0;
   end Poll;

   procedure Cancel is
   begin
      Channel.Stop;
   end Cancel;

end Mail_Import;
