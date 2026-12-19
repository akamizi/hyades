with Interfaces; use Interfaces;

package body Mail_Decode with SPARK_Mode is

   LF  : constant Character := Character'Val (10);
   CR  : constant Character := Character'Val (13);
   Tab : constant Character := Character'Val (9);

   function Line_End (Raw : String; From : Positive) return Positive is
   begin
      for I in From .. Raw'Last loop
         if Raw (I) = LF then
            return I;
         end if;
      end loop;
      return Raw'Last + 1;
   end Line_End;

   function Body_Start (Raw : String) return Positive is
      I : Positive := Raw'First;
      J : Positive;
   begin
      while I <= Raw'Last loop
         pragma Loop_Invariant (I in Raw'First .. Raw'Last);
         pragma Loop_Variant (Increases => I);
         J := Line_End (Raw, I);
         if J = I or else (J = I + 1 and then Raw (I) = CR) then
            return Positive'Min (J + 1, Raw'Last + 1);
         end if;
         exit when J > Raw'Last;
         I := J + 1;
      end loop;
      return Raw'Last + 1;
   end Body_Start;

   function Lower (C : Character) return Character is
     (if C in 'A' .. 'Z'
      then Character'Val (Character'Pos (C) + 32) else C);

   function Matches
     (Raw : String; From, Stop : Positive; Name : String) return Boolean
   with Pre => Sane (Raw) and then Name'First = 1
               and then Name'Length in 1 .. 100
               and then From >= Raw'First and then Stop <= Raw'Last + 1
   is
   begin
      if From > Max_Text or else From + Name'Length >= Stop
        or else Raw (From + Name'Length) /= ':'
      then
         return False;
      end if;
      for K in Name'Range loop
         if Lower (Raw (From + K - 1)) /= Name (K) then
            return False;
         end if;
      end loop;
      return True;
   end Matches;

   procedure Find_Field
     (Raw, Name : String; First : out Positive; Last : out Natural)
   is
      Stop : constant Positive := Body_Start (Raw);
      I    : Positive := Raw'First;
      J    : Positive;
   begin
      First := Raw'First;
      Last := 0;
      while I < Stop and then I <= Raw'Last loop
         pragma Loop_Invariant
           (I in Raw'First .. Raw'Last and then Stop <= Raw'Last + 1
            and then Last = 0);
         pragma Loop_Variant (Increases => I);
         J := Line_End (Raw, I);
         if Matches (Raw, I, J, Name) then
            First := I + Name'Length + 1;
            declare
               K : Positive := J;
            begin
               --  K is always the index of a line's end.
               while K < Raw'Last and then K + 1 < Stop
                 and then Raw (K + 1) in ' ' | Tab
               loop
                  pragma Loop_Invariant (K >= J and then K < Raw'Last);
                  pragma Loop_Variant (Increases => K);
                  K := Line_End (Raw, K + 1);
               end loop;
               Last := Natural'Min (K - 1, Raw'Last);
               if Last = 0 then
                  First := Raw'First;
               else
                  --  Clamp so that the returned slice is never backwards,
                  --  even if Name itself contained a line feed.
                  First := Positive'Min (I + Name'Length + 1, Last + 1);
               end if;
            end;
            return;
         end if;
         exit when J >= Raw'Last;
         I := J + 1;
      end loop;
   end Find_Field;

   function Hex (C : Character) return Integer is
     (case C is
         when '0' .. '9' => Character'Pos (C) - Character'Pos ('0'),
         when 'A' .. 'F' => Character'Pos (C) - Character'Pos ('A') + 10,
         when 'a' .. 'f' => Character'Pos (C) - Character'Pos ('a') + 10,
         when others     => -1)
   with Post => Hex'Result in -1 .. 15;

   procedure From_Quoted
     (S : String; In_Header : Boolean; Result : out String; Last : out Natural)
   is
      I : Positive := S'First;
   begin
      Result := [others => ' '];
      Last := 0;
      while I <= S'Last loop
         pragma Loop_Invariant
           (I in S'First .. S'Last and then Last <= I - S'First);
         pragma Loop_Variant (Increases => I);
         if S (I) = '=' and then I < S'Last and then S (I + 1) = LF then
            I := I + 2;
         elsif S (I) = '=' and then I + 1 < S'Last
           and then S (I + 1) = CR and then S (I + 2) = LF
         then
            I := I + 3;
         elsif S (I) = '=' and then I + 1 < S'Last
           and then Hex (S (I + 1)) >= 0 and then Hex (S (I + 2)) >= 0
         then
            Last := Last + 1;
            Result (Last) :=
              Character'Val (Hex (S (I + 1)) * 16 + Hex (S (I + 2)));
            I := I + 3;
         else
            Last := Last + 1;
            Result (Last) :=
              (if In_Header and then S (I) = '_' then ' ' else S (I));
            I := I + 1;
         end if;
         exit when I > S'Last;
      end loop;
   end From_Quoted;

   function Sextet (C : Character) return Integer is
     (case C is
         when 'A' .. 'Z' => Character'Pos (C) - Character'Pos ('A'),
         when 'a' .. 'z' => Character'Pos (C) - Character'Pos ('a') + 26,
         when '0' .. '9' => Character'Pos (C) - Character'Pos ('0') + 52,
         when '+'        => 62,
         when '/'        => 63,
         when others     => -1)
   with Post => Sextet'Result in -1 .. 63;

   procedure From_Base64 (S : String; Result : out String; Last : out Natural)
   is
      Bits  : Unsigned_32 := 0;
      Count : Natural range 0 .. 7 := 0;
   begin
      Result := [others => ' '];
      Last := 0;
      for I in S'Range loop
         pragma Loop_Invariant (Last <= I - S'First);
         if S (I) = '=' then
            exit;
         elsif Sextet (S (I)) >= 0 then
            Bits := Shift_Left (Bits, 6) or Unsigned_32 (Sextet (S (I)));
            if Count + 6 >= 8 then
               Count := Count + 6 - 8;
               Last := Last + 1;
               Result (Last) :=
                 Character'Val (Natural (Shift_Right (Bits, Count) and 255));
            else
               Count := Count + 6;
            end if;
         end if;
      end loop;
   end From_Base64;

end Mail_Decode;
