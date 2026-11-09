with Ada.Containers.Indefinite_Hashed_Maps;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with Ada.Strings.Hash;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.Unchecked_Deallocation;
with GNAT.Directory_Operations;
with GNAT.OS_Lib;

with Mail_Folders;
with Mail_Header;
with Mail_Mime;
with Mail_Search;

package body Mail_Find is

   use type System.Address;

   LF  : constant Character := Character'Val (10);
   Tab : constant Character := Character'Val (9);

   Index_Name  : constant String := "/.grumpydove-text";
   Max_Raw     : constant := 32 * 1024 * 1024;
   Max_Text    : constant := 1024 * 1024;
   Max_Hits    : constant := 10_000;
   Buffer_Size : constant := 4 * 1024 * 1024;

   package Path_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (String, String, Ada.Strings.Hash, "=");

   type Text_Access is access String;
   procedure Free is new Ada.Unchecked_Deallocation (String, Text_Access);

   protected Channel is
      procedure Open;
      procedure Close;
      procedure Stop;
      function Stopped return Boolean;
      procedure Put (Line : String);
      procedure Take (Cap : Natural; Text : out Unbounded_String;
                      Busy : out Boolean);
   private
      Lines     : Unbounded_String;
      Running   : Boolean := False;
      Cancelled : Boolean := False;
   end Channel;

   protected body Channel is
      procedure Open is
      begin
         Lines := Null_Unbounded_String;
         Running := True;
         Cancelled := False;
      end Open;

      procedure Close is
      begin
         Running := False;
      end Close;

      procedure Stop is
      begin
         Cancelled := True;
      end Stop;

      function Stopped return Boolean is (Cancelled);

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
   end Channel;

   type Field_Kind is (Anywhere, From_Field, To_Field, Cc_Field, Subject_Field,
                       Body_Field);

   type Condition is record
      Field  : Field_Kind := Anywhere;
      Match  : Mail_Search.Match_Kind := Mail_Search.Contains;
      Needle : Unbounded_String;
   end record;

   type Parts is array (Field_Kind range From_Field .. Body_Field) of
     Unbounded_String;

   function Chmod (Path : String; Mode : int) return int
   with Import, Convention => C, External_Name => "chmod";

   --  Everything hostile that could end a line or a field of the index.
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

   function Cut (S : String; Size : Natural) return String is
     (if S'Length <= Size then S else S (S'First .. S'First + Size - 1));

   function Base_Of (Name : String) return String is
      Mark : constant Natural := Ada.Strings.Fixed.Index (Name, ":2,");
   begin
      return (if Mark = 0 then Name else Name (Name'First .. Mark - 1));
   end Base_Of;

   function Read_Raw (Path : String) return String is
      use GNAT.OS_Lib;
      Fd : constant File_Descriptor := Open_Read (Path, Binary);
   begin
      if Fd = Invalid_FD then
         return "";
      end if;
      declare
         Wanted : constant Natural :=
           Natural (Long_Long_Integer'Min
             (Long_Long_Integer (File_Length (Fd)),
              Long_Long_Integer (Max_Raw)));
         Data   : Text_Access := new String (1 .. Integer'Max (Wanted, 1));
         Got    : constant Integer :=
           (if Wanted = 0 then 0 else Read (Fd, Data.all'Address, Wanted));
      begin
         Close (Fd);
         return R : constant String := Data (1 .. Natural'Max (Got, 0)) do
            Free (Data);
         end return;
      end;
   end Read_Raw;

   --  The body with the names of the attachments; an inline encrypted message
   --  has nothing readable, and its armour is not worth finding.
   function Body_Of (Raw : String) return String is
      Text : constant String := Mail_Mime.Readable (Raw);
   begin
      if Ada.Strings.Fixed.Index (Text, "-----BEGIN PGP MESSAGE-----") /= 0 then
         return "";
      end if;
      return Clean (Cut (Text, Max_Text));
   end Body_Of;

   procedure Perform (Query : String) is
      use Mail_Header;

      Conditions : array (1 .. 2) of Condition;
      Join       : Natural := 0;
      Rebuild    : Boolean := False;
      Hits       : Natural := 0;
      Finished   : Boolean := False;

      function Holds (C : Condition; P : Parts) return Boolean is
         use Mail_Search;
         Needle : constant String := To_String (C.Needle);

         function On (F : Field_Kind; M : Match_Kind) return Boolean is
           (Holds (To_String (P (F)), Needle, M));
      begin
         if C.Field /= Anywhere then
            return On (C.Field, C.Match);
         elsif C.Match = Not_Contains then
            return (for all F in P'Range => On (F, Not_Contains));
         end if;
         return (for some F in P'Range => On (F, C.Match));
      end Holds;

      procedure Judge
        (Folder : int; Base : String; P : Parts; Date : String) is
      begin
         if Rebuild then
            return;
         end if;
         if (case Join is
                when 1 => Holds (Conditions (1), P)
                          and then Holds (Conditions (2), P),
                when 2 => Holds (Conditions (1), P)
                          or else Holds (Conditions (2), P),
                when others => Holds (Conditions (1), P))
         then
            Channel.Put
              ("+" & Tab & Ada.Strings.Fixed.Trim (Folder'Image, Ada.Strings.Both)
               & Tab & Base
               & Tab & Clean (Cut (Who (To_String (P (From_Field))), 200))
               & Tab & Date
               & Tab & Cut (To_String (P (Subject_Field)), 400));
            Hits := Hits + 1;
            if Hits = Max_Hits then
               Channel.Put ("=");
               Finished := True;
            end if;
         end if;
      end Judge;

      procedure Search_Folder (Folder : int) is
         use GNAT.OS_Lib;

         Root  : constant String := Mail_Folders.Path_Of (Folder);
         Index : constant String := Root & Index_Name;
         Names : Path_Maps.Map;
         Ended : Boolean := True;

         procedure List (Sub : String) is
            use GNAT.Directory_Operations;
            Dir   : Dir_Type;
            Entry_Name : String (1 .. 1024);
            Last  : Natural;
         begin
            if not Is_Directory (Root & Sub) then
               return;
            end if;
            Open (Dir, Root & Sub);
            loop
               Read (Dir, Entry_Name, Last);
               exit when Last = 0;
               if Entry_Name (1) /= '.' then
                  Names.Include
                    (Base_Of (Entry_Name (1 .. Last)),
                     Root & Sub & "/" & Entry_Name (1 .. Last));
               end if;
            end loop;
            Close (Dir);
         end List;

         --  A line whose shape is wrong, or of a message no longer here, is
         --  passed over; the first keeps its message in Names, to be re-read.
         procedure Line_Read (Line : String) is
            Stops : array (1 .. 6) of Natural := [others => 0];
            At_I  : Natural := Line'First - 1;
         begin
            for S of Stops loop
               At_I := Ada.Strings.Fixed.Index
                 (Line (At_I + 1 .. Line'Last), [1 => Tab]);
               if At_I = 0 then
                  return;
               end if;
               S := At_I;
            end loop;
            declare
               Base : constant String := Line (Line'First .. Stops (1) - 1);
               function Part (N : Positive) return Unbounded_String is
                 (To_Unbounded_String
                    (Line (Stops (N) + 1
                           .. (if N = 6 then Line'Last else Stops (N + 1) - 1))));
               C : Path_Maps.Cursor := Names.Find (Base);
            begin
               if Path_Maps.Has_Element (C) then
                  Names.Delete (C);
                  Judge (Folder, Base,
                         [From_Field => Part (1), To_Field => Part (2),
                          Cc_Field => Part (3), Subject_Field => Part (4),
                          Body_Field => Part (6)],
                         To_String (Part (5)));
               end if;
            end;
         end Line_Read;

         procedure Read_Index is
            Fd       : constant File_Descriptor := Open_Read (Index, Binary);
            Buf      : Text_Access;
            First    : Positive := 1;
            Last     : Natural := 0;
            Scan     : Positive := 1;
            Skipping : Boolean := False;
            Got      : Integer;
         begin
            if Fd = Invalid_FD then
               return;
            end if;
            Buf := new String (1 .. Buffer_Size);
            while not Finished and then not Channel.Stopped loop
               while Scan <= Last and then Buf (Scan) /= LF loop
                  Scan := Scan + 1;
               end loop;
               if Scan <= Last then
                  if Skipping then
                     Skipping := False;
                  else
                     Line_Read (Buf (First .. Scan - 1));
                  end if;
                  First := Scan + 1;
                  Scan := First;
               else
                  Buf (1 .. Last - First + 1) := Buf (First .. Last);
                  Last := Last - First + 1;
                  First := 1;
                  if Last = Buf'Last then
                     Skipping := True;
                     Last := 0;
                  end if;
                  Scan := Last + 1;
                  Got := Read (Fd, Buf (Last + 1)'Address, Buf'Last - Last);
                  exit when Got <= 0;
                  Ended := Buf (Last + Got) = LF;
                  Last := Last + Got;
               end if;
            end loop;
            Close (Fd);
            Free (Buf);
         end Read_Index;

         procedure Add_New is
            Fd      : File_Descriptor := Invalid_FD;
            Created : Boolean := False;
            Ignored : Integer;
            pragma Warnings (Off, Ignored);

            procedure Write_Line (S : String) is
            begin
               if Write (Fd, S'Address, S'Length) /= S'Length then
                  Channel.Put ("!" & Tab & "cannot write " & Index);
               end if;
            end Write_Line;

            procedure One (C : Path_Maps.Cursor) is
               Base : constant String := Path_Maps.Key (C);
            begin
               if Finished or else Channel.Stopped then
                  return;
               end if;
               declare
                  Raw : constant String := Read_Raw (Path_Maps.Element (C));
                  function Head (Name : String) return Unbounded_String is
                    (To_Unbounded_String
                       (Clean (Cut (To_UTF_8 (Decode_Words (Field (Raw, Name))),
                                    16 * 1024))));
                  P    : constant Parts :=
                    [From_Field    => Head ("from"),
                     To_Field      => Head ("to"),
                     Cc_Field      => Head ("cc"),
                     Subject_Field => Head ("subject"),
                     Body_Field    => To_Unbounded_String (Body_Of (Raw))];
                  Date    : String (1 .. 64);
                  Last    : Natural;
                  Minutes : Long_Long_Integer;
               begin
                  Parse_Date (Field (Raw, "date"), Minutes, Date, Last);
                  if Fd /= Invalid_FD then
                     Write_Line
                       (Base & Tab & To_String (P (From_Field))
                        & Tab & To_String (P (To_Field))
                        & Tab & To_String (P (Cc_Field))
                        & Tab & To_String (P (Subject_Field))
                        & Tab & Clean (Date (1 .. Last))
                        & Tab & To_String (P (Body_Field)) & LF);
                  end if;
                  Judge (Folder, Base, P, Clean (Date (1 .. Last)));
               end;
            exception
               when Error : others =>
                  Channel.Put
                    ("!" & Tab & "cannot index " & Base & ": "
                     & Clean (Ada.Exceptions.Exception_Message (Error)));
            end One;
         begin
            if Names.Is_Empty or else Finished or else Channel.Stopped then
               return;
            end if;
            Created := not Is_Regular_File (Index);
            Fd := Open_Append (Index, Binary);
            if Fd = Invalid_FD then
               Channel.Put ("!" & Tab & "cannot write " & Index);
            elsif Created then
               --  The same privacy as the mail it repeats.
               Ignored := Integer (Chmod (Index & ASCII.NUL, 8#600#));
            end if;
            if Fd /= Invalid_FD and then not Ended then
               Write_Line ([1 => LF]);
            end if;
            Names.Iterate (One'Access);
            if Fd /= Invalid_FD then
               Close (Fd);
            end if;
         end Add_New;

         Deleted : Boolean;
      begin
         if Root = "" then
            return;
         end if;
         if Rebuild then
            Delete_File (Index, Deleted);
         end if;
         List ("/cur");
         List ("/new");
         Read_Index;
         Add_New;
      end Search_Folder;

      Stops : array (0 .. 9) of Natural := [others => 0];
      Count : Natural := 0;
   begin
      Stops (0) := Query'First - 1;
      for I in Query'Range loop
         if Query (I) = Tab and then Count < 8 then
            Count := Count + 1;
            Stops (Count) := I;
         end if;
      end loop;
      if Count /= 8 then
         Channel.Put ("!" & Tab & "a search of the wrong shape");
         return;
      end if;
      Stops (9) := Query'Last + 1;

      declare
         function Cell (K : Natural) return String is
           (Query (Stops (K) + 1 .. Stops (K + 1) - 1));
         function Needle (K : Natural) return Unbounded_String is
            S : String := Cell (K);
         begin
            Mail_Search.Fold (S);
            return To_Unbounded_String (S);
         end Needle;
         Folders : constant String := Cell (0);
         First   : Positive := Folders'First;
      begin
         Conditions (1) :=
           (Field_Kind'Val (Natural'Value (Cell (1))),
            Mail_Search.Match_Kind'Val (Natural'Value (Cell (2))), Needle (3));
         Join := Natural'Value (Cell (4));
         Conditions (2) :=
           (Field_Kind'Val (Natural'Value (Cell (5))),
            Mail_Search.Match_Kind'Val (Natural'Value (Cell (6))), Needle (7));
         Rebuild := Cell (8) = "1";

         while First <= Folders'Last
           and then not Finished and then not Channel.Stopped
         loop
            declare
               Comma : constant Natural :=
                 Ada.Strings.Fixed.Index (Folders (First .. Folders'Last), ",");
               Stop  : constant Natural :=
                 (if Comma = 0 then Folders'Last else Comma - 1);
            begin
               Search_Folder (int'Value (Folders (First .. Stop)));
               First := Stop + 2;
            end;
         end loop;
      end;
   end Perform;

   --  Larger than the environment task's, for a message of Max_Raw.
   task Worker with Storage_Size => 128 * 1024 * 1024 is
      entry Run (Query : String);
   end Worker;

   task body Worker is
      Current : Unbounded_String;
   begin
      loop
         select
            accept Run (Query : String) do
               Current := To_Unbounded_String (Query);
               Channel.Open;
            end Run;
         or
            terminate;
         end select;
         begin
            Perform (To_String (Current));
         exception
            when Error : others =>
               Channel.Put
                 ("!" & Tab
                  & Clean (Ada.Exceptions.Exception_Information (Error)));
         end;
         Channel.Close;
      end loop;
   end Worker;

   procedure Start (Query : System.Address; Len : int) is
      Text : String (1 .. Natural (Len)) with Import, Address => Query;
   begin
      Channel.Stop;
      Worker.Run (Text);
   exception
      when others =>
         Channel.Put ("!" & Tab & "the search could not start");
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

end Mail_Find;
