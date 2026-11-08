--  The verdict of the filters on a message: a pure function, proved in SPARK.
--  Rules run top to bottom; a matching rule applies its actions, the last
--  Transfer wins, and "skip the rest" ends the run.

package Mail_Filter with SPARK_Mode is

   Max_Short : constant := 1_024;
   Max_Body  : constant := 64 * 1_024;
   Max_Rules : constant := 256;

   type Field_Kind is (From_Line, To_Line, Cc_Line, Subject_Line, Body_Text);
   subtype Header_Kind is Field_Kind range From_Line .. Subject_Line;
   type Match_Kind is (Contains, Not_Contains, Starts, Ends, Equals);
   type Join_Kind is (Alone, Both, Either);

   type Short_Text is record
      Chars  : String (1 .. Max_Short) := [others => ' '];
      Length : Natural range 0 .. Max_Short := 0;
   end record;

   type Header_Array is array (Header_Kind) of Short_Text;

   type Message_View is record
      Headers     : Header_Array;
      Body_Chars  : String (1 .. Max_Body) := [others => ' '];
      Body_Length : Natural range 0 .. Max_Body := 0;
   end record;

   type Condition is record
      Field  : Field_Kind := Subject_Line;
      Match  : Match_Kind := Contains;
      Needle : Short_Text;
   end record;

   type Rule is record
      First, Second : Condition;
      Join          : Join_Kind := Alone;
      Destination   : Integer range -1 .. 65_535 := -1;  -- -1 stays
      Mark_Read     : Boolean := False;
      Priority      : Natural range 0 .. 5 := 0;         -- 0 keeps it
      Label         : Integer range -1 .. 7 := -1;       -- -1 keeps it
      Skip_Rest     : Boolean := False;
   end record;

   type Rule_Array is array (Positive range <>) of Rule;

   type Verdict is record
      Matched     : Boolean := False;
      Destination : Integer range -1 .. 65_535 := -1;
      Mark_Read   : Boolean := False;
      Priority    : Natural range 0 .. 5 := 0;
      Label       : Integer range -1 .. 7 := -1;
   end record;

   function Judge (Rules : Rule_Array; M : Message_View) return Verdict
   with Pre  => Rules'First = 1 and then Rules'Last <= Max_Rules,
        Post => (if Rules'Length = 0 then not Judge'Result.Matched);

end Mail_Filter;
