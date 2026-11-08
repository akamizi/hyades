package body Mail_Filter with SPARK_Mode is

   function Lower (C : Character) return Character is
     (if C in 'A' .. 'Z'
      then Character'Val (Character'Pos (C) + 32) else C);

   --  Needle, case aside, at index P of Text (1 .. Length).
   function Equal_At
     (Text : String; Length : Natural; P : Positive; Needle : Short_Text)
      return Boolean
   with Pre => Text'First = 1 and then Length <= Text'Last
               and then Length <= Max_Body
               and then P <= Max_Body + 1
   is
   begin
      if Needle.Length = 0 or else P + Needle.Length - 1 > Length then
         return False;
      end if;
      for K in 1 .. Needle.Length loop
         if Lower (Text (P + K - 1)) /= Lower (Needle.Chars (K)) then
            return False;
         end if;
      end loop;
      return True;
   end Equal_At;

   function Holds
     (Text : String; Length : Natural; C : Condition) return Boolean
   with Pre => Text'First = 1 and then Length <= Text'Last
               and then Length <= Max_Body
   is
      Found : Boolean := False;
   begin
      case C.Match is
         when Starts =>
            return Equal_At (Text, Length, 1, C.Needle);
         when Ends =>
            return C.Needle.Length in 1 .. Length
              and then Equal_At
                (Text, Length, Length - C.Needle.Length + 1, C.Needle);
         when Equals =>
            return C.Needle.Length = Length
              and then Equal_At (Text, Length, 1, C.Needle);
         when Contains | Not_Contains =>
            for P in 1 .. Length loop
               pragma Loop_Invariant (not Found);
               if Equal_At (Text, Length, P, C.Needle) then
                  Found := True;
                  exit;
               end if;
            end loop;
            return (if C.Match = Contains then Found else not Found);
      end case;
   end Holds;

   function Holds_On (M : Message_View; C : Condition) return Boolean is
     (if C.Field = Body_Text
      then Holds (M.Body_Chars, M.Body_Length, C)
      else Holds
        (M.Headers (C.Field).Chars, M.Headers (C.Field).Length, C));

   function Judge (Rules : Rule_Array; M : Message_View) return Verdict is
      Result : Verdict;
   begin
      for I in Rules'Range loop
         declare
            R  : Rule renames Rules (I);
            Hit : constant Boolean :=
              (case R.Join is
                  when Alone  => Holds_On (M, R.First),
                  when Both   => Holds_On (M, R.First)
                                 and then Holds_On (M, R.Second),
                  when Either => Holds_On (M, R.First)
                                 or else Holds_On (M, R.Second));
         begin
            if Hit then
               Result.Matched := True;
               if R.Destination >= 0 then
                  Result.Destination := R.Destination;
               end if;
               Result.Mark_Read := Result.Mark_Read or R.Mark_Read;
               if R.Priority /= 0 then
                  Result.Priority := R.Priority;
               end if;
               if R.Label >= 0 then
                  Result.Label := R.Label;
               end if;
               exit when R.Skip_Rest;
            end if;
         end;
      end loop;
      return Result;
   end Judge;

end Mail_Filter;
