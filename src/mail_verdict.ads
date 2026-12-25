--  What Mail_Som and Mail_Filing decide, apart from how they compute it: how
--  sure a verdict of the map is, what kind of lesson a message is, and when
--  the map is trained anew. Proved with GNATprove.

package Mail_Verdict with SPARK_Mode is

   type Float_Array is array (Positive range <>) of Float;

   --  A table of confidence: from the margin Edge (K) on, up to the next
   --  edge, verdicts are right Prob (K) of the time.
   function Sound (Edge, Prob : Float_Array) return Boolean is
     (Edge'First = 1 and then Prob'First = 1
      and then Edge'Last = Prob'Last
      and then Edge'Last < Positive'Last
      and then (for all K in Edge'Range => Edge (K) in -1.0 .. 1.0)
      and then (for all P of Prob => P in 0.0 .. 1.0)
      and then (for all K in Edge'Range =>
                  (if K > 1 then Edge (K - 1) <= Edge (K))));

   --  Whether a message is like anything the map was tried on: Cos, how near
   --  the nearest neuron is, no lower than Floor, and the margin no smaller
   --  than the table's first. Mail of a new kind is near nothing, and at
   --  about the same distance from every class.
   function Familiar
     (Edge : Float_Array; Margin, Cos, Floor : Float) return Boolean
   is (Edge'Length > 0 and then Cos > 0.0 and then Cos >= Floor
       and then Margin >= Edge (Edge'First));

   --  How sure a verdict is: 0.0 when the message is not Familiar, never the
   --  confidence of the margins nearest to its own.
   function Confidence
     (Edge, Prob : Float_Array; Margin, Cos, Floor : Float) return Float
   with
     Pre  => Sound (Edge, Prob),
     Post => Confidence'Result in 0.0 .. 1.0
       and then
         (if not Familiar (Edge, Margin, Cos, Floor)
          then Confidence'Result = 0.0
          else (for some K in Edge'Range =>
                  Confidence'Result = Prob (K)
                  and then Edge (K) <= Margin
                  and then (for all L in K + 1 .. Edge'Last =>
                              Edge (L) > Margin)));

   type Lesson is (None, Light, Correction);

   --  The lesson a message in a mailbox is.
   --  Moved: it was learnt in another mailbox, or the map put it in one, and
   --  someone brought it here.
   --  Here: it was learnt in this mailbox already.
   --  Right: the map gives it this mailbox by itself.
   --  Stays: the mailbox is In, where mail also stays for want of a verdict.
   function Lesson_For (Moved, Here, Right, Stays : Boolean) return Lesson
   with
     Contract_Cases =>
       (Moved                             => Lesson_For'Result = Correction,
        not Moved and then Here           => Lesson_For'Result = None,
        not Moved and then not Here
          and then (Right or else Stays)  => Lesson_For'Result = Light,
        not Moved and then not Here
          and then not Right
          and then not Stays              => Lesson_For'Result = Correction);

   --  Lessons beyond which the map is trained anew: a quarter of the Total
   --  it has to know, and at least this many.
   Retrain_Least : constant := 50;

   --  Since: the lessons of the runs before this one, from the last training.
   function Retrain_Due (Since, Lessons, Total : Natural) return Boolean
   with
     Post => Retrain_Due'Result =
       (Long_Long_Integer (Since) + Long_Long_Integer (Lessons)
        > Long_Long_Integer (Natural'Max (Retrain_Least, Total / 4)));

end Mail_Verdict;
