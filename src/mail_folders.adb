with Ada.Characters.Handling;
with Ada.Containers.Indefinite_Vectors;
with Ada.Directories;
with Ada.Environment_Variables;
with Ada.Exceptions;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;

with Mail_Log;

package body Mail_Folders is

   package Dirs renames Ada.Directories;
   package Env renames Ada.Environment_Variables;

   type Folder is record
      Name  : Unbounded_String;
      Path  : Unbounded_String;  -- "" when it holds only other folders
      Depth : Natural;
   end record;

   package Folder_Vectors is new Ada.Containers.Indefinite_Vectors
     (Positive, Folder);
   package Name_Vectors is new Ada.Containers.Indefinite_Vectors
     (Positive, String);

   Found : Folder_Vectors.Vector;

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
   function Rank (Name : String; Depth : Natural) return Natural is
     (if Depth > 0 then 4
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

   function Shown (Name : String; Depth : Natural) return String is
     (if Depth = 0 and then Name = "INBOX" then "In"
      elsif Depth = 0 and then Name = "Sent" then "Out"
      elsif Depth = 0 and then Name = "Entw&APw-rfe" then "Drafts"
      elsif Depth = 0 and then Name = "Gesendet" then "Sent"
      elsif Depth = 0 and then Name = "Gel&APY-scht" then "Trash"
      elsif Depth = 0 and then Name = "Spamverdacht" then "Junk"
      else Decoded (Name));

   procedure Walk (Path : String; Depth : Natural) is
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
            then
               Names.Append (Name);
            end if;
         end;
      end loop;
      End_Search (Search);
      Name_Sorting.Sort (Names);

      for Pass in 0 .. 4 loop
         for Name of Names loop
            if Rank (Stem (Name), Depth) = Pass then
               declare
                  Full : constant String := Path & "/" & Name;
                  Tree : constant Boolean := Ends_With (Name, ".sbd");
                  Box  : constant String := Path & "/" & Stem (Name);
               begin
                  --  Thunderbird keeps a folder X beside a directory X.sbd
                  --  of its children: the two are listed once, as X.
                  if Tree then
                     Found.Append
                       (Folder'(To_Unbounded_String (Shown (Stem (Name), Depth)),
                                To_Unbounded_String
                                  (if Exists (Box & "/cur") then Box else ""),
                                Depth));
                  elsif Exists (Full & "/cur")
                    and then not Names.Contains (Name & ".sbd")
                  then
                     Found.Append
                       (Folder'(To_Unbounded_String (Shown (Stem (Name), Depth)),
                                To_Unbounded_String (Full),
                                Depth));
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

   procedure Scan is
      Root : constant String :=
        (if Env.Exists ("GRUMPYDOVE_MAIL") then Env.Value ("GRUMPYDOVE_MAIL")
         else Env.Value ("HOME", "") & "/Mail");
   begin
      if Dirs.Exists (Root) then
         Walk (Root, 0);
      else
         Report (Root & " does not exist");
      end if;
   exception
      when Error : others =>
         Report (Root & ": " & Ada.Exceptions.Exception_Message (Error));
   end Scan;

   function Path_Of (Index : int) return String is
     (if Index < 0 or else Natural (Index) >= Natural (Found.Length) then ""
      else To_String (Found (Positive (Index + 1)).Path));

   function Folder_At
     (Index : int; Depth : out int; Buf : System.Address; Cap : int) return int
   is
   begin
      Depth := 0;
      if Index < 0 or else Natural (Index) >= Natural (Found.Length) then
         return -1;
      end if;
      declare
         F : constant Folder := Found (Positive (Index + 1));
         S : constant String := To_String (F.Name);
         N : constant Natural := Natural'Min (S'Length, Natural (Cap));
         Target : String (1 .. N) with Import, Address => Buf;
      begin
         Target := S (S'First .. S'First + N - 1);
         Depth := int (F.Depth);
         return int (N);
      end;
   exception
      when others =>
         return -1;
   end Folder_At;

end Mail_Folders;
