--  What the message window shows of a raw message: its text and the names of
--  its attachments. The decoding itself is in Mail_Decode.

package Mail_Mime is

   function Readable (Raw : String) return String;

   --  The text of the message alone, without the attachments' names.
   function Plain_Text (Raw : String) return String;

   --  The first text/html part as UTF-8, or "".
   function Html_Text (Raw : String) return String;

   --  The images a message carries for its HTML, the ones with a Content-ID
   --  that cid: URLs name: each as the Content-ID without its angle
   --  brackets, NUL, the length in decimal, NUL, the bytes. At most 50
   --  images and 16 MB, the rest left out.
   function Inline_Images (Raw : String) return String;

   --  The attached files, to be saved: each as its name (UTF-8, as the
   --  sender gave it: the caller makes it safe), NUL, the length, NUL, the
   --  bytes. At most 200.
   function Attachments (Raw : String) return String;

   --  The content of a single part, its transfer encoding undone.
   function Part_Body (Part : String) return String;

   --  The content of the first application/pgp-keys part, or "".
   function Attached_Key (Raw : String) return String;

   function From_Base64 (S : String) return String;

end Mail_Mime;
