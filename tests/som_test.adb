--  Mail_Som on made-up mail: three senders' kinds of message are told
--  apart, a correction is learnt, a model read back from its file gives the
--  same verdicts, and features survive their text form.

with Ada.Command_Line;
with Ada.Directories;
with Ada.Streams.Stream_IO;
with Ada.Text_IO; use Ada.Text_IO;

with Mail_Names;
with Mail_Som; use Mail_Som;

procedure Som_Test is

   Failed : Natural := 0;

   procedure Expect (Holds : Boolean; What : String) is
   begin
      if not Holds then
         Put_Line ("som_test: FAILED " & What);
         Failed := Failed + 1;
      end if;
   end Expect;

   LF : constant Character := Character'Val (10);

   type Topic is (Lists, Shop, Family);

   Senders : constant array (Topic) of access constant String :=
     [Lists  => new String'("devel@lists.example.org"),
      Shop   => new String'("offers@shop.example.com"),
      Family => new String'("mum@home.example.net")];

   Words : constant array (Topic) of access constant String :=
     [Lists  => new String'("kernel patch build release mailing review commit"),
      Shop   => new String'("discount offer price sale order shipping coupon"),
      Family => new String'("dinner sunday garden holiday photos birthday love")];

   function Mail (T : Topic; N : Positive) return String is
     ("From: " & Senders (T).all & LF
      & "To: me@example.net" & LF
      & "Subject: " & Words (T).all (1 .. 12) & N'Image & LF
      & (if T = Lists then "List-Id: <devel.lists.example.org>" & LF else "")
      & LF
      & Words (T).all & " number" & N'Image & " " & Words (T).all & LF);

   Strangers : constant array (1 .. 3) of access constant String :=
     [new String'(""),
      new String'("From: clerk@bank.example" & LF & "Subject: statement" & LF & LF
                  & "account balance transfer interest quarterly" & LF),
      new String'("From: coach@club.example" & LF & "Subject: training" & LF & LF
                  & "match referee pitch tuesday boots" & LF)];

   function Never return Boolean is (False);

   Per_Topic : constant := 40;
   Samples   : Sample_Array (1 .. 3 * Per_Topic);
   M, Again  : Model_Access;
   Class     : Natural;
   Sure      : Float;
   K         : Natural := 0;
   Path      : constant String := "obj/som_test.model";

   procedure Overwrite (At_Byte : Positive; Value : Integer) is
      package Bytes renames Ada.Streams.Stream_IO;
      File : Bytes.File_Type;
   begin
      Bytes.Open (File, Bytes.Append_File, Path);
      Bytes.Set_Index (File, Bytes.Positive_Count (At_Byte));
      Integer'Write (Bytes.Stream (File), Value);
      Bytes.Close (File);
   end Overwrite;
begin
   for T in Topic loop
      for N in 1 .. Per_Topic loop
         K := K + 1;
         Samples (K) := (Data    => new Counts'(Features_Of (Mail (T, N))),
                         Class   => Topic'Pos (T) + 1,
                         Holdout => N mod 5 = 0);
      end loop;
   end loop;

   declare
      C : constant Counts := Features_Of (Mail (Shop, 1));
   begin
      Expect (C'Length > 10, "features of a message");
      Expect (Value (Image (C)) = C, "features through their text form");
      Expect (Value ("3:1,2:1")'Length = 0, "unsorted features refused");
   end;

   M := Train (Samples, 3, Topic'Pos (Shop) + 1, Never'Access);
   Expect (M /= null, "a model trained");
   for T in Topic loop
      Classify (M.all, Features_Of (Mail (T, 1000)), Class, Sure);
      Expect (Class = Topic'Pos (T) + 1, "a new " & T'Image & " message classed");
      Expect (Sure > 0.5, "sure of a new " & T'Image & " message");
   end loop;
   --  Mail like none of it, and none at all: nothing to be sure of.
   for Text of Strangers loop
      Classify (M.all, Features_Of (Text.all), Class, Sure);
      Expect (Sure = 0.0, "not sure of mail of a new kind");
      Expect (Junk_Score (M.all, Features_Of (Text.all)) = 50, "nor of it as junk");
   end loop;
   Expect (Junk_Score (M.all, Features_Of (Mail (Shop, 1001))) > 50, "junk scored high");
   Expect (Junk_Score (M.all, Features_Of (Mail (Family, 1001))) < 50, "good mail scored low");

   --  A family message the user says belongs with the lists.
   declare
      Odd : constant Counts := Features_Of (Mail (Family, 2000));
   begin
      Adapt (M.all, Odd, Topic'Pos (Lists) + 1, 0.1, Until_Sure => 0.75);
      Classify (M.all, Odd, Class, Sure);
      Expect (Class = Topic'Pos (Lists) + 1 and then Sure >= 0.75,
              "a correction learnt");
   end;

   Save (M.all, Path);
   Again := Load (Path);
   Expect (Again /= null, "a model read back");
   if Again /= null then
      for T in Topic loop
         declare
            C : constant Counts := Features_Of (Mail (T, 3000));
            C1, C2 : Natural;
            S1, S2 : Float;
         begin
            Classify (M.all, C, C1, S1);
            Classify (Again.all, C, C2, S2);
            Expect (C1 = C2 and then S1 = S2, "the same verdict read back");
         end;
      end loop;
      Expect (Score_File (Path, Mail (Shop, 4000)) > 50, "Score_File reads the model");
   end if;
   --  A label and a likeness that cannot be, where the file has them.
   Save (M.all, Path);
   Overwrite (At_Byte => 43, Value => 99);
   Expect (Load (Path) = null, "a label of no class refused");
   Save (M.all, Path);
   Overwrite (At_Byte => 39, Value => -1);
   Expect (Load (Path) = null, "a likeness that is no number refused");
   Free (M);
   Free (Again);
   Ada.Directories.Delete_File (Path);

   --  Without labels: the three topics come back as three groups, each whole.
   declare
      Data   : Data_Array (Samples'Range);
      Groups : Group_Array (Samples'Range);
   begin
      for I in Samples'Range loop
         Data (I) := Samples (I).Data;
      end loop;
      Groups := Cluster (Data, 3, Never'Access);
      Expect ((for all G of Groups => G in 1 .. 3), "every message in a group");
      for T in Topic loop
         declare
            First : constant Positive := Topic'Pos (T) * Per_Topic + 1;
         begin
            Expect ((for all I in First .. First + Per_Topic - 1 =>
                       Groups (I) = Groups (First)),
                    "a topic kept whole: " & T'Image);
         end;
      end loop;
      Expect (Groups (1) /= Groups (Per_Topic + 1)
              and then Groups (1) /= Groups (2 * Per_Topic + 1)
              and then Groups (Per_Topic + 1) /= Groups (2 * Per_Topic + 1),
              "the topics apart");
      --  Laid out by one message in four, the others join the nearest.
      Groups := Cluster (Data, 3, Never'Access, Most => 30);
      Expect ((for all G of Groups => G in 1 .. 3), "those beyond the limit in a group");
      for T in Topic loop
         declare
            First : constant Positive := Topic'Pos (T) * Per_Topic + 1;
         begin
            Expect ((for all I in Samples'Range =>
                       (Groups (I) = Groups (First))
                         = (I in First .. First + Per_Topic - 1)),
                    "their topic's: " & T'Image);
         end;
      end loop;
      Expect (Cluster (Data (1 .. 1), 3, Never'Access) = [0], "one message, no group");
   end;
   declare
      W : constant String := Name_Words
        ("From: Builds <ci@build.vollbio.de>" & LF
         & "List-Id: Drone <drone-builds.example.org>" & LF
         & "Subject: Re: [success] Stabbypossum build 386 for the release" & LF & LF);
   begin
      Expect (W = "vollbio drone-builds success stabbypossum build release",
              "the words to name a group by: " & W);
   end;
   --  Letters outside ASCII, as UTF-8: lowered whole, never cut, and what is
   --  not UTF-8 names nothing.
   declare
      E_Grave   : constant String := Character'Val (16#C3#) & Character'Val (16#A8#);
      A_Grave   : constant String := Character'Val (16#C3#) & Character'Val (16#A0#);
      Big_A     : constant String := Character'Val (16#C3#) & Character'Val (16#80#);
      Broken    : constant String := "caff" & Character'Val (16#E8#);
      Nine      : constant String := "qualit" & A_Grave & " ";
      W         : constant String := Name_Words
        ("From: a@citt" & A_Grave & ".it" & LF
         & "Subject: CITT" & Big_A & " caff" & E_Grave & LF & LF);
   begin
      Expect (Mail_Names.Lower ("CITT" & Big_A) = "citt" & A_Grave, "an accent lowered");
      Expect (Mail_Names.Lower ("citt" & A_Grave) = "citt" & A_Grave, "one lower already");
      Expect (Mail_Names.Readable ("citt" & A_Grave), "UTF-8 readable");
      Expect (not Mail_Names.Readable (Broken), "Latin-1 not readable as UTF-8");
      Expect (Mail_Names.Lower ("C" & Broken) = "c" & Broken, "nor changed but for ASCII");
      Expect (W = "citt" & A_Grave & " caff" & E_Grave, "accented words to name by: " & W);
      Expect (Name_Words ("From: a@" & Broken & ".it" & LF & LF) = "caff" & E_Grave,
              "a Latin-1 address read as such");
      Expect (Name_Words ("List-Id: <" & Broken & ".x.org>" & LF & LF) = "",
              "a word that is not UTF-8 left out");
      Expect (Mail_Names.Box_Name ("citt" & A_Grave & " caff" & E_Grave)
              = "Citt" & A_Grave & " caff" & E_Grave, "a mailbox's name");
      Expect (Mail_Names.Box_Name (A_Grave & "b") = Big_A & "b", "its first letter capital");
      --  Nine bytes each: the fortieth is the first half of an accent.
      Expect (Mail_Names.Box_Name ("aaaaa " & Nine & Nine & Nine & "qualit" & A_Grave)
              = "Aaaaa " & Nine & Nine & Nine & "qualit", "cut between letters");
      Expect (Mail_Names.Box_Name ("a/b: (c) " & E_Grave & "!") = "Ab c " & E_Grave,
              "signs left out");
      Expect (Mail_Names.Box_Name ("!?") = "", "nothing but signs");
   end;

   if Failed > 0 then
      Ada.Command_Line.Set_Exit_Status (Ada.Command_Line.Failure);
   else
      Put_Line ("som_test: all passed");
   end if;
end Som_Test;
