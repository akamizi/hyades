with Ada.Characters.Handling;
with Ada.Strings.UTF_Encoding.Wide_Wide_Strings;
with Ada.Strings.Wide_Wide_Fixed;
with Ada.Wide_Wide_Characters.Handling;

package body Mail_Names is

   package UTF renames Ada.Strings.UTF_Encoding.Wide_Wide_Strings;
   package Letters renames Ada.Wide_Wide_Characters.Handling;

   Most_Bytes : constant := 40;

   function UTF_8 (S : Wide_Wide_String) return String is (UTF.Encode (S));

   function Readable (S : String) return Boolean is
   begin
      return UTF.Decode (S)'Length <= S'Length;
   exception
      when Ada.Strings.UTF_Encoding.Encoding_Error =>
         return False;
   end Readable;

   function Lower (S : String) return String is
   begin
      return UTF_8 (Letters.To_Lower (UTF.Decode (S)));
   exception
      when Ada.Strings.UTF_Encoding.Encoding_Error =>
         return R : String := S do
            for C of R loop
               if C in 'A' .. 'Z' then
                  C := Ada.Characters.Handling.To_Lower (C);
               end if;
            end loop;
         end return;
   end Lower;

   function Box_Name (Words : String) return String is
      All_Of : constant Wide_Wide_String :=
        (if Readable (Words) then UTF.Decode (Words) else "");
      Kept   : Wide_Wide_String (1 .. All_Of'Length);
      Last   : Natural := 0;
   begin
      for C of All_Of loop
         --  A mark is an accent written after its letter.
         if Letters.Is_Alphanumeric (C) or else Letters.Is_Mark (C)
           or else C in ' ' | '-' | '_'
         then
            Last := Last + 1;
            Kept (Last) := C;
         end if;
      end loop;
      declare
         use Ada.Strings;
         S   : Wide_Wide_String :=
           Wide_Wide_Fixed.Trim (Kept (1 .. Last), Both);
         Fit : Natural := S'Last;
      begin
         if S'Length = 0 then
            return "";
         end if;
         S (S'First) := Letters.To_Upper (S (S'First));
         while UTF_8 (S (S'First .. Fit))'Length > Most_Bytes loop
            Fit := Fit - 1;
         end loop;
         return UTF_8 (Wide_Wide_Fixed.Trim (S (S'First .. Fit), Right));
      end;
   end Box_Name;

end Mail_Names;
