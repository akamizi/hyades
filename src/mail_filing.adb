with Ada.Containers.Indefinite_Hashed_Maps;
with Ada.Containers.Indefinite_Vectors;
with Ada.Containers.Vectors;
with Ada.Directories;
with Ada.Environment_Variables;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with Ada.Strings.Hash;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.IO_Exceptions;
with GNAT.Directory_Operations;
with GNAT.OS_Lib; use GNAT.OS_Lib;
with GNAT.SHA1;

with Mail_Folders;
with Mail_Header;
with Mail_Junk;
with Mail_Log;
with Mail_Names;
with Mail_Som;
with Mail_Verdict;

package body Mail_Filing is

   package Dirs renames Ada.Directories;
   use type Mail_Som.Model_Access;
   use type Mail_Verdict.Lesson;

   LF  : constant Character := Character'Val (10);
   Tab : constant Character := Character'Val (9);

   --  Messages a mailbox holds, at least, to take part.
   Least : constant := 10;
   --  Messages learnt, at most, per mailbox and in all: beyond, a stable part
   --  of them, so that a large mailbox costs no more.
   Most       : constant := 1000;
   Most_Total : constant := 8000;
   --  How sure the map is, at least, for a message to be moved.
   Sure : constant := 0.75;
   --  Steps of one lesson: a correction weighs more than a newcomer.
   Correction_Rate : constant := 0.1;
   Newcomer_Rate   : constant := 0.03;

   function Root return String is
     (Ada.Environment_Variables.Value ("HOME", "")
      & "/.local/share/Hyades/som");

   function Dir_Of (In_Path : String) return String is
     (Root & "/" & GNAT.SHA1.Digest (In_Path));

   function Model_Path (In_Path : String) return String is
     (Dir_Of (In_Path) & "/model");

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

   function Read_File (Path : String; Cap : Natural := Natural'Last)
      return String
   is
      Fd : constant File_Descriptor := Open_Read (Path, Binary);
   begin
      if Fd = Invalid_FD then
         return "";
      end if;
      declare
         Size : constant Natural := Natural'Min (Natural (File_Length (Fd)), Cap);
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

   --  Each whole line of a file, a torn last one left out.
   generic
      with procedure Take (Line : String);
   procedure For_Lines (Path : String);

   procedure For_Lines (Path : String) is
      Data : constant String := Read_File (Path);
      I    : Positive := Data'First;
   begin
      while I <= Data'Last loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (Data (I .. Data'Last), [1 => LF]);
         begin
            exit when Stop = 0;
            Take (Data (I .. Stop - 1));
            I := Stop + 1;
         end;
      end loop;
   end For_Lines;

   --  Line cut at its first tab: Before, After; "" both when there is none.
   procedure Split (Line : String; Before, After : out Unbounded_String) is
      Cut : constant Natural := Ada.Strings.Fixed.Index (Line, [1 => Tab]);
   begin
      if Cut > Line'First and then Cut < Line'Last then
         Before := To_Unbounded_String (Line (Line'First .. Cut - 1));
         After := To_Unbounded_String (Line (Cut + 1 .. Line'Last));
      else
         Before := Null_Unbounded_String;
         After := Null_Unbounded_String;
      end if;
   end Split;

   --  The bytes of Text to Fd, all of them, or Use_Error.
   procedure Put_All (Fd : File_Descriptor; Path, Text : String) is
   begin
      if Fd = Invalid_FD then
         raise Ada.IO_Exceptions.Use_Error with "cannot write " & Path;
      end if;
      if Write (Fd, Text'Address, Text'Length) /= Text'Length then
         Close (Fd);
         raise Ada.IO_Exceptions.Use_Error with "cannot write " & Path;
      end if;
      Close (Fd);
   end Put_All;

   procedure Append_To (Path, Text : String) is
      Fd : File_Descriptor;
   begin
      if Text = "" then
         return;
      end if;
      Fd := (if Is_Regular_File (Path) then Open_Append (Path, Binary)
             else Create_File (Path, Binary));
      Put_All (Fd, Path, Text);
   end Append_To;

   procedure Write_File (Path, Text : String) is
      Ok : Boolean;
   begin
      Put_All (Create_File (Path & ".new", Binary), Path & ".new", Text);
      Rename_File (Path & ".new", Path, Ok);  -- rename(2): replaces at once
      if not Ok then
         raise Ada.IO_Exceptions.Use_Error with "cannot rename to " & Path;
      end if;
   end Write_File;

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

   function Stopped return Boolean is (Channel.Stopped);

   procedure Problem (What : String) is
   begin
      Mail_Log.Write ("ERR filing: " & What);
      Channel.Put ("!" & Tab & Clean (What));
   end Problem;

   ---------------------------
   -- Keys and features --
   ---------------------------

   package Text_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (Key_Type => String, Element_Type => String, Hash => Ada.Strings.Hash,
      Equivalent_Keys => "=");

   package Feature_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (Key_Type => String, Element_Type => Mail_Som.Counts_Access,
      Hash => Ada.Strings.Hash, Equivalent_Keys => "=", "=" => Mail_Som."=");

   --  Keys by file, "maildir/base", the flags aside: reading a message for
   --  its Message-ID is the costly part, so it is done once and kept in
   --  Root/keys, one "file<TAB>key" line each. Features by key likewise, in
   --  Root/features, "key<TAB>features".
   Keys         : Text_Maps.Map;
   Features     : Feature_Maps.Map;
   New_Keys     : Unbounded_String;
   New_Features : Unbounded_String;
   Loaded       : Boolean := False;

   function Keys_Path return String is (Root & "/keys");
   function Features_Path return String is (Root & "/features");

   procedure Load_Caches is
      procedure Key_Line (Line : String) is
         A, B : Unbounded_String;
      begin
         Split (Line, A, B);
         --  Those of before were Message-IDs alone: made again.
         if Length (A) > 0 and then Index (B, " sha1:") > 0 then
            Keys.Include (To_String (A), To_String (B));
         end if;
      end Key_Line;

      procedure Feature_Line (Line : String) is
         A, B : Unbounded_String;
      begin
         Split (Line, A, B);
         if Length (A) > 0 then
            Features.Include (To_String (A),
                              new Mail_Som.Counts'(Mail_Som.Value (To_String (B))));
         end if;
      end Feature_Line;

      procedure Read_Keys is new For_Lines (Key_Line);
      procedure Read_Features is new For_Lines (Feature_Line);
   begin
      Loaded := True;
      Read_Keys (Keys_Path);
      Read_Features (Features_Path);
   end Load_Caches;

   procedure Save_Caches is
   begin
      Append_To (Keys_Path, To_String (New_Keys));
      New_Keys := Null_Unbounded_String;
      Append_To (Features_Path, To_String (New_Features));
      New_Features := Null_Unbounded_String;
   end Save_Caches;

   --  The features file again with only the keys some account has learnt,
   --  when it holds more than twice as many: what left every mailbox is
   --  forgotten. All the accounts share the file.
   procedure Compact is
      Wanted : Text_Maps.Map;
      Kept   : Unbounded_String;
      Old    : Feature_Maps.Map;

      procedure Learnt_Line (Line : String) is
         A, B : Unbounded_String;
      begin
         Split (Line, A, B);
         if Length (A) > 0 then
            Wanted.Include (To_String (A), "");
         end if;
      end Learnt_Line;

      procedure Read_Learnt is new For_Lines (Learnt_Line);

      procedure Look (Item : Dirs.Directory_Entry_Type) is
      begin
         if Dirs.Simple_Name (Item) not in "." | ".." then
            Read_Learnt (Dirs.Full_Name (Item) & "/learnt");
         end if;
      end Look;
   begin
      Dirs.Search (Root, "", [Dirs.Directory => True, others => False], Look'Access);
      if Natural (Features.Length) <= 2 * Natural (Wanted.Length) + 100 then
         return;
      end if;
      for C in Features.Iterate loop
         if Wanted.Contains (Feature_Maps.Key (C)) then
            Append (Kept, Feature_Maps.Key (C) & Tab
                    & Mail_Som.Image (Feature_Maps.Element (C).all) & LF);
            Old.Include (Feature_Maps.Key (C), Feature_Maps.Element (C));
         end if;
      end loop;
      Write_File (Features_Path, To_String (Kept));
      Features := Old;  -- the others' memory is lost, not freed: rare
   end Compact;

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

   --  A message's features, read from its file at the first need.
   function Features_For (Key, Path : String) return Mail_Som.Counts_Access is
   begin
      if Features.Contains (Key) then
         return Features (Key);
      end if;
      declare
         F : constant Mail_Som.Counts_Access :=
           new Mail_Som.Counts'(Mail_Som.Features_Of
                                  (Read_File (Path, 1024 * 1024)));
      begin
         Features.Include (Key, F);
         Append (New_Features, Key & Tab & Mail_Som.Image (F.all) & LF);
         return F;
      end;
   end Features_For;

   ---------------------
   -- What is where --
   ---------------------

   type Message is record
      Path, Key : Unbounded_String;
   end record;

   package Message_Vectors is new Ada.Containers.Indefinite_Vectors
     (Positive, Message);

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

   --  Whether a message is among the at most Limit taken from Total: a
   --  stable choice, by its key, so that each run takes the same ones.
   function Taken (Key : String; Total, Limit : Natural) return Boolean is
      use type Ada.Containers.Hash_Type;
      Step : constant Natural := Total / Natural'Max (1, Limit) + 1;
   begin
      return Step = 1
        or else Ada.Strings.Hash (Key) mod Ada.Containers.Hash_Type (Step) = 0;
   end Taken;

   --  One in five held out of the training, to tell how sure the map is.
   function Held_Out (Key : String) return Boolean is
      use type Ada.Containers.Hash_Type;
   begin
      return Ada.Strings.Hash ("holdout:" & Key) mod 5 = 0;
   end Held_Out;

   -------------
   -- Filing --
   -------------

   type Kind is (Filed, Inbox, Junk);

   type Class is record
      Folder : Unbounded_String;  -- its number, as the interface knows it
      Path   : Unbounded_String;
      What   : Kind := Filed;
      Held   : Message_Vectors.Vector;
   end record;

   package Class_Vectors is new Ada.Containers.Indefinite_Vectors (Positive, Class);

   type Asked is record
      Folder, Id, Path : Unbounded_String;
   end record;

   package Asked_Vectors is new Ada.Containers.Indefinite_Vectors
     (Positive, Asked);

   Move_Allowed : Boolean := True;

   procedure Leave_All (Messages : Asked_Vectors.Vector) is
   begin
      for M of Messages loop
         Channel.Put ("?" & Tab & To_String (M.Folder) & Tab & To_String (M.Id));
      end loop;
   end Leave_All;

   --  One account: its map brought up to date, then its messages filed.
   procedure Account (All_Classes : Class_Vectors.Vector; In_Path : String;
                      Messages : Asked_Vectors.Vector)
   is
      Dir       : constant String := Dir_Of (In_Path);
      Classes   : Class_Vectors.Vector;
      Total     : Natural := 0;
      Model     : Mail_Som.Model_Access;
      Learnt    : Text_Maps.Map;  -- key, the path of the mailbox it was learnt in
      Lines     : Natural := 0;   -- of the learnt file: a lesson each
      Chosen    : Text_Maps.Map;  -- key, the path of the one mailbox it counts in
      Filed_In  : Text_Maps.Map;  -- key, the path of where the map filed it
      Asking    : Text_Maps.Map;  -- the keys of Messages
      Same      : Boolean;
      Count     : Natural := 0;
      Junk_At   : Natural := 0;  -- the junk mailbox's class
      Paths     : Unbounded_String;  -- the classes file's text

      procedure Learnt_Line (Line : String) is
         A, B : Unbounded_String;
      begin
         Split (Line, A, B);
         if Length (A) > 0 then
            Learnt.Include (To_String (A), To_String (B));
            Lines := Lines + 1;
         end if;
      end Learnt_Line;

      procedure Read_Learnt is new For_Lines (Learnt_Line);

      procedure Filed_Line (Line : String) is
         A, B : Unbounded_String;
      begin
         Split (Line, A, B);
         if Length (A) > 0 then
            Filed_In.Include (To_String (A), To_String (B));
         end if;
      end Filed_Line;

      procedure Read_Filed is new For_Lines (Filed_Line);

      --  The key of a message asked about, "" if it is gone.
      function Key_At (Path : String) return String is
         Slash : constant Natural :=
           Ada.Strings.Fixed.Index (Path, "/", Ada.Strings.Backward);
      begin
         return (if Slash > Path'First
                 then Key_For (Dirs.Containing_Directory (Path (Path'First .. Slash - 1)),
                               Path (Path'First .. Slash - 1),
                               Path (Slash + 1 .. Path'Last))
                 else "");
      end Key_At;

      --  A message in several mailboxes counts in one, or each run would find
      --  it moved and correct the map back and forth: in the one it was
      --  learnt in, if it is still there, else in the first.
      procedure Choose (Path : String; Held : Message_Vectors.Vector) is
      begin
         for M of Held loop
            declare
               Key : constant String := To_String (M.Key);
            begin
               if not Chosen.Contains (Key)
                 or else (Learnt.Contains (Key) and then Learnt (Key) = Path)
               then
                  Chosen.Include (Key, Path);
               end if;
            end;
         end loop;
      end Choose;

      --  Whether a message in the mailbox Path was brought there from where
      --  it was learnt, or from where the map had filed it.
      function Moved (Key, Path : String) return Boolean is
        (if Filed_In.Contains (Key) then Filed_In (Key) /= Path
         else Learnt.Contains (Key) and then Learnt (Key) /= Path);

      function Learnt_Here (Key, Path : String) return Boolean is
        (Learnt.Contains (Key) and then Learnt (Key) = Path);

      function Lesson_Of (M : Message; N : Positive) return Mail_Verdict.Lesson is
         Key     : constant String := To_String (M.Key);
         Path    : constant String := To_String (Classes (N).Path);
         Given   : Natural := 0;
         Sure_Of : Float := 0.0;
      begin
         if not Learnt.Contains (Key) then
            Mail_Som.Classify (Model.all, Features_For (Key, To_String (M.Path)).all,
                               Given, Sure_Of);
         end if;
         return Mail_Verdict.Lesson_For
           (Moved => Moved (Key, Path),
            Here  => Learnt_Here (Key, Path),
            Right => Given = N,
            --  Taken for junk, and yet read in In: brought back from Junk.
            Stays => Classes (N).What = Inbox
              and then not (Given > 0 and then Given = Junk_At and then Sure_Of >= Sure));
      end Lesson_Of;
   begin
      if In_Path = "" then
         Leave_All (Messages);
         return;
      end if;

      Read_Learnt (Dir & "/learnt");
      Read_Filed (Dir & "/filed");
      for M of Messages loop
         Asking.Include (Key_At (To_String (M.Path)), "");
      end loop;

      --  What each mailbox holds, a stable part of it when it is large.
      declare
         Found : Class_Vectors.Vector;
         Limit : constant Positive := Positive'Max
           (100, Natural'Min (Most, Most_Total / Natural'Max (1, Natural (All_Classes.Length))));
      begin
         for C of All_Classes loop
            exit when Channel.Stopped;
            declare
               Everything : Message_Vectors.Vector;
               Kept       : Class := C;
            begin
               Gather (To_String (C.Path), C.What = Inbox, Everything);
               for M of Everything loop
                  --  One in In that is asked about, though read, is still to
                  --  be filed: not yet mail that stays there.
                  if Taken (To_String (M.Key), Natural (Everything.Length), Limit)
                    and then not (C.What = Inbox
                                  and then Asking.Contains (To_String (M.Key)))
                  then
                     Kept.Held.Append (M);
                  end if;
               end loop;
               Choose (To_String (C.Path), Kept.Held);
               Found.Append (Kept);
            end;
         end loop;
         for C of Found loop
            declare
               Kept : Class := C;
            begin
               Kept.Held.Clear;
               for M of C.Held loop
                  if Chosen.Contains (To_String (M.Key))
                    and then Chosen (To_String (M.Key)) = To_String (C.Path)
                  then
                     Kept.Held.Append (M);
                     Chosen.Exclude (To_String (M.Key));  -- twice in it: once
                  end if;
               end loop;
               if Natural (Kept.Held.Length) >= Least then
                  Classes.Append (Kept);
                  Total := Total + Natural (Kept.Held.Length);
                  Append (Paths, To_String (C.Path) & LF);
                  if C.What = Junk then
                     Junk_At := Natural (Classes.Length);
                  end if;
               end if;
            end;
         end loop;
      end;
      Save_Caches;
      if Channel.Stopped then
         return;
      end if;
      if Natural (Classes.Length) < 2 then
         Leave_All (Messages);  -- nothing to tell apart yet
         return;
      end if;

      Dirs.Create_Path (Dir);
      Model := Mail_Som.Load (Dir & "/model");
      Same := Model /= null
        and then Read_File (Dir & "/classes") = To_String (Paths)
        and then Mail_Som.Class_Count (Model.all) = Natural (Classes.Length);
      if not Same then
         Learnt.Clear;
      end if;

      --  The lessons: messages not learnt yet, or learnt in another mailbox.
      declare
         Lessons : Natural := 0;
      begin
         for C of Classes loop
            for M of C.Held loop
               if Moved (To_String (M.Key), To_String (C.Path))
                 or else not Learnt_Here (To_String (M.Key), To_String (C.Path))
               then
                  Lessons := Lessons + 1;
               end if;
            end loop;
         end loop;
         if not Same
           or else Mail_Verdict.Retrain_Due
             (Since   => Natural'Max (0, Lines - Mail_Som.Trained_Count (Model.all)),
              Lessons => Lessons,
              Total   => Total)
         then
            --  Trained anew, on everything.
            declare
               Samples : Mail_Som.Sample_Array (1 .. Total);
               K       : Natural := 0;
               Text    : Unbounded_String;
            begin
               for N in 1 .. Natural (Classes.Length) loop
                  for M of Classes (N).Held loop
                     exit when Channel.Stopped;
                     K := K + 1;
                     Samples (K) :=
                       (Data    => Features_For (To_String (M.Key), To_String (M.Path)),
                        Class   => N,
                        Holdout => Held_Out (To_String (M.Key)));
                     Append (Text, To_String (M.Key) & Tab
                             & To_String (Classes (N).Path) & LF);
                  end loop;
               end loop;
               Save_Caches;
               if Channel.Stopped then
                  Mail_Som.Free (Model);
                  return;
               end if;
               Mail_Som.Free (Model);
               Model := Mail_Som.Train
                 (Samples (1 .. K), Natural (Classes.Length), Junk_At, Stopped'Access);
               if Model = null then
                  return;  -- stopped
               end if;
               Mail_Som.Save (Model.all, Dir & "/model");
               Write_File (Dir & "/classes", To_String (Paths));
               Write_File (Dir & "/learnt", To_String (Text));
               Write_File (Dir & "/filed", "");
               Compact;
               Count := K;
               Mail_Log.Write ("filing: trained, " & Mail_Som.Summary (Model.all));
            end;
         elsif Lessons > 0 then
            --  One lesson each.
            declare
               Text, Filed_Text : Unbounded_String;
            begin
               for N in 1 .. Natural (Classes.Length) loop
                  for M of Classes (N).Held loop
                     declare
                        Key  : constant String := To_String (M.Key);
                        Path : constant String := To_String (Classes (N).Path);
                        What : constant Mail_Verdict.Lesson :=
                          Lesson_Of (M, N);
                     begin
                        if What /= Mail_Verdict.None then
                           Mail_Som.Adapt
                             (Model.all, Features_For (Key, To_String (M.Path)).all, N,
                              (if What = Mail_Verdict.Correction then Correction_Rate
                               else Newcomer_Rate),
                              Until_Sure => (if What = Mail_Verdict.Correction then Sure else 0.0));
                           Filed_In.Exclude (Key);
                           Append (Text, Key & Tab & Path & LF);
                           Count := Count + 1;
                        end if;
                     end;
                  end loop;
               end loop;
               Save_Caches;
               Mail_Som.Save (Model.all, Dir & "/model");
               Append_To (Dir & "/learnt", To_String (Text));
               for C in Filed_In.Iterate loop
                  Append (Filed_Text, Text_Maps.Key (C) & Tab & Text_Maps.Element (C) & LF);
               end loop;
               Write_File (Dir & "/filed", To_String (Filed_Text));
            end;
         end if;
      end;
      if Count > 0 then
         Mail_Log.Write ("filing: learnt" & Count'Image);
         Channel.Put ("+" & Tab & Trimmed (Count'Image));
      end if;

      --  The messages asked about.
      declare
         New_Filed : Unbounded_String;
      begin
         for M of Messages loop
            exit when Channel.Stopped;
            declare
               Path : constant String := To_String (M.Path);
               Key  : constant String := Key_At (Path);
               Class_Of : Natural := 0;
               Sure_Of  : Float := 0.0;
            begin
               if Key /= "" then
                  Mail_Som.Classify (Model.all, Features_For (Key, Path).all,
                                     Class_Of, Sure_Of);
               end if;
               if Move_Allowed and then Class_Of > 0
                 and then Classes (Class_Of).What = Filed
                 and then Sure_Of >= Sure
                 and then Classes (Class_Of).Folder /= M.Folder
               then
                  Channel.Put ("=" & Tab & To_String (M.Folder) & Tab & To_String (M.Id)
                               & Tab & To_String (Classes (Class_Of).Folder));
                  Append (New_Filed, Key & Tab & To_String (Classes (Class_Of).Path) & LF);
               else
                  Channel.Put ("?" & Tab & To_String (M.Folder) & Tab & To_String (M.Id));
               end if;
            end;
         end loop;
         Append_To (Dir & "/filed", To_String (New_Filed));
      end;
      Save_Caches;
      Mail_Som.Free (Model);
   exception
      when others =>
         Mail_Som.Free (Model);
         raise;
   end Account;

   -----------------------
   -- Reorganization --
   -----------------------

   Reorg_Groups : Natural := 0;             -- asked for, 0: filing
   Reorg_Run    : Unbounded_String;          -- the run's name, for its plan
   Most_Groups  : constant := 50;
   Most_Reorg   : constant := 30_000;        -- messages that lay the map out

   --  Every message of the account's filing mailboxes gathered into groups
   --  by the map alone, where they are now left aside. Lines out: "N group
   --  name" for each group, then "> folder file group" for each message, the
   --  oldest first by its Date, the file's name without its flags.
   --  The plan stays in the account's directory, named by the run: asked
   --  again (the program stopped meanwhile), the same groups come back, each
   --  message by its key; one the plan does not know stays where it is.
   procedure Reorganize (All_Classes : Class_Vectors.Vector; In_Path : String) is
      Dir       : constant String := Dir_Of (In_Path);
      Plan_Path : constant String := Dir & "/reorg-plan";
      Run       : constant String := To_String (Reorg_Run);
      Plan      : Text_Maps.Map;   -- key, group
      Names     : Text_Maps.Map;   -- group, name
      Reused    : Boolean := False;
      Messages  : Message_Vectors.Vector;
      Folder_Of : Text_Maps.Map;   -- message path, the interface's folder number

      procedure Plan_Line (Line : String) is
         A, B : Unbounded_String;
      begin
         Split (Line, A, B);
         if Length (A) = 0 then
            return;
         elsif To_String (A) = "#run" then
            Reused := To_String (B) = Run;
         elsif Element (A, 1) = '=' then
            Names.Include (Slice (A, 2, Length (A)), To_String (B));
         else
            Plan.Include (To_String (A), To_String (B));
         end if;
      end Plan_Line;

      procedure Read_Plan is new For_Lines (Plan_Line);

      function File_Of (Path : String) return String is
        (Path (Ada.Strings.Fixed.Index (Path, "/", Ada.Strings.Backward) + 1
               .. Path'Last));
   begin
      if In_Path = "" then
         Problem ("reorganization: the account has no In");
         return;
      end if;
      for C of All_Classes loop
         exit when Channel.Stopped;
         if C.What = Filed then
            declare
               Here : Message_Vectors.Vector;
            begin
               Gather (To_String (C.Path), False, Here);
               for M of Here loop
                  Messages.Append (M);
                  Folder_Of.Include (To_String (M.Path), To_String (C.Folder));
               end loop;
            end;
         end if;
      end loop;
      Save_Caches;
      if Channel.Stopped then
         return;
      end if;

      Dirs.Create_Path (Dir);
      Read_Plan (Plan_Path);
      if not Reused then
         Plan.Clear;
         Names.Clear;
         declare
            Total : constant Natural := Natural (Messages.Length);
         begin
            if Total < 2 * Reorg_Groups then
               Problem ("reorganization: too few messages," & Total'Image);
               return;
            end if;
            declare
               Data   : Mail_Som.Data_Array (1 .. Total);
               Groups : Mail_Som.Group_Array (Data'Range);
               G      : constant Positive := Positive'Min (Reorg_Groups, Most_Groups);
               Size   : array (1 .. Most_Groups) of Natural := [others => 0];
               Text   : Unbounded_String;
               type Tally is array (1 .. Most_Groups) of Natural;
               package Tally_Maps is new Ada.Containers.Indefinite_Hashed_Maps
                 (Key_Type => String, Element_Type => Tally,
                  Hash => Ada.Strings.Hash, Equivalent_Keys => "=");
               Words : Tally_Maps.Map;
               Used  : Text_Maps.Map;  -- names given, lower case
            begin
               for K in Data'Range loop
                  if Channel.Stopped then
                     Save_Caches;
                     return;
                  end if;
                  Data (K) := Features_For (To_String (Messages (K).Key),
                                            To_String (Messages (K).Path));
               end loop;
               Save_Caches;
               Mail_Log.Write ("reorganize:" & Data'Length'Image & " messages into"
                               & G'Image & " groups");
               Groups := Mail_Som.Cluster (Data, G, Stopped'Access, Most_Reorg);
               if Channel.Stopped then
                  return;
               end if;
               if (for all X of Groups => X = 0) then
                  Problem ("reorganization: the map found no groups");
                  return;
               end if;

               --  What each group's messages are called by, in how many.
               for K in Data'Range loop
                  declare
                     Group : constant Natural := Groups (K);
                     Raw   : constant String :=
                       Read_File (To_String (Messages (K).Path), 64 * 1024);
                     W     : constant String := Mail_Som.Name_Words (Raw);
                     I     : Positive := W'First;
                  begin
                     if Group in Size'Range then
                        Size (Group) := Size (Group) + 1;
                        while I <= W'Last loop
                           declare
                              Stop : Natural :=
                                Ada.Strings.Fixed.Index (W (I .. W'Last), " ");
                           begin
                              if Stop = 0 then
                                 Stop := W'Last + 1;
                              end if;
                              if Stop > I then
                                 declare
                                    Word : constant String := W (I .. Stop - 1);
                                    T    : Tally := [others => 0];
                                 begin
                                    if Words.Contains (Word) then
                                       T := Words (Word);
                                    end if;
                                    T (Group) := T (Group) + 1;
                                    Words.Include (Word, T);
                                 end;
                              end if;
                              I := Stop + 1;
                           end;
                        end loop;
                     end if;
                  end;
               end loop;

               --  A group's name: its words most more frequent in it than
               --  elsewhere, one or two of them.
               for Group in 1 .. G loop
                  exit when Size (Group) = 0;
                  declare
                     Inside  : constant Float := Float (Size (Group));
                     Outside : constant Float :=
                       Float'Max (1.0, Float (Data'Length) - Inside);
                     Best    : array (1 .. 3) of Unbounded_String;
                     Score   : array (1 .. 3) of Float := [others => 0.0];
                     Name    : Unbounded_String;
                  begin
                     for C in Words.Iterate loop
                        declare
                           T     : constant Tally := Tally_Maps.Element (C);
                           Other : Natural := 0;
                           S     : Float;
                        begin
                           for X in T'Range loop
                              if X /= Group then
                                 Other := Other + T (X);
                              end if;
                           end loop;
                           S := Float (T (Group)) / Inside - Float (Other) / Outside;
                           if T (Group) >= Natural'Max (2, Size (Group) / 10) then
                              for P in Score'Range loop
                                 if S > Score (P) then
                                    for Q in reverse P + 1 .. Score'Last loop
                                       Score (Q) := Score (Q - 1);
                                       Best (Q) := Best (Q - 1);
                                    end loop;
                                    Score (P) := S;
                                    Best (P) := To_Unbounded_String (Tally_Maps.Key (C));
                                    exit;
                                 end if;
                              end loop;
                           end if;
                        end;
                     end loop;
                     if Score (1) > 0.05 then
                        Name := Best (1);
                        if Score (2) >= 0.6 * Score (1) then
                           Append (Name, " " & To_String (Best (2)));
                        end if;
                     end if;
                     declare
                        Base : constant String :=
                          Mail_Names.Box_Name (To_String (Name));
                        Pick : Unbounded_String :=
                          To_Unbounded_String
                            (if Base = "" then "Group" & Group'Image else Base);
                     begin
                        if Used.Contains (Mail_Names.Lower (To_String (Pick)))
                          and then Length (Best (3)) > 0
                        then
                           Pick := To_Unbounded_String
                             (Mail_Names.Box_Name
                                (To_String (Pick) & " " & To_String (Best (3))));
                        end if;
                        if Used.Contains (Mail_Names.Lower (To_String (Pick))) then
                           Append (Pick, Group'Image);
                        end if;
                        Used.Include (Mail_Names.Lower (To_String (Pick)), "");
                        Names.Include (Trimmed (Group'Image), To_String (Pick));
                     end;
                  end;
               end loop;

               Append (Text, "#run" & Tab & Run & LF);
               for C in Names.Iterate loop
                  Append (Text, "=" & Text_Maps.Key (C) & Tab & Text_Maps.Element (C) & LF);
               end loop;
               for K in Data'Range loop
                  if Groups (K) > 0 then
                     Plan.Include (To_String (Messages (K).Key), Trimmed (Groups (K)'Image));
                     Append (Text, To_String (Messages (K).Key) & Tab
                             & Trimmed (Groups (K)'Image) & LF);
                  end if;
               end loop;
               Write_File (Plan_Path, To_String (Text));
               for Group in 1 .. G loop
                  if Size (Group) > 0 then
                     Mail_Log.Write ("reorganize: group" & Group'Image & ", "
                                     & Names (Trimmed (Group'Image)) & ","
                                     & Size (Group)'Image & " messages");
                  end if;
               end loop;
            end;
         end;
      else
         Mail_Log.Write ("reorganize: the plan of run " & Run & " again");
      end if;

      for C in Names.Iterate loop
         Channel.Put ("N" & Tab & Text_Maps.Key (C) & Tab & Clean (Text_Maps.Element (C)));
      end loop;
      declare
         type Line is record
            Minutes : Long_Long_Integer := 0;
            Text    : Unbounded_String;
         end record;
         function Older (L, R : Line) return Boolean is (L.Minutes < R.Minutes);
         package Line_Vectors is new Ada.Containers.Vectors (Positive, Line);
         package By_Date is new Line_Vectors.Generic_Sorting (Older);
         Lines : Line_Vectors.Vector;
      begin
         for M of Messages loop
            if Channel.Stopped then
               return;
            end if;
            declare
               Key  : constant String := To_String (M.Key);
               P    : constant String := To_String (M.Path);
               L    : Line;
               Text : String (1 .. 40);
               Last : Natural;
            begin
               if Plan.Contains (Key) then
                  Mail_Header.Parse_Date
                    (Mail_Header.Field (Read_File (P, 64 * 1024), "date"),
                     L.Minutes, Text, Last);
                  L.Text := To_Unbounded_String
                    (">" & Tab & Folder_Of (P) & Tab & Base_Of (File_Of (P))
                     & Tab & Plan (Key));
                  Lines.Append (L);
               end if;
            end;
         end loop;
         By_Date.Sort (Lines);
         for L of Lines loop
            Channel.Put (To_String (L.Text));
         end loop;
      end;
   end Reorganize;

   procedure Work (Config : String) is
      Classes  : Class_Vectors.Vector;
      Messages : Asked_Vectors.Vector;
      In_Path  : Unbounded_String;
      Begun    : Boolean := False;
      I        : Positive := Config'First;

      procedure Finish is
      begin
         if Begun and then not Channel.Stopped then
            begin
               if Reorg_Groups > 0 then
                  Reorganize (Classes, To_String (In_Path));
               else
                  Account (Classes, To_String (In_Path), Messages);
               end if;
            exception
               when Error : others =>
                  Problem (Ada.Exceptions.Exception_Information (Error));
                  Leave_All (Messages);
            end;
         end if;
         Classes.Clear;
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

      procedure Add (What : Kind; Line : String) is
      begin
         Classes.Append (Class'(Folder => To_Unbounded_String (Field (Line, 2)),
                                Path   => To_Unbounded_String (Field (Line, 3)),
                                What   => What,
                                Held   => <>));
      end Add;
   begin
      if not Loaded then
         Load_Caches;
      end if;
      Move_Allowed := True;
      Reorg_Groups := 0;
      Reorg_Run := Null_Unbounded_String;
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
            elsif Line'Length > 2 and then Line (Line'First) = 'R' then
               Reorg_Groups := Natural'Value (Field (Line, 2));
               Reorg_Run := To_Unbounded_String (Field (Line, 3));
            elsif Line'Length > 2 and then Line (Line'First) = 'M' then
               Move_Allowed := Line (Line'Last) = '1';
            elsif Line'Length > 2 and then Line (Line'First) = 'F' then
               Add (Filed, Line);
            elsif Line'Length > 2 and then Line (Line'First) = 'I' then
               In_Path := To_Unbounded_String (Field (Line, 3));
               Add (Inbox, Line);
            elsif Line'Length > 2 and then Line (Line'First) = 'J' then
               Add (Junk, Line);
            elsif Line'Length > 2 and then Line (Line'First) = 'C' then
               Messages.Append (Asked'(Folder => To_Unbounded_String (Field (Line, 2)),
                                       Id     => To_Unbounded_String (Field (Line, 3)),
                                       Path   => To_Unbounded_String (Field (Line, 4))));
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
      while I <= C'Last loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (C (I .. C'Last), [1 => LF]);
            Last : constant Natural := (if Stop = 0 then C'Last else Stop - 1);
            Line : constant String := C (I .. Last);
         begin
            if Line'Length > 2 and then Line (Line'First) in 'F' | 'I' | 'J' then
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
