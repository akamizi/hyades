with Ada.Characters.Handling;
with Ada.Containers.Indefinite_Hashed_Maps;
with Ada.Directories;
with Ada.Environment_Variables;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with Ada.Strings.Hash;
with GNAT.OS_Lib;
with Interfaces.C.Strings;

with Mail_Folders;

package body Mail_Carddav is

   use Ada.Strings.Unbounded;
   use Interfaces.C.Strings;
   package Dirs renames Ada.Directories;
   package Fixed renames Ada.Strings.Fixed;

   LF  : constant Character := Character'Val (10);
   CR  : constant Character := Character'Val (13);
   Tab : constant Character := Character'Val (9);
   CRLF : constant String := CR & LF;

   package Name_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (String, String, Ada.Strings.Hash, "=");

   function C_Request
     (Method, Url, User, Password : chars_ptr; Depth : int;
      Content_Type, If_Match : chars_ptr; If_None_Match : int;
      Data : System.Address; Data_Length : size_t;
      Out_Text : access System.Address; Out_Length : access size_t;
      Etag : System.Address; Etag_Cap : size_t;
      Why : System.Address; Why_Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_dav_request";

   function C_Parse (Xml : System.Address; Length : size_t) return chars_ptr
   with Import, Convention => C, External_Name => "gd_dav_parse";

   procedure C_Free (P : System.Address)
   with Import, Convention => C, External_Name => "gd_dav_free";

   procedure C_Free_Text (P : chars_ptr)
   with Import, Convention => C, External_Name => "gd_dav_free";

   procedure C_Cancel (Stop : int)
   with Import, Convention => C, External_Name => "gd_dav_cancel";

   --  chmod as a procedure: the result is not wanted, since a failure
   --  leaves the umask's mode in place and contacts are not secrets of ours.
   procedure Chmod (Path : char_array; Mode : unsigned)
   with Import, Convention => C, External_Name => "chmod";

   protected Channel is
      procedure Open;
      procedure Close;
      procedure Put (Line : String);
      procedure Take (Cap : Natural; Text : out Unbounded_String;
                      Busy : out Boolean);
   private
      Lines   : Unbounded_String;
      Running : Boolean := False;
   end Channel;

   protected body Channel is
      procedure Open is
      begin
         Lines := Null_Unbounded_String;
         Running := True;
      end Open;

      procedure Close is
      begin
         Running := False;
      end Close;

      procedure Put (Line : String) is
      begin
         Append (Lines, Line & LF);
      end Put;

      procedure Take (Cap : Natural; Text : out Unbounded_String;
                      Busy : out Boolean)
      is
         Cut : Natural := Natural'Min (Length (Lines), Cap);
      begin
         while Cut > 0 and then Element (Lines, Cut) /= LF loop
            Cut := Cut - 1;
         end loop;
         Text := Unbounded_Slice (Lines, 1, Cut);
         Delete (Lines, 1, Cut);
         Busy := Running or else Length (Lines) > 0;
      end Take;
   end Channel;

   function Clean (S : String) return String is
   begin
      return R : String := S do
         for C of R loop
            if Character'Pos (C) < 32 or else Character'Pos (C) = 127 then
               C := ' ';
            end if;
         end loop;
      end return;
   end Clean;

   function Books_Root return String is
     (Ada.Environment_Variables.Value ("HOME", "")
      & "/.local/share/Hyades/books");

   --  Letters, digits and ._- as they are, the rest as %XX: any resource and
   --  etag become one file name.
   function Encode (S : String) return String is
      Hex    : constant String := "0123456789ABCDEF";
      Result : Unbounded_String;
   begin
      for C of S loop
         if C in 'a' .. 'z' | 'A' .. 'Z' | '0' .. '9' | '.' | '_' | '-' then
            Append (Result, C);
         else
            Append (Result, '%');
            Append (Result, Hex (Hex'First + Character'Pos (C) / 16));
            Append (Result, Hex (Hex'First + Character'Pos (C) mod 16));
         end if;
      end loop;
      return To_String (Result);
   end Encode;

   function Decode (S : String) return String is
      Result : Unbounded_String;
      I      : Natural := S'First;

      function Digit (C : Character) return Natural is
        (if C in '0' .. '9' then Character'Pos (C) - 48
         else Character'Pos (C) - 55);
   begin
      while I <= S'Last loop
         if S (I) = '%' and then I + 2 <= S'Last
           and then S (I + 1) in '0' .. '9' | 'A' .. 'F'
           and then S (I + 2) in '0' .. '9' | 'A' .. 'F'
         then
            Append (Result,
                    Character'Val (Digit (S (I + 1)) * 16 + Digit (S (I + 2))));
            I := I + 3;
         else
            Append (Result, S (I));
            I := I + 1;
         end if;
      end loop;
      return To_String (Result);
   end Decode;

   function Read_File (Path : String) return String is
      use GNAT.OS_Lib;
      Fd : constant File_Descriptor := Open_Read (Path, Binary);
   begin
      if Fd = Invalid_FD then
         return "";
      end if;
      declare
         Size : constant Natural := Natural (File_Length (Fd));
         Data : String (1 .. Size);
         Got  : constant Integer := Read (Fd, Data'Address, Size);
      begin
         Close (Fd);
         return Data (1 .. Natural'Max (Got, 0));
      end;
   end Read_File;

   --  Unfolds a vCard into its lines, LF-separated.
   function Unfolded (Raw : String) return String is
      Result : Unbounded_String;
      I      : Natural := Raw'First;
   begin
      while I <= Raw'Last loop
         if Raw (I) = CR then
            I := I + 1;
         elsif Raw (I) = LF and then I < Raw'Last
           and then Raw (I + 1) in ' ' | Tab
         then
            I := I + 2;
         elsif Raw (I) = LF and then I < Raw'Last and then Raw (I + 1) = CR
           and then I + 1 < Raw'Last and then Raw (I + 2) in ' ' | Tab
         then
            I := I + 3;
         else
            Append (Result, Raw (I));
            I := I + 1;
         end if;
      end loop;
      return To_String (Result);
   end Unfolded;

   --  The property of a line, in capitals, without its group and parameters.
   function Property (Line : String) return String is
      Colon : constant Natural := Fixed.Index (Line, ":");
      Semi  : constant Natural := Fixed.Index (Line, ";");
      Stop  : constant Natural :=
        (if Semi /= 0 and then (Colon = 0 or else Semi < Colon) then Semi - 1
         elsif Colon /= 0 then Colon - 1 else 0);
   begin
      if Stop = 0 then
         return "";
      end if;
      declare
         Head : constant String := Line (Line'First .. Stop);
         Dot  : constant Natural := Fixed.Index (Head, ".");
      begin
         return Ada.Characters.Handling.To_Upper
           (Head ((if Dot = 0 then Head'First else Dot + 1) .. Head'Last));
      end;
   end Property;

   function Value_Of (Line : String) return String is
      Colon : constant Natural := Fixed.Index (Line, ":");
   begin
      return (if Colon = 0 then "" else Line (Colon + 1 .. Line'Last));
   end Value_Of;

   function Unescaped (S : String) return String is
      Result : Unbounded_String;
      I      : Natural := S'First;
   begin
      while I <= S'Last loop
         if S (I) = '\' and then I < S'Last then
            Append (Result, (if S (I + 1) in 'n' | 'N' then ' ' else S (I + 1)));
            I := I + 2;
         else
            Append (Result, S (I));
            I := I + 1;
         end if;
      end loop;
      return To_String (Result);
   end Unescaped;

   function Escaped (S : String) return String is
      Result : Unbounded_String;
   begin
      for C of S loop
         if C in ',' | ';' | '\' then
            Append (Result, '\');
         end if;
         if Character'Pos (C) >= 32 and then Character'Pos (C) /= 127 then
            Append (Result, C);
         end if;
      end loop;
      return To_String (Result);
   end Escaped;

   procedure Read_Card (Raw : String; Name, Addresses : out Unbounded_String) is
      Text : constant String := Unfolded (Raw);
      I    : Natural := Text'First;
   begin
      Name := Null_Unbounded_String;
      Addresses := Null_Unbounded_String;
      while I <= Text'Last loop
         declare
            Stop : constant Natural := Fixed.Index (Text (I .. Text'Last), [1 => LF]);
            Last : constant Natural := (if Stop = 0 then Text'Last else Stop - 1);
            Line : constant String := Text (I .. Last);
         begin
            if Property (Line) = "FN" then
               Name := To_Unbounded_String (Clean (Unescaped (Value_Of (Line))));
            elsif Property (Line) = "EMAIL" and then Value_Of (Line) /= "" then
               Append (Addresses, Clean (Unescaped (Value_Of (Line))) & LF);
            end if;
            I := Last + 2;
         end;
      end loop;
   end Read_Card;

   function Edited (Raw, Uid, Name, Address, Old : String) return String is
   begin
      if Raw = "" then
         return "BEGIN:VCARD" & CRLF & "VERSION:3.0" & CRLF
           & "UID:" & Uid & CRLF
           & "FN:" & Escaped (Name) & CRLF
           & "N:" & Escaped (Name) & ";;;;" & CRLF
           & "EMAIL;TYPE=INTERNET:" & Escaped (Address) & CRLF
           & "END:VCARD" & CRLF;
      end if;
      declare
         Text   : constant String := Unfolded (Raw);
         Result : Unbounded_String;
         I      : Natural := Text'First;
         Mailed : Boolean := False;

         function Has_Old return Boolean is
           (Old /= "" and then Fixed.Index (Text, ":" & Escaped (Old)) /= 0);
         Pick : constant Boolean := Has_Old;
      begin
         while I <= Text'Last loop
            declare
               Stop : constant Natural :=
                 Fixed.Index (Text (I .. Text'Last), [1 => LF]);
               Last : constant Natural :=
                 (if Stop = 0 then Text'Last else Stop - 1);
               Line : constant String := Text (I .. Last);
               Mark : constant Natural := Fixed.Index (Line, ":");
            begin
               if Property (Line) = "FN" then
                  Append (Result, Line (Line'First .. Mark) & Escaped (Name));
               elsif Property (Line) = "EMAIL" and then not Mailed
                 and then (not Pick or else Value_Of (Line) = Escaped (Old))
               then
                  Append (Result, Line (Line'First .. Mark) & Escaped (Address));
                  Mailed := True;
               elsif Property (Line) = "END" and then not Mailed then
                  Append (Result, "EMAIL;TYPE=INTERNET:" & Escaped (Address)
                          & CRLF & Line);
                  Mailed := True;
               else
                  Append (Result, Line);
               end if;
               if Line /= "" then
                  Append (Result, CRLF);
               end if;
               I := Last + 2;
            end;
         end loop;
         return To_String (Result);
      end;
   end Edited;

   type Reply is record
      Status : Natural := 0;
      Text   : Unbounded_String;
      Etag   : Unbounded_String;
      Why    : Unbounded_String;
   end record;

   function Request
     (Method, Url, User, Password : String; Depth : Integer := -1;
      Kind : String := ""; If_Match : String := "";
      None_Match : Boolean := False; Data : String := "") return Reply
   is
      use type System.Address;
      R    : Reply;
      Got  : aliased System.Address := System.Null_Address;
      Size : aliased size_t := 0;
      Tag  : aliased char_array (1 .. 512) := [others => nul];
      Why  : aliased char_array (1 .. 512) := [others => nul];
      M    : chars_ptr := New_String (Method);
      U    : chars_ptr := New_String (Url);
      N    : chars_ptr := New_String (User);
      P    : chars_ptr := New_String (Password);
      K    : chars_ptr := New_String (Kind);
      I    : chars_ptr := New_String (If_Match);
      Body_Text : aliased constant String := Data;
      Code : constant int :=
        C_Request (M, U, N, P, int (Depth), K, I, (if None_Match then 1 else 0),
                   Body_Text'Address, size_t (Data'Length),
                   Got'Access, Size'Access, Tag'Address, 512, Why'Address, 512);
   begin
      Free (M);
      Free (U);
      Free (N);
      Free (P);
      Free (K);
      Free (I);
      R.Status := Natural (Code);
      R.Etag := To_Unbounded_String (To_Ada (Tag));
      R.Why := To_Unbounded_String (To_Ada (Why));
      if Got /= System.Null_Address then
         declare
            T : String (1 .. Natural (Size)) with Import, Address => Got;
         begin
            R.Text := To_Unbounded_String (T);
         end;
         C_Free (Got);
      end if;
      return R;
   end Request;

   function Parsed (Text : String) return String is
      Copy : aliased constant String := Text;
      P    : constant chars_ptr := C_Parse (Copy'Address, size_t (Text'Length));
   begin
      if P = Null_Ptr then
         return "";
      end if;
      declare
         V : constant String := Value (P);
      begin
         C_Free_Text (P);
         return V;
      end;
   end Parsed;

   function Cell (Line : String; K : Natural) return String is
      Start : Natural := Line'First;
   begin
      for N in 1 .. K loop
         declare
            T : constant Natural := Fixed.Index (Line (Start .. Line'Last), [1 => Tab]);
         begin
            if T = 0 then
               return "";
            end if;
            Start := T + 1;
         end;
      end loop;
      declare
         T : constant Natural := Fixed.Index (Line (Start .. Line'Last), [1 => Tab]);
      begin
         return Line (Start .. (if T = 0 then Line'Last else T - 1));
      end;
   end Cell;

   function Origin (Url : String) return String is
      After : constant Natural := Fixed.Index (Url, "://");
      Slash : constant Natural :=
        (if After = 0 then 0
         else Fixed.Index (Url (After + 3 .. Url'Last), "/"));
   begin
      return (if Slash = 0 then Url else Url (Url'First .. Slash - 1));
   end Origin;

   --  An href as a URL on the same server, or "": a server may not send the
   --  password somewhere else.
   function Resolved (Base, Href : String) return String is
      Own : constant String := Origin (Base);
   begin
      if Href'Length > 0 and then Href (Href'First) = '/' then
         return Own & Href;
      elsif Href'Length >= Own'Length
        and then Href (Href'First .. Href'First + Own'Length - 1) = Own
      then
         return Href;
      elsif Fixed.Index (Href, ":") = 0 then
         return (if Base (Base'Last) = '/' then Base else Base & "/") & Href;
      end if;
      return "";
   end Resolved;

   function Resource_Of (Href : String) return String is
      Last : constant Natural :=
        (if Href'Length > 0 and then Href (Href'Last) = '/' then Href'Last - 1
         else Href'Last);
      Cut  : constant Natural :=
        Fixed.Index (Href (Href'First .. Last), "/", Ada.Strings.Backward);
   begin
      return Href (Cut + 1 .. Last);
   end Resource_Of;

   Discover : constant String :=
     "<?xml version=""1.0""?><d:propfind xmlns:d=""DAV:"" "
     & "xmlns:c=""urn:ietf:params:xml:ns:carddav""><d:prop><d:resourcetype/>"
     & "<d:current-user-principal/><c:addressbook-home-set/></d:prop>"
     & "</d:propfind>";

   Etags : constant String :=
     "<?xml version=""1.0""?><d:propfind xmlns:d=""DAV:""><d:prop>"
     & "<d:resourcetype/><d:getetag/></d:prop></d:propfind>";

   Xml : constant String := "application/xml; charset=utf-8";

   procedure Say (Book, What : String) is
   begin
      Channel.Put ("!" & Tab & Clean (Book) & ": " & Clean (What));
   end Say;

   function Failed (R : Reply) return String is
     (if R.Status = 0 then To_String (R.Why)
      elsif R.Status = 401 then "the server refused the login (401)"
      elsif R.Status = 403 then "login accepted or not needed, this address is forbidden (403)"
      elsif R.Status = 412 then "changed on the server meanwhile: synchronize first"
      else "the server answered" & R.Status'Image);

   function First_Line (Text : String) return String is
      Stop : constant Natural := Fixed.Index (Text, [1 => LF]);
   begin
      return (if Stop = 0 then Text else Text (Text'First .. Stop - 1));
   end First_Line;

   --  The address book at Url: the URL itself, or the first one found from
   --  there through the principal and its home.
   function Collection (Book, Url, User, Password : String) return String is
      R : Reply := Request ("PROPFIND", Url, User, Password, 0, Xml, Data => Discover);
   begin
      if R.Status /= 207 then
         Say (Book, Failed (R));
         return "";
      end if;
      declare
         First     : constant String := First_Line (Parsed (To_String (R.Text)));
         Principal : constant String := Cell (First, 4);
         Home      : Unbounded_String := To_Unbounded_String (Cell (First, 5));
      begin
         if Cell (First, 2) = "1" then
            return Url;
         end if;
         if Length (Home) = 0 and then Principal /= "" then
            declare
               Where : constant String := Resolved (Url, Principal);
            begin
               if Where /= "" then
                  R := Request ("PROPFIND", Where, User, Password, 0, Xml,
                                Data => Discover);
                  if R.Status = 207 then
                     Home := To_Unbounded_String
                       (Cell (First_Line (Parsed (To_String (R.Text))), 5));
                  end if;
               end if;
            end;
         end if;
         declare
            Place : constant String :=
              (if Length (Home) = 0 then Url else Resolved (Url, To_String (Home)));
         begin
            if Place = "" then
               Say (Book, "the server pointed to another address");
               return "";
            end if;
            R := Request ("PROPFIND", Place, User, Password, 1, Xml, Data => Discover);
            if R.Status /= 207 then
               Say (Book, Failed (R));
               return "";
            end if;
            declare
               List : constant String := Parsed (To_String (R.Text));
               I    : Natural := List'First;
            begin
               while I <= List'Last loop
                  declare
                     Stop : constant Natural :=
                       Fixed.Index (List (I .. List'Last), [1 => LF]);
                     Line : constant String := List (I .. Stop - 1);
                  begin
                     if Cell (Line, 2) = "1" then
                        return Resolved (Place, Cell (Line, 0));
                     end if;
                     I := Stop + 1;
                  end;
               end loop;
            end;
            Say (Book, "no address book found at that address");
            return "";
         end;
      end;
   end Collection;

   function Book_Dir (Book : String) return String is (Books_Root & "/" & Book);

   --  Tidy: a sync stopped between storing a card and removing the one it
   --  replaces left both. One goes, and what is then missing or old is
   --  fetched. Only the sync itself does it: another may be in between now.
   procedure Scan_Local
     (Dir : String; Local : in out Name_Maps.Map; Tidy : Boolean := False)
   is
      use Dirs;
      Search : Search_Type;
      Item   : Directory_Entry_Type;
      Gone   : Boolean;
   begin
      Start_Search (Search, Dir, "*.vcf", [Ordinary_File => True, others => False]);
      while More_Entries (Search) loop
         Get_Next_Entry (Search, Item);
         declare
            File : constant String := Simple_Name (Item);
            Mark : constant Natural := Fixed.Index (File, "=");
         begin
            if Tidy and then Mark /= 0
              and then Local.Contains (File (File'First .. Mark - 1))
            then
               GNAT.OS_Lib.Delete_File (Full_Name (Item), Gone);
            elsif Mark /= 0 then
               Local.Include (File (File'First .. Mark - 1), File);
            end if;
         end;
      end loop;
      End_Search (Search);
   end Scan_Local;

   function Fsync (Fd : int) return int
   with Import, Convention => C, External_Name => "fsync";

   --  The directory synced as well, so a rename survives a crash: without
   --  it the file is safe but its new name may be lost.
   function Synced (Dir : String) return Boolean is
      use GNAT.OS_Lib;
      Fd : constant File_Descriptor := Open_Read (Dir, Binary);
      Ok : Boolean;
   begin
      if Fd = Invalid_FD then
         return False;
      end if;
      Ok := Fsync (int (Fd)) = 0;
      Close (Fd);
      return Ok;
   end Synced;

   procedure Store (Dir, Resource, Etag, Data : String) is
      use GNAT.OS_Lib;
      Final : constant String :=
        Dir & "/" & Encode (Resource) & "=" & Encode (Etag) & ".vcf";
      Temp  : constant String := Dir & "/.tmp-" & Encode (Resource);
      Fd    : constant File_Descriptor := Create_File (Temp, Binary);
      Ok    : Boolean := False;
   begin
      if Fd = Invalid_FD then
         raise Program_Error with "cannot write in the address book";
      end if;
      Ok := Write (Fd, Data'Address, Data'Length) = Data'Length
        and then Fsync (int (Fd)) = 0;
      Close (Fd);
      if Ok then
         Rename_File (Temp, Final, Ok);
      end if;
      if Ok and then not Synced (Dir) then
         raise Program_Error with "cannot sync the address book";
      end if;
      if not Ok then
         Delete_File (Temp, Ok);
         raise Program_Error with "cannot write in the address book";
      end if;
   end Store;

   procedure Sync
     (Book, Url, User, Password : String)
   is
      Dir  : constant String := Book_Dir (Book);
      Base : constant String := Collection (Book, Url, User, Password);
      Local, Seen : Name_Maps.Map;
      Fetched : Natural := 0;
   begin
      if Base = "" then
         return;
      end if;
      Dirs.Create_Path (Dir);
      Chmod (To_C (Dir), 8#700#);
      declare
         R : constant Reply :=
           Request ("PROPFIND", Base, User, Password, 1, Xml, Data => Etags);
      begin
         if R.Status /= 207 then
            Say (Book, Failed (R));
            return;
         end if;
         Scan_Local (Dir, Local, Tidy => True);
         declare
            List : constant String := Parsed (To_String (R.Text));
            I    : Natural := List'First;
         begin
            while I <= List'Last loop
               declare
                  Stop : constant Natural :=
                    Fixed.Index (List (I .. List'Last), [1 => LF]);
                  Line : constant String := List (I .. Stop - 1);
                  Href : constant String := Cell (Line, 0);
                  Etag : constant String := Cell (Line, 1);
                  Name : constant String := Resource_Of (Href);
                  Key  : constant String := Encode (Name);
                  Want : constant String :=
                    Key & "=" & Encode (Etag) & ".vcf";
               begin
                  if Cell (Line, 3) /= "1" and then Name /= "" and then Etag /= ""
                  then
                     Seen.Include (Key, Want);
                     if not Local.Contains (Key) or else Local (Key) /= Want then
                        declare
                           Where : constant String := Resolved (Base, Href);
                           Card  : constant Reply :=
                             (if Where = "" then (others => <>)
                              else Request ("GET", Where, User, Password));
                           Ok    : Boolean;
                        begin
                           if Card.Status = 200 then
                              --  The new one first: if it cannot be
                              --  written the old one is still here.
                              Store (Dir, Name, Etag, To_String (Card.Text));
                              if Local.Contains (Key) then
                                 GNAT.OS_Lib.Delete_File
                                   (Dir & "/" & Local (Key), Ok);
                              end if;
                              Fetched := Fetched + 1;
                           else
                              Say (Book, Failed (Card));
                           end if;
                        end;
                     end if;
                  end if;
                  I := Stop + 1;
               end;
            end loop;
         end;
         for C in Local.Iterate loop
            if not Seen.Contains (Name_Maps.Key (C)) then
               declare
                  Ok : Boolean;
               begin
                  GNAT.OS_Lib.Delete_File
                    (Dir & "/" & Name_Maps.Element (C), Ok);
               end;
            end if;
         end loop;
      end;
      Channel.Put ("+" & Tab & Clean (Book) & Tab
                   & Fixed.Trim (Fetched'Image, Ada.Strings.Both));
   end Sync;

   function New_Id return String is
      use GNAT.OS_Lib;
      Hex : constant String := "0123456789abcdef";
      Fd  : constant File_Descriptor := Open_Read ("/dev/urandom", Binary);
      Raw : String (1 .. 16);
      Out_Text : String (1 .. 32);
   begin
      if Fd = Invalid_FD or else Read (Fd, Raw'Address, 16) /= 16 then
         raise Program_Error with "no random source";
      end if;
      Close (Fd);
      for I in Raw'Range loop
         Out_Text (2 * I - 1) := Hex (Hex'First + Character'Pos (Raw (I)) / 16);
         Out_Text (2 * I) := Hex (Hex'First + Character'Pos (Raw (I)) mod 16);
      end loop;
      return Out_Text;
   end New_Id;

   procedure Change
     (Op, Book, Url, User, Resource, Name, Address, Password : String)
   is
      Dir  : constant String := Book_Dir (Book);
      Base : constant String := Collection (Book, Url, User, Password);
      Local : Name_Maps.Map;
   begin
      if Base = "" then
         return;
      end if;
      Dirs.Create_Path (Dir);
      Scan_Local (Dir, Local);
      declare
         Known : constant Boolean := Resource /= "" and then Local.Contains (Resource);
         File  : constant String := (if Known then Local (Resource) else "");
         Mark  : constant Natural := Fixed.Index (File, "=");
         Etag  : constant String :=
           (if Known then Decode (File (Mark + 1 .. File'Last - 4)) else "");
         Id    : constant String := New_Id;
         Mark2 : constant Natural := Fixed.Index (Address, [1 => Character'Val (31)]);
         Address_New : constant String :=
           (if Mark2 = 0 then Address else Address (Address'First .. Mark2 - 1));
         Address_Old : constant String :=
           (if Mark2 = 0 then "" else Address (Mark2 + 1 .. Address'Last));
         Part  : constant String :=
           (if Resource /= "" then Decode (Resource) else Id & ".vcf");
         Where : constant String :=
           (if Base (Base'Last) = '/' then Base else Base & "/") & Part;
         R     : Reply;
      begin
         if Resource /= "" and then not Known then
            Say (Book, "that contact is no longer here: synchronize first");
            return;
         end if;
         if Op = "D" then
            R := Request ("DELETE", Where, User, Password, If_Match => Etag);
         else
            R := Request
              ("PUT", Where, User, Password,
               Kind => "text/vcard; charset=utf-8", If_Match => Etag,
               None_Match => not Known,
               Data => Edited ((if Known then Read_File (Dir & "/" & File) else ""),
                               Id, Name, Address_New, Address_Old));
         end if;
         if R.Status not in 200 .. 299 then
            Say (Book, Failed (R));
            return;
         end if;
      end;
      Sync (Book, Url, User, Password);
   end Change;

   procedure Handle (Line : String) is
      Stops : array (0 .. 8) of Natural := [others => 0];
      Count : Natural := 0;
   begin
      Stops (0) := Line'First - 1;
      for I in Line'Range loop
         if Line (I) = Tab and then Count < 7 then
            Count := Count + 1;
            Stops (Count) := I;
         end if;
      end loop;
      if Count /= 7 then
         Channel.Put ("!" & Tab & "an address book of the wrong shape");
         return;
      end if;
      Stops (8) := Line'Last + 1;
      declare
         function C (K : Natural) return String is
           (Line (Stops (K) + 1 .. Stops (K + 1) - 1));
         Book : constant String := C (1);
         Url  : constant String := C (2);
      begin
         if not Mail_Folders.Safe (Book) then
            Say (Book, "that name cannot be used");
         elsif Url'Length < 9 or else Url (Url'First .. Url'First + 7) /= "https://"
         then
            Say (Book, "the address must begin with https://");
         elsif C (0) = "S" then
            Sync (Book, Url, C (3), C (7));
         else
            Change (C (0), Book, Url, C (3), C (4), C (5), C (6), C (7));
         end if;
      exception
         when Error : others =>
            Say (Book, Ada.Exceptions.Exception_Message (Error));
      end;
   end Handle;

   task Worker with Storage_Size => 32 * 1024 * 1024 is
      entry Run (Config : String);
   end Worker;

   task body Worker is
      Current : Unbounded_String;
   begin
      loop
         select
            accept Run (Config : String) do
               Current := To_Unbounded_String (Config);
               Channel.Open;
            end Run;
         or
            terminate;
         end select;
         declare
            Work : constant String := To_String (Current);
            I    : Natural := Work'First;
         begin
            Current := Null_Unbounded_String;
            C_Cancel (0);
            while I <= Work'Last loop
               declare
                  Stop : constant Natural :=
                    Fixed.Index (Work (I .. Work'Last), [1 => LF]);
                  Last : constant Natural :=
                    (if Stop = 0 then Work'Last else Stop - 1);
               begin
                  Handle (Work (I .. Last));
                  I := Last + 2;
               end;
            end loop;
         exception
            when Error : others =>
               Channel.Put ("!" & Tab
                            & Clean (Ada.Exceptions.Exception_Information (Error)));
         end;
         Channel.Close;
      end loop;
   end Worker;

   procedure Start (Config : System.Address; Len : int) is
      C : String (1 .. Natural (Len)) with Import, Address => Config;
   begin
      Worker.Run (C);
   exception
      when others =>
         Channel.Put ("!" & Tab & "the synchronization could not start");
   end Start;

   function Poll (Buf : System.Address; Cap : int; Running : out int) return int is
      Out_Text : String (1 .. Natural (Cap)) with Import, Address => Buf;
      Text     : Unbounded_String;
      Busy     : Boolean;
   begin
      Channel.Take (Natural (Cap), Text, Busy);
      Running := (if Busy then 1 else 0);
      Out_Text (1 .. Length (Text)) := To_String (Text);
      return int (Length (Text));
   exception
      when others =>
         Running := 0;
         return 0;
   end Poll;

   procedure Cancel is
   begin
      C_Cancel (1);
   end Cancel;

   function List (Folder : int; Buf : System.Address; Cap : int) return int is
      pragma Unreferenced (Folder);
      use Dirs;
      Target : String (1 .. Natural (Cap)) with Import, Address => Buf;
      Used   : Natural := 0;

      procedure Add (Text : String) is
      begin
         if Used + Text'Length <= Target'Last then
            Target (Used + 1 .. Used + Text'Length) := Text;
            Used := Used + Text'Length;
         end if;
      end Add;

      Books : Search_Type;
      Item  : Directory_Entry_Type;
   begin
      if not Exists (Books_Root) then
         return 0;
      end if;
      Start_Search (Books, Books_Root, "", [Directory => True, others => False]);
      while More_Entries (Books) loop
         Get_Next_Entry (Books, Item);
         declare
            Book : constant String := Simple_Name (Item);
            Local : Name_Maps.Map;
         begin
            if Book (Book'First) /= '.' then
               Scan_Local (Books_Root & "/" & Book, Local);
               for C in Local.Iterate loop
                  declare
                     Raw : constant String :=
                       Read_File (Books_Root & "/" & Book & "/"
                                  & Name_Maps.Element (C));
                     Name, Mails : Unbounded_String;
                  begin
                     Read_Card (Raw, Name, Mails);
                     declare
                        All_Mail : constant String := To_String (Mails);
                        I        : Natural := All_Mail'First;
                     begin
                        while I <= All_Mail'Last loop
                           declare
                              Stop : constant Natural :=
                                Fixed.Index (All_Mail (I .. All_Mail'Last), [1 => LF]);
                           begin
                              Add (Book & Tab & Name_Maps.Key (C) & Tab
                                   & To_String (Name) & Tab
                                   & All_Mail (I .. Stop - 1) & LF);
                              I := Stop + 1;
                           end;
                        end loop;
                     end;
                  end;
               end loop;
            end if;
         end;
      end loop;
      End_Search (Books);
      return int (Used);
   exception
      when others =>
         return int (Used);
   end List;

end Mail_Carddav;
