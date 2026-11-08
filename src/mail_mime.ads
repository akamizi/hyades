--  What the message window shows of a raw message: its text and the names of
--  its attachments. The decoding itself is in Mail_Decode.

package Mail_Mime is

   function Readable (Raw : String) return String;

end Mail_Mime;
