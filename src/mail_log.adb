with Ada.Calendar;
with Ada.Directories;
with Ada.Environment_Variables;
with Ada.Text_IO; use Ada.Text_IO;
with GNAT.Calendar.Time_IO;

package body Mail_Log is

   File : File_Type;

   procedure Start is
      Dir  : constant String :=
        Ada.Environment_Variables.Value ("HOME", "")
        & "/.local/state/GrumpyDove";
      Path : constant String := Dir & "/grumpydove.log";
   begin
      Ada.Directories.Create_Path (Dir);
      if Ada.Directories.Exists (Path) then
         Open (File, Append_File, Path);
      else
         Create (File, Out_File, Path);
      end if;
      Write ("---- start");
   exception
      when others =>
         Put_Line (Standard_Error, "ERR log: cannot open " & Path);
   end Start;

   procedure Write (Line : String) is
   begin
      if Is_Open (File) then
         Put_Line
           (File,
            GNAT.Calendar.Time_IO.Image (Ada.Calendar.Clock, "%Y-%m-%d %H:%M:%S ")
            & Line);
         Flush (File);
      end if;
      if Line'Length >= 3 and then Line (Line'First .. Line'First + 2) = "ERR"
      then
         Put_Line (Standard_Error, Line);
      end if;
   exception
      when others =>
         Put_Line (Standard_Error, "ERR log: cannot write");
   end Write;

   procedure Write_C (Line : Interfaces.C.Strings.chars_ptr) is
   begin
      Write (Interfaces.C.Strings.Value (Line));
   exception
      when others =>
         null;
   end Write_C;

end Mail_Log;
