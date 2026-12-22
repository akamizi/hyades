with Mail_Decode; use Mail_Decode;

package body Mail_Text with SPARK_Mode is

   LF  : constant Character := Character'Val (10);
   CR  : constant Character := Character'Val (13);
   Tab : constant Character := Character'Val (9);

   function Lower (C : Character) return Character is
     (if C in 'A' .. 'Z'
      then Character'Val (Character'Pos (C) + 32) else C);

   function Valid_UTF_8 (S : String) return Boolean is
      I : Natural := S'First;
   begin
      while I <= S'Last loop
         pragma Loop_Invariant (I in S'First .. S'Last);
         pragma Loop_Variant (Increases => I);
         declare
            C    : constant Natural := Character'Pos (S (I));
            More : constant Integer :=
              (if C < 16#80# then 0
               elsif C in 16#C2# .. 16#DF# then 1
               elsif C in 16#E0# .. 16#EF# then 2
               elsif C in 16#F0# .. 16#F4# then 3
               else -1);
         begin
            if More < 0 or else I + More > S'Last then
               return False;
            end if;
            for K in 1 .. More loop
               if Character'Pos (S (I + K)) not in 16#80# .. 16#BF# then
                  return False;
               end if;
            end loop;
            exit when I + More = S'Last;
            I := I + 1 + More;
         end;
      end loop;
      return True;
   end Valid_UTF_8;

   procedure Append
     (S : String; As_Latin : Boolean; Result : in out String;
      Last : in out Natural)
   with Pre  => Short (S) and then Result'First = 1 and then Last <= Result'Last
                and then Result'Last - Last >= 2 * S'Length,
        Post => Last in Last'Old .. Last'Old + 2 * S'Length
   is
      Copy : constant Boolean := not As_Latin and then Valid_UTF_8 (S);
      Base : constant Natural := Last with Ghost;
   begin
      for I in S'Range loop
         pragma Loop_Invariant
           (Last in Base .. Base + 2 * (I - S'First)
            and then Result'Last - Last >= 2 * (S'Last - I + 1));
         if Copy or else Character'Pos (S (I)) < 16#80# then
            Last := Last + 1;
            Result (Last) := S (I);
         else
            Result (Last + 1) :=
              Character'Val (16#C0# + Character'Pos (S (I)) / 64);
            Result (Last + 2) :=
              Character'Val (16#80# + Character'Pos (S (I)) mod 64);
            Last := Last + 2;
         end if;
      end loop;
   end Append;

   procedure To_UTF_8 (S : String; Result : out String; Last : out Natural) is
   begin
      Result := [others => ' '];
      Last := 0;
      if S'Length > 0 then
         Append (S, False, Result, Last);
      end if;
   end To_UTF_8;

   function Find (S : String; From : Positive; C : Character) return Natural
   with Pre  => Short (S) and then From >= S'First,
        Post => (if Find'Result /= 0
                 then Find'Result in From .. S'Last
                      and then S (Find'Result) = C)
   is
   begin
      for I in From .. S'Last loop
         if S (I) = C then
            return I;
         end if;
      end loop;
      return 0;
   end Find;

   --  The index of A immediately followed by B, from From on, or 0.
   function Find_Pair
     (S : String; From : Positive; A, B : Character) return Natural
   with Pre  => Short (S) and then From >= S'First,
        Post => (if Find_Pair'Result /= 0
                 then Find_Pair'Result in From .. S'Last - 1)
   is
   begin
      for I in From .. S'Last - 1 loop
         if S (I) = A and then S (I + 1) = B then
            return I;
         end if;
      end loop;
      return 0;
   end Find_Pair;

   function Is_UTF_8_Name (S : String) return Boolean is
     (S'Length = 5
      and then Lower (S (S'First)) = 'u'
      and then Lower (S (S'First + 1)) = 't'
      and then Lower (S (S'First + 2)) = 'f'
      and then S (S'First + 3) = '-'
      and then S (S'First + 4) = '8')
   with Pre => Short (S);

   procedure Decode_Words (S : String; Result : out String; Last : out Natural)
   is
      I : Positive := S'First;
   begin
      Result := [others => ' '];
      Last := 0;
      while I <= S'Last loop
         pragma Loop_Invariant
           (I in S'First .. S'Last and then Last <= 2 * (I - S'First)
            and then Result'Last - Last >= 2 * (S'Last - I + 1));
         pragma Loop_Variant (Increases => I);
         declare
            Start : constant Natural := Find_Pair (S, I, '=', '?');
            Q1    : constant Natural :=
              (if Start = 0 then 0 else Find (S, Start + 2, '?'));
            Q2    : constant Natural :=
              (if Q1 = 0 or else Q1 > S'Last - 2 then 0
               elsif S (Q1 + 2) /= '?' then 0
               else Q1 + 2);
            Close : constant Natural :=
              (if Q2 = 0 or else Q2 = S'Last then 0
               else Find_Pair (S, Q2 + 1, '?', '='));
         begin
            if Close = 0 then
               Append (S (I .. S'Last), False, Result, Last);
               return;
            end if;
            Append (S (I .. Start - 1), False, Result, Last);
            declare
               Text  : String renames S (Q2 + 1 .. Close - 1);
               Bytes : String (1 .. Text'Length);
               N     : Natural;
            begin
               if S (Q1 + 1) in 'B' | 'b' then
                  From_Base64 (Text, Bytes, N);
               else
                  From_Quoted (Text, True, Bytes, N);
               end if;
               Append
                 (Bytes (1 .. N), not Is_UTF_8_Name (S (Start + 2 .. Q1 - 1)),
                  Result, Last);
            end;
            exit when Close + 2 > S'Last;
            I := Close + 2;
            declare
               K : Positive := I;
            begin
               while K < S'Last and then S (K) = ' ' loop
                  pragma Loop_Invariant (K in I .. S'Last - 1);
                  pragma Loop_Variant (Increases => K);
                  K := K + 1;
               end loop;
               if K < S'Last and then S (K) = '=' and then S (K + 1) = '?' then
                  I := K;
               end if;
            end;
         end;
      end loop;
   end Decode_Words;

   function Is_Space (C : Character) return Boolean is
     (C in ' ' | Tab | CR | LF);

   --  Narrows First .. Last to exclude blanks, and quotes if they enclose it.
   procedure Trim
     (V : String; First : in out Positive; Last : in out Natural)
   with Pre  => Short (V) and then First >= V'First and then Last <= V'Last,
        Post => First >= V'First and then Last <= V'Last
   is
   begin
      while First <= Last and then Is_Space (V (First)) loop
         pragma Loop_Invariant (First >= V'First and then Last <= V'Last);
         pragma Loop_Variant (Increases => First);
         First := First + 1;
      end loop;
      while Last >= First and then Is_Space (V (Last)) loop
         pragma Loop_Invariant (First >= V'First and then Last <= V'Last);
         pragma Loop_Variant (Decreases => Last);
         Last := Last - 1;
      end loop;
      if First < Last and then V (First) = '"' and then V (Last) = '"' then
         First := First + 1;
         Last := Last - 1;
      end if;
   end Trim;

   --  The '<' that opens the address: not one in a quoted name nor in a
   --  comment, which say what the sender likes. A quote or a parenthesis
   --  that never closes hides nothing: then it is the last '<', or 0.
   function Find_Angle (V : String) return Natural
   with Pre  => Short (V),
        Post => (if Find_Angle'Result /= 0
                 then Find_Angle'Result in V'Range
                      and then V (Find_Angle'Result) = '<')
   is
      Quoted, Escaped : Boolean := False;
      Depth  : Natural := 0;
      Latest : Natural := 0;
   begin
      for I in V'Range loop
         pragma Loop_Invariant (Depth <= I - V'First);
         pragma Loop_Invariant
           (Latest = 0 or else (Latest in V'First .. I - 1
                                and then V (Latest) = '<'));
         if V (I) = '<' then
            Latest := I;
         end if;
         if Escaped then
            Escaped := False;
         elsif V (I) = '\' and then (Quoted or else Depth > 0) then
            Escaped := True;
         elsif Quoted then
            Quoted := V (I) /= '"';
         elsif V (I) = '(' then
            Depth := Depth + 1;
         elsif Depth > 0 then
            if V (I) = ')' then
               Depth := Depth - 1;
            end if;
         elsif V (I) = '"' then
            Quoted := True;
         elsif V (I) = '<' then
            return I;
         end if;
      end loop;
      return (if Quoted or else Depth > 0 then Latest else 0);
   end Find_Angle;

   procedure Who (V : String; First : out Positive; Last : out Natural) is
      Open : constant Natural := Find_Angle (V);
      A, B : Natural;
   begin
      First := V'First;
      Last := 0;
      if V'Length = 0 then
         return;
      end if;
      if Open > V'First then
         A := V'First;
         B := Open - 1;
         Trim (V, A, B);
         if B >= A then
            First := A;
            Last := B;
            return;
         end if;
      end if;
      Address (V, First, Last);
      if Last = 0 then
         A := V'First;
         B := V'Last;
         Trim (V, A, B);
         if B >= A then
            First := A;
            Last := B;
         end if;
      end if;
   end Who;

   procedure Address (V : String; First : out Positive; Last : out Natural) is
      Open  : constant Natural := Find_Angle (V);
      Close : constant Natural :=
        (if Open = 0 or else Open = V'Last then 0
         else Find (V, Open + 1, '>'));
      At_Sign : Natural;
      A, B  : Natural;
   begin
      First := V'First;
      Last := 0;
      if Close > Open + 1 then
         First := Open + 1;
         Last := Close - 1;
         return;
      end if;
      if V'Length = 0 then
         return;
      end if;
      At_Sign := Find (V, V'First, '@');
      if At_Sign /= 0 then
         A := V'First;
         B := V'Last;
         Trim (V, A, B);
         if B >= A then
            First := A;
            Last := B;
         end if;
      end if;
   end Address;

   procedure Skip_Blanks (V : String; I : in out Positive)
   with Pre  => Short (V) and then I in V'First .. V'Last + 1,
        Post => I in I'Old .. V'Last + 1
   is
      Base : constant Positive := I with Ghost;
   begin
      while I <= V'Last and then V (I) = ' ' loop
         pragma Loop_Invariant (I in Base .. V'Last);
         pragma Loop_Variant (Increases => I);
         I := I + 1;
      end loop;
   end Skip_Blanks;

   --  Reads up to four digits at I; Ok is False when there is none.
   procedure Number
     (V : String; I : in out Positive; N : out Natural; Ok : out Boolean)
   with Pre  => Short (V) and then I in V'First .. V'Last + 1,
        Post => I in I'Old .. V'Last + 1 and then N <= 9_999
   is
      Base  : constant Positive := I with Ghost;
      Count : Natural := 0;
   begin
      N := 0;
      while I <= V'Last and then V (I) in '0' .. '9' and then Count < 4 loop
         pragma Loop_Invariant
           (I in Base .. V'Last and then Count in 0 .. 3
            and then N < 10 ** Count);
         pragma Loop_Variant (Increases => I);
         N := N * 10 + (Character'Pos (V (I)) - Character'Pos ('0'));
         Count := Count + 1;
         I := I + 1;
      end loop;
      Ok := Count > 0;
   end Number;

   procedure Put_Number
     (N : Natural; Text : in out String; Last : in out Natural)
   with Pre  => N <= 9_999 and then Text'First = 1
                and then Text'Last in 4 .. 1_000
                and then Last <= Text'Last - 4,
        Post => Last in Last'Old + 1 .. Last'Old + 4
   is
      Place   : Natural := 1_000;
      Started : Boolean := False;
      Base    : constant Natural := Last with Ghost;
   begin
      for Step in 1 .. 4 loop
         pragma Loop_Invariant
           (Place = 10 ** (4 - Step)
            and then Last in Base .. Base + Step - 1
            and then (if Step = 4 then True)
            and then (if Started then Last > Base));
         declare
            Digit : constant Natural := N / Place mod 10;
         begin
            if Started or else Digit /= 0 or else Step = 4 then
               Last := Last + 1;
               Text (Last) := Character'Val (Character'Pos ('0') + Digit);
               Started := True;
            end if;
         end;
         Place := Place / 10;
      end loop;
      pragma Assert (Started);
   end Put_Number;

   function Month_Of (V : String; I : Positive) return Natural
   with Pre  => Short (V) and then I >= V'First,
        Post => Month_Of'Result <= 12
   is
      Names : constant String (1 .. 36) :=
        "janfebmaraprmayjunjulaugsepoctnovdec";
   begin
      if I > V'Last - 2 then
         return 0;
      end if;
      for M in 1 .. 12 loop
         if Lower (V (I)) = Names (3 * M - 2)
           and then Lower (V (I + 1)) = Names (3 * M - 1)
           and then Lower (V (I + 2)) = Names (3 * M)
         then
            return M;
         end if;
      end loop;
      return 0;
   end Month_Of;

   --  Minutes east of Greenwich of the zone at I: "+hhmm", "-hhmm" or one of
   --  the American names of RFC 5322 4.3; 0 for any other, as it says.
   function Zone (V : String; I : Positive) return Integer
   with Pre  => Short (V) and then I in V'First .. V'Last + 1,
        Post => Zone'Result in -1_439 .. 1_439
   is
      At_Digit : Positive := I;
      N        : Natural;
      Ok       : Boolean;
      Hours    : Integer;
   begin
      if I > V'Last then
         return 0;
      elsif V (I) in '+' | '-' then
         At_Digit := I + 1;
         Number (V, At_Digit, N, Ok);
         if not Ok or else At_Digit - I /= 5 or else N / 100 > 23
           or else N mod 100 > 59
         then
            return 0;
         end if;
         N := N / 100 * 60 + N mod 100;
         return (if V (I) = '-' then -N else N);
      elsif I > V'Last - 2 or else Lower (V (I + 2)) /= 't'
        or else Lower (V (I + 1)) not in 's' | 'd'
      then
         return 0;
      end if;
      case Lower (V (I)) is
         when 'e'    => Hours := -5;
         when 'c'    => Hours := -6;
         when 'm'    => Hours := -7;
         when 'p'    => Hours := -8;
         when others => return 0;
      end case;
      return 60 * (if Lower (V (I + 1)) = 'd' then Hours + 1 else Hours);
   end Zone;

   --  Days of the Gregorian calendar up to a date, from a March 1st, so that
   --  the leap day is a year's last.
   function Days (Year, Month, Day : Natural) return Long_Long_Integer
   with Pre  => Year in 100 .. 9_999 and then Month in 1 .. 12
                and then Day <= 31,
        Post => Days'Result in 36_000 .. 4_000_000
   is
      Y : constant Long_Long_Integer :=
        Long_Long_Integer (if Month <= 2 then Year - 1 else Year);
      M : constant Long_Long_Integer :=
        Long_Long_Integer ((Month + 9) mod 12);
   begin
      return 365 * Y + Y / 4 - Y / 100 + Y / 400 + (153 * M + 2) / 5
        + Long_Long_Integer (Day);
   end Days;

   procedure Parse_Date
     (V       : String; Minutes : out Long_Long_Integer;
      Text    : out String; Last : out Natural)
   is
      Comma : constant Natural :=
        (if V'Length = 0 then 0 else Find (V, V'First, ','));
      I     : Positive := (if Comma = 0 then V'First else Comma + 1);
      Day, Raw_Year, Hour, Minute : Natural;
      Ok1, Ok2, Ok3, Ok4 : Boolean;
      Month : Natural;
   begin
      Minutes := 0;
      Text := [others => ' '];
      Last := 0;
      Skip_Blanks (V, I);
      Number (V, I, Day, Ok1);
      Skip_Blanks (V, I);
      Month := Month_Of (V, I);
      while I <= V'Last and then V (I) /= ' ' loop
         pragma Loop_Invariant (I in V'First .. V'Last);
         pragma Loop_Variant (Increases => I);
         I := I + 1;
      end loop;
      Skip_Blanks (V, I);
      Number (V, I, Raw_Year, Ok2);
      Skip_Blanks (V, I);
      Number (V, I, Hour, Ok3);
      if I > V'Last or else V (I) /= ':' then
         return;
      end if;
      I := I + 1;
      Number (V, I, Minute, Ok4);
      if I <= V'Last and then V (I) = ':' then
         declare
            Second : Natural;
            Ok5    : Boolean;
         begin
            I := I + 1;
            Number (V, I, Second, Ok5);
            pragma Unreferenced (Second, Ok5);
         end;
      end if;
      Skip_Blanks (V, I);
      if not (Ok1 and Ok2 and Ok3 and Ok4)
        or else Month = 0 or else Day > 31 or else Hour > 23 or else Minute > 59
      then
         return;
      end if;
      declare
         Year : constant Natural :=
           (if Raw_Year >= 100 then Raw_Year
            elsif Raw_Year >= 70 then 1900 + Raw_Year
            else 2000 + Raw_Year);
         Noon : constant Natural :=
           (if Hour mod 12 = 0 then 12 else Hour mod 12);
         Yy   : constant Natural := Year mod 100;
         N    : Natural := 0;
      begin
         Minutes :=
           Days (Year, Month, Day) * 1_440
           + Long_Long_Integer (Hour) * 60 + Long_Long_Integer (Minute)
           - Long_Long_Integer (Zone (V, I));
         Put_Number (Noon, Text, N);
         N := N + 1;
         Text (N) := ':';
         Text (N + 1) := Character'Val (Character'Pos ('0') + Minute / 10);
         Text (N + 2) := Character'Val (Character'Pos ('0') + Minute mod 10);
         Text (N + 3) := ' ';
         Text (N + 4) := (if Hour < 12 then 'A' else 'P');
         Text (N + 5) := 'M';
         Text (N + 6) := ' ';
         N := N + 6;
         Put_Number (Day, Text, N);
         N := N + 1;
         Text (N) := '/';
         Put_Number (Month, Text, N);
         N := N + 1;
         Text (N) := '/';
         Text (N + 1) := Character'Val (Character'Pos ('0') + Yy / 10);
         Text (N + 2) := Character'Val (Character'Pos ('0') + Yy mod 10);
         Last := N + 2;
      end;
   end Parse_Date;

   function Matches_At (S : String; P : Positive; Pat : String) return Boolean
   with Pre => Short (S) and then P >= S'First and then Pat'First = 1
               and then Pat'Length in 1 .. 200
   is
   begin
      if P > S'Last or else S'Last - P < Pat'Length - 1 then
         return False;
      end if;
      for K in Pat'Range loop
         if Lower (S (P + K - 1)) /= Pat (K) then
            return False;
         end if;
      end loop;
      return True;
   end Matches_At;

   procedure Param
     (V : String; Name : String; First : out Positive; Last : out Natural)
   is
      Where : Natural := 0;
   begin
      First := V'First;
      Last := 0;
      if V'Last - V'First < Name'Length then
         return;
      end if;
      for P in V'First .. V'Last - Name'Length loop
         pragma Loop_Invariant (Where = 0);
         if Matches_At (V, P, Name) and then V (P + Name'Length) = '=' then
            Where := P + Name'Length + 1;
            exit;
         end if;
      end loop;
      if Where = 0 or else Where > V'Last then
         return;
      end if;
      if V (Where) = '"' then
         if Where = V'Last then
            return;
         end if;
         declare
            Close : constant Natural := Find (V, Where + 1, '"');
         begin
            First := Where + 1;
            Last := (if Close = 0 then V'Last else Close - 1);
            if Last < First then
               Last := 0;
               First := V'First;
            end if;
         end;
      else
         declare
            Semi : constant Natural := Find (V, Where, ';');
            A    : Natural := Where;
            B    : Natural := (if Semi = 0 then V'Last else Semi - 1);
         begin
            Trim (V, A, B);
            if B >= A then
               First := A;
               Last := B;
            end if;
         end;
      end if;
   end Param;

   --  HTML's character references. 0 stands for one that is dropped, as a
   --  soft hyphen or a direction mark; a no-break space is a plain space.
   type Code_Point is range 0 .. 16#10FFFF#;

   subtype Name_6 is String (1 .. 6);

   --  The entities of Latin-1, 160 to 255, in order.
   Latin_Names : constant array (Code_Point range 160 .. 255) of Name_6 :=
     ["nbsp  ", "iexcl ", "cent  ", "pound ", "curren", "yen   ", "brvbar",
      "sect  ", "uml   ", "copy  ", "ordf  ", "laquo ", "not   ", "shy   ",
      "reg   ", "macr  ", "deg   ", "plusmn", "sup2  ", "sup3  ", "acute ",
      "micro ", "para  ", "middot", "cedil ", "sup1  ", "ordm  ", "raquo ",
      "frac14", "frac12", "frac34", "iquest", "Agrave", "Aacute", "Acirc ",
      "Atilde", "Auml  ", "Aring ", "AElig ", "Ccedil", "Egrave", "Eacute",
      "Ecirc ", "Euml  ", "Igrave", "Iacute", "Icirc ", "Iuml  ", "ETH   ",
      "Ntilde", "Ograve", "Oacute", "Ocirc ", "Otilde", "Ouml  ", "times ",
      "Oslash", "Ugrave", "Uacute", "Ucirc ", "Uuml  ", "Yacute", "THORN ",
      "szlig ", "agrave", "aacute", "acirc ", "atilde", "auml  ", "aring ",
      "aelig ", "ccedil", "egrave", "eacute", "ecirc ", "euml  ", "igrave",
      "iacute", "icirc ", "iuml  ", "eth   ", "ntilde", "ograve", "oacute",
      "ocirc ", "otilde", "ouml  ", "divide", "oslash", "ugrave", "uacute",
      "ucirc ", "uuml  ", "yacute", "thorn ", "yuml  "];

   type Named is record
      Name : Name_6;
      Code : Code_Point;
   end record;

   --  The others met in mail: markup's own, and typography.
   Other_Names : constant array (Positive range <>) of Named :=
     [("quot  ", 34), ("amp   ", 38), ("apos  ", 39), ("lt    ", 60),
      ("gt    ", 62), ("OElig ", 338), ("oelig ", 339), ("Scaron", 352),
      ("scaron", 353), ("Yuml  ", 376), ("circ  ", 710), ("tilde ", 732),
      ("ensp  ", 8194), ("emsp  ", 8195), ("thinsp", 8201), ("zwnj  ", 0),
      ("zwj   ", 0), ("lrm   ", 0), ("rlm   ", 0), ("ndash ", 8211),
      ("mdash ", 8212), ("lsquo ", 8216), ("rsquo ", 8217), ("sbquo ", 8218),
      ("ldquo ", 8220), ("rdquo ", 8221), ("bdquo ", 8222), ("dagger", 8224),
      ("Dagger", 8225), ("bull  ", 8226), ("hellip", 8230), ("permil", 8240),
      ("prime ", 8242), ("Prime ", 8243), ("lsaquo", 8249), ("rsaquo", 8250),
      ("euro  ", 8364), ("trade ", 8482), ("larr  ", 8592), ("uarr  ", 8593),
      ("rarr  ", 8594), ("darr  ", 8595), ("minus ", 8722), ("ne    ", 8800),
      ("le    ", 8804), ("ge    ", 8805)];

   function Digit_Value (C : Character; Hex : Boolean) return Integer is
     (if C in '0' .. '9' then Character'Pos (C) - Character'Pos ('0')
      elsif Hex and then C in 'a' .. 'f' then Character'Pos (C) - Character'Pos ('a') + 10
      elsif Hex and then C in 'A' .. 'F' then Character'Pos (C) - Character'Pos ('A') + 10
      else -1)
   with Post => Digit_Value'Result in -1 .. 15;

   --  The reference at Html (I), an '&': its code point and its length up to
   --  its ';', or a length of 0 when it is none this knows.
   procedure Read_Entity
     (Html : String; I : Positive; Code : out Code_Point; Len : out Natural)
   with Pre  => Short (Html) and then I in Html'Range,
        Post => Len <= Html'Last - I + 1
   is
      Semi : Natural := 0;
   begin
      Code := 0;
      Len := 0;
      for J in I + 1 .. Natural'Min (Html'Last, I + 10) loop
         if Html (J) = ';' then
            Semi := J;
            exit;
         end if;
      end loop;
      if Semi < I + 2 then
         return;
      end if;
      if Html (I + 1) = '#' then
         declare
            Hex   : constant Boolean :=
              Semi > I + 2 and then Html (I + 2) in 'x' | 'X';
            First : constant Positive := (if Hex then I + 3 else I + 2);
            Value : Natural := 0;
         begin
            if First >= Semi then
               return;
            end if;
            for J in First .. Semi - 1 loop
               pragma Loop_Invariant (Value <= 16#10FFFF#);
               declare
                  D : constant Integer := Digit_Value (Html (J), Hex);
               begin
                  if D < 0 then
                     return;
                  end if;
                  Value := Value * (if Hex then 16 else 10) + D;
                  if Value > 16#10FFFF# then
                     return;
                  end if;
               end;
            end loop;
            if Value = 0 or else Value in 16#D800# .. 16#DFFF# then
               return;
            end if;
            Code := (if Value < 32 then 32 else Code_Point (Value));
            Len := Semi - I + 1;
         end;
         return;
      end if;
      if Semi - I - 1 > 6 then
         return;
      end if;
      declare
         Name : Name_6 := [others => ' '];
      begin
         for K in 1 .. Semi - I - 1 loop
            Name (K) := Html (I + K);
         end loop;
         for C in Latin_Names'Range loop
            if Latin_Names (C) = Name then
               Code := (if C = 160 then 32 elsif C = 173 then 0 else C);
               Len := Semi - I + 1;
               return;
            end if;
         end loop;
         for E of Other_Names loop
            if E.Name = Name then
               Code := E.Code;
               Len := Semi - I + 1;
               return;
            end if;
         end loop;
      end;
   end Read_Entity;

   --  Code as UTF-8 in Bytes (1 .. N); nothing for 0.
   procedure Encode (Code : Code_Point; Bytes : out String; N : out Natural)
   with Pre  => Bytes'First = 1 and then Bytes'Last = 4,
        Post => N <= 4
   is
      V : constant Natural := Natural (Code);
   begin
      Bytes := [others => ' '];
      if V = 0 then
         N := 0;
      elsif V < 16#80# then
         Bytes (1) := Character'Val (V);
         N := 1;
      elsif V < 16#800# then
         Bytes (1) := Character'Val (16#C0# + V / 64);
         Bytes (2) := Character'Val (16#80# + V mod 64);
         N := 2;
      elsif V < 16#10000# then
         Bytes (1) := Character'Val (16#E0# + V / 4096);
         Bytes (2) := Character'Val (16#80# + V / 64 mod 64);
         Bytes (3) := Character'Val (16#80# + V mod 64);
         N := 3;
      else
         Bytes (1) := Character'Val (16#F0# + V / 262144);
         Bytes (2) := Character'Val (16#80# + V / 4096 mod 64);
         Bytes (3) := Character'Val (16#80# + V / 64 mod 64);
         Bytes (4) := Character'Val (16#80# + V mod 64);
         N := 4;
      end if;
   end Encode;

   procedure Strip_Tags (Html : String; Result : out String; Last : out Natural)
   is
      I : Positive := Html'First;
   begin
      Result := [others => ' '];
      Last := 0;
      while I <= Html'Last loop
         pragma Loop_Invariant
           (I in Html'First .. Html'Last and then Last <= I - Html'First);
         pragma Loop_Variant (Increases => I);
         declare
            Next : Positive := I + 1;
            Emit : Boolean := False;
            C    : Character := Html (I);
         begin
            if Html (I) = '<' then
               declare
                  Tag_End : constant Natural := Find (Html, I, '>');
                  Style   : constant Boolean := Matches_At (Html, I, "<style");
                  Script  : constant Boolean := Matches_At (Html, I, "<script");
                  Close   : Natural := 0;
               begin
                  if Style or else Script then
                     declare
                        P : Positive := I;
                     begin
                        while P <= Html'Last loop
                           pragma Loop_Invariant (P in I .. Html'Last);
                           pragma Loop_Variant (Increases => P);
                           if Matches_At (Html, P, "</style")
                             or else Matches_At (Html, P, "</script")
                           then
                              Close := Find (Html, P, '>');
                              exit;
                           end if;
                           exit when P = Html'Last;
                           P := P + 1;
                        end loop;
                     end;
                  else
                     Close := Tag_End;
                     if Matches_At (Html, I, "<br")
                       or else Matches_At (Html, I, "<p")
                       or else Matches_At (Html, I, "</p")
                       or else Matches_At (Html, I, "<tr")
                     then
                        Emit := True;
                        C := LF;
                     end if;
                  end if;
                  exit when Close = 0;
                  exit when Close = Html'Last and then not Emit;
                  Next := (if Close = Html'Last then I + 1 else Close + 1);
                  if Close = Html'Last then
                     Last := Last + 1;
                     Result (Last) := C;
                     return;
                  end if;
               end;
            elsif Html (I) = '&' then
               declare
                  Code  : Code_Point;
                  Len   : Natural;
                  Bytes : String (1 .. 4) := [others => ' '];
                  N     : Natural := 0;
               begin
                  Read_Entity (Html, I, Code, Len);
                  if Len > 0 then
                     Encode (Code, Bytes, N);
                  end if;
                  --  A reference is never shorter than its UTF-8: what is
                  --  written stays behind what is read.
                  if Len > 0 and then N <= Len then
                     for K in 1 .. N loop
                        pragma Loop_Invariant
                          (Last <= I - Html'First + K - 1);
                        Last := Last + 1;
                        Result (Last) := Bytes (K);
                     end loop;
                     exit when I + Len > Html'Last;
                     Next := I + Len;
                  else
                     Emit := True;  -- a lone '&', kept
                  end if;
               end;
            elsif Html (I) not in LF | CR then
               Emit := True;
            end if;
            if Emit then
               Last := Last + 1;
               Result (Last) := C;
            end if;
            exit when Next > Html'Last;
            I := Next;
         end;
      end loop;
   end Strip_Tags;

   procedure Next_Mark
     (C       : String; Mark : String; From : Positive;
      Start   : out Positive; Next : out Positive;
      Found   : out Boolean; Closing : out Boolean)
   is
      I : Positive := From;
   begin
      Start := From;
      Next := From;
      Found := False;
      Closing := False;
      while I <= C'Last loop
         pragma Loop_Invariant (I in From .. C'Last and then not Found);
         pragma Loop_Variant (Increases => I);
         declare
            J : constant Positive := Line_End (C, I);
            E : Natural := J - 1;
         begin
            while E >= I and then C (E) in ' ' | CR | Tab loop
               pragma Loop_Invariant (E in I .. J - 1);
               pragma Loop_Variant (Decreases => E);
               E := E - 1;
            end loop;
            if E - I + 1 >= Mark'Length
              and then C (I .. I + Mark'Length - 1) = Mark
            then
               Found := True;
               Start := I;
               Next := (if J > C'Last then C'Last + 1 else J + 1);
               Closing := E - I + 1 = Mark'Length + 2
                 and then C (E - 1) = '-' and then C (E) = '-';
               return;
            end if;
            exit when J >= C'Last;
            I := J + 1;
         end;
      end loop;
   end Next_Mark;

end Mail_Text;
