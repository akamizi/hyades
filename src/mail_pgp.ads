--  Finds the PGP in a raw message and hands it to GPGME. Decrypted text only
--  ever exists in memory: it is returned, never written, never logged.

package Mail_Pgp is

   --  The outcome line for the message window, or "" with no PGP in it.
   function Outcome (Raw : String) return String;

   --  A status line, an empty line and the text.
   function Decrypted (Raw : String) return String;

   --  A key carried by the message (attachment, pasted block or Autocrypt
   --  header), armored or binary, or "".
   function Key_Data (Raw : String) return String;

end Mail_Pgp;
