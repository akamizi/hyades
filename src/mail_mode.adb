with Interfaces.C; use Interfaces.C;

package body Mail_Mode is

   function Umask (Mask : unsigned) return unsigned
     with Import, Convention => C, External_Name => "umask";

   procedure Owner_Only is
      Old : unsigned;
   begin
      Old := Umask (8#077#);
      pragma Unreferenced (Old);
   end Owner_Only;

end Mail_Mode;
