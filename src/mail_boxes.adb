with Ada.Calendar;
with Ada.Calendar.Formatting;
with Ada.Characters.Handling;
with Ada.Containers;
with Ada.Containers.Generic_Array_Sort;
with Ada.Containers.Hashed_Maps;
with Ada.Containers.Indefinite_Hashed_Maps;
with Ada.Containers.Vectors;
with Ada.Directories;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with Ada.Strings.Hash;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.Text_IO;
with Ada.Unchecked_Deallocation;
with GNAT.Directory_Operations;
with GNAT.OS_Lib;
with GNAT.Strings;

with Mail_Folders;
with Mail_Compose;
with Mail_Header;
with Mail_Log;
with Mail_Mime;
with Mail_Imap;
with Mail_Pending;
with Mail_Send;
with Mail_Pgp;

package body Mail_Boxes is

   package Dirs renames Ada.Directories;

   Head_Size : constant := 16 * 1024;
   Body_Size : constant := 1024 * 1024;

   type Message is record
      Path, Who, Subject, Date : Unbounded_String;
      Who_Key, Subject_Key     : GNAT.Strings.String_Access;
      Minutes  : Long_Long_Integer := 0;
      Size_K   : Natural := 0;
      Status   : Character := ' ';
      Priority : Natural range 1 .. 5 := 3;
      Label    : Natural range 0 .. 7 := 0;
      Junk     : Integer range -1 .. 100 := -1;  -- -1: not scored
      Attached : Boolean := False;
      Starred  : Boolean := False;
      Gone     : Boolean := False;
   end record;

   package Message_Vectors is new Ada.Containers.Vectors (Positive, Message);

   type Order_Array is array (Positive range <>) of Positive;
   type Order_Access is access Order_Array;
   procedure Free is new Ada.Unchecked_Deallocation (Order_Array, Order_Access);

   --  A file's name, flags aside, and its message's Id.
   package Name_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (Key_Type => String, Element_Type => Positive, Hash => Ada.Strings.Hash,
      Equivalent_Keys => "=");

   function Id_Hash (Id : Positive) return Ada.Containers.Hash_Type is
     (Ada.Containers.Hash_Type (Id));

   --  Row_Of's inverse of Order, kept in step with it.
   package Row_Maps is new Ada.Containers.Hashed_Maps
     (Key_Type => Positive, Element_Type => Positive, Hash => Id_Hash,
      Equivalent_Keys => "=");

   type Box is record
      Messages : Message_Vectors.Vector;
      Order    : Order_Access;
      Rows     : Row_Maps.Map;
      Total    : long := 0;
      --  Id_Named's index of Messages (1 .. Named): Ids never move, and the
      --  vector only grows, so the index only grows with it.
      Names    : Name_Maps.Map;
      Named    : Natural := 0;
   end record;
   type Box_Access is access Box;
   procedure Free_Box is new Ada.Unchecked_Deallocation (Box, Box_Access);

   Boxes : array (int range 0 .. 4095) of Box_Access;

   --  Unread's counts, reused while cur and new are untouched: a delivery,
   --  a flag's rename or a removal moves the directory's mtime.  The path
   --  is kept because a folder keeps its number across a rename.
   type Unread_Mark is record
      Path      : Unbounded_String;
      Cur_Stamp : Ada.Calendar.Time;
      New_Stamp : Ada.Calendar.Time;
      Count     : Natural := 0;
      Valid     : Boolean := False;
   end record;

   Unread_Cache : array (int range 0 .. 4095) of Unread_Mark;

   Bullet : constant String :=
     Character'Val (16#E2#) & Character'Val (16#80#) & Character'Val (16#A2#);

   --  The black star, for the Flagged flag's column.
   Star   : constant String :=
     Character'Val (16#E2#) & Character'Val (16#98#) & Character'Val (16#85#);

   Sort_Down   : Boolean := False;

   --  Set from C++: which mailbox is Trash, and whether a message moved
   --  into it is marked read (Options > Viewing Mail).
   Trash_Folder : int := -1;
   Trash_Mark   : Boolean := False;

   procedure Report (What : String) is
   begin
      Mail_Log.Write ("ERR mailbox: " & What);
   end Report;

   function Trimmed (S : String) return String is
     (Ada.Strings.Fixed.Trim (S, Ada.Strings.Both));

   Prefixes : constant array (1 .. 6) of Unbounded_String :=
     [To_Unbounded_String ("re:"), To_Unbounded_String ("fwd:"),
      To_Unbounded_String ("fw:"), To_Unbounded_String ("aw:"),
      To_Unbounded_String ("wg:"), To_Unbounded_String ("r:")];

   function Read_File (Path : String; Limit : Positive) return String is
      use GNAT.OS_Lib;
      Fd : constant File_Descriptor := Open_Read (Path, Binary);
   begin
      if Fd = Invalid_FD then
         Report ("cannot read " & Path);
         return "";
      end if;
      declare
         Wanted : constant Natural :=
           Natural (Long_Long_Integer'Min
             (Long_Long_Integer (File_Length (Fd)),
              Long_Long_Integer (Limit)));
         Data   : String (1 .. Wanted);
         Got    : constant Integer :=
           (if Wanted = 0 then 0 else Read (Fd, Data'Address, Wanted));
      begin
         Close (Fd);
         return Data (1 .. Natural'Max (Got, 0));
      end;
   end Read_File;

   --  A message's header, up to the empty line that ends it, read Head_Size
   --  at a time: a mailing list's runs past 16 KB with its Received, DKIM and
   --  ARC lines, From and Date coming last. At most Head_Most.
   Head_Most : constant := 1024 * 1024;

   function Read_Head (Path : String) return String is
      use GNAT.OS_Lib;
      Fd : constant File_Descriptor := Open_Read (Path, Binary);
   begin
      if Fd = Invalid_FD then
         Report ("cannot read " & Path);
         return "";
      end if;
      declare
         Size : constant Natural :=
           Natural (Long_Long_Integer'Min
             (Long_Long_Integer (File_Length (Fd)), Head_Most));
         Data : String (1 .. Size);
         Got  : Natural := 0;
         N    : Integer;
      begin
         while Got < Size loop
            N := Read (Fd, Data (Got + 1)'Address, Natural'Min (Head_Size, Size - Got));
            exit when N <= 0;
            declare
               --  From a little before what is new: the empty line may straddle.
               From : constant Positive := Natural'Max (1, Got - 2);
            begin
               Got := Got + N;
               exit when Ada.Strings.Fixed.Index
                   (Data (From .. Got), [Character'Val (10), Character'Val (10)]) > 0
                 or else Ada.Strings.Fixed.Index
                   (Data (From .. Got),
                    [Character'Val (10), Character'Val (13), Character'Val (10)]) > 0;
            end;
         end loop;
         Close (Fd);
         return Data (1 .. Got);
      end;
   end Read_Head;

   function Status_Of (File_Name : String; From_New : Boolean) return Character
   is
      use Ada.Strings.Fixed;
      Mark  : constant Natural := Index (File_Name, ":2,");
      Flags : constant String :=
        (if Mark = 0 then "" else File_Name (Mark + 3 .. File_Name'Last));
   begin
      if Index (Flags, "q") /= 0 then
         return 'Q';
      elsif Index (Flags, "D") /= 0 then
         return 'D';
      elsif Index (Flags, "z") /= 0 then
         return 'Z';
      elsif Index (Flags, "s") /= 0 then
         return 'S';
      elsif From_New or else Index (Flags, "S") = 0 then
         return 'U';
      elsif Index (Flags, "R") /= 0 then
         return 'R';
      elsif Index (Flags, "P") /= 0 then
         return 'F';
      end if;
      return ' ';
   end Status_Of;

   --  Whether the file name carries the Flagged flag: the star. Like the
   --  status, it is read from the name whenever the mailbox is loaded, so
   --  a star set elsewhere (another client, the server at the next check)
   --  shows up here too.
   function Starred_Of (File_Name : String) return Boolean is
      Mark : constant Natural := Ada.Strings.Fixed.Index (File_Name, ":2,");
   begin
      return Mark /= 0
        and then Ada.Strings.Fixed.Index
          (File_Name (Mark + 3 .. File_Name'Last), "F") /= 0;
   end Starred_Of;

   --  The subject as sorted: lower case, without Re:, Fwd: and their kin.
   function Subject_Key (Subject : String) return String is
      use Ada.Characters.Handling;
      Low : constant String := Trimmed (To_Lower (Subject));
   begin
      for Prefix of Prefixes loop
         declare
            P : constant String := To_String (Prefix);
         begin
            if Low'Length >= P'Length
              and then Low (Low'First .. Low'First + P'Length - 1) = P
            then
               return Subject_Key (Low (Low'First + P'Length .. Low'Last));
            end if;
         end;
      end loop;
      return Low;
   end Subject_Key;

   function Last_Slash (Path : String) return Natural is
   begin
      for I in reverse Path'Range loop
         if Path (I) = '/' then
            return I;
         end if;
      end loop;
      return 0;
   end Last_Slash;

   function File_Part (Path : String) return String is
     (Path (Last_Slash (Path) + 1 .. Path'Last));

   --  The Maildir that holds Path, which is in its cur/ or new/.
   function Maildir_Of (Path : String) return String is
      Dir : constant String := Path (Path'First .. Last_Slash (Path) - 1);
   begin
      return Dir (Dir'First .. Last_Slash (Dir) - 1);
   end Maildir_Of;

   procedure Set_Keys (M : in out Message) is
   begin
      M.Who_Key := new String'
        (Ada.Characters.Handling.To_Lower (To_String (M.Who)));
      M.Subject_Key := new String'(Subject_Key (To_String (M.Subject)));
   end Set_Keys;

   function Parsed (Path : String) return Message is
      use Ada.Strings.Fixed;
      use Mail_Header;
      use type Dirs.File_Size;
      Raw      : constant String := Read_Head (Path);
      M        : Message;
      Text     : String (1 .. 40);
      Last     : Natural;
      Priority : constant String := Field (Raw, "x-priority");
      Label    : constant String := Field (Raw, "x-grumpydove-label");
      Kind     : constant String := Field (Raw, "content-type");
      Score    : constant String := Field (Raw, "x-grumpydove-junk");
      --  bogofilter's, on mail that came before the map
      Bogosity : constant String := Field (Raw, "x-bogosity");
      Mark     : constant Natural := Index (Bogosity, "spamicity=");
   begin
      M.Who := To_Unbounded_String (Who (Field (Raw, "from")));
      M.Subject := To_Unbounded_String (Decode_Words (Field (Raw, "subject")));
      Parse_Date (Field (Raw, "date"), M.Minutes, Text, Last);
      M.Date := To_Unbounded_String (Text (1 .. Last));
      M.Size_K := Natural ((Dirs.Size (Path) + 1023) / 1024);
      if Priority'Length > 0 and then Priority (Priority'First) in '1' .. '5'
      then
         M.Priority :=
           Character'Pos (Priority (Priority'First)) - Character'Pos ('0');
      end if;
      if Label'Length > 0 and then Label (Label'First) in '1' .. '7' then
         M.Label := Character'Pos (Label (Label'First)) - Character'Pos ('0');
      end if;
      M.Attached := Index (Kind, "ultipart/mixed") /= 0;
      if Score'Length > 0 then
         begin
            M.Junk := Integer'Max (0, Integer'Min (100, Integer'Value (Score)));
         exception
            when Constraint_Error =>
               null;  -- not a number: not scored
         end;
      elsif Mark > 0 then
         declare
            From : constant Positive := Mark + 10;
            Stop : Natural := From;
         begin
            while Stop <= Bogosity'Last
              and then Bogosity (Stop) in '0' .. '9' | '.'
            loop
               Stop := Stop + 1;
            end loop;
            M.Junk := Integer'Max (0, Integer'Min (100, Integer
              (Float'Value (Bogosity (From .. Stop - 1)) * 100.0)));
         exception
            when Constraint_Error =>
               null;  -- not a number: not scored
         end;
      end if;
      return M;
   end Parsed;

   ---------------
   -- Summaries --
   ---------------

   Summary_Name : constant String := "/.hyades-summary";
   --  3: every header read to its end. A summary of 1 or 2 was written
   --  from the first 16 KB of each header, which may lack a long mailing
   --  list header's From, Date or Subject: its mailbox is read again once.
   --  4: dates count their time zone; before, the sender's clock was taken.
   Summary_Head : constant String := "hyades-summary 4";
   Tab          : constant Character := Character'Val (9);

   package Summary_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (Key_Type => String, Element_Type => Message, Hash => Ada.Strings.Hash,
      Equivalent_Keys => "=");

   function Base_Of (File_Name : String) return String is
      Mark : constant Natural := Ada.Strings.Fixed.Index (File_Name, ":2,");
   begin
      return (if Mark = 0 then File_Name
              else File_Name (File_Name'First .. Mark - 1));
   end Base_Of;

   function Clean (S : String) return String is
      Result : String := S;
   begin
      for C of Result loop
         if C in Tab | Character'Val (10) | Character'Val (13) then
            C := ' ';
         end if;
      end loop;
      return Result;
   end Clean;

   function Entry_Line (Base : String; M : Message) return String is
     (Base & Tab & Trimmed (M.Size_K'Image) & Tab & Trimmed (M.Minutes'Image)
      & Tab & Trimmed (M.Priority'Image) & Tab & Trimmed (M.Label'Image) & Tab
      & (if M.Attached then "1" else "0") & Tab & Clean (To_String (M.Date))
      & Tab & Clean (To_String (M.Who))
      & Tab & Clean (To_String (M.Subject)) & Tab & Trimmed (M.Junk'Image));

   type Text_Access is access String;
   procedure Free_Text is new Ada.Unchecked_Deallocation (String, Text_Access);

   function Read_All (Path : String) return Text_Access is
      use GNAT.OS_Lib;
      Fd : constant File_Descriptor := Open_Read (Path, Binary);
   begin
      if Fd = Invalid_FD then
         return null;
      end if;
      declare
         Data : Text_Access := new String (1 .. Natural (File_Length (Fd)));
         Got  : Natural := 0;
         N    : Integer;
      begin
         while Got < Data'Last loop
            N := Read (Fd, Data (Got + 1)'Address, Data'Last - Got);
            exit when N <= 0;
            Got := Got + N;
         end loop;
         Close (Fd);
         if Got /= Data'Last then
            Free_Text (Data);
         end if;
         return Data;
      end;
   end Read_All;

   --  One line of the summary, later lines overriding earlier ones. A line
   --  that does not parse is ignored, and its message read again.
   procedure Take_Line (Line : String; Map : in out Summary_Maps.Map) is
      Stops : array (1 .. 10) of Natural := [others => 0];
      Count : Natural := 0;
      M     : Message;
   begin
      if Line'Length > 1 and then Line (Line'First) = '-' then
         Map.Exclude (Line (Line'First + 1 .. Line'Last));
         return;
      end if;
      for I in Line'Range loop
         if Line (I) = Tab and then Count < 9 then
            Count := Count + 1;
            Stops (Count) := I;
         end if;
      end loop;
      if Count not in 8 .. 9 then  -- 8: written before the junk score
         return;
      end if;
      Stops (Count + 1) := Line'Last + 1;
      M.Size_K := Natural'Value (Line (Stops (1) + 1 .. Stops (2) - 1));
      M.Minutes :=
        Long_Long_Integer'Value (Line (Stops (2) + 1 .. Stops (3) - 1));
      M.Priority := Natural'Value (Line (Stops (3) + 1 .. Stops (4) - 1));
      M.Label := Natural'Value (Line (Stops (4) + 1 .. Stops (5) - 1));
      M.Attached := Line (Stops (5) + 1 .. Stops (6) - 1) = "1";
      M.Date := To_Unbounded_String (Line (Stops (6) + 1 .. Stops (7) - 1));
      M.Who := To_Unbounded_String (Line (Stops (7) + 1 .. Stops (8) - 1));
      M.Subject := To_Unbounded_String (Line (Stops (8) + 1 .. Stops (9) - 1));
      if Count = 9 then
         M.Junk := Integer'Value (Line (Stops (9) + 1 .. Line'Last));
      end if;
      Map.Include (Line (Line'First .. Stops (1) - 1), M);
   exception
      when others =>
         null;
   end Take_Line;

   --  Returns how many lines the file held.
   procedure Read_Summary
     (Dir : String; Map : in out Summary_Maps.Map; Lines : out Natural)
   is
      Data : Text_Access := Read_All (Dir & Summary_Name);
      I    : Natural := 1;
      LF   : constant Character := Character'Val (10);
   begin
      Lines := 0;
      if Data = null then
         return;
      end if;
      while I <= Data'Last loop
         declare
            J : Natural := I;
         begin
            while J <= Data'Last and then Data (J) /= LF loop
               J := J + 1;
            end loop;
            if Lines = 0 and then Data (I .. J - 1) /= Summary_Head then
               Mail_Log.Write ("summary of " & Dir & " is of an older format: "
                               & "its messages are read again");
               Map.Clear;
               exit;
            end if;
            if Lines > 0 and then J <= Data'Last then  -- a torn last line is not taken
               Take_Line (Data (I .. J - 1), Map);
            end if;
            Lines := Lines + 1;
            I := J + 1;
         end;
      end loop;
      Free_Text (Data);
   end Read_Summary;

   procedure Append_Summary (Dir, Line : String) is
      use Ada.Text_IO;
      Path : constant String := Dir & Summary_Name;
      File : File_Type;
   begin
      if not Dirs.Exists (Path) then
         return;  -- nothing to correct: the next opening reads the messages
      end if;
      Open (File, Append_File, Path);
      Put_Line (File, Line);
      Close (File);
   exception
      when Error : others =>
         Report ("cannot append to " & Path & ": "
                 & Ada.Exceptions.Exception_Information (Error));
   end Append_Summary;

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

   procedure Write_Summary (Dir : String; B : Box_Access) is
      use GNAT.OS_Lib;
      Path : constant String := Dir & Summary_Name;
      Temp : constant String := Path & ".tmp";
      LF   : constant Character := Character'Val (10);
      Fd   : File_Descriptor := Invalid_FD;
      Ok   : Boolean := False;
   begin
      Fd := Create_File (Temp, Binary);
      if Fd = Invalid_FD then
         Report ("cannot create " & Temp);
         return;
      end if;
      declare
         Text : Unbounded_String := To_Unbounded_String (Summary_Head & LF);
      begin
         for M of B.Messages loop
            Append
              (Text,
               Entry_Line (Base_Of (File_Part (To_String (M.Path))), M) & LF);
         end loop;
         declare
            Flat : constant String := To_String (Text);
         begin
            Ok := Write (Fd, Flat'Address, Flat'Length) = Flat'Length
              and then Sync (int (Fd)) = 0;
         end;
      end;
      Close (Fd);
      Fd := Invalid_FD;
      if Ok then
         Rename_File (Temp, Path, Ok);
      end if;
      if Ok and then not Synced (Dir) then
         Report ("cannot sync " & Dir);
      elsif not Ok then
         Report ("cannot write " & Path);
      end if;
   exception
      when Error : others =>
         if Fd /= Invalid_FD then
            Close (Fd);
         end if;
         Report ("cannot write " & Path & ": "
                 & Ada.Exceptions.Exception_Information (Error));
   end Write_Summary;

   --  Names only: readdir costs nothing, a stat for each file would.
   procedure Load_Dir
     (B     : Box_Access; Dir : String; From_New : Boolean;
      Known : Summary_Maps.Map; Found, Fresh : in out Natural)
   is
      use GNAT.Directory_Operations;
      Handle : Dir_Type;
      Name   : String (1 .. 1024);
      Last   : Natural;
   begin
      if not Dirs.Exists (Dir) then  -- Thunderbird creates new/ only when needed
         return;
      end if;
      Open (Handle, Dir);
      loop
         Read (Handle, Name, Last);
         exit when Last = 0;
         if Name (1) /= '.' then
            declare
               File : constant String := Name (1 .. Last);
               Path : constant String := Dir & "/" & File;
               Base : constant String := Base_Of (File);
               At_Base : constant Summary_Maps.Cursor := Known.Find (Base);
               M    : Message;
            begin
               if Summary_Maps.Has_Element (At_Base) then
                  M := Summary_Maps.Element (At_Base);
                  Found := Found + 1;
               else
                  M := Parsed (Path);
                  Fresh := Fresh + 1;
               end if;
               Set_Keys (M);
               M.Path := To_Unbounded_String (Path);
               M.Status := Status_Of (File, From_New);
               M.Starred := Starred_Of (File);
               B.Messages.Append (M);
               B.Total := B.Total + long (M.Size_K);
            exception
               when Error : others =>
                  Report (Path & ": "
                          & Ada.Exceptions.Exception_Information (Error));
            end;
         end if;
      end loop;
      Close (Handle);
   end Load_Dir;

   ----------
   -- Sort --
   ----------

   type Sort_Key is record
      Number  : Long_Long_Integer := 0;
      Text    : GNAT.Strings.String_Access;
      Minutes : Long_Long_Integer := 0;
   end record;
   type Key_Array is array (Positive range <>) of Sort_Key;
   type Key_Access is access Key_Array;
   procedure Free_Keys is new Ada.Unchecked_Deallocation (Key_Array, Key_Access);

   Keys : Key_Access;

   function Earlier (Left, Right : Positive) return Boolean is
      use type GNAT.Strings.String_Access;
      A : Sort_Key renames Keys (Left);
      B : Sort_Key renames Keys (Right);

      function Less (X, Y : Sort_Key) return Boolean is
        (if X.Text /= null then X.Text.all < Y.Text.all
         else X.Number < Y.Number);
   begin
      if Less (A, B) then
         return not Sort_Down;
      elsif Less (B, A) then
         return Sort_Down;
      elsif A.Minutes /= B.Minutes then
         return A.Minutes < B.Minutes;
      end if;
      return Left < Right;
   end Earlier;

   procedure Sort_Order is new Ada.Containers.Generic_Array_Sort
     (Index_Type   => Positive,
      Element_Type => Positive,
      Array_Type   => Order_Array,
      "<"          => Earlier);

   --  Row_Of's inverse of Order, rebuilt wherever Order changes.
   procedure Index_Rows (B : Box_Access) is
   begin
      B.Rows.Clear;
      for I in B.Order'Range loop
         B.Rows.Include (B.Order (I), I);
      end loop;
   end Index_Rows;

   function Open (Folder : int; Total_K : out long) return int is
   begin
      Total_K := 0;
      if Folder not in Boxes'Range then
         return -1;
      end if;
      if Boxes (Folder) = null then
         declare
            Path : constant String := Mail_Folders.Path_Of (Folder);
            B    : constant Box_Access := new Box;
         begin
            if Path = "" then
               return -1;
            end if;
            declare
               Known : Summary_Maps.Map;
               Lines, Found, Fresh : Natural := 0;
            begin
               Read_Summary (Path, Known, Lines);
               Load_Dir (B, Path & "/cur", False, Known, Found, Fresh);
               Load_Dir (B, Path & "/new", True, Known, Found, Fresh);
               Mail_Log.Write
                 ("summary of " & Path & ":" & Found'Image & " known,"
                  & Fresh'Image & " read," & Lines'Image & " lines");
               if Fresh > 0 or else Lines /= Found + 1 then
                  Write_Summary (Path, B);
               end if;
            end;
            Boxes (Folder) := B;
            Commit (Folder);
         end;
      --  Held since a filing or a check without a window: what the server
      --  renamed, removed or brought since is taken in before it is shown.
      elsif Absorb (Folder) > 0 then
         Commit (Folder);
      end if;
      Total_K := Boxes (Folder).Total;
      return int (Boxes (Folder).Order'Length);
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return -1;
   end Open;

   function C_String (P : System.Address) return String is
      function Strlen (S : System.Address) return size_t
      with Import, Convention => C, External_Name => "strlen";
      Text : String (1 .. Natural (Strlen (P))) with Import, Address => P;
   begin
      return Text;
   end C_String;

   function Put (S : String; Buf : System.Address; Cap : int) return int is
      N      : constant Natural := Natural'Min (S'Length, Natural (Cap));
      Target : String (1 .. N) with Import, Address => Buf;
   begin
      Target := S (S'First .. S'First + N - 1);
      return int (N);
   end Put;

   function Cell
     (Folder, Row, Column : int; Buf : System.Address; Cap : int) return int
   is
   begin
      declare
      B : constant Box_Access := Boxes (Folder);
      M : Message renames
        B.Messages.Constant_Reference (B.Order (Positive (Row + 1)));
      begin
      return Put
        ((case Column is
            when 0      =>
              (if M.Status = 'U' then Bullet
               elsif M.Status = ' ' then ""
               else [1 => M.Status]),
            when 1      => (if M.Starred then Star else ""),
            when 2      => Trimmed (Natural'Image (M.Priority)),
            when 3      => (if M.Attached then "1" else ""),
            when 4      =>
              (if M.Label = 0 then ""
               else "Label" & Natural'Image (M.Label)),
            when 5      => To_String (M.Who),
            when 6      => To_String (M.Date),
            when 7      => Trimmed (Natural'Image (M.Size_K)),
            when 9      => (if M.Junk < 0 then "" else Trimmed (M.Junk'Image)),
            when others => To_String (M.Subject)),
         Buf, Cap);
      end;
   exception
      when Error : others =>
         Report ("Cell" & Folder'Image & Row'Image & Column'Image & ": "
                 & Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Cell;

   function Message_Body
     (Folder, Row : int; Buf : System.Address; Cap : int) return int
   is
   begin
      declare
      use Mail_Header;
      LF  : constant Character := Character'Val (10);
      B   : constant Box_Access := Boxes (Folder);
      M   : Message renames
        B.Messages.Constant_Reference (B.Order (Positive (Row + 1)));
      Raw : constant String := Read_File (To_String (M.Path), Body_Size);
      Whole : constant Boolean := Raw'Length < Body_Size;

      function Pgp_Line (Text : String) return String is
        (if Text = "" then "" else "PGP: " & Text & LF);
      begin
      return Put
        ((if Whole then Pgp_Line (Mail_Pgp.Outcome_Now (Raw, To_String (M.Path)))
          else "PGP: not checked, the message is over 1 MB" & LF)
         & "Date: " & To_UTF_8 (Field (Raw, "date")) & LF
         & "From: " & Decode_Words (Field (Raw, "from")) & LF
         & "To: " & Decode_Words (Field (Raw, "to")) & LF
         & "Subject: " & Decode_Words (Field (Raw, "subject")) & LF & LF
         & Mail_Mime.Readable (Raw),
         Buf, Cap);
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Message_Body;

   --  Larger than any mail worth decrypting here, and bounded.
   Whole_Limit : constant := 64 * 1024 * 1024;

   function With_Whole
     (Folder, Id : int; Buf : System.Address; Cap : int;
      Action : access function (Raw : String) return String) return int
   is
   begin
      declare
         Path : constant String :=
           To_String (Boxes (Folder).Messages (Positive (Id)).Path);
         use type Dirs.File_Size;
      begin
         if Dirs.Size (Path) > Whole_Limit then
            return Put ("The message is too large for this", Buf, Cap);
         end if;
         declare
            Data : Text_Access := Read_All (Path);
         begin
            if Data = null then
               Report ("cannot read " & Path);
               return 0;
            end if;
            return N : constant int := Put (Action (Data.all), Buf, Cap) do
               Free_Text (Data);
            end return;
         end;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return 0;
   end With_Whole;

   function Decrypt (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   is (With_Whole (Folder, Id, Buf, Cap, Mail_Pgp.Decrypted'Access));

   function Decrypt_File
     (Path : System.Address; Len : int; Buf : System.Address; Cap : int)
      return int
   is
      Where : String (1 .. Natural (Len)) with Import, Address => Path;
      use type Dirs.File_Size;
   begin
      if Dirs.Size (Where) > Whole_Limit then
         return Put ("The message is too large for this", Buf, Cap);
      end if;
      declare
         Data : Text_Access := Read_All (Where);
      begin
         if Data = null then
            Report ("cannot read " & Where);
            return 0;
         end if;
         return N : constant int := Put (Mail_Pgp.Decrypted (Data.all), Buf, Cap) do
            Free_Text (Data);
         end return;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Decrypt_File;

   function Key_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   is (With_Whole (Folder, Id, Buf, Cap, Mail_Pgp.Key_Data'Access));

   function Sender (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   is
   begin
      declare
         use Mail_Header;
         M    : Message renames
           Boxes (Folder).Messages.Constant_Reference (Positive (Id));
         Raw  : constant String := Read_Head (To_String (M.Path));
         From : constant String := Field (Raw, "from");
      begin
         return Put (Clean (Who (From)) & Tab & Clean (Address (From)), Buf, Cap);
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Sender;

   function Header_Of
     (Folder, Id : int; Name : System.Address; Buf : System.Address; Cap : int)
      return int
   is
   begin
      declare
         use Mail_Header;
         Key : constant String := C_String (Name);
         M   : Message renames
           Boxes (Folder).Messages.Constant_Reference (Positive (Id));
         Raw : constant String := Read_Head (To_String (M.Path));
      begin
         return Put (Decode_Words (Field (Raw, Key)), Buf, Cap);
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Header_Of;

   function Plain_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   is (With_Whole (Folder, Id, Buf, Cap, Mail_Mime.Plain_Text'Access));

   function Html_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   is (With_Whole (Folder, Id, Buf, Cap, Mail_Mime.Html_Text'Access));

   function Attachments_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   is (With_Whole (Folder, Id, Buf, Cap, Mail_Mime.Attachments'Access));

   function Path_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   is
   begin
      return Put (To_String (Boxes (Folder).Messages (Positive (Id)).Path), Buf, Cap);
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Path_Of;

   function Images_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   is (With_Whole (Folder, Id, Buf, Cap, Mail_Mime.Inline_Images'Access));

   function Sheet_Of (Folder, Id : int; Buf : System.Address; Cap : int)
      return int
   is
      Status : Character;
   begin
      Status := Boxes (Folder).Messages (Positive (Id)).Status;
      return With_Whole
        (Folder, Id, Buf, Cap,
         (case Status is
             when 'D' | 'Q' => Mail_Compose.Sheet_Of'Access,
             when 'S' | 'Z' => Mail_Compose.Sheet_Of_Sent'Access,
             when others    => Mail_Compose.Sheet_Of_Received'Access));
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Sheet_Of;

   procedure Sort (Folder, Column, Descending : int) is
   begin
      Sort_Down := Descending /= 0;
      declare
         B : constant Box_Access := Boxes (Folder);
      begin
         Keys := new Key_Array (1 .. Natural (B.Messages.Length));
         for I in Keys'Range loop
            declare
               M : Message renames B.Messages.Constant_Reference (I);
            begin
               Keys (I).Minutes := M.Minutes;
               case Column is
                  when 0 =>
                     Keys (I).Number := Character'Pos (M.Status);
                  when 1 =>
                     Keys (I).Number := (if M.Starred then 1 else 0);
                  when 2 =>
                     Keys (I).Number := Long_Long_Integer (M.Priority);
                  when 3 =>
                     Keys (I).Number := (if M.Attached then 0 else 1);
                  when 4 =>
                     Keys (I).Number := Long_Long_Integer (M.Label);
                  when 5 =>
                     Keys (I).Text := M.Who_Key;
                  when 7 =>
                     Keys (I).Number := Long_Long_Integer (M.Size_K);
                  when 8 =>
                     Keys (I).Text := M.Subject_Key;
                  when 9 =>
                     Keys (I).Number := Long_Long_Integer (M.Junk);
                  when others =>
                     Keys (I).Number := M.Minutes;
               end case;
            end;
         end loop;
         Sort_Order (B.Order.all);
         Index_Rows (B);
         Free_Keys (Keys);
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
   end Sort;

   --  Never replaces a file: rename(2) would, silently.
   function Renamed (From, To : String) return Boolean is
      Done : Boolean;
   begin
      if From = To then
         return True;
      end if;
      if GNAT.OS_Lib.Is_Regular_File (To) then
         Report ("refusing to replace " & To);
         return False;
      end if;
      GNAT.OS_Lib.Rename_File (From, To, Done);
      if Done then
         Mail_Log.Write ("rename " & From & " -> " & To);
      else
         Report ("rename failed " & From & " -> " & To);
      end if;
      return Done;
   end Renamed;

   --  The file name with one flag set or cleared, the others kept in order.
   function Flagged
     (Name : String; Flag : Character; On : Boolean) return String
   is
      use Ada.Strings.Fixed;
      Mark : constant Natural := Index (Name, ":2,");
      Base : constant String :=
        (if Mark = 0 then Name else Name (Name'First .. Mark - 1));
      Old  : constant String :=
        (if Mark = 0 then "" else Name (Mark + 3 .. Name'Last));
      Kept : Unbounded_String;
      Put  : Boolean := not On;
   begin
      for C of Old loop
         if not Put and then C > Flag then
            Append (Kept, Flag);
            Put := True;
         end if;
         if C /= Flag then
            Append (Kept, C);
         elsif not Put then
            Append (Kept, Flag);
            Put := True;
         end if;
      end loop;
      if not Put then
         Append (Kept, Flag);
      end if;
      return Base & ":2," & To_String (Kept);
   end Flagged;

   procedure Mark_Read (Folder, Row, Read : int) is
   begin
      declare
      B  : constant Box_Access := Boxes (Folder);
      Id : constant Positive := B.Order (Positive (Row + 1));
      M  : Message := B.Messages (Id);
      Was : constant String := To_String (M.Path);
      Now : constant String :=
        Maildir_Of (Was) & "/cur/" & Flagged (File_Part (Was), 'S', Read /= 0);
      begin
      if Renamed (Was, Now) then
         M.Path := To_Unbounded_String (Now);
         M.Status := Status_Of (File_Part (Now), False);
         B.Messages.Replace_Element (Id, M);
         Mail_Pending.Note_Seen (Now, Read /= 0);
      end if;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
   end Mark_Read;

   --  Value /= 0 sets the Flagged flag in the file's name (the star),
   --  0 clears it. The rename carries the flag, so the star survives
   --  every later move and reads back at the next load.
   procedure Set_Starred (Folder, Row, Value : int) is
   begin
      declare
      B   : constant Box_Access := Boxes (Folder);
      Id  : constant Positive := B.Order (Positive (Row + 1));
      M   : Message := B.Messages (Id);
      Was : constant String := To_String (M.Path);
      Now : constant String :=
        Maildir_Of (Was) & "/cur/"
        & Flagged (File_Part (Was), 'F', Value /= 0);
      begin
         if Value not in 0 .. 1 or else M.Starred = (Value /= 0) then
            return;
         end if;
         if Renamed (Was, Now) then
            M.Path := To_Unbounded_String (Now);
            M.Starred := Value /= 0;
            B.Messages.Replace_Element (Id, M);
            Mail_Pending.Note_Starred (Now, Value /= 0);
         end if;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
   end Set_Starred;

   --  Replaces field Name (lower case) by Line, or removes it if Line is "".
   --  The file on disk changes in one rename, or not at all.
   function Rewritten (Path, Name, Line : String) return Boolean is
      use GNAT.OS_Lib;
      use Mail_Header;
      type Text_Access is access String;
      procedure Free_Text is new Ada.Unchecked_Deallocation (String, Text_Access);
      LF    : constant Character := Character'Val (10);
      CR    : constant Character := Character'Val (13);
      Limit : constant := 256 * 1024 * 1024;
      Fd    : File_Descriptor := Open_Read (Path, Binary);
      Temp  : constant String :=
        Maildir_Of (Path) & "/tmp/" & File_Part (Path) & ".hyades";
      Raw   : Text_Access;
      Kept  : Unbounded_String;
      Ok    : Boolean := False;
   begin
      if Fd = Invalid_FD then
         Report ("cannot read " & Path);
         return False;
      end if;
      if File_Length (Fd) > Limit then
         Close (Fd);
         Report ("too large to rewrite: " & Path);
         return False;
      end if;
      Raw := new String (1 .. Natural (File_Length (Fd)));
      declare
         Got : Natural := 0;
         N   : Integer;
      begin
         while Got < Raw'Last loop
            N := Read (Fd, Raw (Got + 1)'Address, Raw'Last - Got);
            exit when N <= 0;
            Got := Got + N;
         end loop;
         Close (Fd);
         if Got /= Raw'Last then
            Report ("short read of " & Path);
            Free_Text (Raw);
            return False;
         end if;
      end;

      declare
         Crlf : constant Boolean :=
           Raw'Length > 1 and then Line_End (Raw.all, 1) in 2 .. Raw'Last
           and then Raw (Line_End (Raw.all, 1) - 1) = CR;
         EOL  : constant String :=
           (if Crlf then CR & LF else [1 => LF]);
         Stop : constant Positive := Body_Start (Raw.all);
         I    : Positive := 1;
      begin
         while I < Stop loop
            declare
               J : constant Positive := Line_End (Raw.all, I);
               K : Positive := J;
            begin
               exit when J = I or else (J = I + 1 and then Raw (I) = CR);
               while K < Raw'Last and then K + 1 < Stop
                 and then Raw (K + 1) in ' ' | Character'Val (9)
               loop
                  K := Line_End (Raw.all, K + 1);
               end loop;
               declare
                  Whole : constant String :=
                    Raw (I .. Natural'Min (K, Raw'Last));
                  Low   : constant String :=
                    Ada.Characters.Handling.To_Lower (Whole);
               begin
                  if Low'Length <= Name'Length
                    or else Low (1 .. Name'Length + 1) /= Name & ":"
                  then
                     Append (Kept, Whole);
                     if Whole (Whole'Last) /= LF then
                        Append (Kept, EOL);
                     end if;
                  end if;
               end;
               I := K + 1;
            end;
         end loop;
         if Line /= "" then
            Append (Kept, Line & EOL);
         end if;

         Fd := Create_File (Temp, Binary);
         if Fd = Invalid_FD then
            Report ("cannot create " & Temp);
            Free_Text (Raw);
            return False;
         end if;
         declare
            Head : constant String := To_String (Kept);
            Size : constant Integer := Raw'Last - I + 1;
         begin
            Ok := Write (Fd, Head'Address, Head'Length) = Head'Length
              and then (Size <= 0
                        or else Write (Fd, Raw (I)'Address, Size) = Size)
              and then Sync (int (Fd)) = 0;
         end;
         Close (Fd);
      end;
      Free_Text (Raw);

      if Ok then
         Rename_File (Temp, Path, Ok);
      end if;
      if Ok then
         Mail_Log.Write ("rewrote " & Name & " of " & Path & ": " & Line);
      else
         Report ("rewrite failed, original kept: " & Path);
         Delete_File (Temp, Ok);
         Ok := False;
      end if;
      return Ok;
   end Rewritten;

   --  Before a change: a crash during it then costs a re-read, not a lie.
   procedure Forget (M : Message) is
      Path : constant String := To_String (M.Path);
   begin
      Append_Summary (Maildir_Of (Path), "-" & Base_Of (File_Part (Path)));
   end Forget;

   procedure Remember (M : Message) is
      Path : constant String := To_String (M.Path);
   begin
      Append_Summary
        (Maildir_Of (Path), Entry_Line (Base_Of (File_Part (Path)), M));
   end Remember;

   procedure Set_Priority (Folder, Row, Value : int) is
   begin
      declare
      B  : constant Box_Access := Boxes (Folder);
      Id : constant Positive := B.Order (Positive (Row + 1));
      M  : Message := B.Messages (Id);
      begin
      if Value not in 1 .. 5 then
         return;
      end if;
      Forget (M);
      if Rewritten
        (To_String (M.Path), "x-priority",
         (if Value = 3 then "" else "X-Priority:" & Value'Image))
      then
         M.Priority := Natural (Value);
         B.Messages.Replace_Element (Id, M);
         Remember (M);
      end if;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
   end Set_Priority;

   procedure Set_Label (Folder, Row, Value : int) is
   begin
      declare
      B  : constant Box_Access := Boxes (Folder);
      Id : constant Positive := B.Order (Positive (Row + 1));
      M  : Message := B.Messages (Id);
      begin
      if Value not in 0 .. 7 then
         return;
      end if;
      Forget (M);
      if Rewritten
        (To_String (M.Path), "x-grumpydove-label",
         (if Value = 0 then "" else "X-GrumpyDove-Label:" & Value'Image))
      then
         M.Label := Natural (Value);
         B.Messages.Replace_Element (Id, M);
         Remember (M);
      end if;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
   end Set_Label;

   procedure Set_Status (Folder, Row, Value : int) is
      use Ada.Strings.Fixed;
   begin
      if Value not in 0 .. 6 then
         return;
      end if;
      declare
         B    : constant Box_Access := Boxes (Folder);
         Id   : constant Positive := B.Order (Positive (Row + 1));
         M    : Message := B.Messages (Id);
         Was  : constant String := To_String (M.Path);
         Name : constant String := File_Part (Was);
         Mark : constant Natural := Index (Name, ":2,");
         Old  : constant String :=
           (if Mark = 0 then "" else Name (Mark + 3 .. Name'Last));
         Written : constant Boolean :=
           Index (Old, "q") /= 0 or else Index (Old, "D") /= 0
           or else Index (Old, "s") /= 0;
         Kept : Unbounded_String;
      begin
         if Index (Old, "z") /= 0 then
            Report ("Set_Status: being sent, left as it is: " & Was);
            return;
         elsif Written /= (Value >= 4) then
            Report ("Set_Status: status" & Value'Image & " is not for " & Was);
            return;
         end if;
         for C of Old loop
            if C not in 'S' | 'R' | 'P' | 'q' | 'D' | 's' then
               Append (Kept, C);
            end if;
         end loop;
         case Value is
            when 1 => Append (Kept, "S");
            when 2 => Append (Kept, "RS");
            when 3 => Append (Kept, "PS");
            when 4 => Append (Kept, "q");
            when 5 => Append (Kept, "D");
            when 6 => Append (Kept, "s");
            when others => null;
         end case;
         declare
            Merged : String := To_String (Kept);
         begin
            for I in Merged'Range loop  -- Maildir wants the flags in order
               for J in I + 1 .. Merged'Last loop
                  if Merged (J) < Merged (I) then
                     declare
                        T : constant Character := Merged (I);
                     begin
                        Merged (I) := Merged (J);
                        Merged (J) := T;
                     end;
                  end if;
               end loop;
            end loop;
            declare
               Now : constant String :=
                 Maildir_Of (Was) & "/cur/" & Base_Of (Name) & ":2," & Merged;
            begin
               if Now = Was then
                  return;
               end if;
               if Renamed (Was, Now) then
                  M.Path := To_Unbounded_String (Now);
                  M.Status := Status_Of (File_Part (Now), False);
                  B.Messages.Replace_Element (Id, M);
                  if not Written then
                     Mail_Pending.Note_Seen (Now, Value /= 0);
                  end if;
                  Mail_Log.Write ("status" & Value'Image & ": " & Now);
               end if;
            end;
         end;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
   end Set_Status;

   procedure Set_Trash (Folder, Mark_Read : int) is
   begin
      Trash_Folder := Folder;
      Trash_Mark := Mark_Read /= 0;
   end Set_Trash;

   function Move (Folder, Id, Target : int) return int is
   begin
      declare
      B    : constant Box_Access := Boxes (Folder);
      Goal : constant String := Mail_Folders.Path_Of (Target);
      M    : Message := B.Messages (Positive (Id));
      Was  : constant String := To_String (M.Path);
      Name : constant String :=
        (if Target = Trash_Folder and then Trash_Mark
         then Flagged (File_Part (Was), 'S', True)
         else File_Part (Was));
      Now  : constant String := Goal & "/cur/" & Name;
      begin
      if Goal = "" or else Folder = Target or else M.Gone then
         Report ("cannot move " & Was & " to folder" & Target'Image);
         return 0;
      end if;
      if not Renamed (Was, Now) then
         return 0;
      end if;
      Mail_Pending.Note_Move (Was, Goal);
      B.Total := B.Total - long (M.Size_K);
      M.Gone := True;
      B.Messages.Replace_Element (Positive (Id), M);
      if Boxes (Target) /= null then
         M.Gone := False;
         M.Path := To_Unbounded_String (Now);
         if Target = Trash_Folder and then Trash_Mark then
            M.Status := Status_Of (Name, False);
         end if;
         Boxes (Target).Messages.Append (M);
         Boxes (Target).Total := Boxes (Target).Total + long (M.Size_K);
      end if;
      return 1;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Move;

   procedure Commit (Folder : int) is
      B : constant Box_Access :=
        (if Folder in Boxes'Range then Boxes (Folder) else null);
      Count : Natural := 0;
   begin
      if B = null then
         return;
      end if;
      for M of B.Messages loop
         if not M.Gone then
            Count := Count + 1;
         end if;
      end loop;
      Free (B.Order);
      B.Order := new Order_Array (1 .. Count);
      Count := 0;
      for I in 1 .. Natural (B.Messages.Length) loop
         if not B.Messages (I).Gone then
            Count := Count + 1;
            B.Order (Count) := I;
         end if;
      end loop;
      Index_Rows (B);
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
   end Commit;

   function Empty (Folder : int) return int is
      Total_K : long;
      Rows    : constant int := Open (Folder, Total_K);
      Count   : int := 0;
   begin
      if Rows < 0 then
         return 0;
      end if;
      declare
         B : constant Box_Access := Boxes (Folder);
      begin
         for I in 1 .. Natural (B.Messages.Length) loop
            declare
               M    : Message := B.Messages (I);
               Done : Boolean;
            begin
               if not M.Gone then
                  GNAT.OS_Lib.Delete_File (To_String (M.Path), Done);
                  if Done then
                     Mail_Log.Write ("unlink " & To_String (M.Path));
                     B.Total := B.Total - long (M.Size_K);
                     M.Gone := True;
                     B.Messages.Replace_Element (I, M);
                     Count := Count + 1;
                  else
                     Report ("unlink failed " & To_String (M.Path));
                  end if;
               end if;
            end;
         end loop;
      end;
      Commit (Folder);
      return Count;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return Count;
   end Empty;

   function Purge (Folder, Id : int) return int is
      B    : constant Box_Access := Boxes (Folder);
      M    : Message := B.Messages (Positive (Id));
      Done : Boolean;
   begin
      if M.Gone then
         return 0;
      end if;
      GNAT.OS_Lib.Delete_File (To_String (M.Path), Done);
      if not Done then
         Report ("unlink failed " & To_String (M.Path));
         return 0;
      end if;
      Mail_Log.Write ("purge " & To_String (M.Path));
      B.Total := B.Total - long (M.Size_K);
      M.Gone := True;
      B.Messages.Replace_Element (Positive (Id), M);
      return 1;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Purge;

   Sequence : Natural := 0;

   function Fresh_Name return String is
      use Ada.Calendar;
   begin
      Sequence := Sequence + 1;
      return Trimmed (Long_Long_Integer'Image
                        (Long_Long_Integer
                           (Clock - Time_Of (2000, 1, 1, 0.0))))
        & "." & Trimmed (Integer'Image
                           (GNAT.OS_Lib.Pid_To_Integer
                              (GNAT.OS_Lib.Current_Process_Id)))
        & "." & Trimmed (Sequence'Image) & ".hyades";
   end Fresh_Name;

   --  The file appears whole or not at all: tmp/ first, then one rename.
   function Stored (Dir, File, Content : String) return Boolean is
      use GNAT.OS_Lib;
      Temp : constant String := Dir & "/tmp/" & File;
      Fd   : constant File_Descriptor := Create_File (Temp, Binary);
      Ok   : Boolean;
   begin
      if Fd = Invalid_FD then
         Report ("cannot create " & Temp);
         return False;
      end if;
      Ok := Write (Fd, Content'Address, Content'Length) = Content'Length
        and then Sync (int (Fd)) = 0;
      Close (Fd);
      if not Ok then
         Report ("cannot write " & Temp);
         Delete_File (Temp, Ok);
         return False;
      end if;
      return Renamed (Temp, Dir & "/cur/" & File);
   end Stored;

   procedure Mark_Origin (Folder, Id : int; Flag : Character) is
      B    : constant Box_Access := Boxes (Folder);
      M    : Message := B.Messages (Positive (Id));
      Was  : constant String := To_String (M.Path);
      Name : constant String := File_Part (Was);
      Mark : constant Natural := Ada.Strings.Fixed.Index (Name, ":2,");
      Base : constant String := Base_Of (Name);
      Old  : constant String :=
        (if Mark = 0 then "" else Name (Mark + 3 .. Name'Last));
   begin
      if Ada.Strings.Fixed.Index (Old, [1 => Flag]) /= 0 then
         return;
      end if;
      declare
         Merged : String := Old & Flag;
         Now    : Unbounded_String;
      begin
         for I in Merged'Range loop  -- Maildir wants the flags in order
            for J in I + 1 .. Merged'Last loop
               if Merged (J) < Merged (I) then
                  declare
                     T : constant Character := Merged (I);
                  begin
                     Merged (I) := Merged (J);
                     Merged (J) := T;
                  end;
               end if;
            end loop;
         end loop;
         Now := To_Unbounded_String
           (Maildir_Of (Was) & "/cur/" & Base & ":2," & Merged);
         if Renamed (Was, To_String (Now)) then
            M.Path := Now;
            M.Status := Status_Of (File_Part (To_String (Now)), False);
            B.Messages.Replace_Element (Positive (Id), M);
         end if;
      end;
   end Mark_Origin;

   function Compose
     (Out_Box : int; Sheet : System.Address; Len : int;
      Html : System.Address; Html_Len : int;
      Queue, Encrypt, Sign, Kind, Origin_Folder, Origin_Id, Draft : int;
      Status  : System.Address; Cap : int) return int
   is
   begin
      declare
         use Mail_Compose;
         Text    : String (1 .. Natural (Len)) with Import, Address => Sheet;
         Styled  : String (1 .. Natural (Html_Len)) with Import, Address => Html;
         Dir     : constant String := Mail_Folders.Path_Of (Out_Box);
         Which   : constant Origin_Kind := Origin_Kind'Val (Natural (Kind));
         Origin  : Text_Access;
         Content : Unbounded_String;
         Failure : Unbounded_String;
         Saved_Id : int := 0;
         Total   : long;
         Rows    : constant int := Open (Out_Box, Total);
         pragma Unreferenced (Rows);
      begin
         if Dir = "" then
            Report ("no Out mailbox");
            return -Put ("There is no Out mailbox", Status, Cap);
         end if;
         if Which /= None then
            Origin := Read_All
              (To_String (Boxes (Origin_Folder).Messages
                            (Positive (Origin_Id)).Path));
            if Origin = null then
               Report ("cannot read the original message");
               return -Put ("Cannot read the original", Status, Cap);
            end if;
         end if;
         Build (Text, Styled, Queue /= 0, Which,
                (if Origin = null then "" else Origin.all),
                Encrypt /= 0, Sign /= 0, Content, Failure);
         Free_Text (Origin);
         if Length (Failure) = 0 and then Queue /= 0 and then Which = Reply
           and then Wants_Fcc (Text) and then Mail_Folders.Path_Of (Origin_Folder) /= ""
         then
            Content := "X-GrumpyDove-Fcc: " & Mail_Folders.Path_Of (Origin_Folder)
              & ASCII.LF & Content;
         end if;
         if Length (Failure) > 0 then
            declare
               N : constant int := Put (To_String (Failure), Status, Cap);
            begin
               Mail_Log.Write ("compose refused: " & To_String (Failure));
               return -N;
            end;
         end if;
         declare
            File : constant String :=
              Fresh_Name & ":2," & (if Queue /= 0 then "Sq" else "DS");
            Full : constant String := Dir & "/cur/" & File;
            Data : constant String := To_String (Content);
         begin
            if not Stored (Dir, File, Data) then
               return -Put ("Cannot write the message", Status, Cap);
            end if;
            declare
               B : constant Box_Access := Boxes (Out_Box);
               M : Message := Parsed (Full);
            begin
               Set_Keys (M);
               M.Path := To_Unbounded_String (Full);
               M.Status := Status_Of (File, False);
               B.Messages.Append (M);
               B.Total := B.Total + long (M.Size_K);
               Saved_Id := int (B.Messages.Length);
            end;
         end;
         if Draft >= 0 then
            declare
               B    : constant Box_Access := Boxes (Out_Box);
               M    : Message := B.Messages (Positive (Draft));
               Done : Boolean;
            begin
               GNAT.OS_Lib.Delete_File (To_String (M.Path), Done);
               if Done then
                  Mail_Log.Write ("replaced draft " & To_String (M.Path));
                  B.Total := B.Total - long (M.Size_K);
                  M.Gone := True;
                  B.Messages.Replace_Element (Positive (Draft), M);
               else
                  Report ("cannot remove old draft " & To_String (M.Path));
               end if;
            end;
         end if;
         Commit (Out_Box);
         if Queue /= 0 and then Kind in 1 .. 2 then
            Mark_Origin
              (Origin_Folder, Origin_Id, (if Kind = 1 then 'R' else 'P'));
         end if;
         return Saved_Id;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Compose;

   function Last_Id (Folder : int) return int is
     (int (Boxes (Folder).Messages.Length));

   function Id_Of (Folder, Row : int) return int is
   begin
      return int (Boxes (Folder).Order (Positive (Row + 1)));
   exception
      when Error : others =>
         Report ("Id_Of" & Folder'Image & Row'Image & ": "
                 & Ada.Exceptions.Exception_Information (Error));
         return 1;
   end Id_Of;

   --  Moves message Id from one state flag to another, in one rename.
   function Reflagged (B : Box_Access; Id : Positive; From, To : Character)
      return String
   is
      use Ada.Strings.Fixed;
      M    : Message := B.Messages (Id);
      Was  : constant String := To_String (M.Path);
      Name : constant String := File_Part (Was);
      Mark : constant Natural := Index (Name, ":2,");
      Flag : constant Natural :=
        (if Mark = 0 then 0 else Index (Name (Mark .. Name'Last), [1 => From]));
   begin
      if Flag = 0 then
         Report ("no flag " & From & " in " & Was);
         return "";
      end if;
      declare
         New_Name : String := Name;
      begin
         New_Name (Flag) := To;
         declare
            Now : constant String := Maildir_Of (Was) & "/cur/" & New_Name;
         begin
            if not Renamed (Was, Now) then
               return "";
            end if;
            M.Path := To_Unbounded_String (Now);
            M.Status := Status_Of (New_Name, False);
            B.Messages.Replace_Element (Id, M);
            return Now;
         end;
      end;
   end Reflagged;

   function Forget (Folder : int) return int is
   begin
      if Folder in Boxes'Range then
         Unread_Cache (Folder).Valid := False;
         if Boxes (Folder) /= null then
            declare
               B : Box_Access := Boxes (Folder);
            begin
               Boxes (Folder) := null;
               Free (B.Order);
               Free_Box (B);
            end;
         end if;
      end if;
      return 0;
   end Forget;

   function Queue_Sent (Folder, Id : int; Persona : System.Address; Len : int)
      return int
   is
      Who : String (1 .. Natural (Len)) with Import, Address => Persona;
   begin
      declare
         Path : constant String :=
           To_String (Boxes (Folder).Messages (Positive (Id)).Path);
         Name : constant String := Base_Of (File_Part (Path));
         Raw  : Text_Access := Read_All (Path);
         From, Rcpt, Wire, Error : Unbounded_String;
      begin
         if Raw = null then
            Report ("ERR sent copy: cannot read " & Path);
            return 0;
         end if;
         Mail_Send.Prepare (Raw.all, From, Rcpt, Wire, Error);
         Free_Text (Raw);
         if Length (Error) > 0 then
            Report ("ERR sent copy: " & To_String (Error));
            return 0;
         end if;
         Mail_Imap.Queue_Sent (Who, To_String (Wire), Name);
      end;
      return 1;
   exception
      when Error : others =>
         Report ("Queue_Sent: " & Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Queue_Sent;

   function Absorb (Folder : int) return int is
      B     : constant Box_Access :=
        (if Folder in Boxes'Range then Boxes (Folder) else null);
      Added : Natural := 0;
   begin
      if B = null then
         return 0;
      end if;
      declare
         use GNAT.Directory_Operations;
         Path  : constant String := Mail_Folders.Path_Of (Folder);
         Known : Summary_Maps.Map;

         --  cur/'s names by their name flags aside, read once at the first
         --  file that went missing: the worker renames files for the
         --  server's flags, many at a time.
         package Stem_Maps is new Ada.Containers.Indefinite_Hashed_Maps
           (Key_Type => String, Element_Type => String,
            Hash => Ada.Strings.Hash, Equivalent_Keys => "=");
         Cur_Names : Stem_Maps.Map;
         Cur_Read  : Boolean := False;

         function Now_Named (Stem : String) return String is
         begin
            if not Cur_Read then
               Cur_Read := True;
               if Dirs.Exists (Path & "/cur") then
                  declare
                     Handle : Dir_Type;
                     Name   : String (1 .. 1024);
                     Last   : Natural;
                  begin
                     Open (Handle, Path & "/cur");
                     loop
                        Read (Handle, Name, Last);
                        exit when Last = 0;
                        if Name (1) /= '.' then
                           Cur_Names.Include
                             (Base_Of (Name (1 .. Last)), Name (1 .. Last));
                        end if;
                     end loop;
                     Close (Handle);
                  end;
               end if;
            end if;
            return (if Cur_Names.Contains (Stem) then Cur_Names.Element (Stem)
                    else "");
         end Now_Named;

         procedure Look (Dir : String; From_New : Boolean) is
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
               exit when Last = 0;
               if Name (1) /= '.'
                 and then not Known.Contains (Base_Of (Name (1 .. Last)))
               then
                  declare
                     Full : constant String := Dir & "/" & Name (1 .. Last);
                     M    : Message := Parsed (Full);
                  begin
                     Set_Keys (M);
                     M.Path := To_Unbounded_String (Full);
                     M.Status := Status_Of (Name (1 .. Last), From_New);
                     B.Messages.Append (M);
                     B.Total := B.Total + long (M.Size_K);
                     Added := Added + 1;
                  end;
               end if;
            end loop;
            Close (Handle);
         end Look;
      begin
         for M of B.Messages loop
            --  Mail_Imap renames a file for the server's flags and removes the
            --  ones the server dropped or past the personality's limit.
            if not M.Gone and then not Dirs.Exists (To_String (M.Path)) then
               declare
                  Stem  : constant String :=
                    Base_Of (File_Part (To_String (M.Path)));
                  Found : constant String := Now_Named (Stem);
               begin
                  if Found /= "" then
                     M.Path := To_Unbounded_String (Path & "/cur/" & Found);
                     M.Status := Status_Of (Found, False);
                  else
                     M.Gone := True;
                     B.Total := B.Total - long (M.Size_K);
                  end if;
                  Added := Added + 1;
               end;
            end if;
            Known.Include (Base_Of (File_Part (To_String (M.Path))), M);
         end loop;
         Look (Path & "/cur", False);
         Look (Path & "/new", True);
      end;
      return int (Added);
   exception
      when Error : others =>
         Report ("Absorb: " & Ada.Exceptions.Exception_Information (Error));
         return int (Added);
   end Absorb;

   function Unread (Folder : int) return int is
      use GNAT.Directory_Operations;
      use Ada.Calendar;
      Path  : constant String := Mail_Folders.Path_Of (Folder);
      Count : Natural := 0;

      --  A stamp no real directory has, for one that is not there: Look skips
      --  it too, and no real mtime is this.
      No_Stamp : constant Time := Time_Of (1901, 1, 1, 0.0);

      function Stamp (Dir : String) return Time is
        (if Dirs.Exists (Dir) then Dirs.Modification_Time (Dir)
         else No_Stamp);

      procedure Look (Dir : String; From_New : Boolean) is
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
            exit when Last = 0;
            if Name (1) /= '.'
              and then Status_Of (Name (1 .. Last), From_New) = 'U'
            then
               Count := Count + 1;
            end if;
         end loop;
         Close (Handle);
      end Look;
   begin
      if Path = "" then
         return 0;
      end if;
      declare
         --  Taken before the count: a change during it is caught by the
         --  next call's comparison, never hidden by it.
         Cur_Stamp : constant Time := Stamp (Path & "/cur");
         New_Stamp : constant Time := Stamp (Path & "/new");
      begin
         if Folder in Unread_Cache'Range then
            declare
               Mark : Unread_Mark renames Unread_Cache (Folder);
            begin
               if Mark.Valid
                 and then Mark.Path = To_Unbounded_String (Path)
                 and then Mark.Cur_Stamp = Cur_Stamp
                 and then Mark.New_Stamp = New_Stamp
               then
                  return int (Mark.Count);
               end if;
            end;
         end if;
         Look (Path & "/cur", False);
         Look (Path & "/new", True);
         if Folder in Unread_Cache'Range then
            declare
               Mark : Unread_Mark renames Unread_Cache (Folder);
            begin
               Mark.Path := To_Unbounded_String (Path);
               Mark.Cur_Stamp := Cur_Stamp;
               Mark.New_Stamp := New_Stamp;
               Mark.Count := Count;
               Mark.Valid := True;
            end;
         end if;
         return int (Count);
      end;
   exception
      when Error : others =>
         Report ("Unread: " & Ada.Exceptions.Exception_Information (Error));
         return int (Count);
   end Unread;

   --  Minutes since 1970, UTC.
   function Minutes_Now return Long_Long_Integer is
      use Ada.Calendar;
      Epoch : constant Time :=
        Ada.Calendar.Formatting.Time_Of (1970, 1, 1, 0.0, Time_Zone => 0);
   begin
      return Long_Long_Integer (Clock - Epoch) / 60;
   end Minutes_Now;

   --  When a queued message may go, from its X-GrumpyDove-Send-At; 0: any time.
   function Send_At_Of (Path : String) return Long_Long_Integer is
      Value : constant String :=
        Trimmed (Mail_Header.Field (Read_Head (Path), "x-grumpydove-send-at"));
   begin
      if Value'Length = 0 or else Value'Length > 12 then
         return 0;
      end if;
      for C of Value loop
         if C not in '0' .. '9' then
            return 0;
         end if;
      end loop;
      return Long_Long_Integer'Value (Value);
   end Send_At_Of;

   procedure Set_Send_At (Folder, Row, Value : int) is
   begin
      declare
         B  : constant Box_Access := Boxes (Folder);
         Id : constant Positive := B.Order (Positive (Row + 1));
         M  : constant Message := B.Messages (Id);
      begin
         if M.Status /= 'Q' or else Value < 0 then
            Report ("Set_Send_At: not a queued message: " & To_String (M.Path));
            return;
         end if;
         Forget (M);
         if Rewritten
           (To_String (M.Path), "x-grumpydove-send-at",
            (if Value = 0 then "" else "X-GrumpyDove-Send-At: " & Trimmed (Value'Image)))
         then
            B.Messages.Replace_Element (Id, M);
            Remember (M);
            Mail_Log.Write ("send at" & Value'Image & ": " & To_String (M.Path));
         end if;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
   end Set_Send_At;

   function Due_Queued (Folder : int; Buf : System.Address; Cap : int)
      return int
   is
      Target  : String (1 .. Natural (Cap)) with Import, Address => Buf;
      Used    : Natural := 0;
      Now     : constant Long_Long_Integer := Minutes_Now;
      Total_K : long;
   begin
      --  Out may not have been opened yet: it is read first, as Empty does.
      if Open (Folder, Total_K) < 0 then
         return 0;
      end if;
      declare
         B : constant Box_Access := Boxes (Folder);
      begin
         for Id in 1 .. Natural (B.Messages.Length) loop
            if B.Messages (Id).Status = 'Q' and then not B.Messages (Id).Gone then
               declare
                  At_Time : constant Long_Long_Integer :=
                    Send_At_Of (To_String (B.Messages (Id).Path));
                  Line    : constant String :=
                    Trimmed (Id'Image) & Character'Val (10);
               begin
                  if At_Time > 0 and then At_Time <= Now
                    and then Used + Line'Length < Target'Last
                  then
                     Target (Used + 1 .. Used + Line'Length) := Line;
                     Used := Used + Line'Length;
                  end if;
               end;
            end if;
         end loop;
      end;
      return int (Used);
   exception
      when Error : others =>
         Report ("Due_Queued: " & Ada.Exceptions.Exception_Information (Error));
         return int (Used);
   end Due_Queued;

   function Claim_Queued (Folder : int; Buf : System.Address; Cap : int)
      return int
   is
      Now    : constant Long_Long_Integer := Minutes_Now;
      Target : String (1 .. Natural (Cap)) with Import, Address => Buf;
      Used   : Natural := 0;
   begin
      declare
         B : constant Box_Access := Boxes (Folder);
      begin
         for Id in 1 .. Natural (B.Messages.Length) loop
            if B.Messages (Id).Status = 'Q' and then not B.Messages (Id).Gone
              and then Used + 8192 < Target'Last
              and then Send_At_Of (To_String (B.Messages (Id).Path)) <= Now
            then
               declare
                  Now  : constant String := Reflagged (B, Id, 'q', 'z');
                  Line : constant String :=
                    Trimmed (Id'Image) & Character'Val (9) & Now
                    & Character'Val (10);
               begin
                  if Now /= "" then
                     Target (Used + 1 .. Used + Line'Length) := Line;
                     Used := Used + Line'Length;
                  end if;
               end;
            end if;
         end loop;
      end;
      return int (Used);
   exception
      when Error : others =>
         Report ("Claim_Queued: "
                 & Ada.Exceptions.Exception_Information (Error));
         return int (Used);
   end Claim_Queued;

   --  A reply asked for a copy in its original's mailbox (Options > Replying,
   --  Fcc): it goes there read, without the private line that named it.
   procedure Copy_Sent (Path : String) is
      Data : Text_Access := Read_All (Path);
   begin
      if Data = null then
         return;
      end if;
      declare
         Goal : constant String := Mail_Header.Field (Data.all, "x-grumpydove-fcc");
         Root : constant String := Mail_Folders.Root & "/";
         File : constant String := Fresh_Name & ":2,S";
      begin
         if Goal /= "" then
            if Goal'Length <= Root'Length
              or else Goal (Goal'First .. Goal'First + Root'Length - 1) /= Root
              or else Ada.Strings.Fixed.Index (Goal, "..") /= 0
              or else not Dirs.Exists (Goal & "/cur")
            then
               Report ("ERR fcc: no mailbox " & Goal);
            elsif Stored (Goal, File, Data.all) then
               if not Rewritten (Goal & "/cur/" & File, "x-grumpydove-fcc", "") then
                  Report ("ERR fcc: the copy keeps its private line: " & File);
               end if;
               Mail_Pending.Note_Copy (Goal, File);
               Mail_Log.Write ("fcc " & Goal & "/cur/" & File);
            else
               Report ("ERR fcc: cannot write in " & Goal);
            end if;
         end if;
      end;
      Free_Text (Data);
   exception
      when Error : others =>
         Free_Text (Data);
         Report ("ERR fcc: " & Ada.Exceptions.Exception_Message (Error));
   end Copy_Sent;

   procedure Send_Done (Folder, Id, Sent : int) is
      Now : constant String :=
        Reflagged (Boxes (Folder), Positive (Id), 'z',
                   (if Sent /= 0 then 's' else 'q'));
   begin
      if Now = "" then
         Report ("ERR after sending: the message stays marked as being sent, id"
                 & Id'Image);
      else
         Mail_Log.Write ((if Sent /= 0 then "sent " else "back in the queue ")
                         & Now);
         if Sent /= 0 then
            Copy_Sent (Now);
         end if;
      end if;
   exception
      when Error : others =>
         Report ("Send_Done: " & Ada.Exceptions.Exception_Information (Error));
   end Send_Done;

   function Id_Named (Folder : int; Name : System.Address; Len : int) return int
   is
      Wanted : String (1 .. Natural (Len)) with Import, Address => Name;
      B      : constant Box_Access := Boxes (Folder);
   begin
      --  Messages that came in since the last call join the index; a
      --  lookup per message stays a lookup, not a walk of the mailbox.
      for I in B.Named + 1 .. Natural (B.Messages.Length) loop
         declare
            Path : constant String := To_String (B.Messages (I).Path);
         begin
            B.Names.Include (Base_Of (File_Part (Path)), I);
         end;
      end loop;
      B.Named := Natural (B.Messages.Length);
      declare
         At_Name : constant Name_Maps.Cursor := B.Names.Find (Wanted);
      begin
         if Name_Maps.Has_Element (At_Name) then
            declare
               I : constant Positive := Name_Maps.Element (At_Name);
               M : Message renames B.Messages.Constant_Reference (I);
            begin
               if not M.Gone
                 and then Base_Of (File_Part (To_String (M.Path))) = Wanted
               then
                  return int (I);
               end if;
            end;
         end if;
      end;
      --  A name is a message's for good, flags aside: one moved away and
      --  back was appended again, and the index took its new Id then.
      return -1;
   exception
      when Error : others =>
         Report ("Id_Named" & Folder'Image & ": "
                 & Ada.Exceptions.Exception_Information (Error));
         return -1;
   end Id_Named;

   function Row_Of (Folder, Id : int) return int is
   begin
      declare
         B : constant Box_Access := Boxes (Folder);
      begin
         if B.Rows.Contains (Positive (Id)) then
            return int (B.Rows.Element (Positive (Id)) - 1);
         end if;
      end;
      return 0;
   exception
      when Error : others =>
         Report ("Row_Of" & Folder'Image & Id'Image & ": "
                 & Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Row_Of;

end Mail_Boxes;
