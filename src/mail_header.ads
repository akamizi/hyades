--  Reads the fields of a raw message on top of Mail_Decode, which is proved.
--  This unit, with its dates and encoded words, is plain Ada: no proof yet.

package Mail_Header is

   --  The index of the first character after the header block.
   function Body_Start (Raw : String) return Positive;

   function Line_End (Raw : String; From : Positive) return Positive;

   --  The first field called Name (lower case), unfolded, or "".
   function Field (Raw, Name : String) return String;

   --  RFC 2047 encoded words decoded; the result is UTF-8.
   function Decode_Words (S : String) return String;

   --  The display name of a From value, or its address.
   function Who (From : String) return String;

   --  Valid UTF-8 is returned as it is; anything else is read as Latin-1.
   function To_UTF_8 (S : String) return String;

   --  Minutes grow with time; 0 and "" when the date cannot be read.
   procedure Parse_Date
     (Value : String; Minutes : out Long_Long_Integer; Text : out String;
      Last  : out Natural);

end Mail_Header;
