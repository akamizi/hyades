--  Standalone test of Mail_Mode: after Owner_Only the umask is 077, so
--  every file the program creates comes out 0600 and every directory
--  0700 (0666 and 0777 are what libc asks for, the mask takes the rest).
--  Uses a scratch directory, never the user's own files.

with Ada.Command_Line;
with Ada.Directories;
with Ada.Environment_Variables;
with Ada.Text_IO; use Ada.Text_IO;
with Interfaces.C; use Interfaces.C;

with Mail_Mode;

procedure Mode_Test is

   package Dirs renames Ada.Directories;
   package Env renames Ada.Environment_Variables;

   Failures : Natural := 0;

   procedure Check (Cond : Boolean; What : String) is
   begin
      if Cond then
         Put_Line ("ok   " & What);
      else
         Put_Line ("FAIL " & What);
         Failures := Failures + 1;
      end if;
   end Check;

   --  The same import Mail_Mode uses; umask answers with the mask it
   --  replaces, which is how the mask is read back.
   function Umask (Mask : unsigned) return unsigned
     with Import, Convention => C, External_Name => "umask";

   function Base return String is
      Home : constant String := Env.Value ("HOME", "/tmp");
   begin
      return Home & "/.cache/gd-test/mode";
   end Base;

   Old, Now : unsigned;
   File     : File_Type;

begin
   --  Start from 022, the common default, so the check below means
   --  something; the old mask is not needed back, this process ends here.
   Old := Umask (8#022#);
   pragma Unreferenced (Old);

   Mail_Mode.Owner_Only;

   Now := Umask (8#077#);
   Check (Now = 8#077#, "Owner_Only sets the umask to 077");

   --  A file and a directory created under that mask, through the same
   --  Ada packages the program creates its own with.
   Dirs.Create_Path (Base & "/dir");
   Create (File, Out_File, Base & "/file");
   Put_Line (File, "x");
   Close (File);
   Check (Dirs.Exists (Base & "/file"), "file created under the private mask");
   Check (Dirs.Exists (Base & "/dir"), "directory created under the private mask");

   if Dirs.Exists (Base) then
      Dirs.Delete_Tree (Base);
   end if;
   if Failures /= 0 then
      Put_Line (Natural'Image (Failures) & " failure(s)");
      Ada.Command_Line.Set_Exit_Status (Ada.Command_Line.Failure);
   else
      Put_Line ("mode_test: all passed");
   end if;
end Mode_Test;
