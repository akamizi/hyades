with Ada.Containers.Indefinite_Hashed_Maps;
with Ada.Strings.Hash;
with Ada.Unchecked_Conversion;
with GNAT.OS_Lib;
with Ada.Characters.Handling; use Ada.Characters.Handling;
with Ada.Strings.Fixed;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Interfaces.C; use Interfaces.C;
with Interfaces.C.Strings;

with Mail_Header;
with Mail_Mime;
with Mail_Text;

package body Mail_Pgp is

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

   LF : constant Character := Character'Val (10);
   CR : constant Character := Character'Val (13);

   Status_Size : constant := 1024;

   function Verify_Detached
     (Data : System.Address; Len : int; Sig : System.Address; Sig_Len : int;
      Status : System.Address; Cap : int;
      Sender : System.Address) return int
   with Import, Convention => C, External_Name => "gd_pgp_verify_detached";

   function Verify_Clear
     (Data : System.Address; Len : int; Status : System.Address; Cap : int;
      Sender : System.Address)
      return int
   with Import, Convention => C, External_Name => "gd_pgp_verify_clear";

   function Decrypt
     (Data : System.Address; Len : int; Plain : out CS.chars_ptr;
      Plain_Len : out int; Status : System.Address; Cap : int;
      Sender : System.Address) return int
   with Import, Convention => C, External_Name => "gd_pgp_decrypt";

   procedure Free_Plain (Plain : CS.chars_ptr)
   with Import, Convention => C, External_Name => "gd_pgp_free";

   function Smime_Verify_Detached
     (Data : System.Address; Len : int; Sig : System.Address; Sig_Len : int;
      Status : System.Address; Cap : int;
      Sender : System.Address) return int
   with Import, Convention => C, External_Name => "gd_smime_verify_detached";

   function Smime_Decrypt
     (Data : System.Address; Len : int; Plain : out CS.chars_ptr;
      Plain_Len : out int; Status : System.Address; Cap : int;
      Sender : System.Address) return int
   with Import, Convention => C, External_Name => "gd_smime_decrypt";

   function Smime_Open_Signed
     (Data : System.Address; Len : int; Plain : out CS.chars_ptr;
      Plain_Len : out int; Status : System.Address; Cap : int;
      Sender : System.Address) return int
   with Import, Convention => C, External_Name => "gd_smime_open_signed";

   Begin_Message : constant String := "-----BEGIN PGP MESSAGE-----";
   End_Message   : constant String := "-----END PGP MESSAGE-----";
   Begin_Signed  : constant String := "-----BEGIN PGP SIGNED MESSAGE-----";
   End_Signature : constant String := "-----END PGP SIGNATURE-----";
   Begin_Key     : constant String := "-----BEGIN PGP PUBLIC KEY BLOCK-----";
   End_Key       : constant String := "-----END PGP PUBLIC KEY BLOCK-----";

   function Kind_Of (Raw : String) return String is
     (To_Lower (Mail_Header.Field (Raw, "content-type")));

   function Starts (S, Head : String) return Boolean is
     (S'Length >= Head'Length
      and then S (S'First .. S'First + Head'Length - 1) = Head);

   --  S/MIME (RFC 8551): a whole message enveloped or signed inside, and
   --  signatures made by protocol application/pkcs7-signature.
   function Pkcs7_Mime (Kind : String) return Boolean is
     (Starts (Kind, "application/pkcs7-mime")
      or else Starts (Kind, "application/x-pkcs7-mime"));

   function Enclosed_Signed (Kind : String) return Boolean is
     (Pkcs7_Mime (Kind) and then Index (Kind, "signed-data") /= 0);

   function Smime_Signature (Kind : String) return Boolean is
     (Starts (Kind, "multipart/signed") and then Index (Kind, "pkcs7-signature") /= 0);

   --  What to look for inline: the bytes of a single part, as sent.
   function Text_Of (Raw : String) return String is
     (if Starts (Kind_Of (Raw), "multipart/") then Mail_Mime.Readable (Raw)
      else Mail_Mime.Part_Body (Raw));

   --  From the first Open to the end of the last Close after it, or "".
   function Armored (S, Open, Close : String) return String is
      A : constant Natural := Index (S, Open);
      B : constant Natural :=
        (if A = 0 then 0 else Index (S (A .. S'Last), Close));
   begin
      return (if B = 0 then "" else S (A .. B + Close'Length - 1));
   end Armored;

   --  RFC 3156 signs the canonical form, and a Maildir keeps bare LF.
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

   --  The ranges of the first two parts of a multipart body. More: others
   --  come after them.
   procedure Two_Parts
     (Raw : String; F1, L1, F2, L2 : out Natural; Found, More : out Boolean)
   is
      Kind_Raw : constant String := Mail_Header.Field (Raw, "content-type");
      First, Last : Natural;
      Start_At : constant Positive := Mail_Header.Body_Start (Raw);
      Content  : String renames Raw (Start_At .. Raw'Last);
      A, B, Na, Nb : Positive;
      Hit, Closing : Boolean;
   begin
      F1 := 0; L1 := 0; F2 := 0; L2 := 0;
      Found := False;
      More := False;
      Mail_Text.Param (Kind_Raw, "boundary", First, Last);
      if Last = 0 or else Last - First + 3 > 200 or else Content'Length = 0 then
         return;
      end if;
      declare
         Mark : constant String := "--" & Kind_Raw (First .. Last);
      begin
         Mail_Text.Next_Mark (Content, Mark, Content'First, A, Na, Hit, Closing);
         if not Hit or else Closing or else Na > Content'Last then
            return;
         end if;
         Mail_Text.Next_Mark (Content, Mark, Na, B, Nb, Hit, Closing);
         if not Hit or else Closing or else Nb > Content'Last or else B <= Na then
            return;
         end if;
         F1 := Na;
         L1 := B - 1;
         --  The line break before a boundary belongs to the boundary.
         if L1 >= F1 and then Raw (L1) = LF then
            L1 := L1 - 1;
            if L1 >= F1 and then Raw (L1) = CR then
               L1 := L1 - 1;
            end if;
         end if;
         F2 := Nb;
         Mail_Text.Next_Mark (Content, Mark, Nb, A, Na, Hit, Closing);
         L2 := (if Hit then A - 1 else Raw'Last);
         More := Hit and then not Closing;
         Found := True;
      end;
   end Two_Parts;

   function Blank (S : String) return Boolean is
     (for all C of S => C in ' ' | LF | CR | Character'Val (9));

   --  The address the message says it is from, for C.
   function Sender_Of (Raw : String) return String is
     (Mail_Header.Address (Mail_Header.Field (Raw, "from")));

   --  Whether the window shows text next to an inline signature's: around
   --  Armor in Text, or as HTML, which is no part of Text.
   function Partial (Raw, Text, Armor : String) return Boolean is
      At_Armor : constant Natural := Index (Text, Armor);
   begin
      return not Blank (Text (Text'First .. At_Armor - 1))
        or else not Blank (Text (At_Armor + Armor'Length .. Text'Last))
        or else (Starts (Kind_Of (Raw), "multipart/")
                 and then Mail_Mime.Html_Text (Raw) /= "");
   end Partial;

   --  The outcome of a signature, which must not seem to cover what it
   --  does not.
   function Told (Status : String; Partly : Boolean) return String is
     (if Partly and then Starts (Status, "Good signature")
      then Status & ". ONLY PART of this message is signed" else Status);

   function Check_Clear (Armor, Sender : String) return String is
      From   : aliased constant String := Sender & Character'Val (0);
      Status : aliased String (1 .. Status_Size);
      N : constant int := Verify_Clear
        (Armor'Address, Armor'Length, Status'Address, Status_Size,
         From'Address);
   begin
      return Status (1 .. Natural (N));
   end Check_Clear;

   function Outcome (Raw, Sender : String) return String is
      Kind : constant String := Kind_Of (Raw);
   begin
      if Starts (Kind, "multipart/encrypted") then
         return "Encrypted: use PGP > Decrypt Message";
      elsif Enclosed_Signed (Kind) then
         return "Signed inside (S/MIME): use PGP > Decrypt Message to open it";
      elsif Pkcs7_Mime (Kind) then
         return "Encrypted (S/MIME): use PGP > Decrypt Message";
      elsif Starts (Kind, "multipart/signed") then
         declare
            F1, L1, F2, L2 : Natural;
            Found, More : Boolean;
         begin
            Two_Parts (Raw, F1, L1, F2, L2, Found, More);
            if not Found then
               return "Signed, but its parts cannot be found";
            end if;
            declare
               Data   : constant String := Canonical (Raw (F1 .. L1));
               Sig    : constant String := Mail_Mime.Part_Body (Raw (F2 .. L2));
               --  A second part that is no signature is shown as text, which
               --  GnuPG skips to find a signature further on in it.
               Sig_Kind : constant String := Kind_Of (Raw (F2 .. L2));
               Partly : constant Boolean :=
                 More or else not
                   (Starts (Sig_Kind, "application/pgp-signature")
                    or else Starts (Sig_Kind, "application/pkcs7-signature")
                    or else Starts (Sig_Kind, "application/x-pkcs7-signature"));
               From   : aliased constant String := Sender & Character'Val (0);
               Status : aliased String (1 .. Status_Size);
               N : constant int :=
                 (if Smime_Signature (Kind)
                  then Smime_Verify_Detached
                    (Data'Address, Data'Length, Sig'Address, Sig'Length,
                     Status'Address, Status_Size, From'Address)
                  else Verify_Detached
                    (Data'Address, Data'Length, Sig'Address, Sig'Length,
                     Status'Address, Status_Size, From'Address));
            begin
               return Told (Status (1 .. Natural (N)), Partly);
            end;
         end;
      end if;
      declare
         Text : constant String := Text_Of (Raw);
      begin
         if Index (Text, Begin_Message) /= 0 then
            return "Encrypted: use PGP > Decrypt Message";
         end if;
         declare
            Armor : constant String :=
              Armored (Text, Begin_Signed, End_Signature);
         begin
            return (if Armor = "" then ""
                    else Told (Check_Clear (Armor, Sender),
                               Partial (Raw, Text, Armor)));
         end;
      end;
   end Outcome;

   function Outcome (Raw : String) return String is
     (Outcome (Raw, Sender_Of (Raw)));

   type Unwrapping is (Pgp, Smime_Enveloped, Smime_Signed);

   function Run_Decrypt
     (Cipher, Sender : String; As_Mime : Boolean; How : Unwrapping := Pgp)
      return String
   is
      From   : aliased constant String := Sender & Character'Val (0);
      Status : aliased String (1 .. Status_Size);
      Plain  : CS.chars_ptr;
      Size   : int;
      N      : int;
      use type CS.chars_ptr;
   begin
      if Cipher = "" then
         return "Nothing to decrypt in this message";
      end if;
      N := (case How is
              when Pgp => Decrypt (Cipher'Address, Cipher'Length, Plain, Size,
                                   Status'Address, Status_Size, From'Address),
              when Smime_Enveloped =>
                Smime_Decrypt (Cipher'Address, Cipher'Length, Plain, Size,
                               Status'Address, Status_Size, From'Address),
              when Smime_Signed =>
                Smime_Open_Signed (Cipher'Address, Cipher'Length, Plain, Size,
                                   Status'Address, Status_Size,
                                   From'Address));
      if Plain = CS.Null_Ptr then
         return Status (1 .. Natural (N));
      end if;
      declare
         Bytes : constant String := Bytes_At (Plain, Size);
      begin
         Free_Plain (Plain);
         if How /= Pgp then
            --  Signed before it was enveloped: that signature is told too.
            declare
               Inner : constant String := Outcome (Bytes, Sender);
            begin
               return Status (1 .. Natural (N))
                 & (if Inner = "" then "" else LF & Inner) & LF & LF
                 & Mail_Mime.Readable (Bytes);
            end;
         end if;
         return Status (1 .. Natural (N)) & LF & LF
           & (if As_Mime then Mail_Mime.Readable (Bytes)
              else Mail_Header.To_UTF_8 (Bytes));
      end;
   end Run_Decrypt;

   function Decrypted (Raw : String) return String is
      Sender : constant String := Sender_Of (Raw);
   begin
      if Pkcs7_Mime (Kind_Of (Raw)) then
         return Run_Decrypt
           (Mail_Mime.Part_Body (Raw), Sender, True,
            (if Enclosed_Signed (Kind_Of (Raw)) then Smime_Signed else Smime_Enveloped));
      end if;
      if Starts (Kind_Of (Raw), "multipart/encrypted") then
         declare
            F1, L1, F2, L2 : Natural;
            Found, More : Boolean;
         begin
            Two_Parts (Raw, F1, L1, F2, L2, Found, More);
            return (if Found
                    then Run_Decrypt
                      (Mail_Mime.Part_Body (Raw (F2 .. L2)), Sender, True)
                    else "Encrypted, but its parts cannot be found");
         end;
      end if;
      return Run_Decrypt
        (Armored (Text_Of (Raw), Begin_Message, End_Message), Sender, False);
   end Decrypted;

   function Key_Data (Raw : String) return String is
      Attached : constant String := Mail_Mime.Attached_Key (Raw);
   begin
      if Attached /= "" then
         return Attached;
      end if;
      declare
         Pasted : constant String :=
           Armored (Text_Of (Raw), Begin_Key, End_Key);
      begin
         if Pasted /= "" then
            return Pasted;
         end if;
      end;
      declare
         Header : constant String := Mail_Header.Field (Raw, "autocrypt");
         First  : Positive;
         Last   : Natural;
      begin
         Mail_Text.Param (Header, "keydata", First, Last);
         return (if Last = 0 then ""
                 else Mail_Mime.From_Base64 (Header (First .. Last)));
      end;
   end Key_Data;

   ------------------------------------------------- signatures, in the back

   package Outcome_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (Key_Type => String, Element_Type => String, Hash => Ada.Strings.Hash,
      Equivalent_Keys => "=");

   --  Outcomes by the message's file name without its flags, which stays
   --  the same when it is read, flagged or moved.
   protected Checked is
      procedure Put (Key, Text : String);
      procedure Get (Key : String; Found : out Boolean; Text : out Unbounded_String);
   private
      Known : Outcome_Maps.Map;
   end Checked;

   protected body Checked is
      procedure Put (Key, Text : String) is
      begin
         Known.Include (Key, Text);
      end Put;
      procedure Get (Key : String; Found : out Boolean; Text : out Unbounded_String) is
      begin
         Found := Known.Contains (Key);
         Text := (if Found then To_Unbounded_String (Known.Element (Key))
                  else Null_Unbounded_String);
      end Get;
   end Checked;

   function Key_Of (Path : String) return String is
      Slash : constant Natural :=
        Ada.Strings.Fixed.Index (Path, "/", Ada.Strings.Backward);
      Name  : constant String := Path (Slash + 1 .. Path'Last);
      Mark  : constant Natural := Ada.Strings.Fixed.Index (Name, ":2,");
   begin
      return (if Mark = 0 then Name else Name (Name'First .. Mark - 1));
   end Key_Of;

   --  Only a detached signature is checked by GPGME here; the rest is known
   --  from the headers at once.
   function Needs_Check (Raw : String) return Boolean is
      Kind : constant String := Kind_Of (Raw);
   begin
      return Starts (Kind, "multipart/signed") and then not Enclosed_Signed (Kind)
        and then not Pkcs7_Mime (Kind);
   end Needs_Check;

   function Outcome_Now (Raw, Path : String) return String is
   begin
      if not Needs_Check (Raw) then
         return Outcome (Raw);
      end if;
      declare
         Found : Boolean;
         Text  : Unbounded_String;
      begin
         Checked.Get (Key_Of (Path), Found, Text);
         return (if Found then To_String (Text) else Checking);
      end;
   end Outcome_Now;

   procedure Check (Path : System.Address; Len : Interfaces.C.int) is
      Where : String (1 .. Natural (Len)) with Import, Address => Path;
      use GNAT.OS_Lib;
      Fd : constant File_Descriptor := Open_Read (Where, Binary);
   begin
      if Fd = Invalid_FD then
         return;
      end if;
      declare
         Size : constant Long_Integer := File_Length (Fd);
      begin
         if Size <= 0 or else Size >= 1024 * 1024 then
            Close (Fd);
            return;
         end if;
         declare
            Raw : String (1 .. Natural (Size));
            Got : constant Integer := Read (Fd, Raw'Address, Raw'Length);
         begin
            Close (Fd);
            if Got = Raw'Length then
               Checked.Put (Key_Of (Where), Outcome (Raw));
            end if;
         end;
      end;
   exception
      when others =>
         Checked.Put (Key_Of (Where), "Signed, but the signature could not be checked");
   end Check;

end Mail_Pgp;
