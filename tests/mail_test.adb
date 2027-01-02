--  One action of the mail code per run, for tests/mail_test.py, which sets
--  HYADES_MAIL and looks at what is left on the disk and on its server.
--    check <port> <times>  Check Mail of the personality Acc on localhost
--    seen <file>           marked read here; so starred and unstarred
--    move <file> <goal>    moved here to the Maildir <goal>
--    copy <mailbox> <file> put here, to go up to the server
--    open                  what the message window asks of each first message
--    sheet <file> <kind>   draft, sent or received: the sheet it opens as
--    redirect <file>       the recipients once redirected to friend@x.it
--    from <value>          who a From header names, and the address in it
--    date <value>...       the minutes of each Date header, one per line
--    outcome <file>        the line on the message's signature
--    decrypt <file>        the same for an encrypted one, and its text
--    send <port> <file>    sent through the JMAP server on localhost
--    roles                 each mailbox of Acc with a role on its server
--    sent <text>           Text queued for the Sent mailbox of Acc
--    filing <file>...      the mail of Acc learnt, then these messages of
--                          its In filed: into Alpha, Beta or Gamma;
--                          their numbers come first; the mail of
--                          Bcc, if there is any, is learnt too
--    reorganize <n> <run>  the mail of Alpha, Beta and Gamma in n groups

with Ada.Command_Line;      use Ada.Command_Line;
with Ada.Directories;
with Ada.Environment_Variables;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.Text_IO;           use Ada.Text_IO;
with GNAT.OS_Lib;
with Interfaces.C;          use Interfaces.C;

with Mail_Boxes;
with Mail_Compose;
with Mail_Filing;
with Mail_Folders;
with Mail_Header;
with Mail_Imap;
with Mail_Pending;
with Mail_Pgp;
with Mail_Send;
with Mail_Text;

