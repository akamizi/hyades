package body Mail_Verdict with SPARK_Mode is

   function Confidence
     (Edge, Prob : Float_Array; Margin, Cos, Floor : Float) return Float is
   begin
      if not Familiar (Edge, Margin, Cos, Floor) then
         return 0.0;
      end if;
      for K in reverse Edge'Range loop
         if Edge (K) <= Margin then
            return Prob (K);
         end if;
         pragma Loop_Invariant
           (for all L in K .. Edge'Last => Edge (L) > Margin);
      end loop;
      --  Familiar has Edge (1) <= Margin, so the loop has returned.
      raise Program_Error;
   end Confidence;

   function Lesson_For (Moved, Here, Right, Stays : Boolean) return Lesson is
     (if Moved then Correction
      elsif Here then None
      elsif Right or else Stays then Light
      else Correction);

   function Retrain_Due (Since, Lessons, Total : Natural) return Boolean is
      Bound : constant Natural := Natural'Max (Retrain_Least, Total / 4);
   begin
      return Since > Bound or else Lessons > Bound - Since;
   end Retrain_Due;

end Mail_Verdict;
