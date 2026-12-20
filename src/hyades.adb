with Ada.Calendar;
with Ada.Command_Line;
with Ada.Exceptions;
with GNAT.Exception_Traces;
with GNAT.OS_Lib;
with GNAT.Traceback.Symbolic;
with Interfaces.C; use Interfaces.C;

with Mail_Boxes;
with Mail_Filing;
with Mail_Find;
with Mail_Folders;
with Mail_Carddav;
with Mail_Imap;
with Mail_Import;
with Mail_Junk;
with Mail_Log;
with Mail_Mode;
with Mail_Send;
with Qt_Bridge;
with System;

procedure Hyades is
   Result : int;

   --  The workers were told to stop; one in the middle of a slow server's
   --  answer notices only when the answer comes, minutes later maybe. The
   --  window is gone by now: after five seconds the program leaves without
   --  them. What they write lands whole or not at all (Maildir's tmp/ and a
   --  rename), and what they had not done yet is done at the next start.
   procedure Leave (Code : int) is
      use type Ada.Calendar.Time;
      Deadline : constant Ada.Calendar.Time := Ada.Calendar.Clock + 5.0;
      Buffer   : String (1 .. 64 * 1024);
      Busy     : Boolean;

      type Poll_Fn is access function
        (Buf : System.Address; Cap : int; Running : out int) return int
      with Convention => C;

      function Running (Poll : Poll_Fn) return Boolean is
         Now  : int;
         Read : int;
      begin
         Read := Poll (Buffer'Address, Buffer'Length, Now);
         pragma Unreferenced (Read);
         return Now /= 0;
      end Running;
   begin
      loop
         Busy := Running (Mail_Imap.Poll'Access)
           or else Running (Mail_Import.Poll'Access)
           or else Running (Mail_Junk.Poll'Access)
           or else Running (Mail_Filing.Poll'Access)
           or else Running (Mail_Carddav.Poll'Access)
           or else Running (Mail_Find.Poll'Access)
           or else Running (Mail_Send.Poll'Access);
         exit when not Busy or else Ada.Calendar.Clock > Deadline;
         delay 0.1;
      end loop;
      if Busy then
         Mail_Log.Write ("exit: a worker still busy after 5 s, left behind");
         GNAT.OS_Lib.OS_Exit (Integer (Code));
      end if;
   end Leave;
   function Single_Instance return int
   with Import, Convention => C, External_Name => "gd_single_instance";
   procedure Already_Open
   with Import, Convention => C, External_Name => "gd_already_open";
begin
   --  Before anything creates a file: everything from here on is
   --  owner-only, files 0600 and directories 0700, subprocesses included.
   Mail_Mode.Owner_Only;
   GNAT.Exception_Traces.Set_Trace_Decorator
     (GNAT.Traceback.Symbolic.Symbolic_Traceback'Access);
   GNAT.Exception_Traces.Trace_On (GNAT.Exception_Traces.Every_Raise);
   Mail_Log.Start;
   if Single_Instance = 0 then
      Mail_Log.Write ("another Hyades is open: this one leaves");
      Already_Open;
      return;
   end if;
   Mail_Folders.Scan;
   Result := Qt_Bridge.Run
     (Folder    => Mail_Folders.Folder_At'Access,
      Open      => Mail_Boxes.Open'Access,
      Cell      => Mail_Boxes.Cell'Access,
      Message   => Mail_Boxes.Message_Body'Access,
      Sort      => Mail_Boxes.Sort'Access,
      Mark_Read => Mail_Boxes.Mark_Read'Access,
      Id_Of     => Mail_Boxes.Id_Of'Access,
      Row_Of    => Mail_Boxes.Row_Of'Access,
      Move      => Mail_Boxes.Move'Access,
      Commit    => Mail_Boxes.Commit'Access,
      Empty     => Mail_Boxes.Empty'Access,
      Log       => Mail_Log.Write_C'Access,
      Priority  => Mail_Boxes.Set_Priority'Access,
      Label     => Mail_Boxes.Set_Label'Access,
      Decrypt   => Mail_Boxes.Decrypt'Access,
      Sender    => Mail_Boxes.Sender'Access,
      Key_Of    => Mail_Boxes.Key_Of'Access,
      Header    => Mail_Boxes.Header_Of'Access,
      Plain     => Mail_Boxes.Plain_Of'Access,
      Sheet     => Mail_Boxes.Sheet_Of'Access,
      Compose   => Mail_Boxes.Compose'Access,
      Last_Id   => Mail_Boxes.Last_Id'Access,
      Find_Start  => Mail_Find.Start'Access,
      Find_Poll   => Mail_Find.Poll'Access,
      Find_Cancel => Mail_Find.Cancel'Access,
      Id_Named    => Mail_Boxes.Id_Named'Access,
      Claim       => Mail_Boxes.Claim_Queued'Access,
      Send_Done   => Mail_Boxes.Send_Done'Access,
      Send_Start  => Mail_Send.Start'Access,
      Send_Poll   => Mail_Send.Poll'Access,
      Imap_Start  => Mail_Imap.Start'Access,
      Imap_Poll   => Mail_Imap.Poll'Access,
      Absorb      => Mail_Boxes.Absorb'Access,
      Rescan      => Mail_Folders.Rescan'Access,
      Shown_At    => Mail_Folders.Shown_At'Access,
      Can_Hold    => Mail_Folders.Can_Hold'Access,
      Make_Folder => Mail_Folders.Make_Folder'Access,
      Can_Change  => Mail_Folders.Can_Change'Access,
      Change      => Mail_Folders.Change_Folder'Access,
      Forget      => Mail_Boxes.Forget'Access,
      Has_Box     => Mail_Folders.Has_Box'Access,
      Place       => Mail_Folders.Place'Access,
      Imap_Create => Mail_Imap.Create'Access,
      Book_Start  => Mail_Carddav.Start'Access,
      Book_Poll   => Mail_Carddav.Poll'Access,
      Book_List   => Mail_Carddav.List'Access,
      Queue_Sent  => Mail_Boxes.Queue_Sent'Access,
      Html        => Mail_Boxes.Html_Of'Access,
      Images      => Mail_Boxes.Images_Of'Access,
      Attachments => Mail_Boxes.Attachments_Of'Access,
      Path        => Mail_Boxes.Path_Of'Access,
      Unread      => Mail_Boxes.Unread'Access,
      Status      => Mail_Boxes.Set_Status'Access,
      Send_At     => Mail_Boxes.Set_Send_At'Access,
      Due         => Mail_Boxes.Due_Queued'Access,
      Purge       => Mail_Boxes.Purge'Access,
      Set_Trash   => Mail_Boxes.Set_Trash'Access,
      Star        => Mail_Boxes.Set_Starred'Access);
   Mail_Log.Write ("---- exit");
   Mail_Imap.Cancel;
   Mail_Import.Cancel;
   Mail_Junk.Cancel;
   Mail_Filing.Cancel;
   Mail_Carddav.Cancel;
   Mail_Find.Cancel;
   Mail_Send.Cancel;
   Ada.Command_Line.Set_Exit_Status (Ada.Command_Line.Exit_Status (Result));
   Leave (Result);
exception
   when Error : others =>
      Mail_Find.Cancel;
      Mail_Send.Cancel;
      Mail_Imap.Cancel;
      Mail_Import.Cancel;
      Mail_Junk.Cancel;
      Mail_Filing.Cancel;
      Mail_Carddav.Cancel;
      Mail_Log.Write ("ERR " & Ada.Exceptions.Exception_Information (Error));
      Ada.Command_Line.Set_Exit_Status (Ada.Command_Line.Failure);
end Hyades;
