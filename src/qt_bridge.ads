with Interfaces.C; use Interfaces.C;
with Interfaces.C.Strings;
with System;

package Qt_Bridge is

   type Folder_Fn is access function
     (Index : int; Depth : out int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   type Open_Fn is access function (Folder : int; Total_K : out long) return int
   with Convention => C;

   type Cell_Fn is access function
     (Folder, Row, Column : int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   type Body_Fn is access function
     (Folder, Row : int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   type Sort_Fn is access procedure (Folder, Column, Descending : int)
   with Convention => C;

   type Read_Fn is access procedure (Folder, Row, Read : int)
   with Convention => C;

   type Set_Fn is access procedure (Folder, Row, Value : int)
   with Convention => C;

   type Text_Fn is access function
     (Folder, Id : int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   type Header_Fn is access function
     (Folder, Id : int; Name, Buf : System.Address; Cap : int) return int
   with Convention => C;

   type Compose_Fn is access function
     (Out_Box : int; Sheet : System.Address; Len : int;
      Html : System.Address; Html_Len : int;
      Queue, Encrypt, Sign, Kind, Origin_Folder, Origin_Id, Draft : int;
      Status  : System.Address; Cap : int) return int
   with Convention => C;

   type Last_Id_Fn is access function (Folder : int) return int
   with Convention => C;

   type Move_Fn is access function (Folder, Id, Target : int) return int
   with Convention => C;

   type Commit_Fn is access procedure (Folder : int)
   with Convention => C;

   type Empty_Fn is access function (Folder : int) return int
   with Convention => C;

   type Log_Fn is access procedure (Line : Interfaces.C.Strings.chars_ptr)
   with Convention => C;

   type Id_Of_Fn is access function (Folder, Row : int) return int
   with Convention => C;

   type Row_Of_Fn is access function (Folder, Id : int) return int
   with Convention => C;

   type Find_Start_Fn is access procedure (Query : System.Address; Len : int)
   with Convention => C;

   type Find_Poll_Fn is access function
     (Buf : System.Address; Cap : int; Running : out int) return int
   with Convention => C;

   type Find_Cancel_Fn is access procedure
   with Convention => C;

   type Id_Named_Fn is access function
     (Folder : int; Name : System.Address; Len : int) return int
   with Convention => C;

   type Claim_Fn is access function
     (Folder : int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   type Can_Hold_Fn is access function (Folder : int) return int
   with Convention => C;

   type Make_Folder_Fn is access function
     (Parent : int; Name : System.Address; Length, Mailbox : int) return int
   with Convention => C;

   type Place_Fn is access function
     (Folder : int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   type Queue_Sent_Fn is access function
     (Folder, Id : int; Persona : System.Address; Len : int) return int
   with Convention => C;

   type Rescan_Fn is access function return int
   with Convention => C;

   type Shown_At_Fn is access function (Position : int) return int
   with Convention => C;

   type Absorb_Fn is access function (Folder : int) return int
   with Convention => C;

   type Send_Done_Fn is access procedure (Folder, Id, Sent : int)
   with Convention => C;

   type Send_Start_Fn is access procedure
     (Config : System.Address; Config_Len : int;
      Items  : System.Address; Items_Len : int)
   with Convention => C;

   type Set_Trash_Fn is access procedure (Folder, Mark_Read : int)
   with Convention => C;

   function Run
     (Folder    : Folder_Fn;
      Open      : Open_Fn;
      Cell      : Cell_Fn;
      Message   : Body_Fn;
      Sort      : Sort_Fn;
      Mark_Read : Read_Fn;
      Id_Of     : Id_Of_Fn;
      Row_Of    : Row_Of_Fn;
      Move      : Move_Fn;
      Commit    : Commit_Fn;
      Empty     : Empty_Fn;
      Log       : Log_Fn;
      Priority  : Set_Fn;
      Label     : Set_Fn;
      Decrypt   : Text_Fn;
      Sender    : Text_Fn;
      Key_Of    : Text_Fn;
      Header    : Header_Fn;
      Plain     : Text_Fn;
      Sheet     : Text_Fn;
      Compose   : Compose_Fn;
      Last_Id   : Last_Id_Fn;
      Find_Start  : Find_Start_Fn;
      Find_Poll   : Find_Poll_Fn;
      Find_Cancel : Find_Cancel_Fn;
      Id_Named    : Id_Named_Fn;
      Claim       : Claim_Fn;
      Send_Done   : Send_Done_Fn;
      Send_Start  : Send_Start_Fn;
      Send_Poll   : Find_Poll_Fn;
      Imap_Start  : Find_Start_Fn;
      Imap_Poll   : Find_Poll_Fn;
      Absorb      : Absorb_Fn;
      Rescan      : Rescan_Fn;
      Shown_At    : Shown_At_Fn;
      Can_Hold    : Can_Hold_Fn;
      Make_Folder : Make_Folder_Fn;
      Can_Change  : Can_Hold_Fn;
      Change      : Make_Folder_Fn;
      Forget      : Can_Hold_Fn;
      Has_Box     : Can_Hold_Fn;
      Role_Of     : Can_Hold_Fn;
      Place       : Place_Fn;
      Imap_Create : Find_Start_Fn;
      Book_Start  : Find_Start_Fn;
      Book_Poll   : Find_Poll_Fn;
      Book_List   : Place_Fn;
      Queue_Sent  : Queue_Sent_Fn;
      Html        : Text_Fn;
      Images      : Text_Fn;
      Attachments : Text_Fn;
      Path        : Text_Fn;
      Unread      : Can_Hold_Fn;
      Status      : Set_Fn;
      Send_At     : Set_Fn;
      Due         : Place_Fn;
      Purge       : Row_Of_Fn;
      Set_Trash   : Set_Trash_Fn;
      Star        : Set_Fn) return int
   with Import, Convention => C, External_Name => "gd_run";

end Qt_Bridge;
