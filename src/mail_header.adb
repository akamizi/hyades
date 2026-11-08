with Ada.Characters.Handling; use Ada.Characters.Handling;
with Ada.Strings.Fixed;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;

with Mail_Decode;

package body Mail_Header is

   LF : constant Character := Character'Val (10);
   CR : constant Character := Character'Val (13);

   function Trim (S : String) return String is
     (Ada.Strings.Fixed.Trim (S, Ada.Strings.Both));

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
      return Trim (To_String (Value));
   end Field;

   function Valid_UTF_8 (S : String) return Boolean is
      I : Natural := S'First;
   begin
      while I <= S'Last loop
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
            I := I + 1 + More;
         end;
      end loop;
      return True;
   end Valid_UTF_8;

   function Latin_1 (S : String) return String is
      Result : Unbounded_String;
   begin
      for C of S loop
         if Character'Pos (C) < 16#80# then
            Append (Result, C);
         else
            Append (Result, Character'Val (16#C0# + Character'Pos (C) / 64));
            Append (Result, Character'Val (16#80# + Character'Pos (C) mod 64));
         end if;
      end loop;
      return To_String (Result);
   end Latin_1;

   function To_UTF_8 (S : String) return String is
     (if Valid_UTF_8 (S) then S else Latin_1 (S));

   function From_Q (S : String) return String is
      Result : String (1 .. S'Length);
      Last   : Natural;
   begin
      Mail_Decode.From_Quoted (S, True, Result, Last);
      return Result (1 .. Last);
   end From_Q;

   function From_B (S : String) return String is
      Result : String (1 .. S'Length);
      Last   : Natural;
   begin
      Mail_Decode.From_Base64 (S, Result, Last);
      return Result (1 .. Last);
   end From_B;

   function Decode_Words (S : String) return String is
      use Ada.Strings.Fixed;
      Result : Unbounded_String;
      I      : Natural := S'First;
   begin
      while I <= S'Last loop
         declare
            Start : constant Natural := Index (S (I .. S'Last), "=?");
            Q1    : constant Natural :=
              (if Start = 0 then 0
               else Index (S (Start + 2 .. S'Last), "?"));
            Q2    : constant Natural :=
              (if Q1 = 0 or else Q1 + 2 > S'Last then 0
               elsif S (Q1 + 2) /= '?' then 0
               else Q1 + 2);
            Close : constant Natural :=
              (if Q2 = 0 then 0 else Index (S (Q2 + 1 .. S'Last), "?="));
         begin
            if Close = 0 then
               Append (Result, To_UTF_8 (S (I .. S'Last)));
               exit;
            end if;
            Append (Result, To_UTF_8 (S (I .. Start - 1)));
            declare
               Charset : constant String :=
                 To_Lower (S (Start + 2 .. Q1 - 1));
               Text    : constant String := S (Q2 + 1 .. Close - 1);
               Bytes   : constant String :=
                 (if To_Upper (S (Q1 + 1)) = 'B'
                  then From_B (Text) else From_Q (Text));
            begin
               Append (Result,
                       (if Charset = "utf-8" then To_UTF_8 (Bytes)
                        else Latin_1 (Bytes)));
            end;
            I := Close + 2;
            declare
               K : Natural := I;
            begin
               while K <= S'Last and then S (K) = ' ' loop
                  K := K + 1;
               end loop;
               if K < S'Last and then S (K .. K + 1) = "=?" then
                  I := K;
               end if;
            end;
         end;
      end loop;
      return To_String (Result);
   end Decode_Words;

   function Who (From : String) return String is
      use Ada.Strings.Fixed;
      V     : constant String := Trim (Decode_Words (From));
      Angle : constant Natural := Index (V, "<");
   begin
      if Angle > V'First then
         declare
            Name : constant String := Trim (V (V'First .. Angle - 1));
         begin
            if Name'Length >= 2 and then Name (Name'First) = '"'
              and then Name (Name'Last) = '"'
            then
               return Name (Name'First + 1 .. Name'Last - 1);
            end if;
            return Name;
         end;
      elsif Angle = V'First then
         declare
            Close : constant Natural := Index (V, ">");
         begin
            return (if Close > Angle then V (Angle + 1 .. Close - 1) else V);
         end;
      end if;
      return V;
   end Who;

   procedure Parse_Date
     (Value : String; Minutes : out Long_Long_Integer; Text : out String;
      Last  : out Natural)
   is
      use Ada.Strings.Fixed;
      Months : constant String := "janfebmaraprmayjunjulaugsepoctnovdec";

      function Image (N : Natural) return String is
        (Trim (Natural'Image (N)));

      Comma : constant Natural := Index (Value, ",");
      I     : Natural := (if Comma = 0 then Value'First else Comma + 1);

      function Next return String is
      begin
         while I <= Value'Last and then Value (I) = ' ' loop
            I := I + 1;
         end loop;
         declare
            Start : constant Natural := I;
         begin
            while I <= Value'Last and then Value (I) /= ' ' loop
               I := I + 1;
            end loop;
            return Value (Start .. I - 1);
         end;
      end Next;
   begin
      Minutes := 0;
      Last := Text'First - 1;
      declare
         Day    : constant Natural := Natural'Value (Next);
         Name   : constant String := To_Lower (Next);
         Found  : constant Natural :=
           Index (Months, Name (Name'First .. Name'First + 2));
         Month  : constant Natural := (Found + 2) / 3;
         Raw_Y  : constant Natural := Natural'Value (Next);
         Year   : constant Natural :=
           (if Raw_Y >= 100 then Raw_Y
            elsif Raw_Y >= 70 then 1900 + Raw_Y else 2000 + Raw_Y);
         Clock  : constant String := Next;
         Colon  : constant Natural := Index (Clock, ":");
         Hour   : constant Natural :=
           Natural'Value (Clock (Clock'First .. Colon - 1));
         Minute : constant Natural :=
           Natural'Value (Clock (Colon + 1 .. Colon + 2));
         Noon   : constant Natural :=
           (if Hour mod 12 = 0 then 12 else Hour mod 12);
         Two    : constant String := Image (100 + Minute);
         Out_S  : constant String :=
           Image (Noon) & ":" & Two (Two'Last - 1 .. Two'Last)
           & (if Hour < 12 then " AM " else " PM ")
           & Image (Day) & "/" & Image (Month) & "/"
           & Image (Year mod 100 + 100) (2 .. 3);
      begin
         if Found /= 0 and then Out_S'Length <= Text'Length then
            Minutes :=
              ((Long_Long_Integer (Year) * 12 + Long_Long_Integer (Month)) * 31
               + Long_Long_Integer (Day)) * 1440
              + Long_Long_Integer (Hour) * 60 + Long_Long_Integer (Minute);
            Last := Text'First + Out_S'Length - 1;
            Text (Text'First .. Last) := Out_S;
         end if;
      end;
   exception
      when others =>
         Minutes := 0;
         Last := Text'First - 1;
   end Parse_Date;

end Mail_Header;