procedure Mail_Test is

   LF  : constant Character := Character'Val (10);
   Tab : constant Character := Character'Val (9);

   type Text is access String;

   function Contents (Path : String) return Text is
      use GNAT.OS_Lib;
      Fd     : constant File_Descriptor := Open_Read (Path, Binary);
      Result : constant Text := new String (1 .. Natural (File_Length (Fd)));
   begin
      if Read (Fd, Result.all'Address, Result'Length) /= Result'Length then
         raise Program_Error with "cannot read " & Path;
      end if;
      Close (Fd);
      return Result;
   end Contents;

   procedure Check (Port : String) is
      Personality : aliased constant String :=
        "Acc" & Tab & "localhost" & Tab & Port & Tab & "2" & Tab & "0" & Tab
        & "u" & Tab & "p";
      Buffer  : aliased String (1 .. 65536);
      Running : int := 1;
      N       : int;
   begin
      Mail_Imap.Start (Personality'Address, Personality'Length);
      loop
         N := Mail_Imap.Poll (Buffer'Address, Buffer'Length, Running);
         Put (Buffer (1 .. Natural (N)));
         exit when Running = 0 and then N = 0;
         delay 0.01;
      end loop;
   end Check;

   procedure Open is
      Buffer : constant Text := new String (1 .. 64 * 1024 * 1024);
      Name   : aliased String (1 .. 200);
      Depth  : int;
      Total  : long;
      Folder : int := 0;
   begin
      while Mail_Folders.Folder_At (Folder, Depth, Name'Address, 200) > 0 loop
         if Mail_Boxes.Open (Folder, Total) > 0 then
            Put_Line
              ("attachments"
               & Mail_Boxes.Attachments_Of
                   (Folder, 1, Buffer.all'Address, Buffer'Length)'Image
               & " plain"
               & Mail_Boxes.Plain_Of
                   (Folder, 1, Buffer.all'Address, Buffer'Length)'Image);
         end if;
         Folder := Folder + 1;
      end loop;
   end Open;

   procedure Redirect (Origin : String) is
      Message, From, Recipients, Wire, Error : Unbounded_String;
   begin
      Mail_Compose.Build
        ("To: friend@x.it" & LF & "From: a@x.it" & LF & "Subject: s" & LF & LF,
         "", True, Mail_Compose.Redirect, Origin, False, False, Message, Error);
      if Length (Error) = 0 then
         Mail_Send.Prepare (To_String (Message), From, Recipients, Wire, Error);
      end if;
      Put_Line (To_String (Recipients) & To_String (Error));
   end Redirect;

   procedure Send (Port, Path : String) is
      Config  : aliased constant String :=
        "https://localhost:" & Port & "/session" & Tab & Port & Tab & "3" & Tab
        & "u" & Tab & "p";
      Items   : aliased constant String := "1" & Tab & Path & LF;
      Buffer  : aliased String (1 .. 65536);
      Running : int := 1;
      N       : int;
   begin
      Mail_Send.Start (Config'Address, Config'Length,
                       Items'Address, Items'Length);
      loop
         N := Mail_Send.Poll (Buffer'Address, Buffer'Length, Running);
         Put (Buffer (1 .. Natural (N)));
         exit when Running = 0 and then N = 0;
         delay 0.01;
      end loop;
   end Send;

   --  Plan: the groups and the run's name, or "" to file.
   procedure Filing (Plan : String := "") is
      function Number (Mailbox : String; Account : String := "Acc") return String is
         Path : constant String :=
           Ada.Environment_Variables.Value ("HYADES_MAIL")
           & "/" & Account & "/" & Mailbox;
      begin
         for I in int range 0 .. 100 loop
            if Mail_Folders.Path_Of (I) = Path then
               declare
                  Image : constant String := I'Image;
               begin
                  return Image (2 .. Image'Last);
               end;
            end if;
         end loop;
         raise Program_Error with "no mailbox " & Path;
      end Number;

      Config  : Unbounded_String;
      Buffer  : aliased String (1 .. 65536);
      Running : int := 1;
      N       : int;

      procedure Learn (Account : String) is
      begin
         Append (Config, "A" & LF
                 & "F" & Tab & Number ("Alpha", Account) & LF
                 & "F" & Tab & Number ("Beta", Account) & LF
                 & "F" & Tab & Number ("Gamma", Account) & LF
                 & "I" & Tab & Number ("INBOX", Account) & LF);
         if Plan = "" then
            Append (Config, "J" & Tab & Number ("Junk", Account) & LF);
         end if;
      end Learn;
   begin
      Append (Config, (if Plan = "" then "M" & Tab & "1" & LF
                       else "R" & Tab & Plan & LF));
      if Ada.Directories.Exists
        (Ada.Environment_Variables.Value ("HYADES_MAIL") & "/Bcc")
      then
         Learn ("Bcc");
      end if;
      Learn ("Acc");
      for K in 2 .. (if Plan = "" then Argument_Count else 1) loop
         Append (Config, "C" & Tab & Number ("INBOX") & Tab & K'Image & Tab
                 & Argument (K) & LF);
      end loop;
      declare
         Request : aliased constant String := To_String (Config);
      begin
         Mail_Filing.Start (Request'Address, Request'Length);
      end;
      Put_Line ("Alpha " & Number ("Alpha"));
      Put_Line ("Beta " & Number ("Beta"));
      Put_Line ("Gamma " & Number ("Gamma"));
      loop
         N := Mail_Filing.Poll (Buffer'Address, Buffer'Length, Running);
         Put (Buffer (1 .. Natural (N)));
         exit when Running = 0 and then N = 0;
         delay 0.01;
      end loop;
   end Filing;

   procedure Roles is
      Prefix : constant String :=
        Ada.Environment_Variables.Value ("HYADES_MAIL") & "/Acc/";
      Names  : constant array (int range 1 .. 4) of Unbounded_String :=
        [To_Unbounded_String ("sent"), To_Unbounded_String ("junk"),
         To_Unbounded_String ("trash"), To_Unbounded_String ("apart")];
   begin
      for I in int range 0 .. 100 loop
         declare
            Path : constant String := Mail_Folders.Path_Of (I);
            Role : constant int := Mail_Folders.Role_Of (I);
         begin
            if Role /= 0 then
               Put_Line (Path (Path'First + Prefix'Length .. Path'Last) & " "
                         & To_String (Names (Role)));
            end if;
         end;
      end loop;
   end Roles;

   procedure Date (Value : String) is
      Minutes : Long_Long_Integer;
      Text    : String (1 .. 40);
      Last    : Natural;
   begin
      Mail_Text.Parse_Date (Value, Minutes, Text, Last);
      Put_Line (Minutes'Image);
   end Date;

   Action : constant String := Argument (1);
begin
   Mail_Folders.Scan;
   if Action = "check" then
      for Time in 1 .. Positive'Value (Argument (3)) loop
         Check (Argument (2));
      end loop;
   elsif Action = "seen" then
      Mail_Pending.Note_Seen (Argument (2), True);
   elsif Action = "starred" or else Action = "unstarred" then
      Mail_Pending.Note_Starred (Argument (2), Action = "starred");
   elsif Action = "move" then
      Mail_Pending.Note_Move (Argument (2), Argument (3));
   elsif Action = "copy" then
      Mail_Pending.Note_Copy (Argument (2), Argument (3));
   elsif Action = "open" then
      Open;
   elsif Action = "sheet" then
      declare
         Raw  : constant Text := Contents (Argument (2));
         Kind : constant String := Argument (3);
      begin
         Put (if Kind = "draft" then Mail_Compose.Sheet_Of (Raw.all)
              elsif Kind = "sent" then Mail_Compose.Sheet_Of_Sent (Raw.all)
              else Mail_Compose.Sheet_Of_Received (Raw.all));
      end;
   elsif Action = "redirect" then
      Redirect (Contents (Argument (2)).all);
   elsif Action = "from" then
      Put_Line (Mail_Header.Who (Argument (2)));
      Put_Line (Mail_Header.Address (Argument (2)));
   elsif Action = "date" then
      for I in 2 .. Argument_Count loop
         Date (Argument (I));
      end loop;
   elsif Action = "outcome" then
      Put_Line (Mail_Pgp.Outcome (Contents (Argument (2)).all));
   elsif Action = "decrypt" then
      Put_Line (Mail_Pgp.Decrypted (Contents (Argument (2)).all));
   elsif Action = "filing" then
      Filing;
   elsif Action = "reorganize" then
      Filing (Plan => Argument (2) & Tab & Argument (3));
   elsif Action = "roles" then
      Roles;
   elsif Action = "send" then
      Send (Argument (2), Argument (3));
   elsif Action = "sent" then
      begin
         Mail_Imap.Queue_Sent ("Acc", Argument (2), "one");
         Put_Line ("kept");
      exception
         when Program_Error =>
            Put_Line ("not kept");
      end;
   else
      raise Program_Error with "no such action: " & Action;
   end if;
end Mail_Test;
