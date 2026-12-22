--  What the rest of the program asks of a raw message, as strings. The reading
--  itself is proved, in Mail_Decode and Mail_Text; this unit only sizes the
--  buffers, on the heap since a part can be megabytes.

package Mail_Header is

   function Body_Start (Raw : String) return Positive;

   function Line_End (Raw : String; From : Positive) return Positive;

   --  The first field called Name (lower case), unfolded, or "".
   function Field (Raw, Name : String) return String;

   --  RFC 2047 encoded words decoded; the result is UTF-8. A control
   --  character comes out as a space: an encoded line feed would otherwise
   --  start a header of the sender's making wherever the value is written.
   function Decode_Words (S : String) return String;

   --  The display name of a From value, or its address.
   function Who (From : String) return String;

   --  The address of a From value, or "".
   function Address (From : String) return String;

   --  Valid UTF-8 is returned as it is; anything else is read as Latin-1.
   function To_UTF_8 (S : String) return String;

   --  Minutes grow with time; 0 and "" when the date cannot be read.
   procedure Parse_Date
     (Value : String; Minutes : out Long_Long_Integer; Text : out String;
      Last  : out Natural);

end Mail_Header;
