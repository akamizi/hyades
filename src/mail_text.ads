--  Reading the text of a message's fields, on input that anyone can send.
--  Proved in SPARK: no index, overflow or range error for any input.

with Mail_Decode;

package Mail_Text with SPARK_Mode is

   Max_Short : constant := 2 ** 28;

   function Short (S : String) return Boolean is
     (Mail_Decode.Sane (S) and then S'Last <= Max_Short);

   function Valid_UTF_8 (S : String) return Boolean
   with Pre => Short (S);

   --  Valid UTF-8 is copied; anything else is read as Latin-1.
   procedure To_UTF_8 (S : String; Result : out String; Last : out Natural)
   with Pre  => Short (S) and then Result'First = 1
                and then Result'Length >= 2 * S'Length,
        Post => Last <= 2 * S'Length;

   --  RFC 2047 encoded words decoded; the result is UTF-8.
   procedure Decode_Words (S : String; Result : out String; Last : out Natural)
   with Pre  => Short (S) and then Result'First = 1
                and then Result'Length >= 2 * S'Length,
        Post => Last <= 2 * S'Length;

   --  The range of the display name of a From value, or of its address.
   --  Last is 0 when it is empty.
   procedure Who (V : String; First : out Positive; Last : out Natural)
   with Pre  => Short (V),
        Post => Last = 0 or else (First >= V'First and then Last <= V'Last);

   --  The range of the address of a From value. Last is 0 when there is none.
   procedure Address (V : String; First : out Positive; Last : out Natural)
   with Pre  => Short (V),
        Post => Last = 0 or else (First >= V'First and then Last <= V'Last);

   --  Minutes grow with time; 0 and Last = 0 when the date cannot be read.
   procedure Parse_Date
     (V       : String; Minutes : out Long_Long_Integer;
      Text    : out String; Last : out Natural)
   with Pre  => Short (V) and then Text'First = 1
                and then Text'Length in 40 .. 1_000,
        Post => Last <= Text'Last;

   --  The range of parameter Name (lower case, without '=') of a header value.
   procedure Param
     (V : String; Name : String; First : out Positive; Last : out Natural)
   with Pre  => Short (V) and then Name'First = 1
                and then Name'Length in 1 .. 20,
        Post => Last = 0 or else (First >= V'First and then Last <= V'Last);

   --  HTML without tags, styles and scripts, its character references
   --  (&ograve;, &#242;, &#xF2;) written as UTF-8: Html should be UTF-8.
   procedure Strip_Tags (Html : String; Result : out String; Last : out Natural)
   with Pre  => Short (Html) and then Result'First = 1
                and then Result'Length >= Html'Length,
        Post => Last <= Html'Length;

   --  The next line from From on that starts with Mark. Closing tells a line
   --  that is exactly Mark followed by "--".
   procedure Next_Mark
     (C       : String; Mark : String; From : Positive;
      Start   : out Positive; Next : out Positive;
      Found   : out Boolean; Closing : out Boolean)
   with Pre  => Short (C) and then Mark'First = 1
                and then Mark'Length in 1 .. 200
                and then From in C'First .. C'Last + 1,
        Post => (if Found
                 then Start in From .. C'Last
                      and then Next in Start .. C'Last + 1);

end Mail_Text;
