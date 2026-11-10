with Ada.Containers.Indefinite_Hashed_Maps;
with Ada.Containers.Indefinite_Vectors;
with Ada.Directories;
with Ada.Environment_Variables;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with Ada.Strings.Hash;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.Text_IO;
with GNAT.Directory_Operations;
with GNAT.OS_Lib; use GNAT.OS_Lib;
with GNAT.SHA1;

with Mail_Folders;
with Mail_Header;
with Mail_Log;

package body Mail_Junk is

   package Dirs renames Ada.Directories;
   use type Dirs.File_Size;

   LF  : constant Character := Character'Val (10);
   Tab : constant Character := Character'Val (9);

   function Sync (Fd : int) return int
   with Import, Convention => C, External_Name => "fsync";

   function Word_Dir return String is
     (Ada.Environment_Variables.Value ("HOME", "")
      & "/.local/share/GrumpyDove/bogofilter");

   Program : constant GNAT.OS_Lib.String_Access := Locate_Exec_On_Path ("bogofilter");

   function Available return int is (if Program = null then 0 else 1);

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

   --  Runs bogofilter with Args, its messages going to Dir/Log. Returns its
   --  exit code, or -1 if it could not run; what it said is logged when the
   --  code is not 0.
   function Run (Args : Argument_List; Log : String) return Integer is
      Path : constant String := Word_Dir & "/" & Log;
      Fd   : File_Descriptor;
      Code : Integer := -1;
   begin
      if Program = null then
         return -1;
      end if;
      Fd := Create_File (Path, Binary);
      if Fd = Invalid_FD then
         Mail_Log.Write ("ERR junk: cannot write " & Path);
         return -1;
      end if;
      Spawn (Program.all, Args, Fd, Code, Err_To_Out => True);
      Close (Fd);
      if Code /= 0 then
         Mail_Log.Write ("ERR junk: bogofilter " & Trimmed (Code'Image) & ": "
                         & Clean (Read_File (Path, 300)));
      end if;
      return Code;
   end Run;

   procedure Free_All (Args : in out Argument_List) is
   begin
      for A of Args loop
         Free (A);
      end loop;
   end Free_All;

   --  0.99 for 99: the cutoff as bogofilter takes it.
   function Fraction (Cutoff : Positive) return String is
     (if Cutoff >= 100 then "1.00"
      elsif Cutoff < 10 then "0.0" & Trimmed (Cutoff'Image)
      else "0." & Trimmed (Cutoff'Image));

   function Score (From, Into : String; Cutoff : Positive) return Boolean is
      Args : Argument_List :=
        [new String'("-C"), new String'("-d"), new String'(Word_Dir),
         new String'("-o"), new String'(Fraction (Cutoff) & ",0"),
         new String'("-p"), new String'("-e"), new String'("-I"),
         new String'(From), new String'("-O"), new String'(Into)];
      Code : Integer;
      Done : Boolean;
      Ok   : Boolean := False;
   begin
      if Program = null or else not Is_Regular_File (Word_Dir & "/wordlist.db")
      then
         Free_All (Args);
         return False;  -- nothing learnt yet: no score to give
      end if;
      Code := Run (Args, "score.out");
      Free_All (Args);
      if Code = 0 and then Is_Regular_File (Into)
        and then Dirs.Size (Into) >= Dirs.Size (From)
      then
         declare
            Fd : constant File_Descriptor := Open_Read (Into, Binary);
         begin
            if Fd /= Invalid_FD then
               Ok := Sync (int (Fd)) = 0;
               Close (Fd);
            end if;
         end;
      end if;
      if not Ok then
         Delete_File (Into, Done);
      end if;
      return Ok;
   exception
      when Error : others =>
         Mail_Log.Write ("ERR junk: score " & From & ": "
                         & Ada.Exceptions.Exception_Message (Error));
         Delete_File (Into, Done);
         return False;
   end Score;

   ---------------
   -- Training --
   ---------------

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

   procedure Problem (What : String) is
   begin
      Mail_Log.Write ("ERR junk: " & What);
      Channel.Put ("!" & Tab & Clean (What));
   end Problem;

   --  What each message was learnt as, 'S' or 'H', by its key. The file holds
   --  one line per lesson, "S<TAB>key"; a later line overrides an earlier one.
   package Lesson_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (Key_Type => String, Element_Type => Character, Hash => Ada.Strings.Hash,
      Equivalent_Keys => "=");

   package Text_Vectors is new Ada.Containers.Indefinite_Vectors
     (Positive, String);

   function Lessons_Path return String is (Word_Dir & "/learnt");

   procedure Read_Lessons (Map : out Lesson_Maps.Map) is
      Data : constant String := Read_File (Lessons_Path);
      I    : Positive := Data'First;
   begin
      Map.Clear;
      while I <= Data'Last loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (Data (I .. Data'Last), [1 => LF]);
         begin
            exit when Stop = 0;  -- a torn last line is not taken
            if Stop - I > 2 and then Data (I) in 'S' | 'H'
              and then Data (I + 1) = Tab
            then
               Map.Include (Data (I + 2 .. Stop - 1), Data (I));
            end if;
            I := Stop + 1;
         end;
      end loop;
   end Read_Lessons;

   procedure Note_Lessons (Kind : Character; Keys : Text_Vectors.Vector) is
      use Ada.Text_IO;
      File : File_Type;
   begin
      if Dirs.Exists (Lessons_Path) then
         Open (File, Append_File, Lessons_Path);
      else
         Create (File, Out_File, Lessons_Path);
      end if;
      for K of Keys loop
         Put_Line (File, Kind & Tab & K);
      end loop;
      Close (File);
   end Note_Lessons;

   --  The Message-ID, or else a digest of what follows the header, which
   --  X-Bogosity never changes.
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
            Cut := Ada.Strings.Fixed.Index
              (Whole, Character'Val (13) & LF & Character'Val (13) & LF);
         end if;
         return "sha1:" & GNAT.SHA1.Digest
           (if Cut = 0 then Whole else Whole (Cut .. Whole'Last));
      end;
   end Key_Of;

   function Is_Seen (File : String) return Boolean is
      Mark : constant Natural := Ada.Strings.Fixed.Index (File, ":2,");
   begin
      return Mark > 0
        and then Ada.Strings.Fixed.Index (File (Mark + 3 .. File'Last), "S") > 0;
   end Is_Seen;

   --  Files to teach with one bogofilter option, and their keys.
   type Batch is record
      Files, Keys : Text_Vectors.Vector;
   end record;

   Per_Run : constant := 200;  -- files on one command line

   --  Teaches Lesson ("-s", "-Ns", "-n", "-Sn") from B; Kind is what the
   --  messages are now. Returns how many were learnt.
   function Teach (B : Batch; Lesson : String; Kind : Character;
                   Map : in out Lesson_Maps.Map) return Natural
   is
      Count : Natural := 0;
      First : Positive := 1;
   begin
      while First <= Natural (B.Files.Length) and then not Channel.Stopped loop
         declare
            Last : constant Natural :=
              Natural'Min (First + Per_Run - 1, Natural (B.Files.Length));
            Args : Argument_List (1 .. 6 + Last - First);
            Done : Text_Vectors.Vector;
         begin
            Args (1) := new String'("-C");
            Args (2) := new String'("-d");
            Args (3) := new String'(Word_Dir);
            Args (4) := new String'(Lesson);
            Args (5) := new String'("-B");
            for I in First .. Last loop
               Args (6 + I - First) := new String'(B.Files (I));
            end loop;
            if Run (Args, "train.out") = 0 then
               for I in First .. Last loop
                  Done.Append (B.Keys (I));
                  Map.Include (B.Keys (I), Kind);
               end loop;
               Note_Lessons (Kind, Done);
               Count := Count + (Last - First + 1);
            else
               Problem ("bogofilter " & Lesson & " failed: see the log");
            end if;
            Free_All (Args);
            First := Last + 1;
         end;
      end loop;
      return Count;
   end Teach;

   procedure Learn (Work : String) is
      Map : Lesson_Maps.Map;
      To_Spam, Ham_To_Spam, To_Ham, Spam_To_Ham : Batch;
      Seen : Lesson_Maps.Map;  -- the keys met in this run, so each goes once

      procedure Add (B : in out Batch; Path, Key : String; Kind : Character) is
      begin
         B.Files.Append (Path);
         B.Keys.Append (Key);
         Seen.Include (Key, Kind);
      end Add;

      procedure Look (Kind : Character; Dir : String) is
         use GNAT.Directory_Operations;
         Handle : Dir_Type;
         Name   : String (1 .. 1024);
         Last   : Natural;
      begin
         if not Dirs.Exists (Dir) then
            return;
         end if;
         Open (Handle, Dir);
         loop
            Read (Handle, Name, Last);
            exit when Last = 0 or else Channel.Stopped;
            if Name (1) /= '.' then
               declare
                  Path : constant String := Dir & "/" & Name (1 .. Last);
                  Key  : constant String := Key_Of (Path);
                  Was  : constant Character :=
                    (if Map.Contains (Key) then Map (Key) else ' ');
               begin
                  if Seen.Contains (Key) then
                     null;
                  elsif Kind = 'S' then
                     if Was = ' ' then
                        Add (To_Spam, Path, Key, 'S');
                     elsif Was = 'H' then
                        Add (Ham_To_Spam, Path, Key, 'S');
                     end if;
                  elsif Was = 'S' then
                     Add (Spam_To_Ham, Path, Key, 'H');  -- out of Junk by hand
                  elsif Was = ' ' and then Is_Seen (Name (1 .. Last)) then
                     Add (To_Ham, Path, Key, 'H');
                  end if;
               end;
            end if;
         end loop;
         Close (Handle);
      exception
         when Error : others =>
            Problem (Dir & ": " & Ada.Exceptions.Exception_Message (Error));
      end Look;

      I : Positive := Work'First;
      Spam, Ham : Natural := 0;
   begin
      Dirs.Create_Path (Word_Dir);
      Read_Lessons (Map);
      while I <= Work'Last and then not Channel.Stopped loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (Work (I .. Work'Last), [1 => LF]);
            Last : constant Natural := (if Stop = 0 then Work'Last else Stop - 1);
            Line : constant String := Work (I .. Last);
         begin
            if Line'Length > 2 and then Line (Line'First) in 'S' | 'H'
              and then Line (Line'First + 1) = Tab
            then
               Look (Line (Line'First), Line (Line'First + 2 .. Line'Last) & "/cur");
               Look (Line (Line'First), Line (Line'First + 2 .. Line'Last) & "/new");
            elsif Line'Length > 0 then
               Problem ("bad training line");
            end if;
            I := Last + 2;
         end;
      end loop;
      Spam := Teach (To_Spam, "-s", 'S', Map) + Teach (Ham_To_Spam, "-Ns", 'S', Map);
      Ham := Teach (To_Ham, "-n", 'H', Map) + Teach (Spam_To_Ham, "-Sn", 'H', Map);
      Mail_Log.Write ("junk: learnt" & Spam'Image & " spam," & Ham'Image & " ham");
      Channel.Put ("+" & Tab & Trimmed (Spam'Image) & Tab & Trimmed (Ham'Image));
   end Learn;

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
         begin
            Learn (To_String (Current));
         exception
            when Error : others =>
               Problem (Ada.Exceptions.Exception_Information (Error));
         end;
         Current := Null_Unbounded_String;
         Channel.Close;
      end loop;
   end Worker;

   --  The folders become paths here, in the caller's thread: the tree of
   --  folders is not the worker's to read.
   procedure Train (Config : System.Address; Len : int) is
      C     : String (1 .. Natural (Len)) with Import, Address => Config;
      Paths : Unbounded_String;
      I     : Positive := 1;
   begin
      while I <= C'Last loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (C (I .. C'Last), [1 => LF]);
            Last : constant Natural := (if Stop = 0 then C'Last else Stop - 1);
            Line : constant String := C (I .. Last);
         begin
            if Line'Length > 2 and then Line (Line'First) in 'S' | 'H' then
               declare
                  Path : constant String := Mail_Folders.Path_Of
                    (int'Value (Line (Line'First + 2 .. Line'Last)));
               begin
                  if Path /= "" then
                     Append (Paths, Line (Line'First) & Tab & Path & LF);
                  end if;
               end;
            end if;
            I := Last + 2;
         end;
      end loop;
      Worker.Run (To_String (Paths));
   exception
      when others =>
         Channel.Put ("!" & Tab & "the junk training could not start");
   end Train;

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

end Mail_Junk;
