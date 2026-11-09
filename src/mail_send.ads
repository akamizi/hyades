--  Send Queued, in a task of its own. It reads the claimed files and carries
--  them over SMTP; every change on the disk stays with the interface thread.

with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Interfaces.C; use Interfaces.C;
with System;

package Mail_Send is

   --  What goes on the wire from a message file: the envelope's sender, its
   --  recipients one per line, the text in CRLF without Bcc and without our
   --  private headers. Error is "" on success.
   procedure Prepare
     (Raw : String; From, Recipients, Wire, Error : out Unbounded_String);

   --  Config, tab-separated: host, port, security (0 plain, 1 STARTTLS, 2 TLS),
   --  user, password. Items: "id<TAB>path" lines.
   procedure Start (Config : System.Address; Config_Len : int;
                    Items  : System.Address; Items_Len : int)
   with Convention => C;

   --  Whole lines: "+<TAB>id" sent, "-<TAB>id<TAB>why" not sent. Running is 0
   --  when the work is over and everything was taken.
   function Poll (Buf : System.Address; Cap : int; Running : out int) return int
   with Convention => C;

   procedure Cancel
   with Convention => C;

end Mail_Send;
