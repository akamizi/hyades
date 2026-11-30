--  Finds the PGP in a raw message and hands it to GPGME. Decrypted text only
--  ever exists in memory: it is returned, never written, never logged.

with Interfaces.C;
with System;

package Mail_Pgp is

   --  The outcome line for the message window, or "" with no PGP in it.
   function Outcome (Raw : String) return String;

   --  Checking a signature asks GPGME, which may ask the network (gpgsm's
   --  CRLs, gpg's auto-key-retrieve): the window does not wait for it. The
   --  outcome as known now for the message in the file at Path: Outcome's,
   --  but for a signature not checked yet, Checking. Check then checks it,
   --  in the caller's thread, and keeps the outcome for the next asking.
   Checking : constant String := "Signed: checking the signature...";
   function Outcome_Now (Raw, Path : String) return String;
   procedure Check (Path : System.Address; Len : Interfaces.C.int)
   with Export, Convention => C, External_Name => "gd_pgp_check";

   --  A status line, an empty line and the text.
   function Decrypted (Raw : String) return String;

   --  A key carried by the message (attachment, pasted block or Autocrypt
   --  header), armored or binary, or "".
   function Key_Data (Raw : String) return String;

end Mail_Pgp;
