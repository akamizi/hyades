--  The comparison behind Find Messages, on text that anyone can send. Case is
--  ignored for ASCII and for the Latin-1 letters of UTF-8. Proved in SPARK.

package Mail_Search with SPARK_Mode is

   Max_Length : constant := 2 ** 30;

   type Match_Kind is (Contains, Not_Contains, Starts, Ends, Equals);

   --  What Holds wants as its Needle.
   procedure Fold (S : in out String)
   with Pre => S'First >= 1 and then S'Last <= Max_Length;

   --  An empty Needle holds only for Not_Contains.
   function Holds (Text, Needle : String; Match : Match_Kind) return Boolean
   with Pre => Text'First >= 1 and then Text'Last <= Max_Length
               and then Needle'First >= 1 and then Needle'Last <= Max_Length,
        Post => (if Needle'Length = 0 or else Needle'Length > Text'Length
                 then Holds'Result = (Match = Not_Contains));

end Mail_Search;
