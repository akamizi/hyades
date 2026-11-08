with Ada.Characters.Handling;
with Ada.Containers.Generic_Array_Sort;
with Ada.Containers.Vectors;
with Ada.Directories;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.Unchecked_Deallocation;
with GNAT.OS_Lib;

with Mail_Folders;
with Mail_Header;
with Mail_Log;
with Mail_Mime;

package body Mail_Boxes is

   package Dirs renames Ada.Directories;

   Head_Size : constant := 16 * 1024;
   Body_Size : constant := 1024 * 1024;

   type Message is record
      Path, Who, Subject, Date : Unbounded_String;
      Who_Key, Subject_Key     : Unbounded_String;
      Minutes  : Long_Long_Integer := 0;
      Size_K   : Natural := 0;
      Status   : Character := ' ';
      Priority : Natural range 1 .. 5 := 3;
      Label    : Natural range 0 .. 7 := 0;
      Attached : Boolean := False;
      Gone     : Boolean := False;
   end record;

   package Message_Vectors is new Ada.Containers.Vectors (Positive, Message);

   type Order_Array is array (Positive range <>) of Positive;
   type Order_Access is access Order_Array;
   procedure Free is new Ada.Unchecked_Deallocation (Order_Array, Order_Access);

   type Box is record
      Messages : Message_Vectors.Vector;
      Order    : Order_Access;
      Total    : long := 0;
   end record;
   type Box_Access is access Box;

   Boxes : array (int range 0 .. 4095) of Box_Access;

   Bullet : constant String :=
     Character'Val (16#E2#) & Character'Val (16#80#) & Character'Val (16#A2#);

   Sorting     : Box_Access;
   Sort_Column : int := 5;
   Sort_Down   : Boolean := False;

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

   function Status_Of (File_Name : String; From_New : Boolean) return Character
   is
      use Ada.Strings.Fixed;
      Mark  : constant Natural := Index (File_Name, ":2,");
      Flags : constant String :=
        (if Mark = 0 then "" else File_Name (Mark + 3 .. File_Name'Last));
   begin
      if From_New or else Index (Flags, "S") = 0 then
         return 'U';
      elsif Index (Flags, "R") /= 0 then
         return 'R';
      elsif Index (Flags, "P") /= 0 then
         return 'F';
      end if;
      return ' ';
   end Status_Of;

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

   procedure Add (B : Box_Access; Path, File_Name : String;
                  Size : Dirs.File_Size; From_New : Boolean)
   is
      use Ada.Strings.Fixed;
      use Mail_Header;
      use type Dirs.File_Size;
      Raw      : constant String := Read_File (Path, Head_Size);
      M        : Message;
      Text     : String (1 .. 40);
      Last     : Natural;
      Priority : constant String := Field (Raw, "x-priority");
      Label    : constant String := Field (Raw, "x-grumpydove-label");
      Kind     : constant String := Field (Raw, "content-type");
   begin
      M.Path := To_Unbounded_String (Path);
      M.Who := To_Unbounded_String (Who (Field (Raw, "from")));
      M.Subject := To_Unbounded_String (Decode_Words (Field (Raw, "subject")));
      Parse_Date (Field (Raw, "date"), M.Minutes, Text, Last);
      M.Date := To_Unbounded_String (Text (1 .. Last));
      M.Size_K := Natural ((Size + 1023) / 1024);
      M.Status := Status_Of (File_Name, From_New);
      if Priority'Length > 0 and then Priority (Priority'First) in '1' .. '5'
      then
         M.Priority :=
           Character'Pos (Priority (Priority'First)) - Character'Pos ('0');
      end if;
      if Label'Length > 0 and then Label (Label'First) in '1' .. '7' then
         M.Label := Character'Pos (Label (Label'First)) - Character'Pos ('0');
      end if;
      M.Who_Key := To_Unbounded_String
        (Ada.Characters.Handling.To_Lower (To_String (M.Who)));
      M.Subject_Key := To_Unbounded_String (Subject_Key (To_String (M.Subject)));
      M.Attached := Index (Kind, "ultipart/mixed") /= 0;
      B.Messages.Append (M);
      B.Total := B.Total + long (M.Size_K);
   end Add;

   procedure Load_Dir (B : Box_Access; Dir : String; From_New : Boolean) is
      use Dirs;
      Search : Search_Type;
      Item   : Directory_Entry_Type;
   begin
      if not Exists (Dir) then  -- Thunderbird creates new/ only when needed
         return;
      end if;
      Start_Search (Search, Dir, "", [Ordinary_File => True, others => False]);
      while More_Entries (Search) loop
         Get_Next_Entry (Search, Item);
         begin
            Add (B, Full_Name (Item), Simple_Name (Item), Size (Item),
                 From_New);
         exception
            when Error : others =>
               Report (Full_Name (Item) & ": "
                       & Ada.Exceptions.Exception_Message (Error));
         end;
      end loop;
      End_Search (Search);
   end Load_Dir;

   function Earlier (Left, Right : Positive) return Boolean is
      A : Message renames Sorting.Messages.Constant_Reference (Left);
      B : Message renames Sorting.Messages.Constant_Reference (Right);

      function Less (X, Y : Message) return Boolean is
        (case Sort_Column is
            when 0      => X.Status < Y.Status,
            when 1      => X.Priority < Y.Priority,
            when 2      => X.Attached > Y.Attached,
            when 3      => X.Label < Y.Label,
            when 4      => X.Who_Key < Y.Who_Key,
            when 6      => X.Size_K < Y.Size_K,
            when 7      => X.Subject_Key < Y.Subject_Key,
            when others => X.Minutes < Y.Minutes);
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
            Load_Dir (B, Path & "/cur", False);
            Load_Dir (B, Path & "/new", True);
            Boxes (Folder) := B;
            Commit (Folder);
         end;
      end if;
      Total_K := Boxes (Folder).Total;
      return int (Boxes (Folder).Order'Length);
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
         return -1;
   end Open;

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
            when 1      => Trimmed (Natural'Image (M.Priority)),
            when 2      => (if M.Attached then "1" else ""),
            when 3      =>
              (if M.Label = 0 then ""
               else "Label" & Natural'Image (M.Label)),
            when 4      => To_String (M.Who),
            when 5      => To_String (M.Date),
            when 6      => Trimmed (Natural'Image (M.Size_K)),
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
      begin
      return Put
        ("Date: " & To_UTF_8 (Field (Raw, "date")) & LF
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

   procedure Sort (Folder, Column, Descending : int) is
   begin
      Sorting := Boxes (Folder);
      Sort_Column := Column;
      Sort_Down := Descending /= 0;
      Sort_Order (Sorting.Order.all);
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
   end Sort;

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

   --  The file name with the Seen flag set or cleared, flags kept in order.
   function Flagged (Name : String; Seen : Boolean) return String is
      use Ada.Strings.Fixed;
      Mark : constant Natural := Index (Name, ":2,");
      Base : constant String :=
        (if Mark = 0 then Name else Name (Name'First .. Mark - 1));
      Old  : constant String :=
        (if Mark = 0 then "" else Name (Mark + 3 .. Name'Last));
      Kept : Unbounded_String;
      Put  : Boolean := not Seen;
   begin
      for C of Old loop
         if not Put and then C > 'S' then
            Append (Kept, 'S');
            Put := True;
         end if;
         if C /= 'S' then
            Append (Kept, C);
         elsif not Put then
            Append (Kept, 'S');
            Put := True;
         end if;
      end loop;
      if not Put then
         Append (Kept, 'S');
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
        Maildir_Of (Was) & "/cur/" & Flagged (File_Part (Was), Read /= 0);
      begin
      if Renamed (Was, Now) then
         M.Path := To_Unbounded_String (Now);
         M.Status := Status_Of (File_Part (Now), False);
         B.Messages.Replace_Element (Id, M);
      end if;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
   end Mark_Read;

   function Sync (Fd : int) return int
   with Import, Convention => C, External_Name => "fsync";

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
        Maildir_Of (Path) & "/tmp/" & File_Part (Path) & ".grumpydove";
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

   procedure Set_Priority (Folder, Row, Value : int) is
   begin
      declare
      B  : constant Box_Access := Boxes (Folder);
      Id : constant Positive := B.Order (Positive (Row + 1));
      M  : Message := B.Messages (Id);
      begin
      if Value in 1 .. 5
        and then Rewritten
          (To_String (M.Path), "x-priority",
           (if Value = 3 then "" else "X-Priority:" & Value'Image))
      then
         M.Priority := Natural (Value);
         B.Messages.Replace_Element (Id, M);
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
      if Value in 0 .. 7
        and then Rewritten
          (To_String (M.Path), "x-grumpydove-label",
           (if Value = 0 then "" else "X-GrumpyDove-Label:" & Value'Image))
      then
         M.Label := Natural (Value);
         B.Messages.Replace_Element (Id, M);
      end if;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Information (Error));
   end Set_Label;

   function Move (Folder, Id, Target : int) return int is
   begin
      declare
      B    : constant Box_Access := Boxes (Folder);
      Goal : constant String := Mail_Folders.Path_Of (Target);
      M    : Message := B.Messages (Positive (Id));
      Was  : constant String := To_String (M.Path);
      Now  : constant String := Goal & "/cur/" & File_Part (Was);
      begin
      if Goal = "" or else Folder = Target or else M.Gone then
         Report ("cannot move " & Was & " to folder" & Target'Image);
         return 0;
      end if;
      if not Renamed (Was, Now) then
         return 0;
      end if;
      B.Total := B.Total - long (M.Size_K);
      M.Gone := True;
      B.Messages.Replace_Element (Positive (Id), M);
      if Boxes (Target) /= null then
         M.Gone := False;
         M.Path := To_Unbounded_String (Now);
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

   function Id_Of (Folder, Row : int) return int is
   begin
      return int (Boxes (Folder).Order (Positive (Row + 1)));
   exception
      when Error : others =>
         Report ("Id_Of" & Folder'Image & Row'Image & ": "
                 & Ada.Exceptions.Exception_Information (Error));
         return 1;
   end Id_Of;

   function Row_Of (Folder, Id : int) return int is
   begin
      declare
         Order : Order_Array renames Boxes (Folder).Order.all;
      begin
         for I in Order'Range loop
            if Order (I) = Positive (Id) then
               return int (I - 1);
            end if;
         end loop;
      end;
      return 0;
   exception
      when Error : others =>
         Report ("Row_Of" & Folder'Image & Id'Image & ": "
                 & Ada.Exceptions.Exception_Information (Error));
         return 0;
   end Row_Of;

end Mail_Boxes;
