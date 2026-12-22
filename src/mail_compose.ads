--  Turns the sheet of a composition window into an RFC 5322 message, with
--  PGP/MIME when asked. The input is the user's own.

with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;

package Mail_Compose is

   type Origin_Kind is (None, Reply, Forward, Redirect);

   --  Message is the file's content; Error is "" on success. A draft keeps
   --  the attachments' paths in a private header, and is refused encryption.
   --  Html, unless empty, is the body styled: sent with the sheet's text as
   --  multipart/alternative, or alone if the options say html=only.
   procedure Build
     (Sheet   : String; Html : String; Queue : Boolean; Kind : Origin_Kind;
      Origin  : String;
      Encrypt : Boolean; Sign : Boolean;
      Message : out Unbounded_String; Error : out Unbounded_String);

   --  The sheet's private options line, X-GrumpyDove-Options: key=value; ...
   --  (priority 1-5, qp 0/1, fcc 0/1), asks for a copy of the reply in its
   --  original's mailbox once sent.
   function Wants_Fcc (Sheet : String) return Boolean;

   --  The sheet of a saved draft or queued message.
   function Sheet_Of (Raw : String) return String;

   --  The sheet to send a message again: one sent from here, or one that
   --  came from others. Neither names files to attach, as a draft does: the
   --  header that lists them is anybody's to write in a received message,
   --  and would have files of this disk sent out. Nor is a received Bcc kept.
   function Sheet_Of_Sent (Raw : String) return String;
   function Sheet_Of_Received (Raw : String) return String;

end Mail_Compose;
