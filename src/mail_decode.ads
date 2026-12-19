--  The byte-level reading of a raw message, on input that anyone can send.
--  Proved in SPARK: no index, overflow or range error for any input.

package Mail_Decode with SPARK_Mode is

   Max_Text : constant := 2 ** 30;

   function Sane (S : String) return Boolean is
     (S'First >= 1 and then S'First <= Max_Text
      and then S'Last >= S'First - 1 and then S'Last <= Max_Text);

   function Line_End (Raw : String; From : Positive) return Positive
   with Pre  => Sane (Raw) and then From in Raw'First .. Raw'Last + 1,
        Post => Line_End'Result in From .. Raw'Last + 1;

   --  The index of the first character after the header block.
   function Body_Start (Raw : String) return Positive
   with Pre  => Sane (Raw),
        Post => Body_Start'Result in Raw'First .. Raw'Last + 1;

   --  Finds the first field called Name (lower case); its value, folding
   --  included, is Raw (First .. Last). Last is 0 when there is none.
   procedure Find_Field
     (Raw, Name : String; First : out Positive; Last : out Natural)
   with Pre  => Sane (Raw) and then Name'First = 1
                and then Name'Length in 1 .. 100,
        Post => (if Last = 0
                 then First = Raw'First
                 else First >= Raw'First
                      and then First <= Last + 1
                      and then Last <= Raw'Last);

   --  Quoted-printable; In_Header also reads '_' as a space (RFC 2047).
   procedure From_Quoted
     (S : String; In_Header : Boolean; Result : out String; Last : out Natural)
   with Pre  => Sane (S) and then Result'First = 1
                and then Result'Length >= S'Length,
        Post => Last <= S'Length and then Last <= Result'Length;

   --  Base64; characters outside the alphabet are skipped.
   procedure From_Base64 (S : String; Result : out String; Last : out Natural)
   with Pre  => Sane (S) and then Result'First = 1
                and then Result'Length >= S'Length,
        Post => Last <= S'Length and then Last <= Result'Length;

end Mail_Decode;
