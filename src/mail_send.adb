with Ada.Characters.Handling;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with GNAT.OS_Lib;
with Interfaces.C.Strings;

with Mail_Header;
with Mail_Pending;

package body Mail_Send is

   LF  : constant Character := Character'Val (10);
   CR  : constant Character := Character'Val (13);
   Tab : constant Character := Character'Val (9);

   Max_Message : constant := 256 * 1024 * 1024;
   Timeout     : constant := 600;
   Detail_Size : constant := 256;

   procedure C_Cancel (Stop : int)
   with Import, Convention => C, External_Name => "gd_smtp_cancel";

   function C_Send
     (Host                 : Interfaces.C.Strings.chars_ptr;
      Port                 : int;
      User, Password       : Interfaces.C.Strings.chars_ptr;
      Security             : int;
      From, Recipients     : Interfaces.C.Strings.chars_ptr;
      Message              : System.Address;
      Message_Length       : size_t;
      Seconds              : long;
      Code                 : access long;
      Detail               : System.Address;
      Size                 : size_t) return int
   with Import, Convention => C, External_Name => "gd_smtp_send";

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

   --  A comma inside quotes or angle brackets does not end an address.
   procedure Add_List
     (Value : String; Recipients, Error : in out Unbounded_String)
   is
      Start  : Positive := Value'First;
      Quoted : Boolean := False;
      Angle  : Boolean := False;

      procedure One (Item : String) is
         Trimmed : constant String :=
           Ada.Strings.Fixed.Trim (Item, Ada.Strings.Both);
         A       : constant String := Mail_Header.Address (Trimmed);
      begin
         if Trimmed = "" then
            return;
         end if;
         if A = "" or else Ada.Strings.Fixed.Index (A, "@") = 0
           or else (for some C of A =>
                      Character'Pos (C) <= 32 or else Character'Pos (C) = 127
                      or else C in '<' | '>' | '(' | ')' | ',' | ';')
         then
            Append (Error, "bad address: " & Trimmed & ". ");
            return;
         end if;
         Append (Recipients, "<" & A & ">" & LF);
      end One;
   begin
      for I in Value'Range loop
         if Value (I) = '"' and then
           (I = Value'First or else Value (I - 1) /= '\')
         then
            Quoted := not Quoted;
         elsif not Quoted and then Value (I) = '<' then
            Angle := True;
         elsif not Quoted and then Value (I) = '>' then
            Angle := False;
         elsif not Quoted and then not Angle and then Value (I) = ',' then
            One (Value (Start .. I - 1));
            Start := I + 1;
         end if;
      end loop;
      if Start <= Value'Last then
         One (Value (Start .. Value'Last));
      end if;
   end Add_List;

   procedure Prepare
     (Raw : String; From, Recipients, Wire, Error : out Unbounded_String)
   is
      use Mail_Header;
      use Ada.Characters.Handling;

      Resent_To : constant String := Field (Raw, "resent-to");
      Sender    : constant String :=
        (if Resent_To /= "" then Field (Raw, "resent-from")
         else Field (Raw, "from"));

      --  Appends Text with every line ending made CRLF.
      procedure Copy (Text : String) is
         Mark : Positive := Text'First;
      begin
         for I in Text'Range loop
            if Text (I) = LF and then
              (I = Text'First or else Text (I - 1) /= CR)
            then
               Append (Wire, Text (Mark .. I - 1) & CR & LF);
               Mark := I + 1;
            end if;
         end loop;
         if Mark <= Text'Last then
            Append (Wire, Text (Mark .. Text'Last));
         end if;
      end Copy;

      Start : constant Positive := Body_Start (Raw);
      I     : Positive := Raw'First;
   begin
      From := Null_Unbounded_String;
      Recipients := Null_Unbounded_String;
      Wire := Null_Unbounded_String;
      Error := Null_Unbounded_String;

      From := To_Unbounded_String (Address (Sender));
      if Length (From) = 0
        or else (for some C of To_String (From) =>
                   Character'Pos (C) <= 32 or else C in '<' | '>')
      then
         Error := To_Unbounded_String ("the From line has no usable address");
         return;
      end if;

      --  Redirected: To, Cc and Bcc are the original's, who had it already.
      if Resent_To /= "" then
         Add_List (Resent_To, Recipients, Error);
      else
         Add_List (Field (Raw, "to"), Recipients, Error);
         Add_List (Field (Raw, "cc"), Recipients, Error);
         Add_List (Field (Raw, "bcc"), Recipients, Error);
      end if;
      if Length (Error) > 0 then
         return;
      elsif Length (Recipients) = 0 then
         Error := To_Unbounded_String ("no recipients");
         return;
      end if;

      --  A header is its line and the indented lines after it.
      while I < Start loop
         declare
            Stop : Positive := I;
         begin
            loop
               while Stop < Start and then Raw (Stop) /= LF loop
                  Stop := Stop + 1;
               end loop;
               exit when Stop + 1 >= Start
                 or else Raw (Stop + 1) not in ' ' | Tab;
               Stop := Stop + 1;
            end loop;
            declare
               Item  : constant String :=
                 Raw (I .. Positive'Min (Stop, Start - 1));
               Colon : constant Natural :=
                 Ada.Strings.Fixed.Index (Item, ":");
               Name  : constant String :=
                 (if Colon = 0 then "" else To_Lower (Item (I .. Colon - 1)));
            begin
               if Name /= "bcc"
                 and then Ada.Strings.Fixed.Index (Name, "x-grumpydove-") /= 1
               then
                  Copy (Item);
               end if;
            end;
            I := Stop + 1;
         end;
      end loop;
      Copy (Raw (Start .. Raw'Last));
   end Prepare;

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

   function Trimmed_Image (N : int) return String is
     (Ada.Strings.Fixed.Trim (N'Image, Ada.Strings.Both));

   --  A JMAP account sends through its server (jmap_shim.h), not SMTP.
   function J_Open
     (Where, User, Secret : Interfaces.C.Strings.chars_ptr;
      Why : System.Address; Cap : size_t) return System.Address
   with Import, Convention => C, External_Name => "gd_jmap_open";

   procedure J_Close (S : System.Address)
   with Import, Convention => C, External_Name => "gd_jmap_close";

   function J_Submit
     (S : System.Address; From, Recipients : Interfaces.C.Strings.chars_ptr;
      Data : System.Address; Length : size_t; Again : int;
      Why : System.Address; Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_jmap_submit";

   --  Sends the message of the file at Path. A note next to its mailbox says
   --  that a try began and how it ended is not known, also if the program is
   --  stopped: the next one asks the server before it sends.
   function Submit
     (Session : System.Address; Path, From, Recipients, Wire : String)
      return String
   is
      use Interfaces.C.Strings;
      use GNAT.OS_Lib;
      Slash  : constant Natural :=
        Ada.Strings.Fixed.Index (Path, "/", Ada.Strings.Backward);
      Mark   : constant Natural :=
        Ada.Strings.Fixed.Index (Path (Slash + 1 .. Path'Last), ":2,");
      Name   : constant String :=
        Path (Slash + 1 .. (if Mark = 0 then Path'Last else Mark - 1))
        & ".trying";
      Box    : constant String := Path (Path'First .. Slash - 1) & "/..";
      Note   : constant String := Box & "/.grumpydove-pending/" & Name;
      Again  : constant Boolean := Is_Regular_File (Note);
      C_From : chars_ptr;
      C_To   : chars_ptr;
      Detail : aliased String (1 .. Detail_Size) := [others => ASCII.NUL];
      Result : int;
      Gone   : Boolean;
   begin
      if not Again then
         Mail_Pending.Write_Record (Box, Name, "");
      end if;
      C_From := New_String (From);
      C_To := New_String (Recipients);
      Result := J_Submit (Session, C_From, C_To, Wire'Address, Wire'Length,
                          Boolean'Pos (Again), Detail'Address, Detail_Size);
      Free (C_From);
      Free (C_To);
      if Result >= 0 then
         Delete_File (Note, Gone);
      end if;
      if Result > 0 then
         return "";
      end if;
      return Detail
        (1 .. Ada.Strings.Fixed.Index (Detail & ASCII.NUL, [1 => ASCII.NUL]) - 1);
   exception
      when Error : Program_Error =>
         return "not sent: " & Ada.Exceptions.Exception_Message (Error);
   end Submit;

   procedure Perform (Config, Items : String) is
      use Interfaces.C.Strings;

      Stops : array (0 .. 5) of Natural := [others => 0];
      Count : Natural := 0;
   begin
      Stops (0) := Config'First - 1;
      for I in Config'Range loop
         if Config (I) = Tab and then Count < 4 then
            Count := Count + 1;
            Stops (Count) := I;
         end if;
      end loop;
      if Count /= 4 then
         raise Constraint_Error with "the account has the wrong shape";
      end if;
      Stops (5) := Config'Last + 1;

      declare
         function Cell (K : Natural) return String is
           (Config (Stops (K) + 1 .. Stops (K + 1) - 1));
         Port     : constant int := int'Value (Cell (1));
         Security : constant int := int'Value (Cell (2));
         C_Host   : chars_ptr := New_String (Cell (0));
         C_User   : chars_ptr := New_String (Cell (3));
         C_Pass   : chars_ptr := New_String (Cell (4));
         I        : Positive := Items'First;
         --  Security 3: the host is a JMAP server, opened once for the batch.
         Session  : System.Address := System.Null_Address;
         Opening  : Unbounded_String;
         use type System.Address;
      begin
         if Security = 3 then
            declare
               Why : aliased String (1 .. Detail_Size) := [others => ASCII.NUL];
               Stop : Natural;
            begin
               Session := J_Open (C_Host, C_User, C_Pass, Why'Address,
                                  Detail_Size);
               if Session = System.Null_Address then
                  Stop := Ada.Strings.Fixed.Index (Why, [1 => ASCII.NUL]);
                  Opening := To_Unbounded_String
                    (Why (1 .. (if Stop = 0 then Detail_Size else Stop - 1)));
               end if;
            end;
         end if;
         while I <= Items'Last and then not Channel.Stopped loop
            declare
               End_Line : constant Natural :=
                 Ada.Strings.Fixed.Index (Items (I .. Items'Last), [1 => LF]);
               Last     : constant Natural :=
                 (if End_Line = 0 then Items'Last else End_Line - 1);
               Mid      : constant Natural :=
                 Ada.Strings.Fixed.Index (Items (I .. Last), [1 => Tab]);
               Id       : constant int := int'Value (Items (I .. Mid - 1));
               Path     : constant String := Items (Mid + 1 .. Last);
               use GNAT.OS_Lib;
               Fd       : constant File_Descriptor := Open_Read (Path, Binary);
               Data     : GNAT.OS_Lib.String_Access;
               Whole    : Boolean := False;
               From, To, Wire, Why : Unbounded_String;
            begin
               if Fd = Invalid_FD then
                  Why := To_Unbounded_String ("cannot read the message");
               else
                  if File_Length (Fd) > Max_Message then
                     Why := To_Unbounded_String ("the message is too large");
                  else
                     Data := new String (1 .. Natural (File_Length (Fd)));
                     Whole := Data'Length = 0
                       or else Read (Fd, Data.all'Address, Data'Length)
                               = Data'Length;
                     if not Whole then
                        Why := To_Unbounded_String ("cannot read the message");
                     end if;
                  end if;
                  Close (Fd);
               end if;

               if Whole then
                  Prepare (Data.all, From, To, Wire, Why);
               end if;
               Free (Data);

               if Length (Why) = 0 and then Security = 3 then
                  if Session = System.Null_Address then
                     Why := Opening;
                  else
                     Why := To_Unbounded_String
                       (Submit (Session, Path, To_String (From),
                                To_String (To), To_String (Wire)));
                  end if;
               elsif Length (Why) = 0 then
                  declare
                     Text    : aliased constant String := To_String (Wire);
                     C_From  : chars_ptr := New_String (To_String (From));
                     C_To    : chars_ptr := New_String (To_String (To));
                     Code    : aliased long := 0;
                     Detail  : aliased String (1 .. Detail_Size) :=
                       [others => ASCII.NUL];
                     Result  : constant int :=
                       C_Send (C_Host, Port, C_User, C_Pass, Security,
                               C_From, C_To, Text'Address, Text'Length,
                               Timeout, Code'Access, Detail'Address,
                               Detail_Size);
                     Stop    : constant Natural :=
                       Ada.Strings.Fixed.Index (Detail, [1 => ASCII.NUL]);
                  begin
                     Free (C_From);
                     Free (C_To);
                     if Result /= 0 then
                        Why := To_Unbounded_String
                          ("server said" & Code'Image & ", curl"
                           & Result'Image & ": "
                           & Detail (1 .. (if Stop = 0 then Detail_Size
                                           else Stop - 1)));
                     end if;
                  end;
               end if;

               if Length (Why) = 0 then
                  Channel.Put ("+" & Tab & Trimmed_Image (Id));
               else
                  Channel.Put ("-" & Tab & Trimmed_Image (Id) & Tab
                               & Clean (To_String (Why)));
               end if;
               I := Last + 2;
            end;
         end loop;
         if Session /= System.Null_Address then
            J_Close (Session);
         end if;
         Free (C_Host);
         Free (C_User);
         Free (C_Pass);
      end;
   end Perform;

   task Worker with Storage_Size => 64 * 1024 * 1024 is
      entry Run (Config, Items : String);
   end Worker;

   task body Worker is
      Current, Work : Unbounded_String;
   begin
      loop
         select
            accept Run (Config, Items : String) do
               Current := To_Unbounded_String (Config);
               Work := To_Unbounded_String (Items);
               Channel.Open;
            end Run;
         or
            terminate;
         end select;
         begin
            Perform (To_String (Current), To_String (Work));
         exception
            when Error : others =>
               Channel.Put
                 ("!" & Tab
                  & Clean (Ada.Exceptions.Exception_Information (Error)));
         end;
         Current := Null_Unbounded_String;
         Channel.Close;
      end loop;
   end Worker;

   procedure Start (Config : System.Address; Config_Len : int;
                    Items  : System.Address; Items_Len : int)
   is
      C : String (1 .. Natural (Config_Len)) with Import, Address => Config;
      I : String (1 .. Natural (Items_Len)) with Import, Address => Items;
   begin
      C_Cancel (0);
      Worker.Run (C, I);
   exception
      when others =>
         Channel.Put ("!" & Tab & "the sending could not start");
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
      C_Cancel (1);
   end Cancel;

end Mail_Send;
