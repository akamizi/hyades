package body Mail_Search with SPARK_Mode is

   Latin_Lead : constant Character := Character'Val (16#C3#);

   --  S (I) with case folded; a Latin-1 capital is C3 followed by 80 .. 9E,
   --  and its small letter is 20 further on, 97 being the sign of multiplying.
   function Folded_At (S : String; I : Positive) return Character
   with Pre => I in S'Range
   is
      C : constant Character := S (I);
   begin
      if C in 'A' .. 'Z' then
         return Character'Val (Character'Pos (C) + 32);
      elsif I > S'First and then S (I - 1) = Latin_Lead
        and then Character'Pos (C) in 16#80# .. 16#9E#
        and then Character'Pos (C) /= 16#97#
      then
         return Character'Val (Character'Pos (C) + 32);
      end if;
      return C;
   end Folded_At;

   procedure Fold (S : in out String) is
   begin
      for I in S'Range loop
         S (I) := Folded_At (S, I);
      end loop;
   end Fold;

   function Equal_At (Text, Needle : String; P : Positive) return Boolean
   with Pre => Text'First >= 1 and then Text'Last <= Max_Length
               and then Needle'First >= 1
               and then Needle'Last <= Max_Length
               and then P >= Text'First and then P <= Text'Last + 1
               and then Needle'Length <= Text'Last - P + 1
   is
   begin
      for K in 0 .. Needle'Length - 1 loop
         if Folded_At (Text, P + K) /= Needle (Needle'First + K) then
            return False;
         end if;
      end loop;
      return True;
   end Equal_At;

   function Holds (Text, Needle : String; Match : Match_Kind) return Boolean is
      Found : Boolean := False;
   begin
      if Needle'Length = 0 or else Needle'Length > Text'Length then
         return Match = Not_Contains;
      end if;

      case Match is
         when Starts =>
            return Equal_At (Text, Needle, Text'First);
         when Ends =>
            return Equal_At (Text, Needle, Text'Last - Needle'Length + 1);
         when Equals =>
            return Needle'Length = Text'Length
              and then Equal_At (Text, Needle, Text'First);
         when Contains | Not_Contains =>
            for P in Text'First .. Text'Last - Needle'Length + 1 loop
               pragma Loop_Invariant (not Found);
               if Equal_At (Text, Needle, P) then
                  Found := True;
                  exit;
               end if;
            end loop;
            return Found = (Match = Contains);
      end case;
   end Holds;

end Mail_Search;
