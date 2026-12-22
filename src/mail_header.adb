with Ada.Strings.Fixed;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.Unchecked_Deallocation;

with Mail_Decode;
with Mail_Text;

package body Mail_Header is

   LF : constant Character := Character'Val (10);
   CR : constant Character := Character'Val (13);

   Longest_Value : constant := 64 * 1024;

   type Text_Access is access String;
   procedure Free is new Ada.Unchecked_Deallocation (String, Text_Access);

   function Capped (S : String) return String is
     (if S'Length <= Longest_Value then S
      else S (S'First .. S'First + Longest_Value - 1));

   function Body_Start (Raw : String) return Positive is
     (Mail_Decode.Body_Start (Raw));

   function Line_End (Raw : String; From : Positive) return Positive is
     (Mail_Decode.Line_End (Raw, From));

   function Field (Raw, Name : String) return String is
      First : Positive;
      Last  : Natural;
      Value : Unbounded_String;
      Skip  : Boolean := False;
   begin
      Mail_Decode.Find_Field (Raw, Name, First, Last);
      if Last = 0 then
         return "";
      end if;
      for C of Raw (First .. Last) loop
         if C = LF then
            Append (Value, ' ');
            Skip := True;
         elsif C /= CR and then not (Skip and then C in ' ' | Character'Val (9))
         then
            Append (Value, C);
            Skip := False;
         end if;
      end loop;
      return Ada.Strings.Fixed.Trim (To_String (Value), Ada.Strings.Both);
   end Field;

   function To_UTF_8 (S : String) return String is
      Result : Text_Access := new String (1 .. 2 * S'Length);
      Last   : Natural;
   begin
      Mail_Text.To_UTF_8 (S, Result.all, Last);
      return R : constant String := Result (1 .. Last) do
         Free (Result);
      end return;
   end To_UTF_8;

   function Decode_Words (S : String) return String is
      Input  : constant String := Capped (S);
      Result : Text_Access := new String (1 .. 2 * Input'Length);
      Last   : Natural;
   begin
      Mail_Text.Decode_Words (Input, Result.all, Last);
      for C of Result (1 .. Last) loop
         if Character'Pos (C) < 32 or else Character'Pos (C) = 127 then
            C := ' ';
         end if;
      end loop;
      return R : constant String := Result (1 .. Last) do
         Free (Result);
      end return;
   end Decode_Words;

   --  Both look at the value as it came: a name's encoded words may hold a
   --  "<somebody@else>", which is no address.
   function Who (From : String) return String is
      V     : constant String := Capped (From);
      First : Positive;
      Last  : Natural;
   begin
      Mail_Text.Who (V, First, Last);
      if Last = 0 then
         return "";
      end if;
      declare
         Name : constant String :=
           Ada.Strings.Fixed.Trim
             (Decode_Words (V (First .. Last)), Ada.Strings.Both);
      begin
         return (if Name'Length > 2 and then Name (Name'First) = '"'
                   and then Name (Name'Last) = '"'
                 then Name (Name'First + 1 .. Name'Last - 1) else Name);
      end;
   end Who;

   function Address (From : String) return String is
      V     : constant String := To_UTF_8 (Capped (From));
      First : Positive;
      Last  : Natural;
   begin
      Mail_Text.Address (V, First, Last);
      return (if Last = 0 then "" else V (First .. Last));
   end Address;

   procedure Parse_Date
     (Value : String; Minutes : out Long_Long_Integer; Text : out String;
      Last  : out Natural)
   is
   begin
      Mail_Text.Parse_Date (Capped (Value), Minutes, Text, Last);
   end Parse_Date;

end Mail_Header;
