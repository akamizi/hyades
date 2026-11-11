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
with Mail_Junk;
with Mail_Log;

package body Mail_Filing is

   package Dirs renames Ada.Directories;

   LF  : constant Character := Character'Val (10);
   Tab : constant Character := Character'Val (9);

   --  Messages learnt each way, at least, before a word list is asked.
   Least : constant := 10;
   --  Messages taught each way, at most, per word list and run: beyond, a
   --  stable part of them, so that a large mailbox costs no more.
   Most : constant := 1000;
   Per_Run : constant := 200;  -- files on one bogofilter command line

   function Root return String is
     (Ada.Environment_Variables.Value ("HOME", "")
      & "/.local/share/GrumpyDove/filing");

   --  A mailbox's word list, named by its Maildir's path.
   function Dir_Of (Mailbox : String) return String is
     (Root & "/" & GNAT.SHA1.Digest (Mailbox));

   Program : constant GNAT.OS_Lib.String_Access := Locate_Exec_On_Path ("bogofilter");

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

   function Read_File (Path : String) return String is
      Fd : constant File_Descriptor := Open_Read (Path, Binary);
   begin
      if Fd = Invalid_FD then
         return "";
      end if;
      declare
         Size : constant Natural := Natural (File_Length (Fd));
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

   procedure Free_All (Args : in out Argument_List) is
   begin
      for A of Args loop
         Free (A);
      end loop;
   end Free_All;

   ---------------
   -- Channel --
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
      Mail_Log.Write ("ERR filing: " & What);
      Channel.Put ("!" & Tab & Clean (What));
   end Problem;

   --  Runs bogofilter with Args, what it writes going to Into. Its exit code,
   --  or -1 if it could not run.
   function Run (Args : Argument_List; Into : String) return Integer is
      Fd   : File_Descriptor;
      Code : Integer := -1;
   begin
      if Program = null then
         return -1;
      end if;
      Fd := Create_File (Into, Binary);
      if Fd = Invalid_FD then
         Problem ("cannot write " & Into);
         return -1;
      end if;
      Spawn (Program.all, Args, Fd, Code, Err_To_Out => True);
      Close (Fd);
      return Code;
   end Run;

   ---------------------
   -- What is where --
   ---------------------

   type Message is record
      Path, Key : Unbounded_String;
   end record;

   package Message_Vectors is new Ada.Containers.Indefinite_Vectors
     (Positive, Message);

   package Text_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (Key_Type => String, Element_Type => String, Hash => Ada.Strings.Hash,
      Equivalent_Keys => "=");

   package Lesson_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (Key_Type => String, Element_Type => Character, Hash => Ada.Strings.Hash,
      Equivalent_Keys => "=");

   --  Keys by file, "maildir/base", the flags aside: reading a message for
   --  its Message-ID is the costly part, so it is done once and kept in
   --  Root/keys, one "file<TAB>key" line each.
   Keys     : Text_Maps.Map;
   New_Keys : Unbounded_String;
   Loaded   : Boolean := False;

   function Keys_Path return String is (Root & "/keys");

   procedure Load_Keys is
      Data : constant String := Read_File (Keys_Path);
      I    : Positive := Data'First;
   begin
      Loaded := True;
      while I <= Data'Last loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (Data (I .. Data'Last), [1 => LF]);
         begin
            exit when Stop = 0;  -- a torn last line is not taken
            declare
               Line : constant String := Data (I .. Stop - 1);
               Cut  : constant Natural :=
                 Ada.Strings.Fixed.Index (Line, [1 => Tab]);
            begin
               if Cut > Line'First and then Cut < Line'Last then
                  Keys.Include (Line (Line'First .. Cut - 1),
                                Line (Cut + 1 .. Line'Last));
               end if;
            end;
            I := Stop + 1;
         end;
      end loop;
   end Load_Keys;

   procedure Save_Keys is
      use Ada.Text_IO;
      File : File_Type;
   begin
      if Length (New_Keys) = 0 then
         return;
      end if;
      if Dirs.Exists (Keys_Path) then
         Open (File, Append_File, Keys_Path);
      else
         Create (File, Out_File, Keys_Path);
      end if;
      Put (File, To_String (New_Keys));
      Close (File);
      New_Keys := Null_Unbounded_String;
   end Save_Keys;

   function Base_Of (Name : String) return String is
      Mark : constant Natural := Ada.Strings.Fixed.Index (Name, ":2,");
   begin
      return (if Mark = 0 then Name else Name (Name'First .. Mark - 1));
   end Base_Of;

   function Is_Seen (Name : String) return Boolean is
      Mark : constant Natural := Ada.Strings.Fixed.Index (Name, ":2,");
   begin
      return Mark > 0
        and then Ada.Strings.Fixed.Index (Name (Mark + 3 .. Name'Last), "S") > 0;
   end Is_Seen;

   function Key_For (Maildir, Dir, Name : String) return String is
      File : constant String := Maildir & "/" & Base_Of (Name);
   begin
      if Keys.Contains (File) then
         return Keys (File);
      end if;
      if not Is_Regular_File (Dir & "/" & Name) then
         return "";  -- moved meanwhile: nothing to remember it by
      end if;
      declare
         Key : constant String := Clean (Mail_Junk.Key_Of (Dir & "/" & Name));
      begin
         Keys.Include (File, Key);
         Append (New_Keys, File & Tab & Key & LF);
         return Key;
      end;
   end Key_For;

   --  The messages of a Maildir; Only_Seen: the read ones alone.
   procedure Gather (Maildir : String; Only_Seen : Boolean;
                     Into : in out Message_Vectors.Vector)
   is
      procedure Look (Dir : String; From_New : Boolean) is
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
            if Name (1) /= '.'
              and then (not Only_Seen
                        or else (not From_New and then Is_Seen (Name (1 .. Last))))
            then
               declare
                  Key : constant String := Key_For (Maildir, Dir, Name (1 .. Last));
               begin
                  if Key /= "" then
                     Into.Append
                       (Message'(Path => To_Unbounded_String (Dir & "/" & Name (1 .. Last)),
                                 Key  => To_Unbounded_String (Key)));
                  end if;
               end;
            end if;
         end loop;
         Close (Handle);
      exception
         when Error : others =>
            Problem (Dir & ": " & Ada.Exceptions.Exception_Message (Error));
      end Look;
   begin
      Look (Maildir & "/cur", False);
      Look (Maildir & "/new", True);
   end Gather;

   --  Whether a message is among the at most Most taken from Total: a stable
   --  choice, by its key, so that each run teaches the same ones again.
   function Taken (Key : String; Total : Natural) return Boolean is
      use type Ada.Containers.Hash_Type;
      Step : constant Natural := Total / Most + 1;
   begin
      return Step = 1
        or else Ada.Strings.Hash (Key) mod Ada.Containers.Hash_Type (Step) = 0;
   end Taken;

   -----------------
   -- Word lists --
   -----------------

   --  A mailbox's lessons: what each message was taught as, "S" (this one)
   --  or "H" (not this one), by its key, in Dir/learnt; a later line wins.
   procedure Read_Lessons (Dir : String; Map : out Lesson_Maps.Map) is
      Data : constant String := Read_File (Dir & "/learnt");
      I    : Positive := Data'First;
   begin
      Map.Clear;
      while I <= Data'Last loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (Data (I .. Data'Last), [1 => LF]);
         begin
            exit when Stop = 0;
            if Stop - I > 2 and then Data (I) in 'S' | 'H'
              and then Data (I + 1) = Tab
            then
               Map.Include (Data (I + 2 .. Stop - 1), Data (I));
            end if;
            I := Stop + 1;
         end;
      end loop;
   end Read_Lessons;

   package Text_Vectors is new Ada.Containers.Indefinite_Vectors
     (Positive, String);

   type Batch is record
      Files, Keys : Text_Vectors.Vector;
   end record;

   --  Teaches Lesson ("-s", "-Ns", "-n", "-Sn") from B to the word list in
   --  Dir, Kind being what the messages are now. How many were learnt.
   function Teach (Dir : String; B : Batch; Lesson : String; Kind : Character;
                   Map : in out Lesson_Maps.Map) return Natural
   is
      use Ada.Text_IO;
      Count : Natural := 0;
      First : Positive := 1;
   begin
      while First <= Natural (B.Files.Length) and then not Channel.Stopped loop
         declare
            Last : constant Natural :=
              Natural'Min (First + Per_Run - 1, Natural (B.Files.Length));
            Args : Argument_List (1 .. 6 + Last - First);
            File : File_Type;
         begin
            Args (1) := new String'("-C");
            Args (2) := new String'("-d");
            Args (3) := new String'(Dir);
            Args (4) := new String'(Lesson);
            Args (5) := new String'("-B");
            for I in First .. Last loop
               Args (6 + I - First) := new String'(B.Files (I));
            end loop;
            if Run (Args, Dir & "/train.out") = 0 then
               if Dirs.Exists (Dir & "/learnt") then
                  Open (File, Append_File, Dir & "/learnt");
               else
                  Create (File, Out_File, Dir & "/learnt");
               end if;
               for I in First .. Last loop
                  Map.Include (B.Keys (I), Kind);
                  Put_Line (File, Kind & Tab & B.Keys (I));
               end loop;
               Close (File);
               Count := Count + (Last - First + 1);
            else
               Problem ("bogofilter " & Lesson & " failed: "
                        & Clean (Read_File (Dir & "/train.out")));
            end if;
            Free_All (Args);
            First := Last + 1;
         end;
      end loop;
      return Count;
   end Teach;

   --  Brings the word list of a mailbox up to date: its own messages are
   --  "this one", Rest' "not this one". How many were learnt.
   function Learn (Mailbox : String; Own, Rest : Message_Vectors.Vector;
                   Mine, Theirs : out Natural) return Natural
   is
      Dir  : constant String := Dir_Of (Mailbox);
      Map  : Lesson_Maps.Map;
      Seen : Lesson_Maps.Map;  -- the keys met in this run, each taught once
      To_S, H_To_S, To_H, S_To_H : Batch;

      procedure Add (B : in out Batch; M : Message; Kind : Character) is
      begin
         B.Files.Append (To_String (M.Path));
         B.Keys.Append (To_String (M.Key));
         Seen.Include (To_String (M.Key), Kind);
      end Add;

      Count : Natural := 0;
   begin
      Dirs.Create_Path (Dir);
      Read_Lessons (Dir, Map);
      for M of Own loop
         declare
            K   : constant String := To_String (M.Key);
            Was : constant Character := (if Map.Contains (K) then Map (K) else ' ');
         begin
            if not Seen.Contains (K) and then Taken (K, Natural (Own.Length)) then
               if Was = ' ' then
                  Add (To_S, M, 'S');
               elsif Was = 'H' then
                  Add (H_To_S, M, 'S');  -- moved in by hand
               else
                  Seen.Include (K, 'S');
               end if;
            end if;
         end;
      end loop;
      for M of Rest loop
         declare
            K   : constant String := To_String (M.Key);
            Was : constant Character := (if Map.Contains (K) then Map (K) else ' ');
         begin
            if not Seen.Contains (K) and then Taken (K, Natural (Rest.Length))
            then
               if Was = ' ' then
                  Add (To_H, M, 'H');
               elsif Was = 'S' then
                  Add (S_To_H, M, 'H');  -- moved out by hand
               else
                  Seen.Include (K, 'H');
               end if;
            end if;
         end;
      end loop;
      Count := Teach (Dir, To_S, "-s", 'S', Map) + Teach (Dir, H_To_S, "-Ns", 'S', Map)
        + Teach (Dir, To_H, "-n", 'H', Map) + Teach (Dir, S_To_H, "-Sn", 'H', Map);
      Mine := 0;
      Theirs := 0;
      for C in Map.Iterate loop
         if Lesson_Maps.Element (C) = 'S' then
            Mine := Mine + 1;
         else
            Theirs := Theirs + 1;
         end if;
      end loop;
      return Count;
   end Learn;

   -------------
   -- Filing --
   -------------

   type Box is record
      Folder  : Unbounded_String;  -- its number, as the interface knows it
      Path    : Unbounded_String;
      Ready   : Boolean := False;  -- learnt enough to be asked
   end record;

   package Box_Vectors is new Ada.Containers.Indefinite_Vectors (Positive, Box);

   type Asked is record
      Folder, Id, Path : Unbounded_String;
      Claims           : Natural := 0;   -- mailboxes that took it
      Unsure           : Boolean := False;
      Target           : Unbounded_String;
   end record;

   package Asked_Vectors is new Ada.Containers.Indefinite_Vectors
     (Positive, Asked);

   package Index_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (Key_Type => String, Element_Type => Positive, Hash => Ada.Strings.Hash,
      Equivalent_Keys => "=");

   --  The lines of "bogofilter -T -B": a path, then its verdict letter and
   --  score, parted by spaces; a path may hold spaces, so it is read from the
   --  end. Folder claims the messages it calls spam, "this one".
   procedure Verdicts (Out_Text : String; Where : Index_Maps.Map;
                       Messages : in out Asked_Vectors.Vector; Folder : String)
   is
      I : Positive := Out_Text'First;
   begin
      while I <= Out_Text'Last loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (Out_Text (I .. Out_Text'Last), [1 => LF]);
            Last : constant Natural := (if Stop = 0 then Out_Text'Last else Stop - 1);
            Line : constant String := Out_Text (I .. Last);
            S2   : constant Natural :=
              Ada.Strings.Fixed.Index (Line, " ", Ada.Strings.Backward);
            S1   : constant Natural :=
              (if S2 > Line'First
               then Ada.Strings.Fixed.Index
                 (Line (Line'First .. S2 - 1), " ", Ada.Strings.Backward)
               else 0);
         begin
            if S1 > Line'First and then S2 = S1 + 2
              and then Where.Contains (Line (Line'First .. S1 - 1))
            then
               declare
                  M : Asked renames
                    Messages.Reference (Where (Line (Line'First .. S1 - 1)));
               begin
                  if Line (S1 + 1) = 'S' then
                     M.Claims := M.Claims + 1;
                     M.Target := To_Unbounded_String (Folder);
                  elsif Line (S1 + 1) = 'U' then
                     M.Unsure := True;
                  end if;
               end;
            end if;
            exit when Stop = 0;
            I := Stop + 1;
         end;
      end loop;
   end Verdicts;

   procedure File_Messages (Boxes : Box_Vectors.Vector;
                            Messages : in out Asked_Vectors.Vector)
   is
      Where : Index_Maps.Map;
      Total : constant Natural := Natural (Messages.Length);
   begin
      if Total = 0 then
         return;
      end if;
      for K in 1 .. Total loop
         Where.Include (To_String (Messages (K).Path), K);
      end loop;
      for B of Boxes loop
         exit when Channel.Stopped;
         if B.Ready then
            declare
               Dir   : constant String := Dir_Of (To_String (B.Path));
               First : Positive := 1;
            begin
               while First <= Total and then not Channel.Stopped loop
                  declare
                     Last : constant Natural :=
                       Natural'Min (First + Per_Run - 1, Total);
                     Args : Argument_List (1 .. 10 + Last - First);
                     Code : Integer;
                  begin
                     Args (1) := new String'("-C");
                     Args (2) := new String'("-d");
                     Args (3) := new String'(Dir);
                     Args (4) := new String'("-o");
                     Args (5) := new String'("0.99,0.45");  -- this one, not this one
                     --  robs 1, not 0.0178: a word met in a message or two
                     --  weighs next to nothing, so that a message known by a
                     --  word or two is unsure, never filed on so little.
                     Args (6) := new String'("-m");
                     Args (7) := new String'("0.375,1,0.52");
                     Args (8) := new String'("-T");
                     Args (9) := new String'("-B");
                     for K in First .. Last loop
                        Args (10 + K - First) := new String'(To_String (Messages (K).Path));
                     end loop;
                     Code := Run (Args, Dir & "/score.out");
                     Free_All (Args);
                     if Code in 0 .. 2 then
                        Verdicts (Read_File (Dir & "/score.out"), Where, Messages,
                                  To_String (B.Folder));
                     else
                        Problem ("bogofilter could not score for " & To_String (B.Path)
                                 & ": " & Clean (Read_File (Dir & "/score.out")));
                     end if;
                     First := Last + 1;
                  end;
               end loop;
            end;
         end if;
      end loop;
      for M of Messages loop
         if M.Claims = 1 and then not M.Unsure then
            Channel.Put ("=" & Tab & To_String (M.Folder) & Tab & To_String (M.Id)
                         & Tab & To_String (M.Target));
         else
            Channel.Put ("?" & Tab & To_String (M.Folder) & Tab & To_String (M.Id));
         end if;
      end loop;
   end File_Messages;

   --  One account: its word lists brought up to date, then its messages filed.
   procedure Account (Boxes : in out Box_Vectors.Vector; In_Path : String;
                      Messages : in out Asked_Vectors.Vector)
   is
      type Content is array (Positive range <>) of Message_Vectors.Vector;
      Held  : Content (1 .. Natural (Boxes.Length));
      Inbox : Message_Vectors.Vector;
      Learnt : Natural := 0;
   begin
      for K in Held'Range loop
         Gather (To_String (Boxes (K).Path), False, Held (K));
      end loop;
      if In_Path /= "" then
         Gather (In_Path, True, Inbox);
      end if;
      Save_Keys;
      for K in Held'Range loop
         exit when Channel.Stopped;
         declare
            Rest : Message_Vectors.Vector := Inbox;
            Mine, Theirs : Natural;
         begin
            for J in Held'Range loop
               if J /= K then
                  Rest.Append (Held (J));
               end if;
            end loop;
            Learnt := Learnt + Learn (To_String (Boxes (K).Path), Held (K), Rest,
                                      Mine, Theirs);
            Boxes (K).Ready := Mine >= Least and then Theirs >= Least;
         end;
      end loop;
      if Learnt > 0 then
         Mail_Log.Write ("filing: learnt" & Learnt'Image);
         Channel.Put ("+" & Tab & Trimmed (Learnt'Image));
      end if;
      File_Messages (Boxes, Messages);
   end Account;

   procedure Work (Config : String) is
      Boxes    : Box_Vectors.Vector;
      Messages : Asked_Vectors.Vector;
      In_Path  : Unbounded_String;
      Begun    : Boolean := False;
      I        : Positive := Config'First;

      procedure Finish is
      begin
         if Begun then
            Account (Boxes, To_String (In_Path), Messages);
         end if;
         Boxes.Clear;
         Messages.Clear;
         In_Path := Null_Unbounded_String;
      end Finish;

      --  The Count-th tab-separated field of Line.
      function Field (Line : String; Count : Positive) return String is
         First : Positive := Line'First;
      begin
         for N in 1 .. Count loop
            declare
               Cut : constant Natural :=
                 Ada.Strings.Fixed.Index (Line (First .. Line'Last), [1 => Tab]);
            begin
               if N = Count then
                  return (if Cut = 0 then Line (First .. Line'Last)
                          else Line (First .. Cut - 1));
               end if;
               if Cut = 0 then
                  return "";
               end if;
               First := Cut + 1;
            end;
         end loop;
         return "";
      end Field;
   begin
      if not Loaded then
         Load_Keys;
      end if;
      while I <= Config'Last and then not Channel.Stopped loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (Config (I .. Config'Last), [1 => LF]);
            Last : constant Natural := (if Stop = 0 then Config'Last else Stop - 1);
            Line : constant String := Config (I .. Last);
         begin
            if Line = "A" then
               Finish;
               Begun := True;
            elsif Line'Length > 2 and then Line (Line'First) = 'F' then
               Boxes.Append (Box'(Folder => To_Unbounded_String (Field (Line, 2)),
                              Path   => To_Unbounded_String (Field (Line, 3)),
                              Ready  => False));
            elsif Line'Length > 2 and then Line (Line'First) = 'I' then
               In_Path := To_Unbounded_String (Field (Line, 3));
            elsif Line'Length > 2 and then Line (Line'First) = 'C' then
               Messages.Append (Asked'(Folder => To_Unbounded_String (Field (Line, 2)),
                                 Id     => To_Unbounded_String (Field (Line, 3)),
                                 Path   => To_Unbounded_String (Field (Line, 4)),
                                 others => <>));
            end if;
            I := Last + 2;
         end;
      end loop;
      Finish;
   end Work;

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
            Dirs.Create_Path (Root);
            Work (To_String (Current));
         exception
            when Error : others =>
               Problem (Ada.Exceptions.Exception_Information (Error));
         end;
         Current := Null_Unbounded_String;
         Channel.Close;
      end loop;
   end Worker;

   --  Folder numbers become paths here, in the caller's thread: the tree of
   --  folders is not the worker's to read.
   procedure Start (Config : System.Address; Len : int) is
      C     : String (1 .. Natural (Len)) with Import, Address => Config;
      Lines : Unbounded_String;
      I     : Positive := 1;
   begin
      if Program = null then
         Channel.Put ("!" & Tab & "bogofilter is not installed");
         return;
      end if;
      while I <= C'Last loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (C (I .. C'Last), [1 => LF]);
            Last : constant Natural := (if Stop = 0 then C'Last else Stop - 1);
            Line : constant String := C (I .. Last);
         begin
            if Line'Length > 2 and then Line (Line'First) in 'F' | 'I' then
               declare
                  Number : constant String := Line (Line'First + 2 .. Line'Last);
                  Path   : constant String :=
                    Mail_Folders.Path_Of (int'Value (Number));
               begin
                  if Path /= "" then
                     Append (Lines, Line (Line'First) & Tab & Number & Tab & Path & LF);
                  end if;
               end;
            elsif Line'Length > 0 then
               Append (Lines, Line & LF);
            end if;
            I := Last + 2;
         end;
      end loop;
      Worker.Run (To_String (Lines));
   exception
      when others =>
         Channel.Put ("!" & Tab & "the filing could not start");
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

end Mail_Filing;
