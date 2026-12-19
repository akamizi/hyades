with Ada.Calendar;
with Ada.Directories;
with Ada.Environment_Variables;
with Ada.Text_IO; use Ada.Text_IO;
with GNAT.Calendar.Time_IO;

package body Mail_Log is

   --  One lock for the file: the workers and the interface thread all write
   --  through here, and a File_Type is not safe to share between tasks.
   --  Log never calls into other packages, so the lock cannot deadlock with
   --  theirs.
   protected Log is
      procedure Start (Dir, Path : String);
      procedure Write (Line : String);
   private
      File : File_Type;
   end Log;

   protected body Log is
      procedure Start (Dir, Path : String) is
      begin
         Ada.Directories.Create_Path (Dir);
         if Ada.Directories.Exists (Path) then
            Open (File, Append_File, Path);
         else
            Create (File, Out_File, Path);
         end if;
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
   end Log;

   procedure Start is
      Dir  : constant String :=
        Ada.Environment_Variables.Value ("HOME", "")
        & "/.local/state/Hyades";
      Path : constant String := Dir & "/hyades.log";
   begin
      Log.Start (Dir, Path);
      Write ("---- start");
   end Start;

   procedure Write (Line : String) is
   begin
      Log.Write (Line);
   end Write;

   procedure Write_C (Line : Interfaces.C.Strings.chars_ptr) is
   begin
      Write (Interfaces.C.Strings.Value (Line));
   exception
      when others =>
         null;
   end Write_C;

end Mail_Log;
