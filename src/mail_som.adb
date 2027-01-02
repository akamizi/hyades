with Ada.Characters.Handling;
with Ada.Containers.Generic_Array_Sort;
with Ada.Containers.Vectors;
with Ada.Directories;
with Ada.Numerics.Elementary_Functions;
with Ada.Streams.Stream_IO;
with Ada.Calendar.Formatting;
with Ada.Strings.Fixed;
with Ada.Strings.Hash;
with Ada.Unchecked_Deallocation;
with Interfaces;

with GNAT.OS_Lib;

with Mail_Header;
with Mail_Names;
with Mail_Mime;

package body Mail_Som is

   use Ada.Numerics.Elementary_Functions;
   use Ada.Strings.Unbounded;

   package Dirs renames Ada.Directories;

   Max_Neurons  : constant := 400;
   Epochs       : constant := 10;   -- of the batch SOM
   Passes       : constant := 4;     -- of LVQ1 over what is learnt
   Rate_Start   : constant := 0.05;
   Holdout_Rate : constant := 0.02;
   --  Of the least likeness and margin seen in training, what is enough for a
   --  message to be judged at all.
   Slack_Cos    : constant := 0.75;
   Slack_Margin : constant := 0.5;
   Body_Bytes   : constant := 64 * 1024;
   Body_Tokens  : constant := 3000;

   procedure Free_Floats is new Ada.Unchecked_Deallocation (Float_Array, Float_Access);
   procedure Free_Naturals is new Ada.Unchecked_Deallocation (Natural_Array, Natural_Access);
   procedure Free_Model is new Ada.Unchecked_Deallocation (Model, Model_Access);

   function Trimmed (S : String) return String is
     (Ada.Strings.Fixed.Trim (S, Ada.Strings.Both));

   --------------
   -- Features --
   --------------

   type Table is array (Slot) of Natural;

   function Slot_Of (Token : String) return Slot is
      use type Ada.Containers.Hash_Type;
   begin
      return Slot (Ada.Strings.Hash (Token) mod Dim);
   end Slot_Of;

   procedure Add (T : in out Table; Token : String; Weight : Positive) is
      S : constant Slot := Slot_Of (Token);
   begin
      if T (S) <= Natural'Last - Weight then
         T (S) := T (S) + Weight;
      end if;
   end Add;

   function Word_Char (C : Character) return Boolean is
     (C in 'a' .. 'z' | 'A' .. 'Z' | '0' .. '9'
      or else Character'Pos (C) >= 128);

   --  The words of Text, ASCII in lower case, each as Prefix & word.
   procedure Words (T : in out Table; Text, Prefix : String; Weight : Positive;
                    Limit : Positive; Least : Positive := 2)
   is
      Count : Natural := 0;
      I     : Natural := Text'First;
   begin
      while I <= Text'Last and then Count < Limit loop
         if Word_Char (Text (I)) then
            declare
               First : constant Positive := I;
            begin
               while I <= Text'Last and then Word_Char (Text (I)) loop
                  I := I + 1;
               end loop;
               if I - First in Least .. 40 then
                  Add (T, Prefix & Ada.Characters.Handling.To_Lower
                         (Text (First .. I - 1)), Weight);
                  Count := Count + 1;
               end if;
            end;
         else
            I := I + 1;
         end if;
      end loop;
   end Words;

   function Lower (S : String) return String renames
     Ada.Characters.Handling.To_Lower;

   --  An address, its domain and the domain's last two labels.
   procedure Address (T : in out Table; Value, Prefix : String;
                      Weight : Positive)
   is
      A : constant String := Lower (Trimmed (Mail_Header.Address (Value)));
      At_Sign : constant Natural := Ada.Strings.Fixed.Index (A, "@");
   begin
      if A = "" then
         return;
      end if;
      Add (T, Prefix & ":" & A, Weight);
      if At_Sign > 0 and then At_Sign < A'Last then
         declare
            Domain : constant String := A (At_Sign + 1 .. A'Last);
            Last_Dot : constant Natural :=
              Ada.Strings.Fixed.Index (Domain, ".", Ada.Strings.Backward);
            Cut : constant Natural :=
              (if Last_Dot > Domain'First
               then Ada.Strings.Fixed.Index
                 (Domain (Domain'First .. Last_Dot - 1), ".", Ada.Strings.Backward)
               else 0);
         begin
            Add (T, Prefix & "dom:" & Domain, Weight);
            if Cut > 0 then
               Add (T, Prefix & "dom:" & Domain (Cut + 1 .. Domain'Last), Weight);
            end if;
         end;
      end if;
   end Address;

   --  Each address of a list of them, at most 20.
   procedure Addresses (T : in out Table; Value, Prefix : String;
                        Weight : Positive)
   is
      First : Positive := Value'First;
      Count : Natural := 0;
   begin
      for I in Value'First .. Value'Last + 1 loop
         exit when Count >= 20;
         if I > Value'Last or else Value (I) = ',' then
            if I > First then
               Address (T, Value (First .. I - 1), Prefix, Weight);
               Count := Count + 1;
            end if;
            First := I + 1;
         end if;
      end loop;
   end Addresses;

   function Features_Of (Raw : String) return Counts is
      T : Table := [others => 0];
      function Field (Name : String) return String is
        (Mail_Header.Field (Raw, Name));
   begin
      declare
         From : constant String := Field ("from");
      begin
         Address (T, From, "from", 4);
         Words (T, Mail_Header.Decode_Words (Mail_Header.Who (From)),
                "name:", 2, 10);
      end;
      Address (T, Field ("reply-to"), "reply", 2);
      Addresses (T, Field ("to"), "to", 2);
      Addresses (T, Field ("cc"), "to", 1);
      declare
         List : constant String := Lower (Trimmed (Field ("list-id")));
      begin
         if List /= "" then
            Add (T, "list:" & List, 5);
         end if;
      end;
      if Field ("list-unsubscribe") /= "" then
         Add (T, "has:unsubscribe", 2);
      end if;
      if Field ("precedence") /= "" then
         Add (T, "precedence:" & Lower (Trimmed (Field ("precedence"))), 2);
      end if;
      declare
         Kind : constant String := Lower (Trimmed (Field ("content-type")));
         Semi : constant Natural := Ada.Strings.Fixed.Index (Kind, ";");
      begin
         if Kind /= "" then
            Add (T, "type:" & (if Semi = 0 then Kind else Kind (Kind'First .. Semi - 1)), 1);
         end if;
      end;
      Words (T, Mail_Header.Decode_Words (Field ("subject")), "s:", 3, 50);
      declare
         Text : constant String := Mail_Mime.Plain_Text (Raw);
      begin
         Words (T, Text (Text'First .. Text'First - 1
                         + Natural'Min (Text'Length, Body_Bytes)),
                "", 1, Body_Tokens, Least => 3);
      end;
      declare
         N : Natural := 0;
      begin
         for V of T loop
            if V > 0 then
               N := N + 1;
            end if;
         end loop;
         return R : Counts (1 .. N) do
            N := 0;
            for S in T'Range loop
               if T (S) > 0 then
                  N := N + 1;
                  R (N) := (Index => S, Count => T (S));
               end if;
            end loop;
         end return;
      end;
   exception
      when others =>
         return R : Counts (1 .. 0);
   end Features_Of;

   function Image (C : Counts) return String is
      R : Unbounded_String;
   begin
      for K in C'Range loop
         if K > C'First then
            Append (R, ',');
         end if;
         Append (R, Trimmed (C (K).Index'Image) & ":" & Trimmed (C (K).Count'Image));
      end loop;
      return To_String (R);
   end Image;

   function Value (S : String) return Counts is
      N : Natural := (if S = "" then 0 else 1);
   begin
      for C of S loop
         if C = ',' then
            N := N + 1;
         end if;
      end loop;
      declare
         R     : Counts (1 .. N);
         K     : Natural := 0;
         First : Positive := S'First;
         Prev  : Integer := -1;
      begin
         for I in S'First .. S'Last + 1 loop
            if I > S'Last or else S (I) = ',' then
               declare
                  Part  : constant String := S (First .. I - 1);
                  Colon : constant Natural := Ada.Strings.Fixed.Index (Part, ":");
               begin
                  if Colon = 0 then
                     return R (1 .. 0);
                  end if;
                  K := K + 1;
                  R (K) := (Index => Slot'Value (Part (Part'First .. Colon - 1)),
                            Count => Positive'Value (Part (Colon + 1 .. Part'Last)));
                  if R (K).Index <= Prev then
                     return R (1 .. 0);  -- not sorted: not ours
                  end if;
                  Prev := R (K).Index;
               end;
               First := I + 1;
            end if;
         end loop;
         return R (1 .. K);
      end;
   exception
      when others =>
         return R : Counts (1 .. 0);
   end Value;

   ------------------
   -- The vectors --
   ------------------

   type Index_Array is array (Positive range <>) of Slot;

   --  A message as the model sees it: TF-IDF weights, unit length.
   type Vec (Length : Natural) is record
      Idx : Index_Array (1 .. Length);
      Val : Float_Array (1 .. Length);
   end record;

   type Vec_Access is access Vec;
   procedure Free_Vec is new Ada.Unchecked_Deallocation (Vec, Vec_Access);

   function Vectorize (Idf : Float_Array; C : Counts) return Vec_Access is
      V   : constant Vec_Access := new Vec (C'Length);
      Sum : Float := 0.0;
   begin
      for K in C'Range loop
         declare
            J : constant Positive := K - C'First + 1;
         begin
            V.Idx (J) := C (K).Index;
            V.Val (J) := (1.0 + Log (Float (C (K).Count)))
              * Idf (Idf'First + C (K).Index);
            Sum := Sum + V.Val (J) * V.Val (J);
         end;
      end loop;
      if Sum > 0.0 then
         Sum := Sqrt (Sum);
         for X of V.Val loop
            X := X / Sum;
         end loop;
      end if;
      return V;
   end Vectorize;

   --  The cosine between X and neuron J.
   function Cosine (M : Model; J : Positive; X : Vec) return Float is
      Base : constant Natural := (J - 1) * Dim;
      Dot  : Float := 0.0;
   begin
      if M.Norm (J) <= 0.0 then
         return -1.0;
      end if;
      for K in 1 .. X.Length loop
         Dot := Dot + X.Val (K) * M.Proto (Base + 1 + X.Idx (K));
      end loop;
      return Dot / M.Norm (J);
   end Cosine;

   procedure Renorm (M : in out Model; J : Positive) is
      Base : constant Natural := (J - 1) * Dim;
      Sum  : Float := 0.0;
   begin
      for I in Base + 1 .. Base + Dim loop
         Sum := Sum + M.Proto (I) * M.Proto (I);
      end loop;
      M.Norm (J) := Sqrt (Sum);
   end Renorm;

   --  The nearest neuron, all of them or those of a class (Of_Class > 0) or
   --  those not of one (Not_Class > 0); labelled ones only if Labelled.
   procedure Nearest
     (M : Model; X : Vec; Best : out Natural; Cos : out Float;
      Labelled : Boolean := False; Of_Class : Natural := 0;
      Not_Class : Natural := 0)
   is
      C : Float;
   begin
      Best := 0;
      Cos := -2.0;
      for J in 1 .. M.Neurons loop
         if (not Labelled or else M.Label (J) > 0)
           and then (Of_Class = 0 or else M.Label (J) = Of_Class)
           and then (Not_Class = 0 or else M.Label (J) /= Not_Class)
         then
            C := Cosine (M, J, X);
            if C > Cos then
               Cos := C;
               Best := J;
            end if;
         end if;
      end loop;
   end Nearest;

   --  W := (1 - A) W + A X: toward X for A > 0, away for A < 0.
   procedure Move (M : in out Model; J : Positive; X : Vec; A : Float) is
      Base : constant Natural := (J - 1) * Dim;
   begin
      for I in Base + 1 .. Base + Dim loop
         M.Proto (I) := (1.0 - A) * M.Proto (I);
      end loop;
      for K in 1 .. X.Length loop
         --  Never below 0, as no message is: pushed away again and again, a
         --  neuron would otherwise drift into directions no mail has.
         M.Proto (Base + 1 + X.Idx (K)) :=
           Float'Max (0.0, M.Proto (Base + 1 + X.Idx (K)) + A * X.Val (K));
      end loop;
      Renorm (M, J);
   end Move;

   procedure LVQ1 (M : in out Model; X : Vec; Class : Positive; A : Float) is
      Best : Natural;
      Cos  : Float;
   begin
      Nearest (M, X, Best, Cos, Labelled => True);
      if Best > 0 then
         Move (M, Best, X, (if M.Label (Best) = Class then A else -A));
      end if;
   end LVQ1;

   --  How far the verdict on X is from the next class: (d2 - d1) / (d2 + d1),
   --  0 .. 1, with d the cosine distances.
   procedure Verdict (M : Model; X : Vec; Class : out Natural;
                      Margin, Cos : out Float)
   is
      Best, Other : Natural;
      Cos2        : Float;
   begin
      Nearest (M, X, Best, Cos, Labelled => True);
      if Best = 0 then
         Class := 0;
         Margin := 0.0;
         return;
      end if;
      Class := M.Label (Best);
      Nearest (M, X, Other, Cos2, Labelled => True, Not_Class => Class);
      if Other = 0 then
         Margin := 1.0;
      else
         declare
            D1 : constant Float := Float'Max (0.0, 1.0 - Cos);
            D2 : constant Float := Float'Max (0.0, 1.0 - Cos2);
         begin
            Margin := (if D1 + D2 <= 0.0 then 0.0 else (D2 - D1) / (D2 + D1));
         end;
      end if;
   end Verdict;

   function Confidence_At (M : Model; Margin, Cos : Float) return Float is
     (if M.Bins = 0 then 0.0
      else Mail_Verdict.Confidence (M.Edge.all, M.Prob.all, Margin, Cos, M.Floor));

   ---------------
   -- Training --
   ---------------

   --  A permutation of 1 .. N, the same for the same N and Seed.
   type Order is array (Positive range <>) of Positive;

   function Shuffled (N : Natural; Seed : Interfaces.Unsigned_32) return Order is
      use Interfaces;
      R : Order (1 .. N);
      S : Unsigned_32 := Seed;
   begin
      for I in R'Range loop
         R (I) := I;
      end loop;
      for I in reverse 2 .. N loop
         S := S * 1664525 + 1013904223;
         declare
            J : constant Positive := Natural (S mod Unsigned_32 (I)) + 1;
            T : constant Positive := R (I);
         begin
            R (I) := R (J);
            R (J) := T;
         end;
      end loop;
      return R;
   end Shuffled;

   type Vec_Array is array (Positive range <>) of Vec_Access;

   --  How many of the held-out samples the model classes right.
   function Held_Right (M : Model; V : Vec_Array; Samples : Sample_Array)
      return Natural
   is
      Right  : Natural := 0;
      Class  : Natural;
      Margin, Cos : Float;
   begin
      for K in V'Range loop
         if Samples (Samples'First + K - V'First).Holdout then
            Verdict (M, V (K).all, Class, Margin, Cos);
            if Class = Samples (Samples'First + K - V'First).Class then
               Right := Right + 1;
            end if;
         end if;
      end loop;
      return Right;
   end Held_Right;

   --  The map laid out over the messages Learn picks of V: a hexagonal grid
   --  of about 10 sqrt(N) neurons, at least Least and at most Max_Neurons,
   --  W wide, each neuron a message at first, then the batch SOM. Labels
   --  are left to the caller. False when stopped.
   function Lay_Out
     (M : in out Model; V : Vec_Array; Learn : Order; Least : Positive;
      Stopped : not null access function return Boolean) return Boolean
   is
      Learn_Count : constant Natural := Learn'Length;
   begin
      declare
         Want : constant Positive := Positive'Max
           (Least, Natural'Min
              (Max_Neurons,
               Natural (10.0 * Sqrt (Float (Learn_Count)))));
         W : constant Positive := Positive (Float'Ceiling (Sqrt (Float (Want))));
         H : constant Positive := (Want + W - 1) / W;
         Count : constant Positive := W * H;
         X, Y  : Float_Array (1 .. Count);
         Sum   : Float_Access := new Float_Array (1 .. Count * Dim);
         Acc   : Float_Array (1 .. Dim);
         Hits  : Natural_Array (1 .. Count);
         Sigma_Start : constant Float := Float'Max (1.0, Float (Positive'Max (W, H)) / 2.0);
         Sigma_End   : constant Float := 0.7;

         function Near (J, B : Positive; Sigma : Float) return Float is
            D2 : constant Float := (X (J) - X (B)) ** 2 + (Y (J) - Y (B)) ** 2;
         begin
            return Exp (-D2 / (2.0 * Sigma * Sigma));
         end Near;
      begin
         M.Neurons := Count;
         M.Proto := new Float_Array (1 .. Count * Dim);
         M.Norm := new Float_Array (1 .. Count);
         M.Label := new Natural_Array (1 .. Count);
         for J in 1 .. Count loop
            X (J) := Float ((J - 1) mod W)
              + (if ((J - 1) / W) mod 2 = 1 then 0.5 else 0.0);
            Y (J) := Float ((J - 1) / W) * 0.866_025;
         end loop;

         --  At first each neuron is a message, spread over them.
         M.Proto.all := [others => 0.0];
         for J in 1 .. Count loop
            declare
               S    : constant Vec_Access :=
                 V (Learn (((J - 1) * Learn_Count) / Count mod Learn_Count + 1));
               Base : constant Natural := (J - 1) * Dim;
            begin
               for K in 1 .. S.Length loop
                  M.Proto (Base + 1 + S.Idx (K)) := S.Val (K);
               end loop;
               Renorm (M, J);
            end;
         end loop;

         --  The batch SOM.
         for E in 1 .. Epochs loop
            if Stopped.all then
               Free_Floats (Sum);
               return False;
            end if;
            declare
               Sigma : constant Float := Sigma_Start
                 * (Sigma_End / Sigma_Start) ** (Float (E - 1) / Float (Epochs - 1));
               Best  : Natural;
               Cos   : Float;
            begin
               Sum.all := [others => 0.0];
               Hits := [others => 0];
               for K of Learn loop
                  Nearest (M, V (K).all, Best, Cos);
                  Hits (Best) := Hits (Best) + 1;
                  declare
                     Base : constant Natural := (Best - 1) * Dim;
                  begin
                     for I in 1 .. V (K).Length loop
                        Sum (Base + 1 + V (K).Idx (I)) :=
                          Sum (Base + 1 + V (K).Idx (I)) + V (K).Val (I);
                     end loop;
                  end;
               end loop;
               for J in 1 .. Count loop
                  declare
                     Den : Float := 0.0;
                  begin
                     Acc := [others => 0.0];
                     for B in 1 .. Count loop
                        if Hits (B) > 0 then
                           declare
                              H    : constant Float := Near (J, B, Sigma);
                              Base : constant Natural := (B - 1) * Dim;
                           begin
                              if H >= 1.0E-3 then
                                 for I in 1 .. Dim loop
                                    Acc (I) := Acc (I) + H * Sum (Base + I);
                                 end loop;
                                 Den := Den + H * Float (Hits (B));
                              end if;
                           end;
                        end if;
                     end loop;
                     if Den > 0.0 then
                        M.Proto ((J - 1) * Dim + 1 .. J * Dim) :=
                          [for I in 1 .. Dim => Acc (I) / Den];
                        Renorm (M, J);
                     end if;
                  end;
               end loop;
            end;
         end loop;
         Free_Floats (Sum);
         return True;
      end;
   end Lay_Out;

   function Train
     (Samples : Sample_Array; Classes : Positive; Junk : Natural;
      Stopped : not null access function return Boolean)
      return Model_Access
   is
      N  : constant Natural := Samples'Length;
      M  : Model_Access := new Model;
      Df : array (Slot) of Natural := [others => 0];
      V  : Vec_Array (1 .. N);
      Learn_Count : Natural := 0;

      procedure Clean_Up is
      begin
         for X of V loop
            Free_Vec (X);
         end loop;
      end Clean_Up;

      function Give_Up return Model_Access is
      begin
         Clean_Up;
         Free (M);
         return null;
      end Give_Up;
   begin
      M.Classes := Classes;
      M.Junk := Junk;
      for S of Samples loop
         for F of S.Data.all loop
            Df (F.Index) := Df (F.Index) + 1;
         end loop;
         if not S.Holdout then
            Learn_Count := Learn_Count + 1;
         end if;
      end loop;
      if Learn_Count < 2 then
         return Give_Up;
      end if;
      M.Idf := new Float_Array (1 .. Dim);
      for I in 0 .. Dim - 1 loop
         M.Idf (I + 1) := Log (Float (N + 1) / Float (Df (I) + 1)) + 1.0;
      end loop;
      for K in 1 .. N loop
         V (K) := Vectorize (M.Idf.all, Samples (Samples'First + K - 1).Data.all);
      end loop;

      declare
         --  What the map learns from, by index into V.
         Learn : Order (1 .. Learn_Count);
         L     : Natural := 0;
      begin
         for K in 1 .. N loop
            if not Samples (Samples'First + K - 1).Holdout then
               L := L + 1;
               Learn (L) := K;
            end if;
         end loop;

         if not Lay_Out (M.all, V, Learn, 2 * Classes, Stopped) then
            return Give_Up;
         end if;
         declare
            Count : constant Positive := M.Neurons;
         begin

            --  Each neuron takes the class of the Voters messages nearest to
            --  it, weighted by how near: what the neuron is, not where it
            --  lies on the grid, since neurons alike can lie apart.
            declare
               Voters : constant := 3;
               Votes : array (1 .. Count, 1 .. Classes) of Float :=
                 [others => [others => 0.0]];
               Per_Class : Natural_Array (1 .. Classes) := [others => 0];
               Owned     : Natural_Array (1 .. Classes) := [others => 0];
            begin
               for K of Learn loop
                  Per_Class (Samples (Samples'First + K - 1).Class) :=
                    Per_Class (Samples (Samples'First + K - 1).Class) + 1;
               end loop;
               for J in 1 .. Count loop
                  declare
                     Near_Cos   : Float_Array (1 .. Voters) := [others => -2.0];
                     Near_Class : Natural_Array (1 .. Voters) := [others => 0];
                  begin
                     for K of Learn loop
                        declare
                           C : constant Float := Cosine (M.all, J, V (K).all);
                           At_I : Natural := 0;
                        begin
                           for I in reverse 1 .. Voters loop
                              if C > Near_Cos (I) then
                                 At_I := I;
                              end if;
                           end loop;
                           if At_I > 0 then
                              for I in reverse At_I + 1 .. Voters loop
                                 Near_Cos (I) := Near_Cos (I - 1);
                                 Near_Class (I) := Near_Class (I - 1);
                              end loop;
                              Near_Cos (At_I) := C;
                              Near_Class (At_I) := Samples (Samples'First + K - 1).Class;
                           end if;
                        end;
                     end loop;
                     for I in 1 .. Voters loop
                        if Near_Class (I) > 0 and then Near_Cos (I) > 0.0 then
                           Votes (J, Near_Class (I)) :=
                             Votes (J, Near_Class (I)) + Near_Cos (I);
                        end if;
                     end loop;
                  end;
               end loop;
               for J in 1 .. Count loop
                  declare
                     Top : Float := 0.0;
                  begin
                     M.Label (J) := 0;
                     for C in 1 .. Classes loop
                        if Votes (J, C) > Top then
                           Top := Votes (J, C);
                           M.Label (J) := C;
                        end if;
                     end loop;
                     if M.Label (J) > 0 then
                        Owned (M.Label (J)) := Owned (M.Label (J)) + 1;
                     end if;
                  end;
               end loop;
               --  A class with messages and no neuron takes the one that
               --  likes it best of those whose class has more than one.
               for C in 1 .. Classes loop
                  if Per_Class (C) > 0 and then Owned (C) = 0 then
                     declare
                        Pick : Natural := 0;
                        Top  : Float := 0.0;
                     begin
                        for J in 1 .. Count loop
                           if (M.Label (J) = 0 or else Owned (M.Label (J)) > 1)
                             and then Votes (J, C) > Top
                           then
                              Top := Votes (J, C);
                              Pick := J;
                           end if;
                        end loop;
                        --  No vote at all: the neuron nearest to one of its
                        --  messages.
                        if Pick = 0 then
                           Top := -2.0;
                           for J in 1 .. Count loop
                              if M.Label (J) = 0 or else Owned (M.Label (J)) > 1 then
                                 for K of Learn loop
                                    if Samples (Samples'First + K - 1).Class = C
                                      and then Cosine (M.all, J, V (K).all) > Top
                                    then
                                       Top := Cosine (M.all, J, V (K).all);
                                       Pick := J;
                                    end if;
                                 end loop;
                              end if;
                           end loop;
                        end if;
                        if Pick > 0 then
                           if M.Label (Pick) > 0 then
                              Owned (M.Label (Pick)) := Owned (M.Label (Pick)) - 1;
                           end if;
                           M.Label (Pick) := C;
                           Owned (C) := 1;
                        end if;
                     end;
                  end if;
               end loop;
            end;
         end;

         --  LVQ1, the labels in view. Kept only if the held out are not
         --  classed worse than by the map alone.
         declare
            Total  : constant Positive := Passes * Learn_Count;
            Step   : Natural := 0;
            Before : constant Natural := Held_Right (M.all, V, Samples);
            Saved  : Float_Access := new Float_Array'(M.Proto.all);
            Norms  : constant Float_Array := M.Norm.all;
         begin
            for P in 1 .. Passes loop
               if Stopped.all then
                  Free_Floats (Saved);
                  return Give_Up;
               end if;
               for R of Shuffled (Learn_Count, Interfaces.Unsigned_32 (P)) loop
                  declare
                     K : constant Positive := Learn (R);
                  begin
                     LVQ1 (M.all, V (K).all, Samples (Samples'First + K - 1).Class,
                           Rate_Start * (1.0 - Float (Step) / Float (Total)));
                     Step := Step + 1;
                  end;
               end loop;
            end loop;
            if Held_Right (M.all, V, Samples) < Before then
               M.Proto.all := Saved.all;
               M.Norm.all := Norms;
               M.Note := To_Unbounded_String ("; LVQ undone");
            end if;
            Free_Floats (Saved);
         end;
      end;

      --  How often a verdict at a given margin is right, from the held out.
      declare
         type Point is record
            Margin, Cos : Float;
            Right       : Boolean;
         end record;
         type Point_Array is array (Positive range <>) of Point;
         function "<" (A, B : Point) return Boolean is (A.Margin < B.Margin);
         procedure Sort is new Ada.Containers.Generic_Array_Sort
           (Positive, Point, Point_Array);
         function Farther (A, B : Point) return Boolean is (A.Cos < B.Cos);
         procedure Sort_By_Cos is new Ada.Containers.Generic_Array_Sort
           (Positive, Point, Point_Array, Farther);
         Held : constant Natural := N - Learn_Count;
         P    : Point_Array (1 .. Held);
         H    : Natural := 0;
      begin
         for K in 1 .. N loop
            if Samples (Samples'First + K - 1).Holdout then
               declare
                  Class  : Natural;
                  Margin, Cos : Float;
               begin
                  Verdict (M.all, V (K).all, Class, Margin, Cos);
                  H := H + 1;
                  P (H) := (Margin, Cos, Class = Samples (Samples'First + K - 1).Class);
               end;
            end if;
         end loop;
         M.Held := Held;
         M.Right := 0;
         for X of P loop
            if X.Right then
               M.Right := M.Right + 1;
            end if;
         end loop;
         if Held >= 20 then
            --  How near familiar mail is, by all but one in fifty of the held
            --  out: those farther are the odd ones of every mailbox. With
            --  some slack, as mail that is all alike would leave none.
            Sort_By_Cos (P);
            M.Floor := Float'Max
              (0.0, Float'Min (1.0, Slack_Cos * P (Held / 50 + 1).Cos));
            Sort (P);
            declare
               Size  : constant Positive := Positive'Max (10, Held / 10);
               Bins  : constant Positive := Positive'Max (1, Held / Size);
               Edge  : Float_Array (1 .. Bins);
               Right, Count : Float_Array (1 .. Bins) := [others => 0.0];
               Blocks : Natural := 0;
               --  Pooled adjacent violators: right / count never falls.
               B_Right, B_Count : Float_Array (1 .. Bins);
               B_First : Natural_Array (1 .. Bins);
            begin
               for I in 1 .. Held loop
                  declare
                     B : constant Positive := Positive'Min (Bins, (I - 1) / Size + 1);
                  begin
                     if Count (B) = 0.0 then
                        Edge (B) := P (I).Margin;
                     end if;
                     Count (B) := Count (B) + 1.0;
                     if P (I).Right then
                        Right (B) := Right (B) + 1.0;
                     end if;
                  end;
               end loop;
               for B in 1 .. Bins loop
                  Blocks := Blocks + 1;
                  B_Right (Blocks) := Right (B);
                  B_Count (Blocks) := Count (B);
                  B_First (Blocks) := B;
                  while Blocks > 1
                    and then (B_Right (Blocks - 1) + 1.0) / (B_Count (Blocks - 1) + 2.0)
                           > (B_Right (Blocks) + 1.0) / (B_Count (Blocks) + 2.0)
                  loop
                     B_Right (Blocks - 1) := B_Right (Blocks - 1) + B_Right (Blocks);
                     B_Count (Blocks - 1) := B_Count (Blocks - 1) + B_Count (Blocks);
                     Blocks := Blocks - 1;
                  end loop;
               end loop;
               M.Bins := Bins;
               M.Edge := new Float_Array'(Edge);
               M.Edge (1) := Slack_Margin * Float'Max (0.0, M.Edge (1));
               M.Prob := new Float_Array (1 .. Bins);
               for K in 1 .. Blocks loop
                  declare
                     Last : constant Natural :=
                       (if K = Blocks then Bins else B_First (K + 1) - 1);
                  begin
                     for B in B_First (K) .. Last loop
                        --  Laplace: few messages are never a certainty.
                        M.Prob (B) := (B_Right (K) + 1.0) / (B_Count (K) + 2.0);
                     end loop;
                  end;
               end loop;
            end;
         end if;
      end;

      --  The held out are learnt too, now that they have told their part.
      for K in 1 .. N loop
         if Samples (Samples'First + K - 1).Holdout then
            LVQ1 (M.all, V (K).all, Samples (Samples'First + K - 1).Class, Holdout_Rate);
         end if;
      end loop;

      M.Trained := N;
      Clean_Up;
      return M;
   exception
      when others =>
         Clean_Up;
         Free (M);
         raise;
   end Train;

   ----------------
   -- Clustering --
   ----------------

   function Cluster
     (Data : Data_Array; Groups : Positive;
      Stopped : not null access function return Boolean;
      Most : Positive := Positive'Last) return Group_Array
   is
      N      : constant Natural := Data'Length;
      Result : Group_Array (Data'Range) := [others => 0];
      M      : Model_Access := new Model;
      Df     : array (Slot) of Natural := [others => 0];
      L      : constant Natural := Natural'Min (N, Most);
      V      : Vec_Array (1 .. L);  -- those that lay the map out
      Learn  : Order (1 .. L);

      --  The message that is the K-th of them, evenly spread over Data.
      function Spread (K : Positive) return Positive is
        (Data'First + Natural (Long_Long_Integer (K - 1) * Long_Long_Integer (N)
                               / Long_Long_Integer (L)));

      procedure Clean_Up is
      begin
         for X of V loop
            Free_Vec (X);
         end loop;
         Free (M);
      end Clean_Up;
   begin
      if N < 2 then
         Clean_Up;
         return Result;
      end if;
      for C of Data loop
         for F of C.all loop
            Df (F.Index) := Df (F.Index) + 1;
         end loop;
      end loop;
      M.Idf := new Float_Array (1 .. Dim);
      for I in 0 .. Dim - 1 loop
         M.Idf (I + 1) := Log (Float (N + 1) / Float (Df (I) + 1)) + 1.0;
      end loop;
      for K in 1 .. L loop
         V (K) := Vectorize (M.Idf.all, Data (Spread (K)).all);
         Learn (K) := K;
      end loop;
      if not Lay_Out (M.all, V, Learn, 2 * Groups, Stopped) then
         Clean_Up;
         return Result;
      end if;

      declare
         Count : constant Positive := M.Neurons;
         Bmu   : Natural_Array (1 .. N);
         Hits  : Natural_Array (1 .. Count) := [others => 0];
         Used  : Natural := 0;
      begin
         for K in 1 .. N loop
            declare
               X    : Vec_Access :=
                 Vectorize (M.Idf.all, Data (Data'First + K - 1).all);
               Best : Natural;
               Cos  : Float;
            begin
               Nearest (M.all, X.all, Best, Cos);
               Free_Vec (X);
               Bmu (K) := Best;
               Hits (Best) := Hits (Best) + 1;
            end;
         end loop;
         for H of Hits loop
            if H > 0 then
               Used := Used + 1;
            end if;
         end loop;

         --  Spherical k-means over the neurons that have messages, each
         --  weighing as many as it has: the groups follow the mail, not the
         --  grid's empty corners.
         declare
            G      : constant Positive := Positive'Min (Groups, Used);
            Cent   : Float_Array (1 .. G * Dim) := [others => 0.0];
            C_Norm : Float_Array (1 .. G) := [others => 0.0];
            Owner  : Natural_Array (1 .. Count) := [others => 0];
            Chosen : Natural_Array (1 .. G) := [others => 0];

            --  The cosine of neuron J to centroid C.
            function Cos_To (J, C : Positive) return Float is
               JB  : constant Natural := (J - 1) * Dim;
               CB  : constant Natural := (C - 1) * Dim;
               Dot : Float := 0.0;
            begin
               if M.Norm (J) <= 0.0 or else C_Norm (C) <= 0.0 then
                  return -1.0;
               end if;
               for I in 1 .. Dim loop
                  Dot := Dot + M.Proto (JB + I) * Cent (CB + I);
               end loop;
               return Dot / (M.Norm (J) * C_Norm (C));
            end Cos_To;

            --  The cosine between neurons A and B.
            function Cos_Of (A, B : Positive) return Float is
               AB  : constant Natural := (A - 1) * Dim;
               BB  : constant Natural := (B - 1) * Dim;
               Dot : Float := 0.0;
            begin
               if M.Norm (A) <= 0.0 or else M.Norm (B) <= 0.0 then
                  return -1.0;
               end if;
               for I in 1 .. Dim loop
                  Dot := Dot + M.Proto (AB + I) * M.Proto (BB + I);
               end loop;
               return Dot / (M.Norm (A) * M.Norm (B));
            end Cos_Of;

            procedure Set_Centroid (C, J : Positive) is
            begin
               for I in 1 .. Dim loop
                  Cent ((C - 1) * Dim + I) := M.Proto ((J - 1) * Dim + I);
               end loop;
               C_Norm (C) := M.Norm (J);
            end Set_Centroid;
         begin
            --  The seeds, the same every time: the busiest neuron, then each
            --  time the one whose messages are farthest from every seed.
            for C in 1 .. G loop
               declare
                  Pick : Natural := 0;
                  Top  : Float := -1.0;
               begin
                  for J in 1 .. Count loop
                     if Hits (J) > 0
                       and then (for all P of Chosen (1 .. C - 1) => P /= J)
                     then
                        declare
                           Near_Cos : Float := -1.0;
                           Score    : Float;
                        begin
                           for P of Chosen (1 .. C - 1) loop
                              Near_Cos := Float'Max (Near_Cos, Cos_Of (J, P));
                           end loop;
                           Score := (if C = 1 then Float (Hits (J))
                                     else Float (Hits (J)) * (1.0 - Near_Cos));
                           if Score > Top then
                              Top := Score;
                              Pick := J;
                           end if;
                        end;
                     end if;
                  end loop;
                  Chosen (C) := Pick;
                  Set_Centroid (C, Pick);
               end;
            end loop;

            for Round in 1 .. 50 loop
               exit when Stopped.all;
               declare
                  Changed : Boolean := False;
               begin
                  for J in 1 .. Count loop
                     if Hits (J) > 0 then
                        declare
                           Best : Positive := 1;
                           Top  : Float := -2.0;
                           C_J  : Float;
                        begin
                           for C in 1 .. G loop
                              C_J := Cos_To (J, C);
                              if C_J > Top then
                                 Top := C_J;
                                 Best := C;
                              end if;
                           end loop;
                           if Owner (J) /= Best then
                              Owner (J) := Best;
                              Changed := True;
                           end if;
                        end;
                     end if;
                  end loop;
                  exit when not Changed and then Round > 1;
                  Cent := [others => 0.0];
                  for J in 1 .. Count loop
                     if Hits (J) > 0 and then M.Norm (J) > 0.0 then
                        declare
                           W  : constant Float := Float (Hits (J)) / M.Norm (J);
                           CB : constant Natural := (Owner (J) - 1) * Dim;
                           JB : constant Natural := (J - 1) * Dim;
                        begin
                           for I in 1 .. Dim loop
                              Cent (CB + I) := Cent (CB + I) + W * M.Proto (JB + I);
                           end loop;
                        end;
                     end if;
                  end loop;
                  for C in 1 .. G loop
                     declare
                        Sum : Float := 0.0;
                     begin
                        for I in (C - 1) * Dim + 1 .. C * Dim loop
                           Sum := Sum + Cent (I) * Cent (I);
                        end loop;
                        C_Norm (C) := Sqrt (Sum);
                        if Sum <= 0.0 then
                           --  Emptied: it keeps its seed.
                           Set_Centroid (C, Chosen (C));
                        end if;
                     end;
                  end loop;
               end;
            end loop;
            if Stopped.all then
               Clean_Up;
               return Result;
            end if;

            --  The groups numbered by size, the largest first, empty ones
            --  left out.
            declare
               Size   : Natural_Array (1 .. G) := [others => 0];
               Number : Natural_Array (1 .. G) := [others => 0];
               Next   : Natural := 0;
            begin
               for K in 1 .. N loop
                  Size (Owner (Bmu (K))) := Size (Owner (Bmu (K))) + 1;
               end loop;
               loop
                  declare
                     Pick : Natural := 0;
                  begin
                     for C in 1 .. G loop
                        if Number (C) = 0 and then Size (C) > 0
                          and then (Pick = 0 or else Size (C) > Size (Pick))
                        then
                           Pick := C;
                        end if;
                     end loop;
                     exit when Pick = 0;
                     Next := Next + 1;
                     Number (Pick) := Next;
                  end;
               end loop;
               for K in 1 .. N loop
                  Result (Data'First + K - 1) := Number (Owner (Bmu (K)));
               end loop;
            end;
         end;
      end;
      Clean_Up;
      return Result;
   exception
      when others =>
         Clean_Up;
         raise;
   end Cluster;

   --  Words no group should be named after.
   Common : constant array (Positive range <>) of access constant String :=
     [new String'("your"), new String'("with"), new String'("from"),
      new String'("this"), new String'("that"), new String'("have"),
      new String'("been"), new String'("will"), new String'("here"),
      new String'("about"), new String'("there"), new String'("what"),
      new String'("della"), new String'("delle"), new String'("degli"),
      new String'("alla"), new String'("nella"), new String'("sono"),
      new String'("come"), new String'("anche"), new String'("questo"),
      new String'("oder"), new String'("nicht"), new String'("eine"),
      new String'("einer"), new String'("ihre"), new String'("sich"),
      new String'("wird"), new String'("sind"), new String'("haben"),
      new String'("fuer"), new String'("mail"), new String'("email"),
      new String'("e-mail"), new String'("gmail"), new String'("googlemail"),
      new String'("noreply"), new String'("no-reply"), new String'("info"),
      new String'("news"), new String'("fwd"), new String'("re"),
      new String'("und"), new String'("the"), new String'("and"),
      new String'("for"), new String'("per"), new String'("con"),
      new String'("mit"), new String'("von"), new String'("der"),
      new String'("die"), new String'("das"), new String'("den"),
      new String'("dem"), new String'("des"), new String'("ein"),
      new String'("you"), new String'("are"), new String'("new"),
      new String'("not"), new String'("non"), new String'("una"),
      new String'("del"), new String'("dei"), new String'("les"),
      new String'("pour"), new String'("sur")];

   function Name_Words (Raw : String) return String is
      Result : Unbounded_String := To_Unbounded_String (" ");

      procedure Take (Word : String) is
         W      : constant String := Mail_Names.Lower (Word);
         Digits_In : Natural := 0;
      begin
         if W'Length < 3 or else W'Length > 30
           or else not Mail_Names.Readable (W)
         then
            return;
         end if;
         for C of W loop
            if C in '0' .. '9' then
               Digits_In := Digits_In + 1;
            end if;
         end loop;
         if Digits_In > 0 then
            return;  -- numbers, dates, ids: nothing to name a group by
         end if;
         for C of Common loop
            if C.all = W then
               return;
            end if;
         end loop;
         if Ada.Strings.Fixed.Index (To_String (Result), " " & W & " ") = 0 then
            Append (Result, W & " ");
         end if;
      end Take;

      --  Each word of Text, Least letters at least.
      procedure Take_Words (Text : String; Least : Positive) is
         I : Natural := Text'First;
      begin
         while I <= Text'Last loop
            if Word_Char (Text (I)) then
               declare
                  First : constant Positive := I;
               begin
                  while I <= Text'Last
                    and then (Word_Char (Text (I)) or else Text (I) = '-')
                  loop
                     I := I + 1;
                  end loop;
                  if I - First >= Least then
                     Take (Text (First .. I - 1));
                  end if;
               end;
            else
               I := I + 1;
            end if;
         end loop;
      end Take_Words;

      function Field (Name : String) return String is
        (Mail_Header.Field (Raw, Name));
   begin
      --  The sender's domain, the label before the top level: "github".
      declare
         A       : constant String :=
           Trimmed (Mail_Header.Address (Field ("from")));
         At_Sign : constant Natural := Ada.Strings.Fixed.Index (A, "@");
      begin
         if At_Sign > 0 and then At_Sign < A'Last then
            declare
               Domain   : constant String := A (At_Sign + 1 .. A'Last);
               Last_Dot : constant Natural :=
                 Ada.Strings.Fixed.Index (Domain, ".", Ada.Strings.Backward);
               Cut      : constant Natural :=
                 (if Last_Dot > Domain'First
                  then Ada.Strings.Fixed.Index
                    (Domain (Domain'First .. Last_Dot - 1), ".", Ada.Strings.Backward)
                  else 0);
            begin
               if Last_Dot > Domain'First then
                  Take (Domain ((if Cut = 0 then Domain'First else Cut + 1)
                                .. Last_Dot - 1));
               end if;
            end;
         end if;
      end;
      --  The list's name, its first label: "<drone-builds.example.org>".
      declare
         List  : constant String := Trimmed (Field ("list-id"));
         Open  : constant Natural := Ada.Strings.Fixed.Index (List, "<");
         First : constant Positive := (if Open = 0 then List'First else Open + 1);
      begin
         if List /= "" and then First <= List'Last then
            declare
               Dot : constant Natural :=
                 Ada.Strings.Fixed.Index (List (First .. List'Last), ".");
            begin
               Take ((if Dot = 0 then List (First .. List'Last)
                      else List (First .. Dot - 1)));
            end;
         end if;
      end;
      Take_Words (Mail_Header.Decode_Words (Field ("subject")), 4);
      return Trimmed (To_String (Result));
   exception
      when others =>
         return Trimmed (To_String (Result));
   end Name_Words;

   function Class_Count (M : Model) return Natural is (M.Classes);
   function Trained_Count (M : Model) return Natural is (M.Trained);
   function Junk_Class (M : Model) return Natural is (M.Junk);

   procedure Classify
     (M : Model; C : Counts; Class : out Natural; Confidence : out Float)
   is
      X           : Vec_Access;
      Margin, Cos : Float;
   begin
      Class := 0;
      Confidence := 0.0;
      if M.Neurons = 0 then
         return;
      end if;
      X := Vectorize (M.Idf.all, C);
      Verdict (M, X.all, Class, Margin, Cos);
      Free_Vec (X);
      if Class > 0 then
         Confidence := Confidence_At (M, Margin, Cos);
      end if;
   end Classify;

   function Junk_Score (M : Model; C : Counts) return Integer is
      Class      : Natural;
      Confidence : Float;
   begin
      if M.Junk = 0 then
         return -1;
      end if;
      Classify (M, C, Class, Confidence);
      if Class = 0 then
         return -1;
      end if;
      return Integer'Max (0, Integer'Min (100, Integer
        (50.0 + (if Class = M.Junk then 50.0 else -50.0) * Confidence)));
   end Junk_Score;

   procedure Adapt (M : in out Model; C : Counts; Class : Positive;
                    Rate : Float; Until_Sure : Float := 0.0)
   is
      X           : Vec_Access;
      Best, Own   : Natural;
      Cos1, Cos2  : Float;
      Enough      : constant Float :=
        (if M.Bins = 0 then 0.0 else Float'Min (Until_Sure, M.Prob (M.Bins)));

      function Learnt return Boolean is
         Given       : Natural;
         Margin, Cos : Float;
      begin
         Verdict (M, X.all, Given, Margin, Cos);
         return Given = Class and then Confidence_At (M, Margin, Cos) >= Enough;
      end Learnt;
   begin
      if M.Neurons = 0 or else Class > M.Classes then
         return;
      end if;
      X := Vectorize (M.Idf.all, C);
      for Step in 1 .. (if Until_Sure > 0.0 then 20 else 1) loop
         exit when Step > 1 and then Learnt;
         Nearest (M, X.all, Best, Cos2, Labelled => True);
         Nearest (M, X.all, Own, Cos1, Labelled => True, Of_Class => Class);
         if Own > 0 then
            Move (M, Own, X.all, Rate);
         end if;
         if Best > 0 and then M.Label (Best) /= Class then
            Move (M, Best, X.all, -Rate);
         end if;
      end loop;
      Free_Vec (X);
   end Adapt;

   ---------------------
   -- On the disk --
   ---------------------

   Magic : constant String := "GDSOM2";

   procedure Save (M : Model; Path : String) is
      use Ada.Streams.Stream_IO;
      File : File_Type;
      S    : Stream_Access;

      procedure Floats (A : Float_Access) is
      begin
         if A = null or else A'Length = 0 then
            return;
         end if;
         declare
            Bytes : Ada.Streams.Stream_Element_Array
              (1 .. Ada.Streams.Stream_Element_Offset (A'Length * 4))
            with Import, Address => A.all'Address;
         begin
            Write (File, Bytes);
         end;
      end Floats;
   begin
      Create (File, Out_File, Path & ".new");
      S := Stream (File);
      String'Write (S, Magic);
      for Value of Natural_Array'
        [Dim, M.Neurons, M.Classes, M.Junk, M.Bins, M.Trained, M.Right, M.Held]
      loop
         Integer'Write (S, Value);
      end loop;
      Float'Write (S, M.Floor);
      for J in 1 .. M.Neurons loop
         Integer'Write (S, M.Label (J));
      end loop;
      Floats (M.Idf);
      Floats (M.Norm);
      Floats (M.Edge);
      Floats (M.Prob);
      Floats (M.Proto);
      Close (File);
      declare
         Ok : Boolean;
      begin
         --  rename(2): the old model replaced at once, never missing.
         GNAT.OS_Lib.Rename_File (Path & ".new", Path, Ok);
         if not Ok then
            raise Ada.Streams.Stream_IO.Use_Error with "cannot rename to " & Path;
         end if;
      end;
   exception
      when others =>
         if Is_Open (File) then
            Close (File);
         end if;
         raise;
   end Save;

   function Load (Path : String) return Model_Access is
      use Ada.Streams.Stream_IO;
      File : File_Type;
      S    : Stream_Access;
      M    : Model_Access;

      function Floats (Length : Natural) return Float_Access is
         A : constant Float_Access := new Float_Array (1 .. Length);
         Last : Ada.Streams.Stream_Element_Offset;
      begin
         if Length > 0 then
            declare
               Bytes : Ada.Streams.Stream_Element_Array
                 (1 .. Ada.Streams.Stream_Element_Offset (Length * 4))
               with Import, Address => A.all'Address;
            begin
               Read (File, Bytes, Last);
               if Ada.Streams."/=" (Last, Bytes'Last) then
                  raise End_Error;
               end if;
            end;
         end if;
         return A;
      end Floats;

      Head : String (Magic'Range);
   begin
      if not Dirs.Exists (Path) then
         return null;
      end if;
      Open (File, In_File, Path);
      S := Stream (File);
      String'Read (S, Head);
      if Head /= Magic or else Integer'Input (S) /= Dim then
         Close (File);
         return null;
      end if;
      M := new Model;
      M.Neurons := Integer'Input (S);
      M.Classes := Integer'Input (S);
      M.Junk := Integer'Input (S);
      M.Bins := Integer'Input (S);
      M.Trained := Integer'Input (S);
      M.Right := Integer'Input (S);
      M.Held := Integer'Input (S);
      if M.Neurons > Max_Neurons * 2 or else M.Bins > 100_000 then
         raise Data_Error;
      end if;
      Float'Read (S, M.Floor);
      if M.Floor not in 0.0 .. 1.0 or else M.Junk > M.Classes then
         raise Data_Error;
      end if;
      M.Label := new Natural_Array (1 .. M.Neurons);
      for J in 1 .. M.Neurons loop
         M.Label (J) := Integer'Input (S);
         if M.Label (J) > M.Classes then
            raise Data_Error;
         end if;
      end loop;
      M.Idf := Floats (Dim);
      M.Norm := Floats (M.Neurons);
      M.Edge := Floats (M.Bins);
      M.Prob := Floats (M.Bins);
      if not Mail_Verdict.Sound (M.Edge.all, M.Prob.all) then
         raise Data_Error;
      end if;
      M.Proto := Floats (M.Neurons * Dim);
      Close (File);
      return M;
   exception
      when others =>
         if Is_Open (File) then
            Close (File);
         end if;
         Free (M);
         return null;
   end Load;

   procedure Free (M : in out Model_Access) is
   begin
      if M /= null then
         Free_Floats (M.Proto);
         Free_Floats (M.Norm);
         Free_Naturals (M.Label);
         Free_Floats (M.Idf);
         Free_Floats (M.Edge);
         Free_Floats (M.Prob);
         Free_Model (M);
      end if;
   end Free;

   function Summary (M : Model) return String is
     (Trimmed (M.Neurons'Image) & " neurons," & M.Classes'Image & " classes,"
      & M.Trained'Image & " messages; held out" & M.Held'Image
      & "," & M.Right'Image & " classed right" & To_String (M.Note));

   ------------------------
   -- For other tasks --
   ------------------------

   type Kept is record
      Path  : Unbounded_String;
      Stamp : Unbounded_String;
      Model : Model_Access;
   end record;

   package Kept_Vectors is new Ada.Containers.Vectors (Positive, Kept);

   protected Lock is
      entry Seize;
      procedure Release;
   private
      Busy : Boolean := False;
   end Lock;

   protected body Lock is
      entry Seize when not Busy is
      begin
         Busy := True;
      end Seize;

      procedure Release is
      begin
         Busy := False;
      end Release;
   end Lock;

   Cache : Kept_Vectors.Vector;  -- under Lock

   Epoch : constant Ada.Calendar.Time :=
     Ada.Calendar.Formatting.Time_Of (2000, 1, 1);

   use type Ada.Calendar.Time;

   --  What tells that a model file changed: its size and its time.
   function Stamp_Of (Path : String) return String is
   begin
      if not Dirs.Exists (Path) then
         return "";
      end if;
      return Dirs.Size (Path)'Image & " "
        & Duration'Image (Dirs.Modification_Time (Path) - Epoch);
   exception
      when others =>
         return "";
   end Stamp_Of;

   function Score_File (Path, Raw : String) return Integer is
      Features : constant Counts := Features_Of (Raw);
      Result   : Integer := -1;
   begin
      Lock.Seize;
      begin
         declare
            Stamp : constant String := Stamp_Of (Path);
            At_K  : Natural := 0;
         begin
            for K in 1 .. Natural (Cache.Length) loop
               if Cache (K).Path = Path then
                  At_K := K;
               end if;
            end loop;
            if At_K = 0 then
               Cache.Append (Kept'(To_Unbounded_String (Path), Null_Unbounded_String, null));
               At_K := Natural (Cache.Length);
            end if;
            if To_String (Cache (At_K).Stamp) /= Stamp then
               declare
                  K : Kept := Cache (At_K);
               begin
                  Free (K.Model);
                  K.Model := (if Stamp = "" then null else Load (Path));
                  K.Stamp := To_Unbounded_String (Stamp);
                  Cache.Replace_Element (At_K, K);
               end;
            end if;
            if Cache (At_K).Model /= null then
               Result := Junk_Score (Cache (At_K).Model.all, Features);
            end if;
         end;
      exception
         when others =>
            Result := -1;
      end;
      Lock.Release;
      return Result;
   end Score_File;

end Mail_Som;
