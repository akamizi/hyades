--  A Kohonen map that sorts mail: what replaces bogofilter, both for filing
--  and for junk. A message becomes a vector of token counts, hashed into Dim
--  places (sender, list, subject and body words, each kind with a prefix and
--  a weight of its own), weighted by TF-IDF and brought to unit length; the
--  distance is the cosine's.
--
--  Training: a batch SOM on a hexagonal grid lays the messages out, each
--  neuron takes the class most of the messages near it have, and LVQ1 then
--  moves the neurons with the labels in view. One message in five is held
--  out of that and tells, afterwards, how often a verdict at a given margin
--  is right: that is the confidence Classify gives, the held-out ones then
--  learnt too. Adapt is the lesson of a single message, a correction or a
--  newcomer: the nearest neuron of its class comes closer, a nearer one of
--  another class goes away.
--
--  Everything here runs in the caller's task; a Model is not to be shared
--  between tasks, but for Score_File, which keeps its own copies.

with Ada.Strings.Unbounded;

with Mail_Verdict;

package Mail_Som is

   Dim : constant := 4096;

   subtype Slot is Natural range 0 .. Dim - 1;

   type Feature is record
      Index : Slot := 0;
      Count : Positive := 1;
   end record;

   --  Sorted by Index, each Index once.
   type Counts is array (Positive range <>) of Feature;
   type Counts_Access is access Counts;

   --  The features of a raw message, header and body.
   function Features_Of (Raw : String) return Counts;

   --  "index:count,index:count", and back; Value gives an empty Counts for
   --  text it cannot read.
   function Image (C : Counts) return String;
   function Value (S : String) return Counts;

   type Sample is record
      Data    : Counts_Access;
      Class   : Positive := 1;
      Holdout : Boolean := False;  -- for the confidence, learnt last
   end record;

   type Sample_Array is array (Positive range <>) of Sample;

   type Model is limited private;
   type Model_Access is access Model;

   --  Classes 1 .. Classes; Junk is the junk mailbox's class, 0 for none.
   --  Stopped is asked between steps: the training gives up, null back.
   function Train
     (Samples : Sample_Array; Classes : Positive; Junk : Natural;
      Stopped : not null access function return Boolean)
      return Model_Access;

   function Class_Count (M : Model) return Natural;

   --  The messages of the last training: lessons since are not counted.
   function Trained_Count (M : Model) return Natural;

   function Junk_Class (M : Model) return Natural;

   --  The class of the nearest neuron, and how sure: the share of held-out
   --  messages at about this margin that were right, 0.0 for a message like
   --  none of them (Mail_Verdict.Familiar). Class 0 when the model cannot
   --  tell.
   procedure Classify
     (M : Model; C : Counts; Class : out Natural; Confidence : out Float);

   --  0 .. 100, over 50 when the nearest neuron is junk: 50 + 50 times the
   --  confidence then, 50 - 50 times it otherwise. -1 with no junk class.
   function Junk_Score (M : Model; C : Counts) return Integer;

   --  One message's lesson, Rate 0.0 .. 1.0. Until_Sure > 0.0: again, at
   --  most 20 times, until the nearest neuron is of Class and Classify is
   --  that sure of it, or as sure as it ever is: a correction by hand is
   --  learnt, not only heard.
   procedure Adapt (M : in out Model; C : Counts; Class : Positive;
                    Rate : Float; Until_Sure : Float := 0.0);

   --  Written whole to Path & ".new", then renamed over Path.
   procedure Save (M : Model; Path : String);

   --  null when there is none, it cannot be read or it makes no sense.
   function Load (Path : String) return Model_Access;

   procedure Free (M : in out Model_Access);

   --  The junk score of a raw message by the model in Path, for any task:
   --  the models are kept, read again when their file changes. -1 when there
   --  is no model or no junk class in it.
   function Score_File (Path, Raw : String) return Integer;

   type Data_Array is array (Positive range <>) of Counts_Access;
   type Group_Array is array (Positive range <>) of Natural;

   --  Without labels: the map laid out over Data, its neurons then gathered
   --  into at most Groups groups by spherical k-means on their prototypes,
   --  each weighing as many messages as it is nearest to. A message's group
   --  is its nearest neuron's, 1 for the largest group and so on; all 0
   --  when stopped or with fewer than two messages. Beyond Most messages,
   --  as many spread evenly over Data lay the map out, and every other one
   --  joins the group of the neuron nearest to it.
   function Cluster
     (Data : Data_Array; Groups : Positive;
      Stopped : not null access function return Boolean;
      Most : Positive := Positive'Last) return Group_Array;

   --  The words a group of messages may be named after, each once, lower
   --  case, space-separated: the sender's domain without its top level, the
   --  list's name and the subject's words, numbers and common words left out.
   function Name_Words (Raw : String) return String;

   --  What Train found, for the log.
   function Summary (M : Model) return String;

private

   subtype Float_Array is Mail_Verdict.Float_Array;
   type Float_Access is access Float_Array;
   type Natural_Array is array (Positive range <>) of Natural;
   type Natural_Access is access Natural_Array;

   type Model is limited record
      Neurons    : Natural := 0;
      Classes    : Natural := 0;
      Junk       : Natural := 0;
      Proto      : Float_Access;    -- Neurons * Dim, neuron by neuron
      Norm       : Float_Access;    -- each neuron's length
      Label      : Natural_Access;  -- each neuron's class, 0 for none
      Idf        : Float_Access;    -- Dim
      Edge, Prob : Float_Access;    -- the confidence by margin, Bins of it
      Bins       : Natural := 0;
      Floor      : Float := 0.0;    -- the least cosine of familiar mail
      Trained    : Natural := 0;    -- samples, for Summary
      Right      : Natural := 0;    -- held-out ones classed right
      Held       : Natural := 0;
      Note       : Ada.Strings.Unbounded.Unbounded_String;
   end record;

end Mail_Som;
