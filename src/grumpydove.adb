with Ada.Command_Line;
with Ada.Exceptions;
with GNAT.Exception_Traces;
with GNAT.Traceback.Symbolic;
with Interfaces.C; use Interfaces.C;

with Mail_Boxes;
with Mail_Folders;
with Mail_Log;
with Qt_Bridge;

procedure Grumpydove is
   Result : int;
begin
   GNAT.Exception_Traces.Set_Trace_Decorator
     (GNAT.Traceback.Symbolic.Symbolic_Traceback'Access);
   GNAT.Exception_Traces.Trace_On (GNAT.Exception_Traces.Every_Raise);
   Mail_Log.Start;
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
      Filter    => Mail_Boxes.Filter'Access,
      Last_Id   => Mail_Boxes.Last_Id'Access);
   Ada.Command_Line.Set_Exit_Status (Ada.Command_Line.Exit_Status (Result));
exception
   when Error : others =>
      Mail_Log.Write ("ERR " & Ada.Exceptions.Exception_Information (Error));
      Ada.Command_Line.Set_Exit_Status (Ada.Command_Line.Failure);
end Grumpydove;
