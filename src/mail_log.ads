--  One line per event, flushed at once, so a failure leaves its trace:
--  ~/.local/state/GrumpyDove/grumpydove.log

with Interfaces.C.Strings;

package Mail_Log is

   procedure Start;

   --  Failing to log is reported on standard error and never raises.
   procedure Write (Line : String);

   procedure Write_C (Line : Interfaces.C.Strings.chars_ptr)
   with Convention => C;

end Mail_Log;
