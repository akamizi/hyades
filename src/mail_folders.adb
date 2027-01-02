with Ada.Characters.Handling;
with Ada.Containers.Indefinite_Vectors;
with Ada.Containers.Vectors;
with Ada.Directories;
with Ada.Environment_Variables;
with Ada.Exceptions;
with Ada.Strings.Fixed;

with Mail_Log;

package body Mail_Folders is

   use type System.Address;

   package Dirs renames Ada.Directories;
   package Env renames Ada.Environment_Variables;

   type Folder is record
      Name  : Unbounded_String;
      Path  : Unbounded_String;  -- "" when it holds only other folders
      Depth : Natural;
      Key   : Unbounded_String;  -- its directory: what makes it the same folder
   end record;

   package Folder_Vectors is new Ada.Containers.Indefinite_Vectors
     (Positive, Folder);
   package Name_Vectors is new Ada.Containers.Indefinite_Vectors
     (Positive, String);

   package Index_Vectors is new Ada.Containers.Vectors (Positive, Positive);

   Walked : Folder_Vectors.Vector;  -- only while the interface thread scans

   --  Find's task asks for paths while a Check Mail may be ending.
   protected Store is
      procedure Install (Scan : Folder_Vectors.Vector; Added : out Natural);
      function Has (Index : Natural) return Boolean;
      function Item (Index : Natural) return Folder;
      function At_Position (Position : Natural) return Integer;
   private
      Found : Folder_Vectors.Vector;
      Order : Index_Vectors.Vector;
   end Store;

   protected body Store is
      procedure Install (Scan : Folder_Vectors.Vector; Added : out Natural) is
      begin
         Added := 0;
         Order.Clear;
         for E of Scan loop
            declare
               Index : Natural := 0;
            begin
               for I in 1 .. Natural (Found.Length) loop
                  if Found (I).Key = E.Key then
                     Index := I;
                     exit;
                  end if;
               end loop;
               if Index = 0 then
                  Found.Append (E);
                  Index := Natural (Found.Length);
                  Added := Added + 1;
               else
                  Found.Replace_Element (Index, E);
               end if;
               Order.Append (Index);
            end;
         end loop;
         --  A folder no longer there keeps its number and leads nowhere.
         for I in 1 .. Natural (Found.Length) loop
            if not Order.Contains (I) then
               declare
                  Old : Folder := Found (I);
               begin
                  Old.Path := Null_Unbounded_String;
                  Found.Replace_Element (I, Old);
               end;
            end if;
         end loop;
      end Install;

      function Has (Index : Natural) return Boolean is
        (Index < Natural (Found.Length));

      function Item (Index : Natural) return Folder is
        (Found (Index + 1));

      function At_Position (Position : Natural) return Integer is
        (if Position < Natural (Order.Length)
         then Order (Position + 1) - 1 else -1);
   end Store;

   procedure Report (What : String) is
   begin
      Mail_Log.Write ("ERR folders: " & What);
   end Report;

   --  One Unicode code point as UTF-8.
   function UTF_8 (Code : Natural) return String is
      function B (Value : Natural) return Character is (Character'Val (Value));
   begin
      if Code < 16#80# then
         return [1 => B (Code)];
      elsif Code < 16#800# then
         return [B (16#C0# + Code / 64), B (16#80# + Code mod 64)];
      elsif Code < 16#1_0000# then
         return [B (16#E0# + Code / 4096),
                 B (16#80# + Code / 64 mod 64),
                 B (16#80# + Code mod 64)];
      else
         return [B (16#F0# + Code / 262_144),
                 B (16#80# + Code / 4096 mod 64),
                 B (16#80# + Code / 64 mod 64),
                 B (16#80# + Code mod 64)];
      end if;
   end UTF_8;

   function Sextet (C : Character) return Integer is
     (case C is
         when 'A' .. 'Z' => Character'Pos (C) - Character'Pos ('A'),
         when 'a' .. 'z' => Character'Pos (C) - Character'Pos ('a') + 26,
         when '0' .. '9' => Character'Pos (C) - Character'Pos ('0') + 52,
         when '+'        => 62,
         when ','        => 63,
         when others     => -1);

   --  IMAP's modified UTF-7 (RFC 3501, 5.1.3). A malformed name is returned
   --  as it stands.
   function Decoded (Name : String) return String is
      Result : Unbounded_String;
      I      : Natural := Name'First;
   begin
      while I <= Name'Last loop
         if Name (I) /= '&' then
            Append (Result, Name (I));
            I := I + 1;
         elsif I < Name'Last and then Name (I + 1) = '-' then
            Append (Result, '&');
            I := I + 2;
         else
            I := I + 1;
            declare
               Bits      : Natural := 0;
               Bit_Count : Natural := 0;
               High      : Natural := 0;
            begin
               loop
                  if I > Name'Last then
                     return Name;
                  end if;
                  exit when Name (I) = '-';
                  if Sextet (Name (I)) < 0 then
                     return Name;
                  end if;
                  Bits := Bits * 64 + Sextet (Name (I));
                  Bit_Count := Bit_Count + 6;
                  I := I + 1;
                  if Bit_Count >= 16 then
                     Bit_Count := Bit_Count - 16;
                     declare
                        Unit : constant Natural := Bits / 2 ** Bit_Count;
                     begin
                        Bits := Bits mod 2 ** Bit_Count;
                        if Unit in 16#D800# .. 16#DBFF# then
                           High := Unit;
                        elsif Unit in 16#DC00# .. 16#DFFF# then
                           if High = 0 then
                              return Name;
                           end if;
                           Append
                             (Result,
                              UTF_8 (16#1_0000# + (High - 16#D800#) * 1024
                                     + (Unit - 16#DC00#)));
                           High := 0;
                        else
                           Append (Result, UTF_8 (Unit));
                        end if;
                     end;
                  end if;
               end loop;
            end;
            I := I + 1;
         end if;
      end loop;
      return To_String (Result);
   end Decoded;

   function Ends_With (S, Tail : String) return Boolean is
     (S'Length >= Tail'Length
      and then S (S'Last - Tail'Length + 1 .. S'Last) = Tail);

   function Stem (Name : String) return String is
     (if Ends_With (Name, ".sbd")
      then Name (Name'First .. Name'Last - 4) else Name);

   --  At the top level the standard mailboxes come first, as in Eudora.
   function Rank (Name : String; Special : Boolean) return Natural is
     (if not Special then 4
      elsif Name = "INBOX" then 0
      elsif Name = "Sent" then 1
      elsif Name = "Junk" then 2
      elsif Name = "Trash" then 3
      else 4);

   function Before (Left, Right : String) return Boolean is
      use Ada.Characters.Handling;
   begin
      return To_Lower (Stem (Left)) < To_Lower (Stem (Right));
   end Before;

   package Name_Sorting is new Name_Vectors.Generic_Sorting ("<" => Before);

   function Shown (Name : String; Special : Boolean) return String is
     (if not Special then Decoded (Name)
      elsif Name = "INBOX" then "In"
      elsif Name = "Sent" then "Out"
      elsif Name = "Entw&APw-rfe" then "Drafts"
      elsif Name = "Gesendet" then "Sent"
      elsif Name = "Gel&APY-scht" then "Trash"
      elsif Name = "Spamverdacht" then "Junk"
      else Decoded (Name));

   --  Special: the top of Local, with the standard mailboxes. Skip_Inbox: the
   --  top of an account, whose INBOX is the account's own line in the tree.
   Off_Suffix : constant String := " (unsubscribed)";

   function Marked (Box : String; Name : String) return String is
     (if Dirs.Exists (Box & "/.grumpydove-unsubscribed") then Name & Off_Suffix
      else Name);

   procedure Walk (Path : String; Depth : Natural;
                   Special, Skip_Inbox : Boolean := False)
   is
      use Dirs;
      Names  : Name_Vectors.Vector;
      Search : Search_Type;
      Item   : Directory_Entry_Type;
   begin
      Start_Search (Search, Path, "", [Directory => True, others => False]);
      while More_Entries (Search) loop
         Get_Next_Entry (Search, Item);
         declare
            Name : constant String := Simple_Name (Item);
         begin
            if Name (Name'First) /= '.'
              and then Name /= "cur" and then Name /= "new"
              and then Name /= "tmp"
              and then not (Skip_Inbox and then Stem (Name) = "INBOX")
            then
               Names.Append (Name);
            end if;
         end;
      end loop;
      End_Search (Search);
      Name_Sorting.Sort (Names);

      for Pass in 0 .. 4 loop
         for Name of Names loop
            if Rank (Stem (Name), Special) = Pass then
               declare
                  Full : constant String := Path & "/" & Name;
                  Tree : constant Boolean := Ends_With (Name, ".sbd");
                  Box  : constant String := Path & "/" & Stem (Name);
               begin
                  --  Thunderbird keeps a folder X beside a directory X.sbd
                  --  of its children: the two are listed once, as X.
                  if Tree then
                     Walked.Append
                       (Folder'(To_Unbounded_String
                                  (Marked (Box, Shown (Stem (Name), Special))),
                                To_Unbounded_String
                                  (if Exists (Box & "/cur") then Box else ""),
                                Depth,
                                To_Unbounded_String
                                  (if Exists (Box & "/cur") then Box else Full)));
                  elsif Exists (Full & "/cur")
                    and then not Names.Contains (Name & ".sbd")
                  then
                     Walked.Append
                       (Folder'(To_Unbounded_String
                                  (Marked (Full, Shown (Stem (Name), Special))),
                                To_Unbounded_String (Full),
                                Depth, To_Unbounded_String (Full)));
                  end if;
                  if Tree then
                     Walk (Full, Depth + 1);
                  end if;
               end;
            end if;
         end loop;
      end loop;
   exception
      when Error : others =>
         Report (Path & ": " & Ada.Exceptions.Exception_Message (Error));
   end Walk;

   function Root return String is
     (if Env.Exists ("HYADES_MAIL") then Env.Value ("HYADES_MAIL")
      else Env.Value ("HOME", "") & "/Mail");

   --  The standard mailboxes exist from the first start.
   procedure Arrange (Top : String) is
      procedure Make (Name : String) is
         Box : constant String := Top & "/Local/" & Name;
      begin
         if not Dirs.Exists (Box) then
            Dirs.Create_Path (Box & "/cur");
            Dirs.Create_Path (Box & "/new");
            Dirs.Create_Path (Box & "/tmp");
         end if;
      end Make;
   begin
      Make ("INBOX");
      Make ("Sent");
      Make ("Junk");
      Make ("Trash");
   end Arrange;

   procedure Account (Top, Name : String) is
      Dir   : constant String := Top & "/" & Name;
      Inbox : constant String := Dir & "/INBOX";
   begin
      Walked.Append
        (Folder'(To_Unbounded_String (Decoded (Name)),
                 To_Unbounded_String
                   (if Dirs.Exists (Inbox & "/cur") then Inbox else ""),
                 0, To_Unbounded_String (Dir)));
      if Dirs.Exists (Dir & "/INBOX.sbd") then
         Walk (Dir & "/INBOX.sbd", 1);
      end if;
      Walk (Dir, 1, Skip_Inbox => True);
   end Account;

   function Rescan return int is
      use Dirs;
      Top    : constant String := Root;
      Names  : Name_Vectors.Vector;
      Search : Search_Type;
      Item   : Directory_Entry_Type;
      Added  : Natural;
   begin
      Walked.Clear;
      Arrange (Top);
      --  Local first: the standard mailboxes are looked up by name.
      Walked.Append (Folder'(To_Unbounded_String ("Local"),
                             Null_Unbounded_String, 0,
                             To_Unbounded_String (Top & "/Local")));
      Walk (Top & "/Local", 1, Special => True);

      Start_Search (Search, Top, "", [Directory => True, others => False]);
      while More_Entries (Search) loop
         Get_Next_Entry (Search, Item);
         if Simple_Name (Item) (Simple_Name (Item)'First) /= '.'
           and then Simple_Name (Item) /= "Local"
         then
            Names.Append (Simple_Name (Item));
         end if;
      end loop;
      End_Search (Search);
      Name_Sorting.Sort (Names);
      if Names.Contains ("Dominant") then
         Account (Top, "Dominant");
      end if;
      for Name of Names loop
         if Name /= "Dominant" then
            Account (Top, Name);
         end if;
      end loop;
      Store.Install (Walked, Added);
      return int (Added);
   exception
      when Error : others =>
         Report (Top & ": " & Ada.Exceptions.Exception_Message (Error));
         return 0;
   end Rescan;

   procedure Scan is
      Added : constant int := Rescan with Unreferenced;
   begin
      null;
   end Scan;

   function Safe (Part : String) return Boolean is
     (Part'Length in 1 .. 200
      and then Part (Part'First) /= '.'
      and then Part /= "cur" and then Part /= "new" and then Part /= "tmp"
      and then not Ends_With (Part, ".sbd")
      and then (for all C of Part =>
                  C /= '/' and then Character'Pos (C) >= 32
                  and then Character'Pos (C) /= 127));

   function Under_Local (Key : String) return Boolean is
     (Key = Root & "/Local"
      or else (Key'Length > Root'Length + 7
               and then Key (Key'First .. Key'First + Root'Length + 6)
                 = Root & "/Local/"));

   function Can_Hold (Folder : int) return int is
     (if Folder < 0 or else not Store.Has (Natural (Folder)) then 0
      elsif Under_Local (To_String (Store.Item (Natural (Folder)).Key)) then 1
      else 2);

   function Has_Box (Folder : int) return int is
     (if Path_Of (Folder) = "" then 0 else 1);

   function Role_File (Role : String) return String is
     ("/.grumpydove-role-" & Role);

   function Role_Of (Folder : int) return int is
      Box : constant String := Path_Of (Folder);
   begin
      return (if Box = "" then 0
              elsif Dirs.Exists (Box & Role_File ("sent")) then 1
              elsif Dirs.Exists (Box & Role_File ("junk")) then 2
              elsif Dirs.Exists (Box & Role_File ("trash")) then 3
              elsif (for some Role of Roles_Apart =>
                       Dirs.Exists (Box & Role_File (To_String (Role)))) then 4
              else 0);
   end Role_Of;

   function Children_Of (Key : String) return String is
     (if Key = Root & "/Local" or else Ends_With (Key, ".sbd") then Key
      else Key & ".sbd");

   function Place (Folder : int; Buf : System.Address; Cap : int) return int is
   begin
      if Folder < 0 or else not Store.Has (Natural (Folder))
        or else Cap <= 0 or else Buf = System.Null_Address
      then
         return 0;
      end if;
      declare
         Key    : constant String :=
           To_String (Store.Item (Natural (Folder)).Key);
         Prefix : constant Natural := Root'Length + 1;
         Inside : constant String :=
           (if Key'Length > Prefix
            then Key (Key'First + Prefix .. Key'Last) else "");
         Slash  : constant Natural := Ada.Strings.Fixed.Index (Inside, "/");
         Text   : constant String :=
           (if Inside'Length = 0 then ""
            elsif Slash = 0 then Inside & Character'Val (9)
            else Inside (Inside'First .. Slash - 1) & Character'Val (9)
                 & Stem (Inside (Slash + 1 .. Inside'Last)));
         N      : constant Natural := Natural'Min (Text'Length, Natural (Cap));
         Target : String (1 .. N) with Import, Address => Buf;
      begin
         if N > 0 then
            Target := Text (Text'First .. Text'First + N - 1);
         end if;
         return int (N);
      end;
   end Place;

   function Make_Folder
     (Parent : int; Name : System.Address; Length, Mailbox : int) return int
   is
      Text : String (1 .. Natural (Length)) with Import, Address => Name;
   begin
      if Can_Hold (Parent) /= 1 or else not Safe (Text) then
         return -1;
      end if;
      declare
         Dir : constant String :=
           Children_Of (To_String (Store.Item (Natural (Parent)).Key))
           & "/" & Text;
      begin
         if Dirs.Exists (Dir) or else Dirs.Exists (Dir & ".sbd") then
            return 0;
         end if;
         if Mailbox = 0 then
            Dirs.Create_Path (Dir & ".sbd");
         else
            --  cur last: a directory counts as a mailbox once it has that.
            Dirs.Create_Path (Dir & "/tmp");
            Dirs.Create_Path (Dir & "/new");
            Dirs.Create_Path (Dir & "/cur");
         end if;
         return 1;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Message (Error));
         return -1;
   end Make_Folder;

   function Can_Change (Folder : int) return int is
   begin
      if Folder < 0 or else not Store.Has (Natural (Folder)) then
         return 0;
      end if;
      declare
         Key : constant String :=
           To_String (Store.Item (Natural (Folder)).Key);
         Top : constant String := Root & "/Local";
      begin
         if Under_Local (Key) then
            return (if Key /= Top
                      and then Key /= Top & "/INBOX" and then Key /= Top & "/Sent"
                      and then Key /= Top & "/Junk" and then Key /= Top & "/Trash"
                    then 1 else 0);
         end if;
         --  An account's own line is its INBOX, which a server keeps.
         return (if Ada.Strings.Fixed.Index
                       (Key (Key'First + Root'Length + 1 .. Key'Last), "/") = 0
                 then 0 else 2);
      end;
   end Can_Change;

   function Change_Folder
     (Folder : int; Name : System.Address; Length, Target : int) return int
   is
      Text : String (1 .. Natural (Length)) with Import, Address => Name;
   begin
      if Can_Change (Folder) /= 1 then
         return -1;
      end if;
      declare
         Base : constant String :=
           Stem (To_String (Store.Item (Natural (Folder)).Key));
         Tree : constant String := Base & ".sbd";
      begin
         if Length = 0 and then Target < 0 then
            if Dirs.Exists (Base) then
               Dirs.Delete_Tree (Base);
            end if;
            if Dirs.Exists (Tree) then
               Dirs.Delete_Tree (Tree);
            end if;
            return 1;
         end if;
         if (Length > 0 and then not Safe (Text))
           or else (Length = 0 and then Can_Hold (Target) /= 1)
         then
            return -1;
         end if;
         declare
            Goal : constant String :=
              (if Length > 0 then Dirs.Containing_Directory (Base) & "/" & Text
               else Children_Of (To_String (Store.Item (Natural (Target)).Key))
                    & "/" & Dirs.Simple_Name (Base));

            function Inside (Prefix : String) return Boolean is
              (Goal'Length > Prefix'Length
               and then Goal (Goal'First .. Goal'First + Prefix'Length - 1)
                 = Prefix);
         begin
            if Inside (Base & "/") or else Inside (Tree & "/") then
               return -1;
            end if;
            if Dirs.Exists (Goal) or else Dirs.Exists (Goal & ".sbd") then
               return 0;
            end if;
            if Dirs.Exists (Base) then
               Dirs.Rename (Base, Goal);
            end if;
            if Dirs.Exists (Tree) then
               Dirs.Create_Path (Dirs.Containing_Directory (Goal));
               Dirs.Rename (Tree, Goal & ".sbd");
            end if;
            return 1;
         end;
      end;
   exception
      when Error : others =>
         Report (Ada.Exceptions.Exception_Message (Error));
         return -1;
   end Change_Folder;

   function Shown_At (Position : int) return int is
     (if Position < 0 then -1
      else int (Store.At_Position (Natural (Position))));

   function Path_Of (Index : int) return String is
     (if Index < 0 or else not Store.Has (Natural (Index)) then ""
      else To_String (Store.Item (Natural (Index)).Path));

   function Folder_At
     (Index : int; Depth : out int; Buf : System.Address; Cap : int) return int
   is
   begin
      Depth := 0;
      if Index < 0 or else not Store.Has (Natural (Index)) then
         return -1;
      end if;
      if Cap <= 0 or else Buf = System.Null_Address then
         return 0;
      end if;
      declare
         F : constant Folder := Store.Item (Natural (Index));
         S : constant String := To_String (F.Name);
         N : constant Natural := Natural'Min (S'Length, Natural (Cap));
         Target : String (1 .. N) with Import, Address => Buf;
      begin
         if N > 0 then
            Target := S (S'First .. S'First + N - 1);
         end if;
         Depth := int (F.Depth);
         return int (N);
      end;
   exception
      when others =>
         return -1;
   end Folder_At;

end Mail_Folders;
