with Ada.Unchecked_Conversion;
with Ada.Calendar;
with Ada.Calendar.Formatting;
with Ada.Calendar.Time_Zones;
with Ada.Characters.Handling; use Ada.Characters.Handling;
with Ada.Containers.Indefinite_Vectors;
with Ada.Directories;
with Ada.Strings.Fixed;
with GNAT.OS_Lib;
with Interfaces.C; use Interfaces.C;
with Interfaces.C.Strings;
with System;

with Mail_Header;
with Mail_Mime;
with Mail_Text;

package body Mail_Compose is

   --  The Len bytes at a C pointer, NUL bytes and all: Interfaces.C.Strings.Value
   --  stops at the first NUL, which DER and decrypted data may hold.
   function Bytes_At (P : Interfaces.C.Strings.chars_ptr; Len : Interfaces.C.int)
      return String
   is
      function Address_Of is new Ada.Unchecked_Conversion
        (Interfaces.C.Strings.chars_ptr, System.Address);
      Data : constant String (1 .. Natural (Len))
      with Import, Address => Address_Of (P);
   begin
      return Data;
   end Bytes_At;

   use Ada.Strings.Fixed;
   package CS renames Interfaces.C.Strings;
   package String_Vectors is new Ada.Containers.Indefinite_Vectors
     (Positive, String);

   LF : constant Character := Character'Val (10);
   CR : constant Character := Character'Val (13);

   Longest_Attachment : constant := 64 * 1024 * 1024;
   Draft_Attached     : constant String := "X-GrumpyDove-Attached";

   function Protect
     (Data       : System.Address; Len : int; Mode : int;
      Recipients : char_array; Signer : char_array;
      Output     : out CS.chars_ptr; Output_Len : out int;
      Micalg     : System.Address; Micalg_Cap : int;
      Status     : System.Address; Cap : int) return int
   with Import, Convention => C, External_Name => "gd_pgp_protect";

   procedure Free_Output (P : CS.chars_ptr)
   with Import, Convention => C, External_Name => "gd_pgp_free";

   Counter : Natural := 0;

   function Trim (S : String) return String is
     (Ada.Strings.Fixed.Trim (S, Ada.Strings.Both));

   function Is_Ascii (S : String) return Boolean is
     (for all C of S => Character'Pos (C) < 128);

   Alphabet : constant String :=
     "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

   function Base64 (S : String; Wrap : Boolean) return String is
      Result : Unbounded_String;
      Col    : Natural := 0;
      I      : Natural := S'First;

      function B (K : Natural) return Natural is
        (if K <= S'Last then Character'Pos (S (K)) else 0);
   begin
      while I <= S'Last loop
         declare
            N : constant Natural := B (I) * 65_536 + B (I + 1) * 256 + B (I + 2);
         begin
            Append (Result, Alphabet (N / 262_144 + 1));
            Append (Result, Alphabet (N / 4_096 mod 64 + 1));
            Append (Result,
                    (if I + 1 <= S'Last then Alphabet (N / 64 mod 64 + 1)
                     else '='));
            Append (Result,
                    (if I + 2 <= S'Last then Alphabet (N mod 64 + 1) else '='));
         end;
         I := I + 3;
         Col := Col + 4;
         if Wrap and then Col >= 76 then
            Append (Result, LF);
            Col := 0;
         end if;
      end loop;
      if Wrap and then Col > 0 then
         Append (Result, LF);
      end if;
      return To_String (Result);
   end Base64;

   --  RFC 2047, split on UTF-8 boundaries so that each word stays short.
   function Encoded (S : String) return String is
      Result : Unbounded_String;
      I      : Natural := S'First;
   begin
      if Is_Ascii (S) then
         return S;
      end if;
      while I <= S'Last loop
         declare
            J : Natural := Natural'Min (I + 44, S'Last);
         begin
            while J < S'Last
              and then Character'Pos (S (J + 1)) in 16#80# .. 16#BF#
            loop
               J := J + 1;
            end loop;
            if Length (Result) > 0 then
               Append (Result, LF & " ");
            end if;
            Append (Result, "=?UTF-8?B?" & Base64 (S (I .. J), False) & "?=");
            I := J + 1;
         end;
      end loop;
      return To_String (Result);
   end Encoded;

   Hex_Digits : constant String := "0123456789ABCDEF";

   function Hex (N : Natural) return Character is (Hex_Digits (N + 1));

   function Quoted_Printable (S : String) return String is
      Result : Unbounded_String;
      Col    : Natural := 0;

      procedure Emit (T : String) is
      begin
         if Col + T'Length > 75 then
            Append (Result, "=" & LF);
            Col := 0;
         end if;
         Append (Result, T);
         Col := Col + T'Length;
      end Emit;
   begin
      for I in S'Range loop
         declare
            C : constant Character := S (I);
            P : constant Natural := Character'Pos (C);
            At_End : constant Boolean := I = S'Last or else S (I + 1) = LF;
         begin
            if C = LF then
               Append (Result, LF);
               Col := 0;
            elsif C = '=' or else P > 126 or else P < 32
              or else (C = ' ' and then At_End)
            then
               Emit ("=" & Hex (P / 16) & Hex (P mod 16));
            else
               Emit ([1 => C]);
            end if;
         end;
      end loop;
      return To_String (Result);
   end Quoted_Printable;

   function Without_CR (S : String) return String is
      Result : Unbounded_String;
   begin
      for C of S loop
         if C /= CR then
            Append (Result, C);
         end if;
      end loop;
      return To_String (Result);
   end Without_CR;

   function Plain_Encoding_Needed (S : String) return Boolean is
      Col : Natural := 0;
   begin
      for C of S loop
         if Character'Pos (C) > 126 then
            return True;
         end if;
         Col := (if C = LF then 0 else Col + 1);
         if Col > 76 then
            return True;
         end if;
      end loop;
      return False;
   end Plain_Encoding_Needed;

   --  The comma-separated elements of an address line, commas inside quotes
   --  or angle brackets kept.
   function Split_List (S : String) return String_Vectors.Vector is
      Result : String_Vectors.Vector;
      Start  : Natural := S'First;
      Quote  : Boolean := False;
      Angle  : Boolean := False;
   begin
      for I in S'Range loop
         case S (I) is
            when '"' => Quote := not Quote;
            when '<' => Angle := True;
            when '>' => Angle := False;
            when ',' =>
               if not Quote and then not Angle then
                  if Trim (S (Start .. I - 1)) /= "" then
                     Result.Append (Trim (S (Start .. I - 1)));
                  end if;
                  Start := I + 1;
               end if;
            when others => null;
         end case;
      end loop;
      if Start <= S'Last and then Trim (S (Start .. S'Last)) /= "" then
         Result.Append (Trim (S (Start .. S'Last)));
      end if;
      return Result;
   end Split_List;

   function Address_Of (Item : String) return String is
      First : Positive;
      Last  : Natural;
   begin
      Mail_Text.Address (Item, First, Last);
      return (if Last = 0 then "" else Item (First .. Last));
   end Address_Of;

   function Encoded_Address (Item : String) return String is
      --  The last: a quoted name may hold one too.
      Angle : constant Natural := Index (Item, "<", Ada.Strings.Backward);
   begin
      if Angle = 0 or else Is_Ascii (Item) then
         return Item;
      end if;
      return Encoded (Trim (Item (Item'First .. Angle - 1))) & " "
        & Item (Angle .. Item'Last);
   end Encoded_Address;

   function Address_Line (Name, Value : String) return String is
      Items  : constant String_Vectors.Vector := Split_List (Value);
      Result : Unbounded_String := To_Unbounded_String (Name & ": ");
      First  : Boolean := True;
   begin
      for Item of Items loop
         if not First then
            Append (Result, "," & LF & " ");
         end if;
         Append (Result, Encoded_Address (Item));
         First := False;
      end loop;
      return To_String (Result) & LF;
   end Address_Line;

   function Image_2 (N : Natural) return String is
      S : constant String := Trim (Natural'Image (100 + N));
   begin
      return S (S'Last - 1 .. S'Last);
   end Image_2;

   function Date_Now return String is
      use Ada.Calendar;
      use Ada.Calendar.Formatting;
      use type Time_Zones.Time_Offset;
      Now    : constant Time := Clock;
      Offset : constant Time_Zones.Time_Offset :=
        Time_Zones.UTC_Time_Offset (Now);
      Abs_M  : constant Natural := Natural (abs Offset);
      Names  : constant array (Day_Name) of String (1 .. 3) :=
        ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"];
      Months : constant String := "JanFebMarAprMayJunJulAugSepOctNovDec";
      M      : constant Month_Number :=
        Formatting.Month (Now, Time_Zone => Offset);
   begin
      return Names (Day_Of_Week (Now)) & ", "
        & Trim (Day_Number'Image (Formatting.Day (Now, Time_Zone => Offset)))
        & " " & Months (3 * M - 2 .. 3 * M) & " "
        & Trim (Year_Number'Image (Formatting.Year (Now, Time_Zone => Offset)))
        & " " & Image_2 (Natural (Formatting.Hour (Now, Time_Zone => Offset)))
        & ":" & Image_2 (Natural (Formatting.Minute (Now, Time_Zone => Offset)))
        & ":" & Image_2 (Natural (Formatting.Second (Now)))
        & " " & (if Offset < 0 then "-" else "+")
        & Image_2 (Abs_M / 60) & Image_2 (Abs_M mod 60);
   end Date_Now;

   function Unique return String is
      use Ada.Calendar;
      Seconds : constant Duration :=
        Clock - Time_Of (2000, 1, 1, 0.0);
   begin
      Counter := Counter + 1;
      return Trim (Long_Long_Integer'Image (Long_Long_Integer (Seconds)))
        & "." & Trim (Integer'Image (GNAT.OS_Lib.Pid_To_Integer
                                       (GNAT.OS_Lib.Current_Process_Id)))
        & "." & Trim (Natural'Image (Counter));
   end Unique;

   function Message_Id (From : String) return String is
      Addr : constant String := Address_Of (From);
      At_S : constant Natural := Index (Addr, "@");
   begin
      return "<" & Unique & ".hyades@"
        & (if At_S = 0 then "localhost" else Addr (At_S + 1 .. Addr'Last))
        & ">";
   end Message_Id;

   function Read_File (Path : String; Error : in out Unbounded_String)
      return String
   is
      use GNAT.OS_Lib;
      use type Ada.Directories.File_Size;
   begin
      if not Is_Regular_File (Path) then
         Error := To_Unbounded_String ("Cannot attach, no such file: " & Path);
         return "";
      end if;
      if Ada.Directories.Size (Path) > Longest_Attachment then
         Error := To_Unbounded_String ("Attachment too large: " & Path);
         return "";
      end if;
      declare
         Fd   : constant File_Descriptor := Open_Read (Path, Binary);
         Size : constant Natural := Natural (Ada.Directories.Size (Path));
         type Text_Access is access String;
         Data : constant Text_Access := new String (1 .. Size);
         Got  : Natural := 0;
         N    : Integer;
      begin
         if Fd = Invalid_FD then
            Error := To_Unbounded_String ("Cannot read " & Path);
            return "";
         end if;
         while Got < Size loop
            N := Read (Fd, Data (Got + 1)'Address, Size - Got);
            exit when N <= 0;
            Got := Got + N;
         end loop;
         Close (Fd);
         return Data (1 .. Got);
      end;
   end Read_File;

   function Type_Of (Name : String) return String is
      Low : constant String := To_Lower (Name);

      function Ends (Tail : String) return Boolean is
        (Low'Length >= Tail'Length
         and then Low (Low'Last - Tail'Length + 1 .. Low'Last) = Tail);
   begin
      return (if Ends (".txt") then "text/plain"
              elsif Ends (".pdf") then "application/pdf"
              elsif Ends (".png") then "image/png"
              elsif Ends (".jpg") or else Ends (".jpeg") then "image/jpeg"
              elsif Ends (".gif") then "image/gif"
              elsif Ends (".zip") then "application/zip"
              elsif Ends (".asc") then "application/pgp-keys"
              else "application/octet-stream");
   end Type_Of;

   function Simple (Path : String) return String is
   begin
      for I in reverse Path'Range loop
         if Path (I) = '/' then
            return Path (I + 1 .. Path'Last);
         end if;
      end loop;
      return Path;
   end Simple;

   type Parsed_Sheet is record
      To, From, Subject, Cc, Bcc, Attached, Text, Options : Unbounded_String;
   end record;

   function Parse (Sheet : String) return Parsed_Sheet is
      S : constant String := Without_CR (Sheet);
      R : Parsed_Sheet;
      I : Natural := S'First;
   begin
      while I <= S'Last loop
         declare
            J : Natural := I;
         begin
            while J <= S'Last and then S (J) /= LF loop
               J := J + 1;
            end loop;
            declare
               Line  : constant String := S (I .. J - 1);
               Colon : constant Natural := Index (Line, ":");
            begin
               if Trim (Line) = "" then
                  R.Text := To_Unbounded_String
                    (if J >= S'Last then "" else S (J + 1 .. S'Last));
                  return R;
               end if;
               if Colon /= 0 then
                  declare
                     Name  : constant String :=
                       To_Lower (Line (Line'First .. Colon - 1));
                     Value : constant String :=
                       Trim (Line (Colon + 1 .. Line'Last));
                  begin
                     if Name = "to" then
                        R.To := To_Unbounded_String (Value);
                     elsif Name = "from" then
                        R.From := To_Unbounded_String (Value);
                     elsif Name = "subject" then
                        R.Subject := To_Unbounded_String (Value);
                     elsif Name = "cc" then
                        R.Cc := To_Unbounded_String (Value);
                     elsif Name = "bcc" then
                        R.Bcc := To_Unbounded_String (Value);
                     elsif Name = "attached" then
                        R.Attached := To_Unbounded_String (Value);
                     elsif Name = "x-grumpydove-options" then
                        R.Options := To_Unbounded_String (Value);
                     end if;
                  end;
               end if;
               I := J + 1;
            end;
         end;
      end loop;
      return R;
   end Parse;

   function Split_Paths (S : String) return String_Vectors.Vector is
      Result : String_Vectors.Vector;
      Start  : Natural := S'First;
   begin
      for I in S'Range loop
         if S (I) = ';' then
            if Trim (S (Start .. I - 1)) /= "" then
               Result.Append (Trim (S (Start .. I - 1)));
            end if;
            Start := I + 1;
         end if;
      end loop;
      if Start <= S'Last and then Trim (S (Start .. S'Last)) /= "" then
         Result.Append (Trim (S (Start .. S'Last)));
      end if;
      return Result;
   end Split_Paths;

   --  A line SMTP cannot carry as it is: over 998 octets.
   function Overlong (S : String) return Boolean is
      Col : Natural := 0;
   begin
      for C of S loop
         Col := (if C = LF then 0 else Col + 1);
         if Col > 998 then
            return True;
         end if;
      end loop;
      return False;
   end Overlong;

   --  QP: quoted-printable may be used (Options > Composing Mail); without
   --  it, text that needs more than 7 bits goes as 8bit, unless a line is too
   --  long for that.
   function Text_Part (Text : String; QP : Boolean) return String is
     (if Plain_Encoding_Needed (Text) and then (QP or else Overlong (Text))
      then "Content-Type: text/plain; charset=utf-8" & LF
           & "Content-Transfer-Encoding: quoted-printable" & LF & LF
           & Quoted_Printable (Text)
      elsif Plain_Encoding_Needed (Text)
      then "Content-Type: text/plain; charset=utf-8" & LF
           & "Content-Transfer-Encoding: 8bit" & LF & LF & Text
      else "Content-Type: text/plain; charset=utf-8" & LF
           & "Content-Transfer-Encoding: 7bit" & LF & LF & Text);

   --  The value of Key in the sheet's private options, "key=value; ...".
   function Option (Options, Key : String) return String is
      At_Key : constant Natural := Index (Options, Key & "=");
   begin
      if At_Key = 0
        or else (At_Key > Options'First
                 and then Options (At_Key - 1) not in ' ' | ';')
      then
         return "";
      end if;
      declare
         First : constant Positive := At_Key + Key'Length + 1;
         Stop  : constant Natural := Index (Options (First .. Options'Last), ";");
      begin
         return Trim (Options (First .. (if Stop = 0 then Options'Last else Stop - 1)));
      end;
   end Option;

   --  The classic uuencode block of a file, as Eudora's "Uuencode" method.
   function Uuencoded (Name, Bytes : String) return String is
      function Char (V : Natural) return Character is
        (if V = 0 then '`' else Character'Val (32 + V));
      Result : Unbounded_String;
      I      : Natural := Bytes'First;
   begin
      Append (Result, "begin 644 " & Name & LF);
      while I <= Bytes'Last loop
         declare
            Stop : constant Natural := Natural'Min (I + 44, Bytes'Last);
            Line : constant String := Bytes (I .. Stop);
            J    : Natural := Line'First;
         begin
            Append (Result, Char (Line'Length));
            while J <= Line'Last loop
               declare
                  function Byte (K : Natural) return Natural is
                    (if K <= Line'Last then Character'Pos (Line (K)) else 0);
                  A : constant Natural := Byte (J);
                  B : constant Natural := Byte (J + 1);
                  C : constant Natural := Byte (J + 2);
               begin
                  Append (Result, Char (A / 4));
                  Append (Result, Char ((A mod 4) * 16 + B / 16));
                  Append (Result, Char ((B mod 16) * 4 + C / 64));
                  Append (Result, Char (C mod 64));
               end;
               J := J + 3;
            end loop;
            Append (Result, LF);
            I := Stop + 1;
         end;
      end loop;
      Append (Result, "`" & LF & "end" & LF);
      return To_String (Result);
   end Uuencoded;

   --  HTML goes quoted-printable: its lines may be of any length.
   function Html_Part (Html : String) return String is
     ("Content-Type: text/html; charset=utf-8" & LF
      & "Content-Transfer-Encoding: quoted-printable" & LF & LF
      & Quoted_Printable (Html));

   --  The body: its text, or its text and HTML as alternatives, or the HTML
   --  alone (Options > Styled Text).
   function Body_Part (Text, Html : String; QP, Html_Only : Boolean) return String is
      Mark : constant String := "=_gd_alt_" & Unique;
   begin
      if Html = "" then
         return Text_Part (Text, QP);
      elsif Html_Only then
         return Html_Part (Html);
      end if;
      return "Content-Type: multipart/alternative; boundary=""" & Mark & """"
        & LF & LF & "--" & Mark & LF & Text_Part (Text, QP) & LF
        & "--" & Mark & LF & Html_Part (Html) & LF & "--" & Mark & "--" & LF;
   end Body_Part;

   --  Options: Uu, every file uuencoded in the body; Inline, text files in
   --  the body as typed (Options > Attachments).
   function Entity
     (Text, Html, Attached : String; QP, Uu, Inline, Html_Only : Boolean;
      Error : in out Unbounded_String) return String
   is
      Paths : constant String_Vectors.Vector := Split_Paths (Attached);
      Mark  : constant String := "=_gd_" & Unique;
      Whole : Unbounded_String;
      Body_Text : Unbounded_String := To_Unbounded_String (Text);
      Parts : String_Vectors.Vector;
   begin
      for Path of Paths loop
         if Uu or else (Inline and then Type_Of (Simple (Path)) = "text/plain") then
            declare
               Bytes : constant String := Read_File (Path, Error);
            begin
               if Length (Error) > 0 then
                  return "";
               end if;
               Append (Body_Text, LF & (if Uu then Uuencoded (Simple (Path), Bytes)
                                         else Bytes));
            end;
         else
            Parts.Append (Path);
         end if;
      end loop;
      if Parts.Is_Empty then
         return Body_Part (To_String (Body_Text), Html, QP, Html_Only);
      end if;
      Append (Whole, "Content-Type: multipart/mixed; boundary=""" & Mark & """"
              & LF & LF & "--" & Mark & LF
              & Body_Part (To_String (Body_Text), Html, QP, Html_Only) & LF);
      for Path of Parts loop
         declare
            Bytes : constant String := Read_File (Path, Error);
            Name  : constant String := Simple (Path);
         begin
            if Length (Error) > 0 then
               return "";
            end if;
            Append (Whole, "--" & Mark & LF
                    & "Content-Type: " & Type_Of (Name) & "; name="""
                    & Encoded (Name) & """" & LF
                    & "Content-Transfer-Encoding: base64" & LF
                    & "Content-Disposition: attachment; filename="""
                    & Encoded (Name) & """" & LF & LF & Base64 (Bytes, True));
         end;
      end loop;
      Append (Whole, "--" & Mark & "--" & LF);
      return To_String (Whole);
   end Entity;

   function Canonical (S : String) return String is
      Result : Unbounded_String;
      Prev   : Character := ' ';
   begin
      for C of S loop
         if C = LF and then Prev /= CR then
            Append (Result, CR);
         end if;
         Append (Result, C);
         Prev := C;
      end loop;
      return To_String (Result);
   end Canonical;

   function Without_Final_Break (S : String) return String is
     (if S'Length > 0 and then S (S'Last) = LF
      then S (S'First .. S'Last - 1) else S);

   function Recipients (R : Parsed_Sheet; Error : in out Unbounded_String)
      return String
   is
      Result : Unbounded_String;

      procedure Add (Line : String) is
      begin
         for Item of Split_List (Line) loop
            if Index (Address_Of (Item), "@") = 0 then
               Error := To_Unbounded_String ("Not an address: " & Item);
            else
               Append (Result, Address_Of (Item) & LF);
            end if;
         end loop;
      end Add;
   begin
      Add (To_String (R.To));
      Add (To_String (R.Cc));
      Add (To_String (R.Bcc));
      return To_String (Result);
   end Recipients;

   --  S/MIME (RFC 8551) through gpgsm: signed, enveloped, or signed then
   --  enveloped, as gpgsm does one at a time.
   function Smime_Entity
     (Inner  : String; Encrypt, Sign : Boolean; Who, Signer : String;
      Error  : in out Unbounded_String) return String
   is
      function Run (Data : String; Mode : int; Hash : out Unbounded_String)
         return String
      is
         Output : CS.chars_ptr;
         Size   : int;
         Micalg : aliased String (1 .. 64);
         Status : aliased String (1 .. 1024);
         N      : int;
         use type CS.chars_ptr;
      begin
         N := Protect
           (Data'Address, Data'Length, Mode + 4, To_C (Who), To_C (Signer), Output,
            Size, Micalg'Address, Micalg'Length, Status'Address, Status'Length);
         if Output = CS.Null_Ptr then
            Error := To_Unbounded_String (Status (1 .. Natural (N)));
            return "";
         end if;
         return Der : constant String :=
           Bytes_At (Output, Size)
         do
            Free_Output (Output);
            Hash := To_Unbounded_String (Trim (Micalg));
         end return;
      end Run;

      Hash : Unbounded_String;
      Mark : constant String := "=_gd_" & Unique;
   begin
      if Sign and then Encrypt then
         declare
            Signed : constant String := Smime_Entity (Inner, False, True, Who, Signer, Error);
         begin
            return (if Length (Error) > 0 then ""
                    else Smime_Entity (Signed, True, False, Who, Signer, Error));
         end;
      elsif Encrypt then
         declare
            Der : constant String := Run (Canonical (Inner), 2, Hash);
         begin
            return (if Length (Error) > 0 then ""
                    else "Content-Type: application/pkcs7-mime; "
                         & "smime-type=enveloped-data; name=""smime.p7m""" & LF
                         & "Content-Transfer-Encoding: base64" & LF
                         & "Content-Disposition: attachment; filename=""smime.p7m"""
                         & LF & LF & Base64 (Der, True));
         end;
      end if;
      declare
         Der : constant String :=
           Run (Canonical (Without_Final_Break (Inner)), 1, Hash);
      begin
         if Length (Error) > 0 then
            return "";
         end if;
         return "Content-Type: multipart/signed; micalg=" & To_String (Hash)
           & "; protocol=""application/pkcs7-signature""; boundary=""" & Mark
           & """" & LF & LF & "--" & Mark & LF
           & Without_Final_Break (Inner) & LF & "--" & Mark & LF
           & "Content-Type: application/pkcs7-signature; name=""smime.p7s""" & LF
           & "Content-Transfer-Encoding: base64" & LF
           & "Content-Disposition: attachment; filename=""smime.p7s""" & LF & LF
           & Base64 (Der, True) & "--" & Mark & "--" & LF;
      end;
   end Smime_Entity;

   function Protected_Entity
     (Inner  : String; Encrypt, Sign : Boolean; Who, Signer : String;
      Error  : in out Unbounded_String) return String
   is
      Data   : constant String :=
        (if Encrypt then Inner else Canonical (Without_Final_Break (Inner)));
      Mode   : constant int := (if Sign then 1 else 0) + (if Encrypt then 2 else 0);
      Output : CS.chars_ptr;
      Size   : int;
      Micalg : aliased String (1 .. 64);
      Status : aliased String (1 .. 1024);
      N      : int;
      Mark   : constant String := "=_gd_" & Unique;
      use type CS.chars_ptr;
   begin
      N := Protect
        (Data'Address, Data'Length, Mode, To_C (Who), To_C (Signer), Output,
         Size, Micalg'Address, Micalg'Length, Status'Address, Status'Length);
      if Output = CS.Null_Ptr then
         Error := To_Unbounded_String (Status (1 .. Natural (N)));
         return "";
      end if;
      declare
         Armor : constant String :=
           Bytes_At (Output, Size);
         Hash  : constant String := Trim (Micalg);
      begin
         Free_Output (Output);
         if Encrypt then
            return "Content-Type: multipart/encrypted; "
              & "protocol=""application/pgp-encrypted""; boundary=""" & Mark
              & """" & LF & LF & "--" & Mark & LF
              & "Content-Type: application/pgp-encrypted" & LF & LF
              & "Version: 1" & LF & LF & "--" & Mark & LF
              & "Content-Type: application/octet-stream; name=""encrypted.asc"""
              & LF & LF & Without_CR (Armor) & LF & "--" & Mark & "--" & LF;
         end if;
         return "Content-Type: multipart/signed; micalg=" & Hash
           & "; protocol=""application/pgp-signature""; boundary=""" & Mark
           & """" & LF & LF & "--" & Mark & LF
           & Without_Final_Break (Inner) & LF & "--" & Mark & LF
           & "Content-Type: application/pgp-signature; name=""signature.asc"""
           & LF & LF & Without_CR (Armor) & LF & "--" & Mark & "--" & LF;
      end;
   end Protected_Entity;

   procedure Build
     (Sheet   : String; Html : String; Queue : Boolean; Kind : Origin_Kind;
      Origin  : String;
      Encrypt : Boolean; Sign : Boolean;
      Message : out Unbounded_String; Error : out Unbounded_String)
   is
      use Mail_Header;
      R    : constant Parsed_Sheet := Parse (Sheet);
      From : constant String := To_String (R.From);
      Who  : constant String := Recipients (R, Error);
   begin
      Message := Null_Unbounded_String;
      if Length (Error) > 0 then
         return;
      end if;
      if Index (Address_Of (From), "@") = 0 then
         Error := To_Unbounded_String ("The From line has no address");
         return;
      end if;
      if Queue and then Who = "" then
         Error := To_Unbounded_String ("No recipient");
         return;
      end if;
      if not Queue and then Encrypt then
         Error := To_Unbounded_String
           ("An encrypted message cannot be saved: it would stay in clear");
         return;
      end if;

      if Kind = Redirect then
         Message := To_Unbounded_String
           ("Resent-Date: " & Date_Now & LF
            & Address_Line ("Resent-From", From)
            & Address_Line ("Resent-To", To_String (R.To))
            & "Resent-Message-ID: " & Message_Id (From) & LF
            & Origin);
         return;
      end if;

      Append (Message, "Date: " & Date_Now & LF);
      Append (Message, Address_Line ("From", From));
      if Length (R.To) > 0 then
         Append (Message, Address_Line ("To", To_String (R.To)));
      end if;
      if Length (R.Cc) > 0 then
         Append (Message, Address_Line ("Cc", To_String (R.Cc)));
      end if;
      if Length (R.Bcc) > 0 then
         Append (Message, Address_Line ("Bcc", To_String (R.Bcc)));
      end if;
      Append (Message, "Subject: " & Encoded (To_String (R.Subject)) & LF);
      Append (Message, "Message-ID: " & Message_Id (From) & LF);
      if Kind = Reply then
         declare
            Parent : constant String := Field (Origin, "message-id");
            Refs   : constant String := Field (Origin, "references");
         begin
            if Parent /= "" then
               Append (Message, "In-Reply-To: " & Parent & LF);
               Append (Message, "References: "
                       & (if Refs = "" then "" else Refs & " ") & Parent & LF);
            end if;
         end;
      end if;
      declare
         Priority : constant String := Option (To_String (R.Options), "priority");
      begin
         if Priority'Length = 1 and then Priority (Priority'First) in '1' | '2' | '4' | '5'
         then
            Append (Message, "X-Priority: " & Priority & LF);
         end if;
      end;
      Append (Message, "MIME-Version: 1.0" & LF);
      Append (Message, "User-Agent: Hyades" & LF);
      if not Queue and then Length (R.Attached) > 0 then
         Append (Message, Draft_Attached & ": " & To_String (R.Attached) & LF);
      end if;

      declare
         Inner : constant String :=
           Entity (To_String (R.Text), Html, To_String (R.Attached),
                   QP        => Option (To_String (R.Options), "qp") /= "0",
                   Uu        => Option (To_String (R.Options), "enc") = "uu",
                   Inline    => Option (To_String (R.Options), "textbody") = "1",
                   Html_Only => Option (To_String (R.Options), "html") = "only",
                   Error     => Error);
      begin
         if Length (Error) > 0 then
            Message := Null_Unbounded_String;
            return;
         end if;
         if Encrypt or else Sign then
            declare
               Options : constant String := To_String (R.Options);
               --  Options > PGP: a copy readable by the sender, a chosen key.
               Self : constant String :=
                 (if Option (Options, "self") = "0" then ""
                  else Address_Of (From) & LF);
               Signer : constant String :=
                 (if Option (Options, "signer") /= "" then Option (Options, "signer")
                  else Address_Of (From));
               Done : constant String :=
                 (if Option (Options, "smime") = "1"
                  then Smime_Entity (Inner, Encrypt, Sign, Who & Self, Signer, Error)
                  else Protected_Entity
                    (Inner, Encrypt, Sign, Who & Self, Signer, Error));
            begin
               if Length (Error) > 0 then
                  Message := Null_Unbounded_String;
                  return;
               end if;
               Append (Message, Done);
            end;
         else
            Append (Message, Inner);
         end if;
      end;
   end Build;

   function Wants_Fcc (Sheet : String) return Boolean is
     (Option (To_String (Parse (Sheet).Options), "fcc") = "1");

   function Sheet_From (Raw : String; Bcc, Attached : Boolean) return String is
      use Mail_Header;

      function Line (Name, Value : String) return String is
        (Name & ": " & Value & LF);
   begin
      return Line ("To", Decode_Words (Field (Raw, "to")))
        & Line ("From", Decode_Words (Field (Raw, "from")))
        & Line ("Subject", Decode_Words (Field (Raw, "subject")))
        & Line ("Cc", Decode_Words (Field (Raw, "cc")))
        & Line ("Bcc", (if Bcc then Decode_Words (Field (Raw, "bcc")) else ""))
        & Line ("Attached",
                (if Attached then Field (Raw, To_Lower (Draft_Attached)) else ""))
        & LF & Mail_Mime.Plain_Text (Raw);
   end Sheet_From;

   function Sheet_Of (Raw : String) return String is
     (Sheet_From (Raw, Bcc => True, Attached => True));

   function Sheet_Of_Sent (Raw : String) return String is
     (Sheet_From (Raw, Bcc => True, Attached => False));

   function Sheet_Of_Received (Raw : String) return String is
     (Sheet_From (Raw, Bcc => False, Attached => False));

end Mail_Compose;
