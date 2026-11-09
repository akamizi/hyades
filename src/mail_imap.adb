with Ada.Containers.Indefinite_Hashed_Sets;
with Ada.Directories;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with Ada.Strings.Hash;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with GNAT.Directory_Operations;
with GNAT.OS_Lib;
with Interfaces.C.Strings;

with Mail_Folders;

package body Mail_Imap is

   use Interfaces.C.Strings;

   LF  : constant Character := Character'Val (10);
   Tab : constant Character := Character'Val (9);

   Why_Size : constant := 512;

   package Name_Sets is new Ada.Containers.Indefinite_Hashed_Sets
     (String, Ada.Strings.Hash, "=");

   function C_Open
     (Host : chars_ptr; Port, Security : int; User, Password : chars_ptr;
      Why : System.Address; Cap : size_t) return System.Address
   with Import, Convention => C, External_Name => "gd_imap_open";

   procedure C_Close (S : System.Address)
   with Import, Convention => C, External_Name => "gd_imap_close";

   function C_List (S : System.Address; Why : System.Address; Cap : size_t)
      return chars_ptr
   with Import, Convention => C, External_Name => "gd_imap_list";

   function C_Select
     (S : System.Address; Mailbox : chars_ptr;
      Validity, Next : access unsigned; Why : System.Address; Cap : size_t)
      return int
   with Import, Convention => C, External_Name => "gd_imap_select";

   function C_Create
     (S : System.Address; Mailbox : chars_ptr; Why : System.Address; Cap : size_t)
      return int
   with Import, Convention => C, External_Name => "gd_imap_create";

   function C_Uids
     (S : System.Address; Limit : unsigned; Why : System.Address; Cap : size_t)
      return chars_ptr
   with Import, Convention => C, External_Name => "gd_imap_uids";

   function C_Body
     (S : System.Address; Uid : unsigned; Length : access size_t;
      Why : System.Address; Cap : size_t) return System.Address
   with Import, Convention => C, External_Name => "gd_imap_body";

   procedure C_Free (Text : System.Address)
   with Import, Convention => C, External_Name => "gd_imap_free";

   procedure C_Free_Text (Text : chars_ptr)
   with Import, Convention => C, External_Name => "gd_imap_free";

   function Sync (Fd : int) return int
   with Import, Convention => C, External_Name => "fsync";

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

   --  RFC 3501's modified UTF-7, from UTF-8.
   function Encoded (Name : String) return String is
      Alphabet : constant String :=
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+,";
      Result : Unbounded_String;
      Bits, Count : Natural := 0;
      Open : Boolean := False;
      I : Natural := Name'First;

      procedure Unit (Value : Natural) is
      begin
         if not Open then
            Append (Result, '&');
            Open := True;
         end if;
         Bits := Bits * 65536 + Value;
         Count := Count + 16;
         while Count >= 6 loop
            Count := Count - 6;
            Append (Result, Alphabet (Alphabet'First + Bits / 2 ** Count));
            Bits := Bits mod 2 ** Count;
         end loop;
      end Unit;

      procedure Close is
      begin
         if Open then
            if Count > 0 then
               Append (Result,
                       Alphabet (Alphabet'First + Bits * 2 ** (6 - Count)));
            end if;
            Append (Result, '-');
            Open := False;
            Bits := 0;
            Count := 0;
         end if;
      end Close;
   begin
      while I <= Name'Last loop
         declare
            B : constant Natural := Character'Pos (Name (I));
            Len : constant Natural :=
              (if B < 16#80# then 1 elsif B < 16#E0# then 2
               elsif B < 16#F0# then 3 else 4);
            Code : Natural :=
              (case Len is when 1 => B, when 2 => B mod 32,
                  when 3 => B mod 16, when others => B mod 8);
         begin
            if I + Len - 1 > Name'Last then
               exit;
            end if;
            for K in 1 .. Len - 1 loop
               Code := Code * 64 + Character'Pos (Name (I + K)) mod 64;
            end loop;
            if Code in 32 .. 126 then
               Close;
               Append (Result,
                       (if Name (I) = '&' then "&-" else [1 => Name (I)]));
            elsif Code >= 16#1_0000# then
               Unit (16#D800# + (Code - 16#1_0000#) / 1024);
               Unit (16#DC00# + (Code - 16#1_0000#) mod 1024);
            else
               Unit (Code);
            end if;
            I := I + Len;
         end;
      end loop;
      Close;
      return To_String (Result);
   end Encoded;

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

   function Image (N : unsigned) return String is
     (Ada.Strings.Fixed.Trim (N'Image, Ada.Strings.Both));

   function Safe (Part : String) return Boolean renames Mail_Folders.Safe;

   --  The directory of a mailbox, or "" if its name cannot be one.
   function Local_Path (Base, Name : String; Delimiter : Character)
      return String
   is
      Result : Unbounded_String := To_Unbounded_String (Base);
      Start  : Positive := Name'First;
   begin
      for I in Name'First .. Name'Last + 1 loop
         if I > Name'Last or else Name (I) = Delimiter then
            declare
               Part : constant String := Name (Start .. I - 1);
            begin
               if not Safe (Part) then
                  return "";
               end if;
               Append (Result, "/" & Part
                       & (if I > Name'Last then "" else ".sbd"));
               Start := I + 1;
            end;
         end if;
      end loop;
      return To_String (Result);
   end Local_Path;

   procedure Copy_Mailbox
     (S : System.Address; Persona, Base, Name : String; Delimiter : Character;
      Limit : unsigned)
   is
      use GNAT.OS_Lib;

      Dir     : constant String := Local_Path (Base, Name, Delimiter);
      Box     : chars_ptr := New_String (Name);
      Why     : aliased char_array (1 .. Why_Size) := [others => nul];
      V, Next : aliased unsigned := 0;
      Copied  : Natural := 0;
   begin
      if Dir = "" then
         Channel.Put ("!" & Tab & "mailbox name refused: " & Clean (Name));
         Free (Box);
         return;
      end if;
      if not Ada.Directories.Exists (Dir & "/cur") then
         Ada.Directories.Create_Path (Dir & "/cur");
         Ada.Directories.Create_Path (Dir & "/new");
         Ada.Directories.Create_Path (Dir & "/tmp");
         Channel.Put ("*" & Tab & Clean (Name));
      end if;
      if C_Select (S, Box, V'Access, Next'Access, Why'Address, Why_Size) = 0
      then
         Channel.Put ("!" & Tab & Clean (Name) & ": " & To_Ada (Why));
         Free (Box);
         return;
      end if;
      Free (Box);

      declare
         Prefix : constant String := "imap." & Image (V) & ".";
         Have   : Name_Sets.Set;
         Top    : unsigned := 0;
         Bottom : unsigned := unsigned'Last;

         --  Notes the messages here; those below Below leave this disk.
         procedure Look (Sub : String; Below : unsigned := 0) is
            use GNAT.Directory_Operations;
            Handle : Dir_Type;
            Item   : String (1 .. 1024);
            Last   : Natural;
            Done   : Boolean;
         begin
            Open (Handle, Dir & Sub);
            loop
               Read (Handle, Item, Last);
               exit when Last = 0;
               if Last > Prefix'Length
                 and then Item (1 .. Prefix'Length) = Prefix
               then
                  declare
                     Mark : constant Natural :=
                       Ada.Strings.Fixed.Index (Item (1 .. Last), ":2,");
                     Stop : constant Natural :=
                       (if Mark = 0 then Last else Mark - 1);
                     Uid  : constant unsigned :=
                       unsigned'Value (Item (Prefix'Length + 1 .. Stop));
                  begin
                     if Uid < Below then
                        Delete_File (Dir & Sub & "/" & Item (1 .. Last), Done);
                        if not Done then
                           Channel.Put ("!" & Tab & "cannot remove an old"
                                        & " message in " & Clean (Name));
                        end if;
                     else
                        Have.Include (Image (Uid));
                        Top := unsigned'Max (Top, Uid);
                        Bottom := unsigned'Min (Bottom, Uid);
                     end if;
                  exception
                     when Constraint_Error =>
                        null;  -- not one of ours
                  end;
               end if;
            end loop;
            Close (Handle);
         end Look;

         Uids : chars_ptr;
      begin
         Look ("/cur");
         Look ("/new");
         Uids := C_Uids (S, Limit, Why'Address, Why_Size);
         if Uids = Null_Ptr then
            Channel.Put ("!" & Tab & Clean (Name) & ": " & To_Ada (Why));
            return;
         end if;
         declare
            List : constant String := Value (Uids);
            I    : Positive := List'First;
            Seen : Natural := 0;
            Low  : unsigned := unsigned'Last;
         begin
            C_Free_Text (Uids);
            while I <= List'Last and then not Channel.Stopped loop
               declare
                  Stop : constant Natural :=
                    Ada.Strings.Fixed.Index (List (I .. List'Last), [1 => LF]);
                  Mid  : constant Natural :=
                    Ada.Strings.Fixed.Index (List (I .. Stop), [1 => Tab]);
                  Uid  : constant unsigned :=
                    unsigned'Value (List (I .. Mid - 1));
                  File : constant String :=
                    Prefix & Image (Uid) & ":2," & List (Mid + 1 .. Stop - 1);
                  Size : aliased size_t := 0;
                  Data : System.Address;
                  Ok   : Boolean := False;
                  use type System.Address;
               begin
                  Seen := Seen + 1;
                  Low := unsigned'Min (Low, Uid);
                  --  A hole between Bottom and Top was emptied here on
                  --  purpose; outside them the message is simply not here yet.
                  if not Have.Contains (Image (Uid))
                    and then (Uid > Top or else Uid < Bottom)
                  then
                     Data := C_Body (S, Uid, Size'Access, Why'Address, Why_Size);
                     if Data = System.Null_Address then
                        Channel.Put ("!" & Tab & Clean (Name) & ": "
                                     & To_Ada (Why));
                     else
                        declare
                           Temp : constant String := Dir & "/tmp/" & File;
                           Fd   : constant File_Descriptor :=
                             Create_File (Temp, Binary);
                        begin
                           if Fd /= Invalid_FD then
                              Ok := Write (Fd, Data, Integer (Size))
                                = Integer (Size)
                                and then Sync (int (Fd)) = 0;
                              Close (Fd);
                              if Ok then
                                 Rename_File (Temp, Dir & "/cur/" & File, Ok);
                              end if;
                           end if;
                           if not Ok then
                              Delete_File (Temp, Ok);
                              Channel.Put ("!" & Tab & "cannot store a message"
                                           & " in " & Clean (Name));
                           else
                              Copied := Copied + 1;
                           end if;
                        end;
                        C_Free (Data);
                     end if;
                  end if;
                  I := Stop + 1;
               end;
            end loop;
            if Limit > 0 and then Seen >= Natural (Limit)
              and then not Channel.Stopped
            then
               Look ("/cur", Low);
               Look ("/new", Low);
            end if;
         end;
      end;
      Channel.Put ("+" & Tab & Persona & Tab & Clean (Name) & Tab
                   & Ada.Strings.Fixed.Trim (Copied'Image, Ada.Strings.Both));
   end Copy_Mailbox;

   Make_Place, Make_Name : Unbounded_String;  -- only the worker reads them

   --  A place on this disk, "INBOX.sbd/Lists", as the server's name of it.
   function Server_Name (Place : String; Delimiter : Character) return String is
      Result : Unbounded_String;
      Start  : Positive := Place'First;
   begin
      for I in Place'First .. Place'Last + 1 loop
         if I > Place'Last or else Place (I) = '/' then
            declare
               Part : constant String := Place (Start .. I - 1);
            begin
               Append (Result,
                       (if Part'Length > 4
                          and then Part (Part'Last - 3 .. Part'Last) = ".sbd"
                        then Part (Part'First .. Part'Last - 4) else Part));
               if I <= Place'Last then
                  Append (Result, Delimiter);
               end if;
               Start := I + 1;
            end;
         end if;
      end loop;
      return To_String (Result);
   end Server_Name;

   procedure Create_Mailbox (S : System.Address; Base : String; List : String) is
      Delimiter : constant Character :=
        (if List'Length > 0 then List (List'First) else '/');
      Place : constant String := To_String (Make_Place);
      Plain : constant String := To_String (Make_Name);
      Name  : constant String :=
        (if Place = "" then "" else Server_Name (Place, Delimiter) & Delimiter)
        & Encoded (Plain);
      Dir   : constant String := Local_Path (Base, Name, Delimiter);
      Why   : aliased char_array (1 .. Why_Size) := [others => nul];
      Box   : chars_ptr;
   begin
      if Dir = ""
        or else (for some C of Plain => C = Delimiter or else C = '/')
      then
         Channel.Put ("!" & Tab & "that name cannot be used: " & Clean (Plain));
         return;
      end if;
      Box := New_String (Name);
      if C_Create (S, Box, Why'Address, Why_Size) = 0 then
         Channel.Put ("!" & Tab & Clean (Plain) & ": " & To_Ada (Why));
      else
         Ada.Directories.Create_Path (Dir & "/tmp");
         Ada.Directories.Create_Path (Dir & "/new");
         Ada.Directories.Create_Path (Dir & "/cur");
         Channel.Put ("*" & Tab & Clean (Name));
      end if;
      Free (Box);
   end Create_Mailbox;

   procedure Check_Account (Line : String) is
      Stops : array (0 .. 7) of Natural := [others => 0];
      Count : Natural := 0;
   begin
      Stops (0) := Line'First - 1;
      for I in Line'Range loop
         if Line (I) = Tab and then Count < 6 then
            Count := Count + 1;
            Stops (Count) := I;
         end if;
      end loop;
      if Count /= 6 then
         Channel.Put ("!" & Tab & "an account of the wrong shape");
         return;
      end if;
      Stops (7) := Line'Last + 1;

      declare
         function Cell (K : Natural) return String is
           (Line (Stops (K) + 1 .. Stops (K + 1) - 1));
         Shown   : constant String := Cell (0);
         Persona : constant String :=
           (if Shown = "<Dominant>" then "Dominant" else Shown);
         C_Host  : chars_ptr := New_String (Cell (1));
         C_User  : chars_ptr := New_String (Cell (5));
         C_Pass  : chars_ptr := New_String (Cell (6));
         Limit   : constant unsigned := unsigned'Value (Cell (4));
         Why     : aliased char_array (1 .. Why_Size) := [others => nul];
         S       : constant System.Address :=
           C_Open (C_Host, int'Value (Cell (2)), int'Value (Cell (3)), C_User,
                   C_Pass, Why'Address, Why_Size);
         use type System.Address;
      begin
         Free (C_Host);
         Free (C_User);
         Free (C_Pass);
         if S = System.Null_Address then
            Channel.Put ("!" & Tab & Clean (Shown) & ": " & To_Ada (Why));
            return;
         end if;
         if not Safe (Persona) or else Persona = "Local" then
            Channel.Put ("!" & Tab & "personality name refused: "
                         & Clean (Shown));
            C_Close (S);
            return;
         end if;
         declare
            Listed : constant chars_ptr :=
              C_List (S, Why'Address, Why_Size);
         begin
            if Listed = Null_Ptr then
               Channel.Put ("!" & Tab & Clean (Shown) & ": " & To_Ada (Why));
               C_Close (S);
               return;
            end if;
            declare
               List : constant String := Value (Listed);
               Base : constant String :=
                 Mail_Folders.Root & "/" & Persona;
               I    : Positive := List'First;
            begin
               C_Free_Text (Listed);
               if Length (Make_Name) > 0 then
                  Create_Mailbox (S, Base, List);
                  I := List'Last + 1;
               end if;
               while I <= List'Last and then not Channel.Stopped loop
                  declare
                     Stop : constant Natural :=
                       Ada.Strings.Fixed.Index
                         (List (I .. List'Last), [1 => LF]);
                     Name : constant String := List (I + 4 .. Stop - 1);
                  begin
                     if List (I + 2) = '0' then
                        begin
                           Copy_Mailbox (S, Clean (Shown), Base, Name,
                                         List (I), Limit);
                        exception
                           when Error : others =>
                              Channel.Put
                                ("!" & Tab & Clean (Name) & ": "
                                 & Clean (Ada.Exceptions.Exception_Message
                                            (Error)));
                        end;
                     end if;
                     I := Stop + 1;
                  end;
               end loop;
            end;
         end;
         C_Close (S);
      end;
   end Check_Account;

   task Worker with Storage_Size => 16 * 1024 * 1024 is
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
            declare
               Work : constant String := To_String (Current);
               I    : Positive := Work'First;
            begin
               Current := Null_Unbounded_String;
               Make_Name := Null_Unbounded_String;
               if Work'Length > 7 and then Work (I .. I + 6) = "CREATE" & Tab then
                  declare
                     Stop : constant Natural := Ada.Strings.Fixed.Index
                       (Work (I .. Work'Last), [1 => LF]);
                     Mid  : constant Natural := Ada.Strings.Fixed.Index
                       (Work (I + 7 .. Stop), [1 => Tab]);
                  begin
                     Make_Place := To_Unbounded_String (Work (I + 7 .. Mid - 1));
                     Make_Name := To_Unbounded_String (Work (Mid + 1 .. Stop - 1));
                     I := Stop + 1;
                  end;
               end if;
               while I <= Work'Last and then not Channel.Stopped loop
                  declare
                     Stop : constant Natural :=
                       Ada.Strings.Fixed.Index
                         (Work (I .. Work'Last), [1 => LF]);
                     Last : constant Natural :=
                       (if Stop = 0 then Work'Last else Stop - 1);
                  begin
                     Check_Account (Work (I .. Last));
                     I := Last + 2;
                  end;
               end loop;
            end;
         exception
            when Error : others =>
               Channel.Put
                 ("!" & Tab
                  & Clean (Ada.Exceptions.Exception_Information (Error)));
         end;
         Channel.Close;
      end loop;
   end Worker;

   procedure Start (Config : System.Address; Len : int) is
      C : String (1 .. Natural (Len)) with Import, Address => Config;
   begin
      Worker.Run (C);
   exception
      when others =>
         Channel.Put ("!" & Tab & "the check could not start");
   end Start;

   procedure Create (Config : System.Address; Len : int) renames Start;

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

end Mail_Imap;
