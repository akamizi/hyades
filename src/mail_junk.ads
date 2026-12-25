--  Junk mail by the account's Kohonen map (Mail_Som, trained by
--  Mail_Filing), whose classes include the account's junk mailbox. A message
--  is scored as it arrives from the server: an X-GrumpyDove-Junk header,
--  0 .. 100, over 50 when the map takes it for junk, is written on top of
--  our copy, and the interface moves it by the user's threshold.

package Mail_Junk is

   Header : constant String := "X-GrumpyDove-Junk";

   --  Copies the message in From to Into with an X-GrumpyDove-Junk header,
   --  by the map of the account whose In is In_Path. False, and nothing in
   --  Into, when there is no map yet, no junk in it, or a failure.
   function Score (In_Path, From, Into : String) return Boolean;

   --  What a message is known by while it moves: its Message-ID and a digest
   --  of the features the map sees in it. The sender chooses the Message-ID,
   --  so it alone would let one message pass for another; the features do
   --  not change with the junk score. Mail_Filing learns by it.
   function Key_Of (Path : String) return String;

end Mail_Junk;
