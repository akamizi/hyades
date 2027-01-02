with Ada.Calendar;
with Ada.Containers.Indefinite_Hashed_Maps;
with Ada.Containers.Vectors;
with Ada.Containers.Indefinite_Hashed_Sets;
with Ada.Characters.Handling;
with Ada.Directories;
with Ada.Environment_Variables;
with Ada.Exceptions;
with Ada.Strings.Fixed;
with Ada.Strings.Hash;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.Unchecked_Deallocation;
with GNAT.Directory_Operations;
with GNAT.OS_Lib;
with Interfaces.C.Strings;

with Mail_Folders;
with Mail_Junk;
with Mail_Log;
with Mail_Pending;

package body Mail_Imap is

   use Interfaces.C.Strings;
   use type Ada.Calendar.Time;

   LF  : constant Character := Character'Val (10);
   Tab : constant Character := Character'Val (9);

   Why_Size : constant := 512;

   --  Diagnostic timing of a check, written to the log only when
   --  HYADES_IMAP_TRACE is set in the environment: where the seconds
   --  go, account by account and mailbox by mailbox.
   function Tracing return Boolean is
      use Ada.Environment_Variables;
   begin
      return Exists ("HYADES_IMAP_TRACE");
   end Tracing;

   function Us (D : Duration) return Long_Long_Integer is
     (if D < 0.0 then 0 else Long_Long_Integer (D * 1_000_000.0));

   function Img (N : Long_Long_Integer) return String is
     (Ada.Strings.Fixed.Trim (Long_Long_Integer'Image (N), Ada.Strings.Both));

   procedure Trace (Line : String) is
   begin
      if Tracing then
         Mail_Log.Write ("imap-trace: " & Line);
      end if;
   end Trace;

   package Name_Sets is new Ada.Containers.Indefinite_Hashed_Sets
     (String, Ada.Strings.Hash, "=");
   package Name_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (String, String, Ada.Strings.Hash, "=");

   --  What a mailbox looked like when its last check completed: with
   --  CONDSTORE, SELECT alone tells whether anything changed since. Only the
   --  worker touches this.
   Epoch : constant Ada.Calendar.Time := Ada.Calendar.Time_Of (1970, 1, 1);
   type Sync_Mark is record
      Validity : unsigned := 0;
      Next     : unsigned := 0;
      Mod_Seq  : unsigned_long_long := 0;
      --  When the local maildir was last scanned for this mark: if another
      --  program changed it since, the files are looked at again.
      Cur_Time : Ada.Calendar.Time := Epoch;
      New_Time : Ada.Calendar.Time := Epoch;
   end record;
   package Mark_Maps is new Ada.Containers.Indefinite_Hashed_Maps
     (String, Sync_Mark, Ada.Strings.Hash, "=");
   Marks : Mark_Maps.Map;
   --  The status LIST-STATUS reported for this account's mailboxes, before
   --  any of them was selected. Only the worker touches this.
   Fresh_Marks : Mark_Maps.Map;

   Pending : constant String := "/.grumpydove-pending";
   Unsubscribed : constant String := "/.grumpydove-unsubscribed";

   --  The messages a check set out to copy and has not: the start of their
   --  files' names, "imap.<validity>.", then a UID per line.
   Missing : constant String := "/.grumpydove-missing";

   function I_Open
     (Host : chars_ptr; Port, Security : int; User, Password : chars_ptr;
      Why : System.Address; Cap : size_t) return System.Address
   with Import, Convention => C, External_Name => "gd_imap_open";

   procedure I_Close (S : System.Address)
   with Import, Convention => C, External_Name => "gd_imap_close";

   function I_List (S : System.Address; Why : System.Address; Cap : size_t)
      return chars_ptr
   with Import, Convention => C, External_Name => "gd_imap_list";

   function I_List_Status
     (S : System.Address; Why : System.Address; Cap : size_t) return chars_ptr
   with Import, Convention => C, External_Name => "gd_imap_list_status";

   function I_Select
     (S : System.Address; Mailbox : chars_ptr;
      Validity, Next : access unsigned; Why : System.Address; Cap : size_t)
      return int
   with Import, Convention => C, External_Name => "gd_imap_select";

   function I_Select_Mark
     (S : System.Address; Mailbox : chars_ptr;
      Validity, Next : access unsigned;
      Mod_Seq : access unsigned_long_long;
      Why : System.Address; Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_imap_select_mark";

   function I_Store
     (S : System.Address; Uid : unsigned; Add : int; Why : System.Address;
      Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_imap_store";

   function I_Store_Flagged
     (S : System.Address; Uid : unsigned; Add : int; Why : System.Address;
      Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_imap_store_flagged";

   function I_Move
     (S : System.Address; Uid : unsigned; Mailbox : chars_ptr;
      Why : System.Address; Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_imap_move";

   function I_Append
     (S : System.Address; Mailbox : chars_ptr; Seen : int; Data : System.Address;
      Length : size_t; Why : System.Address; Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_imap_append";

   function I_Rename
     (S : System.Address; From, To : chars_ptr; Why : System.Address;
      Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_imap_rename";

   function I_Delete
     (S : System.Address; Mailbox : chars_ptr; Why : System.Address;
      Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_imap_delete";

   function I_Subscribe
     (S : System.Address; Mailbox : chars_ptr; On : int; Why : System.Address;
      Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_imap_subscribe";

   function I_Lsub (S : System.Address; Why : System.Address; Cap : size_t)
      return chars_ptr
   with Import, Convention => C, External_Name => "gd_imap_lsub";

   function I_Create
     (S : System.Address; Mailbox : chars_ptr; Why : System.Address; Cap : size_t)
      return int
   with Import, Convention => C, External_Name => "gd_imap_create";

   function I_Count
     (S : System.Address; Mailbox : chars_ptr; Count : access unsigned;
      Why : System.Address; Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_imap_count";

   function I_Uids
     (S : System.Address; Limit : unsigned; Why : System.Address; Cap : size_t)
      return chars_ptr
   with Import, Convention => C, External_Name => "gd_imap_uids";

   function I_Body
     (S : System.Address; Uid : unsigned; Length : access size_t;
      Why : System.Address; Cap : size_t) return System.Address
   with Import, Convention => C, External_Name => "gd_imap_body";

   type Uid_Array is array (Natural range <>) of unsigned;

   --  Several messages in one UID FETCH: a batch's bodies are indexed like
   --  the UIDs asked for, and freed together.
   function I_Bodies
     (S : System.Address; Uids : System.Address; Count : size_t;
      Why : System.Address; Cap : size_t) return System.Address
   with Import, Convention => C, External_Name => "gd_imap_bodies";

   function I_Body_Data
     (B : System.Address; Index : size_t; Length : access size_t)
      return System.Address
   with Import, Convention => C, External_Name => "gd_bodies_data";

   procedure I_Free_Bodies (B : System.Address)
   with Import, Convention => C, External_Name => "gd_bodies_free";

   procedure C_Free (Text : System.Address)
   with Import, Convention => C, External_Name => "gd_imap_free";

   procedure C_Free_Text (Text : chars_ptr)
   with Import, Convention => C, External_Name => "gd_imap_free";

   --  The same for JMAP (jmap_shim.h): a message's key is its JMAP id.
   function J_Open
     (Where, User, Secret : chars_ptr; Why : System.Address; Cap : size_t)
      return System.Address
   with Import, Convention => C, External_Name => "gd_jmap_open";

   procedure J_Close (S : System.Address)
   with Import, Convention => C, External_Name => "gd_jmap_close";

   function J_List (S : System.Address; Why : System.Address; Cap : size_t)
      return chars_ptr
   with Import, Convention => C, External_Name => "gd_jmap_list";

   function J_Lsub (S : System.Address; Why : System.Address; Cap : size_t)
      return chars_ptr
   with Import, Convention => C, External_Name => "gd_jmap_lsub";

   function I_Role (S : System.Address; Role : chars_ptr) return chars_ptr
   with Import, Convention => C, External_Name => "gd_imap_role";

   function J_Role (S : System.Address; Role : chars_ptr) return chars_ptr
   with Import, Convention => C, External_Name => "gd_jmap_role";

   function J_Select
     (S : System.Address; Mailbox : chars_ptr; Why : System.Address;
      Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_jmap_select";

   function J_Ids
     (S : System.Address; Limit : unsigned; Why : System.Address; Cap : size_t)
      return chars_ptr
   with Import, Convention => C, External_Name => "gd_jmap_ids";

   function J_Body
     (S : System.Address; Id : chars_ptr; Length : access size_t;
      Why : System.Address; Cap : size_t) return System.Address
   with Import, Convention => C, External_Name => "gd_jmap_body";

   function J_Store
     (S : System.Address; Id : chars_ptr; Add : int; Why : System.Address;
      Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_jmap_store";

   function J_Store_Flagged
     (S : System.Address; Id : chars_ptr; Add : int; Why : System.Address;
      Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_jmap_store_flagged";

   function J_Move
     (S : System.Address; Id, Mailbox : chars_ptr; Why : System.Address;
      Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_jmap_move";

   function J_Append
     (S : System.Address; Mailbox : chars_ptr; Seen : int; Data : System.Address;
      Length : size_t; Why : System.Address; Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_jmap_append";

   function J_Create
     (S : System.Address; Mailbox : chars_ptr; Why : System.Address; Cap : size_t)
      return int
   with Import, Convention => C, External_Name => "gd_jmap_create";

   function J_Rename
     (S : System.Address; From, To : chars_ptr; Why : System.Address;
      Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_jmap_rename";

   function J_Delete
     (S : System.Address; Mailbox : chars_ptr; Why : System.Address;
      Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_jmap_delete";

   function J_Subscribe
     (S : System.Address; Mailbox : chars_ptr; On : int; Why : System.Address;
      Cap : size_t) return int
   with Import, Convention => C, External_Name => "gd_jmap_subscribe";

   --  The account being checked speaks JMAP. Only the worker sets and reads it.
   Jmap : Boolean := False;

   procedure C_Close (S : System.Address) is
   begin
      if Jmap then J_Close (S); else I_Close (S); end if;
   end C_Close;

   function C_List (S : System.Address; Why : System.Address; Cap : size_t)
      return chars_ptr is
     (if Jmap then J_List (S, Why, Cap) else I_List (S, Why, Cap));

   function C_Lsub (S : System.Address; Why : System.Address; Cap : size_t)
      return chars_ptr is
     (if Jmap then J_Lsub (S, Why, Cap) else I_Lsub (S, Why, Cap));

   --  A JMAP mailbox has no UIDVALIDITY: its ids never change.
   function C_Select
     (S : System.Address; Mailbox : chars_ptr;
      Validity, Next : access unsigned; Why : System.Address; Cap : size_t)
      return int is
   begin
      if Jmap then
         Validity.all := 0;
         Next.all := 0;
         return J_Select (S, Mailbox, Why, Cap);
      end if;
      return I_Select (S, Mailbox, Validity, Next, Why, Cap);
   end C_Select;

   function C_Select_Mark
     (S : System.Address; Mailbox : chars_ptr;
      Validity, Next : access unsigned;
      Mod_Seq : access unsigned_long_long;
      Why : System.Address; Cap : size_t) return int is
   begin
      if Jmap then
         Mod_Seq.all := 0;
         return C_Select (S, Mailbox, Validity, Next, Why, Cap);
      end if;
      return I_Select_Mark (S, Mailbox, Validity, Next, Mod_Seq, Why, Cap);
   end C_Select_Mark;

   --  Key: a UID's digits for IMAP, which raise Constraint_Error if they are
   --  none, a JMAP id for JMAP.
   function C_Store
     (S : System.Address; Key : String; Add : int; Why : System.Address;
      Cap : size_t) return int
   is
   begin
      if Jmap then
         declare
            Id : chars_ptr := New_String (Key);
            Done : constant int := J_Store (S, Id, Add, Why, Cap);
         begin
            Free (Id);
            return Done;
         end;
      end if;
      return I_Store (S, unsigned'Value (Key), Add, Why, Cap);
   end C_Store;

   --  The same for the Flagged flag: the star.
   function C_Store_Flagged
     (S : System.Address; Key : String; Add : int; Why : System.Address;
      Cap : size_t) return int
   is
   begin
      if Jmap then
         declare
            Id : chars_ptr := New_String (Key);
            Done : constant int := J_Store_Flagged (S, Id, Add, Why, Cap);
         begin
            Free (Id);
            return Done;
         end;
      end if;
      return I_Store_Flagged (S, unsigned'Value (Key), Add, Why, Cap);
   end C_Store_Flagged;

   function C_Move
     (S : System.Address; Key : String; Mailbox : chars_ptr;
      Why : System.Address; Cap : size_t) return int
   is
   begin
      if Jmap then
         declare
            Id : chars_ptr := New_String (Key);
            Done : constant int := J_Move (S, Id, Mailbox, Why, Cap);
         begin
            Free (Id);
            return Done;
         end;
      end if;
      return I_Move (S, unsigned'Value (Key), Mailbox, Why, Cap);
   end C_Move;

   function C_Append
     (S : System.Address; Mailbox : chars_ptr; Seen : int; Data : System.Address;
      Length : size_t; Why : System.Address; Cap : size_t) return int is
     (if Jmap then J_Append (S, Mailbox, Seen, Data, Length, Why, Cap)
      else I_Append (S, Mailbox, Seen, Data, Length, Why, Cap));

   function C_Rename
     (S : System.Address; From, To : chars_ptr; Why : System.Address;
      Cap : size_t) return int is
     (if Jmap then J_Rename (S, From, To, Why, Cap)
      else I_Rename (S, From, To, Why, Cap));

   function C_Delete
     (S : System.Address; Mailbox : chars_ptr; Why : System.Address;
      Cap : size_t) return int is
     (if Jmap then J_Delete (S, Mailbox, Why, Cap)
      else I_Delete (S, Mailbox, Why, Cap));

   function C_Subscribe
     (S : System.Address; Mailbox : chars_ptr; On : int; Why : System.Address;
      Cap : size_t) return int is
     (if Jmap then J_Subscribe (S, Mailbox, On, Why, Cap)
      else I_Subscribe (S, Mailbox, On, Why, Cap));

   function C_Create
     (S : System.Address; Mailbox : chars_ptr; Why : System.Address; Cap : size_t)
      return int is
     (if Jmap then J_Create (S, Mailbox, Why, Cap)
      else I_Create (S, Mailbox, Why, Cap));

   --  "key<TAB>flags" lines: UIDs for IMAP, ids for JMAP.
   function C_Uids
     (S : System.Address; Limit : unsigned; Why : System.Address; Cap : size_t)
      return chars_ptr is
     (if Jmap then J_Ids (S, Limit, Why, Cap) else I_Uids (S, Limit, Why, Cap));

   function C_Body
     (S : System.Address; Key : String; Length : access size_t;
      Why : System.Address; Cap : size_t) return System.Address
   is
   begin
      if Jmap then
         declare
            Id : chars_ptr := New_String (Key);
            Data : constant System.Address := J_Body (S, Id, Length, Why, Cap);
         begin
            Free (Id);
            return Data;
         end;
      end if;
      return I_Body (S, unsigned'Value (Key), Length, Why, Cap);
   end C_Body;

   --  The name of the mailbox the server gives this role, or "".
   function Role (S : System.Address; Name : String) return String is
      R : chars_ptr := New_String (Name);
      P : constant chars_ptr :=
        (if Jmap then J_Role (S, R) else I_Role (S, R));
   begin
      Free (R);
      if P = Null_Ptr then
         return "";
      end if;
      return Text : constant String := Value (P) do
         C_Free_Text (P);
      end return;
   end Role;

   --  How this disk names a message of the mailbox: imap.<uidvalidity>. or
   --  jmap., then its key.
   function Prefix_Of (Validity : unsigned) return String;

   function Sync (Fd : int) return int
   with Import, Convention => C, External_Name => "fsync";

   protected Channel is
      procedure Open;
      procedure Close;
      procedure Stop;
      function Stopped return Boolean;
      procedure Put (Line : String);
      procedure Take (Cap : Natural; Text : out Unbounded_String;
                      Busy : out Boolean);
   private
      Lines     : Unbounded_String;
      Running   : Boolean := False;
      Cancelled : Boolean := False;
   end Channel;

   protected body Channel is
      procedure Open is
      begin
         Lines := Null_Unbounded_String;
         Running := True;
         Cancelled := False;
      end Open;

      procedure Close is
      begin
         Running := False;
      end Close;

      procedure Stop is
      begin
         Cancelled := True;
      end Stop;

      function Stopped return Boolean is (Cancelled);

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

   --  RFC 3501's modified UTF-7, from UTF-8.
   function Encoded (Name : String) return String is
      Alphabet : constant String :=
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+,";
      Result : Unbounded_String;
      Bits, Count : Natural := 0;
      Open : Boolean := False;
      I : Natural := Name'First;

      procedure Unit (Value : Natural) is
      begin
         if not Open then
            Append (Result, '&');
            Open := True;
         end if;
         Bits := Bits * 65536 + Value;
         Count := Count + 16;
         while Count >= 6 loop
            Count := Count - 6;
            Append (Result, Alphabet (Alphabet'First + Bits / 2 ** Count));
            Bits := Bits mod 2 ** Count;
         end loop;
      end Unit;

      procedure Close is
      begin
         if Open then
            if Count > 0 then
               Append (Result,
                       Alphabet (Alphabet'First + Bits * 2 ** (6 - Count)));
            end if;
            Append (Result, '-');
            Open := False;
            Bits := 0;
            Count := 0;
         end if;
      end Close;
   begin
      while I <= Name'Last loop
         declare
            B : constant Natural := Character'Pos (Name (I));
            Len : constant Natural :=
              (if B < 16#80# then 1 elsif B < 16#E0# then 2
               elsif B < 16#F0# then 3 else 4);
            Code : Natural :=
              (case Len is when 1 => B, when 2 => B mod 32,
                  when 3 => B mod 16, when others => B mod 8);
         begin
            if I + Len - 1 > Name'Last then
               exit;
            end if;
            for K in 1 .. Len - 1 loop
               Code := Code * 64 + Character'Pos (Name (I + K)) mod 64;
            end loop;
            if Code in 32 .. 126 then
               Close;
               Append (Result,
                       (if Name (I) = '&' then "&-" else [1 => Name (I)]));
            elsif Code >= 16#1_0000# then
               Unit (16#D800# + (Code - 16#1_0000#) / 1024);
               Unit (16#DC00# + (Code - 16#1_0000#) mod 1024);
            else
               Unit (Code);
            end if;
            I := I + Len;
         end;
      end loop;
      Close;
      return To_String (Result);
   end Encoded;

   --  A mailbox name typed by the user, as the server spells it.
   function Spelled (Name : String) return String is
     (if Jmap then Name else Encoded (Name));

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

   function Image (N : unsigned) return String is
     (Ada.Strings.Fixed.Trim (N'Image, Ada.Strings.Both));

   function Prefix_Of (Validity : unsigned) return String is
     (if Jmap then "jmap." else "imap." & Image (Validity) & ".");

   function Safe (Part : String) return Boolean renames Mail_Folders.Safe;

   --  The directory of a mailbox, or "" if its name cannot be one.
   function Local_Path (Base, Name : String; Delimiter : Character)
      return String
   is
      Result : Unbounded_String := To_Unbounded_String (Base);
      Start  : Positive := Name'First;
   begin
      for I in Name'First .. Name'Last + 1 loop
         if I > Name'Last or else Name (I) = Delimiter then
            declare
               Part : constant String := Name (Start .. I - 1);
            begin
               if not Safe (Part) then
                  return "";
               end if;
               Append (Result, "/" & Part
                       & (if I > Name'Last then "" else ".sbd"));
               Start := I + 1;
            end;
         end if;
      end loop;
      return To_String (Result);
   end Local_Path;

   --  On the heap: a message can be larger than the worker's stack.
   type Text_Access is access String;
   procedure Free is new Ada.Unchecked_Deallocation (String, Text_Access);

   --  The whole file, or null when it cannot be read to its end.
   function Whole_File (Path : String) return Text_Access is
      use GNAT.OS_Lib;
      Fd   : constant File_Descriptor := Open_Read (Path, Binary);
      Data : Text_Access;
      Got  : Natural := 0;
      N    : Integer;
   begin
      if Fd = Invalid_FD then
         return null;
      end if;
      Data := new String
        (1 .. Natural (Long_Integer'Max (File_Length (Fd), 0)));
      while Got < Data'Last loop
         N := Read (Fd, Data (Got + 1)'Address, Data'Last - Got);
         exit when N <= 0;
         Got := Got + N;
      end loop;
      Close (Fd);
      if Got < Data'Last then
         Free (Data);
      end if;
      return Data;
   end Whole_File;

   --  "" also for a file that cannot be read.
   function Read_File (Path : String) return String is
      Data : Text_Access := Whole_File (Path);
   begin
      if Data = null then
         return "";
      end if;
      return R : constant String := Data.all do
         Free (Data);
      end return;
   end Read_File;

   --  A file's name without its flags, which change while it waits.
   function Base_Of (File : String) return String is
      Mark : constant Natural := Ada.Strings.Fixed.Index (File, ":2,");
   begin
      return (if Mark = 0 then File else File (File'First .. Mark - 1));
   end Base_Of;

   --  The message of the Maildir Dir named as File, flags aside: its path
   --  now, or "".
   function Message_Now (Dir, File : String) return String is
      use GNAT.Directory_Operations;
      Base   : constant String := Base_Of (File);
      Handle : Dir_Type;
      Name   : String (1 .. 1024);
      Last   : Natural;
   begin
      if GNAT.OS_Lib.Is_Regular_File (Dir & "/cur/" & File) then
         return Dir & "/cur/" & File;
      end if;
      for Sub of Name_Sets.Set'(["/cur/", "/new/"]) loop
         if GNAT.OS_Lib.Is_Directory (Dir & Sub) then
            Open (Handle, Dir & Sub);
            loop
               Read (Handle, Name, Last);
               exit when Last = 0;
               if Base_Of (Name (1 .. Last)) = Base then
                  Close (Handle);
                  return Dir & Sub & Name (1 .. Last);
               end if;
            end loop;
            Close (Handle);
         end if;
      end loop;
      return "";
   end Message_Now;

   --  Bare LF as CRLF, which is all the server accepts in a message.
   function Wire (Text : String) return String is
      Result : Unbounded_String;
   begin
      for I in Text'Range loop
         if Text (I) = LF
           and then (I = Text'First or else Text (I - 1) /= Character'Val (13))
         then
            Append (Result, Character'Val (13));
         end if;
         Append (Result, Text (I));
      end loop;
      return To_String (Result);
   end Wire;

   function Starts (S, Head : String) return Boolean is
     (S'Length >= Head'Length
      and then S (S'First .. S'First + Head'Length - 1) = Head);

   function Pending_Files (Dir : String) return Name_Sets.Set is
      use Ada.Directories;
      Result : Name_Sets.Set;
      Search : Search_Type;
      Item   : Directory_Entry_Type;
   begin
      if Exists (Dir & Pending) then
         Start_Search (Search, Dir & Pending, "",
                       [Ordinary_File => True, others => False]);
         while More_Entries (Search) loop
            Get_Next_Entry (Search, Item);
            declare
               Name : constant String := Simple_Name (Item);
            begin
               --  Write_Record's half-made file is not a record yet.
               if Name'Length < 4
                 or else Name (Name'Last - 3 .. Name'Last) /= ".tmp"
               then
                  Result.Include (Name);
               end if;
            end;
         end loop;
         End_Search (Search);
      end if;
      return Result;
   end Pending_Files;

   function Local_Ready (Dir : String) return Boolean is
     (Ada.Directories.Exists (Dir & "/cur")
      and then Ada.Directories.Exists (Dir & "/new")
      and then Pending_Files (Dir).Is_Empty);

   function Dir_Time (Path : String) return Ada.Calendar.Time is
   begin
      return Ada.Directories.Modification_Time (Path);
   exception
      when others => return Epoch;
   end Dir_Time;

   function Same_Mark (A, B : Sync_Mark) return Boolean is
     (A.Validity = B.Validity
      and then A.Next = B.Next
      and then A.Mod_Seq = B.Mod_Seq);

   function Local_Matches (M : Sync_Mark; Dir : String) return Boolean is
     (Local_Ready (Dir)
      and then Dir_Time (Dir & "/cur") = M.Cur_Time
      and then Dir_Time (Dir & "/new") = M.New_Time);

   function Has_Marks (Base : String) return Boolean is
      Prefix : constant String := Base & Tab;
   begin
      for C in Marks.Iterate loop
         declare
            K : constant String := Mark_Maps.Key (C);
         begin
            if K'Length > Prefix'Length
              and then K (K'First .. K'First + Prefix'Length - 1) = Prefix
            then
               return True;
            end if;
         end;
      end loop;
      return False;
   end Has_Marks;

   --  Asks for all mailboxes' status in one command; failure or an old
   --  server simply leaves Fresh_Marks empty and each mailbox is selected
   --  as before.
   procedure Load_Statuses (S : System.Address; Base : String) is
      Why  : aliased char_array (1 .. Why_Size) := [others => nul];
      Text : constant chars_ptr := I_List_Status (S, Why'Address, Why_Size);
   begin
      Fresh_Marks.Clear;
      if Text = Null_Ptr then
         Trace ("list-status unavailable: " & To_Ada (Why));
         return;
      end if;
      declare
         Raw : constant String := Value (Text);
         I   : Natural := Raw'First;
      begin
         while I <= Raw'Last loop
            declare
               Stop : constant Natural :=
                 Ada.Strings.Fixed.Index (Raw (I .. Raw'Last), [1 => LF]);
            begin
               exit when Stop = 0;
               declare
                  Line : constant String := Raw (I .. Stop - 1);
                  T1   : Natural := 0;
                  T2   : Natural := 0;
                  T3   : Natural := 0;
               begin
                  if Line'Length > 0 then
                     T1 := Ada.Strings.Fixed.Index (Line, [1 => Tab]);
                     if T1 > 0 and then T1 < Line'Last then
                        T2 := Ada.Strings.Fixed.Index
                          (Line (T1 + 1 .. Line'Last), [1 => Tab]);
                        if T2 > 0 and then T2 < Line'Last then
                           T3 := Ada.Strings.Fixed.Index
                             (Line (T2 + 1 .. Line'Last), [1 => Tab]);
                        end if;
                     end if;
                  end if;
                  if T3 > 0 and then T3 < Line'Last then
                     declare
                        Name  : constant String := Line (Line'First .. T1 - 1);
                        V     : constant unsigned :=
                          unsigned'Value (Line (T1 + 1 .. T2 - 1));
                        Next  : constant unsigned :=
                          unsigned'Value (Line (T2 + 1 .. T3 - 1));
                        Mod_Seq : constant unsigned_long_long :=
                          unsigned_long_long'Value (Line (T3 + 1 .. Line'Last));
                     begin
                        if Mod_Seq /= 0 then
                           Fresh_Marks.Include
                             (Base & Tab & Name,
                              (Validity => V, Next => Next, Mod_Seq => Mod_Seq,
                               Cur_Time => Epoch, New_Time => Epoch));
                        end if;
                     end;
                  end if;
               exception
                  when others => null;
               end;
               I := Stop + 1;
            end;
         end loop;
      end;
      C_Free_Text (Text);
      Trace ("list-status loaded "
             & Img (Long_Long_Integer (Fresh_Marks.Length)));
   end Load_Statuses;

   function Server_Name (Place : String; Delimiter : Character) return String;

   --  Carries the user's changes in this selected mailbox to the server. What
   --  the server refuses stays for the next check and is reported.
   procedure Flush
     (S : System.Address; Dir, Base, Name : String; Delimiter : Character;
      Validity : unsigned; Trash : String)
   is
      use GNAT.OS_Lib;
      Why : aliased char_array (1 .. Why_Size) := [others => nul];

      --  Whether the Maildir Where holds the message Head, flags aside.
      function Holds (Where, Head : String) return Boolean is
         use Ada.Directories;
         Search : Search_Type;
         Found  : Boolean := False;
      begin
         for Sub of Name_Sets.Set'(["/cur", "/new"]) loop
            if not Found and then Exists (Where & Sub) then
               Start_Search (Search, Where & Sub, Head & ":2,*");
               Found := More_Entries (Search);
               End_Search (Search);
            end if;
         end loop;
         return Found or else Is_Regular_File (Where & "/new/" & Head);
      end Holds;

      --  Whether the note is about the message that has its UID now. After a
      --  new UIDVALIDITY the UID is some other message's, or no one's. Notes
      --  of older versions may not name the file: then it must be here, or
      --  where it was moved.
      function Current (Stem, Kind, Note : String) return Boolean is
         Mine : constant String := Prefix_Of (Validity) & Stem;
         Cut  : constant Natural := Ada.Strings.Fixed.Index (Note, [1 => LF]);
      begin
         if Jmap
           or else Kind not in "seen" | "unseen" | "starred" | "unstarred"
                               | "move"
         then
            return True;
         elsif Kind = "move" then
            return (if Cut > 0 then Note (Cut + 1 .. Note'Last) = Mine
                    else Holds (Note, Mine));
         end if;
         if Note /= "" then
            return Note = Mine;
         end if;
         --  Marked, then moved: it is where its move says.
         return Holds (Dir, Mine)
           or else (Is_Regular_File (Dir & Pending & "/" & Stem & ".move")
                    and then Current
                      (Stem, "move",
                       Read_File (Dir & Pending & "/" & Stem & ".move")));
      end Current;

      procedure Run (File : String) is
         Path  : constant String := Dir & Pending & "/" & File;
         Dot   : constant Natural :=
           Ada.Strings.Fixed.Index (File, ".", Ada.Strings.Backward);
         Stem  : constant String :=
           (if Dot <= File'First then "" else File (File'First .. Dot - 1));
         Kind  : constant String :=
           (if Dot = 0 or else Dot >= File'Last then ""
            else File (Dot + 1 .. File'Last));
         Ok    : Boolean := False;
         Done  : Boolean;
      begin
         if Stem = "" or else Kind = "" then
            Delete_File (Path, Done);  -- not one of ours
            return;
         end if;
         if not Current (Stem, Kind,
                         (if Kind = "append" then "" else Read_File (Path)))
         then
            Channel.Put ("!" & Tab & Clean (Name) & ": the server has numbered"
                         & " its messages anew; a message "
                         & (if Kind = "move" then "moved"
                            else "marked "
                                 & (if Kind = "seen" then "read"
                                    elsif Kind = "unseen" then "unread"
                                    elsif Kind = "starred" then "with a star"
                                    else "without a star"))
                         & " here is not changed there");
            Ok := True;
         elsif Kind = "seen" or else Kind = "unseen" then
            Ok := C_Store (S, Stem,
                           (if Kind = "seen" then 1 else 0),
                           Why'Address, Why_Size) /= 0;
         elsif Kind = "starred" or else Kind = "unstarred" then
            Ok := C_Store_Flagged (S, Stem,
                                   (if Kind = "starred" then 1 else 0),
                                   Why'Address, Why_Size) /= 0;
         elsif Kind = "append" then
            declare
               --  The note is named as the file, which may have other flags
               --  since: read, answered or flagged while it waited.
               From : constant String := Message_Now (Dir, Stem);
               Raw  : Text_Access :=
                 (if From = "" then null else Whole_File (From));
            begin
               if From = "" then
                  Ok := True;  -- it has left this mailbox again
               elsif Raw = null then
                  Channel.Put ("!" & Tab & Clean (Name) & ": cannot read "
                               & Clean (From)
                               & ", it waits for the next check");
                  return;
               elsif Raw'Length = 0 then
                  Ok := True;  -- nothing the server would take
                  Free (Raw);
               else
                  declare
                     Data : aliased constant String := Wire (Raw.all);
                     Box  : chars_ptr := New_String (Name);
                  begin
                     Free (Raw);
                     Ok := C_Append (S, Box, 1, Data'Address,
                                     size_t (Data'Length),
                                     Why'Address, Why_Size) /= 0;
                     Free (Box);
                  end;
                  if Ok then
                     --  It comes back with its UID.
                     Delete_File (Message_Now (Dir, Stem), Done);
                  end if;
               end if;
            end;
         elsif Kind = "move" then
            declare
               Record_Text : constant String := Read_File (Path);
               Cut    : constant Natural :=
                 Ada.Strings.Fixed.Index (Record_Text, [1 => LF]);
               --  The goal, then the file's name, which older notes lack.
               Goal   : constant String :=
                 (if Cut = 0 then Record_Text
                  else Record_Text (Record_Text'First .. Cut - 1));
               Inside : constant Boolean := Starts (Goal, Base & "/");
               Local_Trash : constant String := Mail_Folders.Root & "/Local/Trash";
               Target : constant String :=
                 (if Inside
                  then Server_Name (Goal (Goal'First + Base'Length + 1 .. Goal'Last),
                                    Delimiter)
                  elsif Goal = Local_Trash then Trash else "");
               Box    : chars_ptr := New_String (Target);
            begin
               if Target = "" then
                  --  To Local the server's copy stays; to Trash with none known
                  --  the same, and the user is told.
                  if Goal = Local_Trash then
                     Channel.Put ("!" & Tab & "no Trash on the server: "
                                  & "a message stays in " & Clean (Name));
                  end if;
                  Ok := True;
               else
                  --  Read or unread and the star here go first, under the UID
                  --  it has until the move, which carries them: the copy that
                  --  comes back is as the user left it, not new again. A
                  --  refusal leaves the server's flags, as before.
                  if Ada.Directories.Exists (Goal & "/cur") then
                     declare
                        use Ada.Directories;
                        Head   : constant String :=
                          Prefix_Of (Validity) & Stem & ":2,";
                        Search : Search_Type;
                        Item   : Directory_Entry_Type;
                     begin
                        Start_Search (Search, Goal & "/cur", Head & "*");
                        if More_Entries (Search) then
                           Get_Next_Entry (Search, Item);
                           declare
                              File : constant String := Simple_Name (Item);
                           begin
                              declare
                                 Flags : constant String :=
                                   File (File'First + Head'Length .. File'Last);
                              begin
                                 if C_Store
                                      (S, Stem,
                                       (if Ada.Strings.Fixed.Index
                                             (Flags, "S") > 0
                                        then 1 else 0),
                                       Why'Address, Why_Size) = 0
                                 then
                                    Channel.Put
                                      ("!" & Tab & Clean (Name) & ": read or "
                                       & "unread not sent before a move: "
                                       & To_Ada (Why));
                                 end if;
                                 if C_Store_Flagged
                                      (S, Stem,
                                       (if Ada.Strings.Fixed.Index
                                             (Flags, "F") > 0
                                        then 1 else 0),
                                       Why'Address, Why_Size) = 0
                                 then
                                    Channel.Put
                                      ("!" & Tab & Clean (Name) &
                                       ": star not sent before a move: "
                                       & To_Ada (Why));
                                 end if;
                              end;
                           end;
                        end if;
                        End_Search (Search);
                     end;
                  end if;
                  Ok := C_Move (S, Stem, Box, Why'Address,
                                Why_Size) /= 0;
                  --  Its copy here went with the goal if that is gone since.
                  if Ok and then Inside
                    and then Ada.Directories.Exists (Goal & "/cur")
                  then
                     declare
                        use Ada.Directories;
                        Head   : constant String :=
                          Prefix_Of (Validity) & Stem & ":2,";
                        Search : Search_Type;
                        Item   : Directory_Entry_Type;
                     begin
                        Start_Search (Search, Goal & "/cur", Head & "*");
                        while More_Entries (Search) loop
                           Get_Next_Entry (Search, Item);
                           Delete_File (Full_Name (Item));
                        end loop;
                        End_Search (Search);
                     end;
                  end if;
               end if;
               Free (Box);
            end;
         else
            Ok := True;  -- not one of ours
         end if;
         if Ok then
            Delete_File (Path, Done);
         else
            Channel.Put ("!" & Tab & Clean (Name) & ": " & To_Ada (Why));
         end if;
      exception
         when Error : others =>
            --  Leave it for the next check rather than lose it to a read
            --  or parse failure.
            Channel.Put ("!" & Tab & Clean (Name) & ": "
                         & Clean (Ada.Exceptions.Exception_Message (Error)));
      end Run;
   begin
      for File of Pending_Files (Dir) loop
         Run (File);
      end loop;
   end Flush;

   --  Parent: the name has mailboxes under it, so a server that cannot
   --  select it holds it as their container only, which is no error. Not so
   --  if it gave no answer, or if messages of it are here: it was selected
   --  once, and Prune would remove them for what may be a passing refusal.
   --  Cutoff > 0: what arrives is scored by the account's map, as
   --  Mail_Junk.Score.
   procedure Copy_Mailbox
     (S : System.Address; Persona, Base, Name : String; Delimiter : Character;
      Limit : unsigned; Parent : Boolean; Unselectable : in out Name_Sets.Set;
      Cutoff : Natural := 0)
   is
      use GNAT.OS_Lib;

      Dir     : constant String := Local_Path (Base, Name, Delimiter);
      Box     : chars_ptr := New_String (Name);
      Why     : aliased char_array (1 .. Why_Size) := [others => nul];
      V, Next : aliased unsigned := 0;
      Mod_Seq : aliased unsigned_long_long := 0;
      Mark_Key : constant String := Base & Tab & Name;
      Old_Mark : Sync_Mark;
      Have_Mark : Boolean := False;
      Failed  : Boolean := False;
      --  Copied unread: what the user is told is new. A message read, as
      --  one this program moved and the server gives back, is not.
      Copied  : Natural := 0;
      T_Start : constant Ada.Calendar.Time := Ada.Calendar.Clock;
      T_Tmp   : Ada.Calendar.Time;
      D_Select, D_Look, D_Uids, D_Loop, D_Body, D_Store, D_Score,
      D_Flag, D_Prune : Long_Long_Integer := 0;
      N_New, N_Scored, N_Flag : Natural := 0;
      Bytes : Long_Long_Integer := 0;
      Answer  : int;

      function Empty (Sub : String) return Boolean is
         use Ada.Directories;
         Search : Search_Type;
         Found  : Boolean;
      begin
         if not Exists (Dir & Sub) then
            return True;
         end if;
         Start_Search (Search, Dir & Sub, "",
                       [Ordinary_File => True, others => False]);
         Found := More_Entries (Search);
         End_Search (Search);
         return not Found;
      end Empty;
   begin
      if Dir = "" then
         Channel.Put ("!" & Tab & "mailbox name refused: " & Clean (Name));
         Free (Box);
         return;
      end if;
      --  LIST-STATUS already told us this mailbox is as the last complete
      --  check left it: no SELECT either.
      if not Jmap then
         declare
            MC : constant Mark_Maps.Cursor := Marks.Find (Mark_Key);
            FC : constant Mark_Maps.Cursor := Fresh_Marks.Find (Mark_Key);
         begin
            if Mark_Maps.Has_Element (MC)
              and then Mark_Maps.Has_Element (FC)
              and then Same_Mark
                (Mark_Maps.Element (MC), Mark_Maps.Element (FC))
              and then Mark_Maps.Element (MC).Mod_Seq /= 0
              and then Local_Matches (Mark_Maps.Element (MC), Dir)
            then
               Free (Box);
               Trace ("mailbox " & Clean (Name)
                      & " total_us=" & Img (Us (Ada.Calendar.Clock - T_Start))
                      & " select_us=0 modseq="
                      & Img (Long_Long_Integer (Mark_Maps.Element (MC).Mod_Seq))
                      & " skipped=1 status=1");
               Channel.Put
                 ("+" & Tab & Persona & Tab & Clean (Name) & Tab & "0");
               return;
            end if;
         end;
      end if;
      T_Tmp := Ada.Calendar.Clock;
      Answer := C_Select_Mark (S, Box, V'Access, Next'Access, Mod_Seq'Access,
                               Why'Address, Why_Size);
      if Answer <= 0 then
         Trace ("mailbox " & Clean (Name) & " select failed after "
                & Img (Us (Ada.Calendar.Clock - T_Tmp)) & " us");
         if Parent and then Answer = 0
           and then Ada.Characters.Handling.To_Upper (Name) /= "INBOX"
           and then Empty ("/cur") and then Empty ("/new")
           and then Empty (Pending)
         then
            Unselectable.Include (Name);
         else
            Channel.Put ("!" & Tab & Clean (Name) & ": " & To_Ada (Why));
         end if;
         Free (Box);
         return;
      end if;
      D_Select := Us (Ada.Calendar.Clock - T_Tmp);
      Free (Box);
      if Mod_Seq /= 0 then
         declare
            C : constant Mark_Maps.Cursor := Marks.Find (Mark_Key);
         begin
            if Mark_Maps.Has_Element (C) then
               Old_Mark := Mark_Maps.Element (C);
               Have_Mark := Old_Mark.Validity = V
                 and then Old_Mark.Next = Next
                 and then Old_Mark.Mod_Seq = Mod_Seq;
            end if;
         end;
      end if;
      if Have_Mark and then Local_Matches (Old_Mark, Dir) then
         --  Nothing on the server changed since the last complete check:
         --  no UID FETCH, no local scan, no pruning.
         Trace ("mailbox " & Clean (Name)
                & " total_us=" & Img (Us (Ada.Calendar.Clock - T_Start))
                & " select_us=" & Img (D_Select)
                & " modseq=" & Img (Long_Long_Integer (Mod_Seq))
                & " skipped=1");
         Channel.Put ("+" & Tab & Persona & Tab & Clean (Name) & Tab & "0");
         return;
      end if;
      if Have_Mark then
         --  The mark was not usable (missing local files or changes of ours
         --  pending): if this pass fails, do not let it skip the retry.
         Marks.Delete (Mark_Key);
      end if;
      if not Ada.Directories.Exists (Dir & "/cur") then
         Ada.Directories.Create_Path (Dir & "/cur");
         Ada.Directories.Create_Path (Dir & "/new");
         Ada.Directories.Create_Path (Dir & "/tmp");
         Channel.Put ("*" & Tab & Clean (Name));
      end if;

      declare
         Prefix : constant String := Prefix_Of (V);
         Have   : Name_Maps.Map;  -- key to "/cur/<file>"
         Top    : unsigned := 0;
         Bottom : unsigned := unsigned'Last;

         --  Notes the messages here; those below Below leave this disk.
         procedure Look (Sub : String; Below : unsigned := 0) is
            use GNAT.Directory_Operations;
            Handle : Dir_Type;
            Item   : String (1 .. 1024);
            Last   : Natural;
            Done   : Boolean;
         begin
            Open (Handle, Dir & Sub);
            loop
               Read (Handle, Item, Last);
               exit when Last = 0;
               if Last > Prefix'Length
                 and then Item (1 .. Prefix'Length) = Prefix
               then
                  declare
                     Mark : constant Natural :=
                       Ada.Strings.Fixed.Index (Item (1 .. Last), ":2,");
                     Stop : constant Natural :=
                       (if Mark = 0 then Last else Mark - 1);
                     Key  : constant String := Item (Prefix'Length + 1 .. Stop);
                     --  A JMAP id has no order: 0 keeps it from Below.
                     Uid  : constant unsigned :=
                       (if Jmap then (if Key = "" then raise Constraint_Error
                                      else 0)
                        else unsigned'Value (Key));
                  begin
                     if Jmap then
                        Have.Include (Key, Sub & "/" & Item (1 .. Last));
                     elsif Uid < Below then
                        Delete_File (Dir & Sub & "/" & Item (1 .. Last), Done);
                        if not Done then
                           Failed := True;
                           Channel.Put ("!" & Tab & "cannot remove an old"
                                        & " message in " & Clean (Name));
                        end if;
                     else
                        Have.Include (Image (Uid), Sub & "/" & Item (1 .. Last));
                        Top := unsigned'Max (Top, Uid);
                        Bottom := unsigned'Min (Bottom, Uid);
                     end if;
                  exception
                     when Constraint_Error =>
                        null;  -- not one of ours
                  end;
               end if;
            end loop;
            Close (Handle);
         end Look;

         function Waiting (Uid : String) return Boolean is
           (Is_Regular_File (Dir & Pending & "/" & Uid & ".seen")
            or else Is_Regular_File (Dir & Pending & "/" & Uid & ".unseen")
            or else Is_Regular_File (Dir & Pending & "/" & Uid & ".starred")
            or else Is_Regular_File (Dir & Pending & "/" & Uid & ".unstarred")
            or else Is_Regular_File (Dir & Pending & "/" & Uid & ".move"));

         --  What the last check left out, by key.
         function Left_Out return Name_Sets.Set is
            Text   : constant String := Read_File (Dir & Missing);
            Result : Name_Sets.Set;
            Start  : Positive := Text'First;
            Head   : Boolean := True;
         begin
            for I in Text'Range loop
               if Text (I) = LF then
                  exit when Head and then Text (Start .. I - 1) /= Prefix;
                  if not Head then
                     Result.Include (Text (Start .. I - 1));
                  end if;
                  Head := False;
                  Start := I + 1;
               end if;
            end loop;
            return Result;
         end Left_Out;

         --  Written before the first is copied, so that a check cut short in
         --  any way leaves it behind.
         procedure Note_Missing (Keys : Name_Sets.Set) is
            Path : constant String := Dir & Missing;
            Text : Unbounded_String;
            Fd   : File_Descriptor;
            Ok   : Boolean;
         begin
            if Keys.Is_Empty then
               if Is_Regular_File (Path) then
                  Delete_File (Path, Ok);
               end if;
               return;
            end if;
            Append (Text, Prefix & LF);
            for K of Keys loop
               Append (Text, K & LF);
            end loop;
            Fd := Create_File (Path & ".tmp", Binary);
            Ok := Fd /= Invalid_FD;
            if Ok then
               declare
                  Data : constant String := To_String (Text);
               begin
                  Ok := Write (Fd, Data'Address, Data'Length) = Data'Length
                    and then Sync (int (Fd)) = 0;
                  Close (Fd);
               end;
               if Ok then
                  Rename_File (Path & ".tmp", Path, Ok);
               end if;
            end if;
            if not Ok then
               Channel.Put ("!" & Tab & "cannot write " & Clean (Path));
            end if;
         end Note_Missing;

         Uids : chars_ptr;
      begin
         T_Tmp := Ada.Calendar.Clock;
         Look ("/cur");
         Look ("/new");
         D_Look := Us (Ada.Calendar.Clock - T_Tmp);
         T_Tmp := Ada.Calendar.Clock;
         Uids := C_Uids (S, Limit, Why'Address, Why_Size);
         D_Uids := Us (Ada.Calendar.Clock - T_Tmp);
         if Uids = Null_Ptr then
            Trace ("mailbox " & Clean (Name) & " uids failed after "
                   & Img (Us (Ada.Calendar.Clock - T_Start)) & " us");
            Channel.Put ("!" & Tab & Clean (Name) & ": " & To_Ada (Why));
            return;
         end if;
         declare
            List   : constant String := Value (Uids);
            I      : Positive := List'First;
            Seen   : Natural := 0;
            Low    : unsigned := unsigned'Last;
            Listed : Name_Sets.Set;
            Wanted : Name_Sets.Set;  -- IMAP only: to be copied, not yet here
            Done   : Boolean;
            T_Loop : Ada.Calendar.Time;

            type Todo_Item is record
               First : Positive;
               Mid   : Positive;
               Stop  : Positive;
               Uid   : unsigned;
            end record;
            package Todo_Vectors is new Ada.Containers.Vectors
              (Index_Type => Positive, Element_Type => Todo_Item);
            Todo : Todo_Vectors.Vector;

            --  A message copied from the server: written beside the others,
            --  scored where asked, and put in cur with the server's flags.
            procedure Store
              (Key, Flags : String; Data : System.Address; Size : size_t)
            is
               Name_In_Cur : constant String :=
                 Prefix & Key & ":2," & Flags;
               Temp : constant String := Dir & "/tmp/" & Name_In_Cur;
               T_Store : constant Ada.Calendar.Time := Ada.Calendar.Clock;
               Fd   : constant File_Descriptor := Create_File (Temp, Binary);
               Ok   : Boolean := False;
               Scored : Boolean := False;
               T_Msg : Ada.Calendar.Time;
            begin
               N_New := N_New + 1;
               Bytes := Bytes + Long_Long_Integer (Size);
               if Fd /= Invalid_FD then
                  Ok := Write (Fd, Data, Integer (Size)) = Integer (Size)
                    and then Sync (int (Fd)) = 0;
                  Close (Fd);
                  if Ok and then Cutoff > 0 then
                     T_Msg := Ada.Calendar.Clock;
                     Scored := Mail_Junk.Score
                       (Local_Path (Base, "INBOX", Delimiter),
                        Temp, Temp & ".scored");
                     D_Score := D_Score + Us (Ada.Calendar.Clock - T_Msg);
                     if Scored then
                        N_Scored := N_Scored + 1;
                     end if;
                  end if;
                  if Ok and then Scored then
                     Delete_File (Temp, Ok);
                     Rename_File (Temp & ".scored", Dir & "/cur/" & Name_In_Cur,
                                  Ok);
                  elsif Ok then
                     Rename_File (Temp, Dir & "/cur/" & Name_In_Cur, Ok);
                  end if;
               end if;
               if not Ok then
                  Failed := True;
                  Delete_File (Temp, Ok);
                  Channel.Put ("!" & Tab & "cannot store a message in "
                               & Clean (Name));
               else
                  Wanted.Exclude (Key);
                  if Ada.Strings.Fixed.Index (Flags, "S") = 0 then
                     Copied := Copied + 1;
                  end if;
                  if Name = "INBOX" then
                     Channel.Put
                       ("~" & Tab & Persona & Tab & Prefix & Key & Tab
                        & (if Ada.Strings.Fixed.Index (Flags, "S") > 0
                           then "1" else "0"));
                  end if;
               end if;
               D_Store := D_Store + Us (Ada.Calendar.Clock - T_Store);
            end Store;
            use type System.Address;
         begin
            C_Free_Text (Uids);
            T_Loop := Ada.Calendar.Clock;
            --  Existing messages have their flags brought into line; the
            --  new ones are noted and fetched after the whole list is read.
            if not Jmap then
               declare
                  Before : constant Name_Sets.Set := Left_Out;
                  J      : Positive := List'First;
               begin
                  while J <= List'Last loop
                     declare
                        Stop : constant Natural := Ada.Strings.Fixed.Index
                          (List (J .. List'Last), [1 => LF]);
                        Mid  : constant Natural := Ada.Strings.Fixed.Index
                          (List (J .. Stop), [1 => Tab]);
                        Uid  : constant unsigned :=
                          unsigned'Value (List (J .. Mid - 1));
                        Key  : constant String := Image (Uid);
                     begin
                        --  A hole between Bottom and Top was emptied here on
                        --  purpose, unless it was left out; outside them the
                        --  message is not here yet.
                        if not Have.Contains (Key)
                          and then (Uid > Top or else Uid < Bottom
                                    or else (Before.Contains (Key)
                                             and then not Waiting (Key)))
                        then
                           Wanted.Include (Key);
                        end if;
                        J := Stop + 1;
                     end;
                  end loop;
                  if not Wanted.Is_Empty or else not Before.Is_Empty then
                     Note_Missing (Wanted);
                  end if;
               end;
            end if;
            while I <= List'Last and then not Channel.Stopped loop
               declare
                  Stop : constant Natural :=
                    Ada.Strings.Fixed.Index (List (I .. List'Last), [1 => LF]);
                  Mid  : constant Natural :=
                    Ada.Strings.Fixed.Index (List (I .. Stop), [1 => Tab]);
                  Key  : constant String :=
                    (if Jmap then List (I .. Mid - 1)
                     else Image (unsigned'Value (List (I .. Mid - 1))));
                  Uid  : constant unsigned :=
                    (if Jmap then 0 else unsigned'Value (Key));
                  File : constant String :=
                    Prefix & Key & ":2," & List (Mid + 1 .. Stop - 1);
                  T_Msg : Ada.Calendar.Time;
               begin
                  Seen := Seen + 1;
                  Low := unsigned'Min (Low, Uid);
                  Listed.Include (Key);
                  if Have.Contains (Key) then
                     --  The server's flags win, unless a change of ours waits.
                     T_Msg := Ada.Calendar.Clock;
                     if Have (Key) /= "/cur/" & File and then not Waiting (Key)
                     then
                        Rename_File (Dir & Have (Key), Dir & "/cur/" & File, Done);
                        N_Flag := N_Flag + 1;
                     end if;
                     D_Flag := D_Flag + Us (Ada.Calendar.Clock - T_Msg);
                  elsif Jmap or else Wanted.Contains (Key) then
                     --  JMAP has no order: the newest are what is listed.
                     Todo.Append
                       (Todo_Item'(First => I, Mid => Mid, Stop => Stop,
                                   Uid => Uid));
                  end if;
                  I := Stop + 1;
               end;
            end loop;
            --  New messages. IMAP asks several bodies in one UID FETCH, so a
            --  check waits a round trip per batch, not per message; JMAP
            --  asks one at a time.
            if not Jmap then
               declare
                  Batch_Size : constant := 10;
                  Total : constant Natural := Natural (Todo.Length);
                  Start : Positive := 1;
               begin
                  while Start <= Total and then not Channel.Stopped loop
                     declare
                        Last : constant Positive :=
                          Positive'Min (Start + Batch_Size - 1, Total);
                        Count : constant size_t := size_t (Last - Start + 1);
                        Asked : aliased Uid_Array (0 .. Natural (Count) - 1);
                        Fetched : System.Address;
                        T_Msg : constant Ada.Calendar.Time :=
                          Ada.Calendar.Clock;
                     begin
                        for K in Asked'Range loop
                           Asked (K) := Todo (Start + K).Uid;
                        end loop;
                        Fetched := I_Bodies (S, Asked'Address, Count,
                                             Why'Address, Why_Size);
                        D_Body := D_Body + Us (Ada.Calendar.Clock - T_Msg);
                        if Fetched = System.Null_Address then
                           Failed := True;
                           Channel.Put ("!" & Tab & Clean (Name) & ": "
                                        & To_Ada (Why));
                        else
                           for K in Asked'Range loop
                              declare
                                 Len : aliased size_t := 0;
                                 Data : constant System.Address :=
                                   I_Body_Data (Fetched, size_t (K), Len'Access);
                                 Item : constant Todo_Item := Todo (Start + K);
                                 Key : constant String := Image (Item.Uid);
                              begin
                                 if Data = System.Null_Address then
                                    Failed := True;
                                    Channel.Put
                                      ("!" & Tab & Clean (Name)
                                       & ": the server sent no body for uid "
                                       & Image (Item.Uid));
                                 else
                                    Store (Key,
                                           List (Item.Mid + 1 .. Item.Stop - 1),
                                           Data, Len);
                                 end if;
                              end;
                           end loop;
                           I_Free_Bodies (Fetched);
                        end if;
                        Start := Last + 1;
                     end;
                  end loop;
               end;
            else
               for Index in 1 .. Natural (Todo.Length) loop
                  exit when Channel.Stopped;
                  declare
                     Item : constant Todo_Item := Todo (Positive (Index));
                     Key : constant String := List (Item.First .. Item.Mid - 1);
                     Size : aliased size_t := 0;
                     Data : System.Address;
                     T_Msg : constant Ada.Calendar.Time := Ada.Calendar.Clock;
                  begin
                     Data := C_Body (S, Key, Size'Access, Why'Address, Why_Size);
                     D_Body := D_Body + Us (Ada.Calendar.Clock - T_Msg);
                     if Data = System.Null_Address then
                        Channel.Put ("!" & Tab & Clean (Name) & ": "
                                     & To_Ada (Why));
                     else
                        Store (Key, List (Item.Mid + 1 .. Item.Stop - 1),
                               Data, Size);
                        C_Free (Data);
                     end if;
                  end;
               end loop;
            end if;
            D_Loop := Us (Ada.Calendar.Clock - T_Loop);
            if not Jmap then
               Note_Missing (Wanted);
            end if;
            if not Channel.Stopped then
               T_Tmp := Ada.Calendar.Clock;
               --  Gone from the server's window: gone from here too.
               for C in Have.Iterate loop
                  declare
                     Key : constant String := Name_Maps.Key (C);
                     Uid : constant unsigned :=
                       (if Jmap then 0 else unsigned'Value (Key));
                  begin
                     if (Jmap or else Seen = 0 or else Uid >= Low)
                       and then not Listed.Contains (Key)
                       and then not Waiting (Key)
                     then
                        Delete_File (Dir & Name_Maps.Element (C), Done);
                        if not Done then
                           Failed := True;
                        end if;
                     end if;
                  end;
               end loop;
               if not Jmap and then Limit > 0 and then Seen >= Natural (Limit)
               then
                  Have.Clear;
                  Look ("/cur", Low);
                  Look ("/new", Low);
               end if;
               D_Prune := Us (Ada.Calendar.Clock - T_Tmp);
            end if;
            if not Jmap and then not Failed and then not Channel.Stopped
              and then Mod_Seq /= 0
            then
               Marks.Include
                 (Mark_Key,
                  (Validity => V, Next => Next, Mod_Seq => Mod_Seq,
                   Cur_Time => Dir_Time (Dir & "/cur"),
                   New_Time => Dir_Time (Dir & "/new")));
            end if;
            Trace ("mailbox " & Clean (Name)
                   & " total_us=" & Img (Us (Ada.Calendar.Clock - T_Start))
                   & " select_us=" & Img (D_Select)
                   & " look_us=" & Img (D_Look)
                   & " uids_us=" & Img (D_Uids)
                   & " loop_us=" & Img (D_Loop)
                   & " body_us=" & Img (D_Body)
                   & " store_us=" & Img (D_Store)
                   & " score_us=" & Img (D_Score)
                   & " flag_us=" & Img (D_Flag)
                   & " del_us=" & Img (D_Prune)
                   & " modseq=" & Img (Long_Long_Integer (Mod_Seq))
                   & " skipped=0"
                   & " listed=" & Img (Long_Long_Integer (Seen))
                   & " new=" & Img (Long_Long_Integer (N_New))
                   & " scored=" & Img (Long_Long_Integer (N_Scored))
                   & " flagged=" & Img (Long_Long_Integer (N_Flag))
                   & " bytes=" & Img (Bytes));
         end;
      end;
      Channel.Put ("+" & Tab & Persona & Tab & Clean (Name) & Tab
                   & Ada.Strings.Fixed.Trim (Copied'Image, Ada.Strings.Both));
   end Copy_Mailbox;

   Make_Op, Make_Place, Make_Name : Unbounded_String;  -- only the worker

   --  A place on this disk, "INBOX.sbd/Lists", as the server's name of it.
   function Server_Name (Place : String; Delimiter : Character) return String is
      Result : Unbounded_String;
      Start  : Positive := Place'First;
   begin
      for I in Place'First .. Place'Last + 1 loop
         if I > Place'Last or else Place (I) = '/' then
            declare
               Part : constant String := Place (Start .. I - 1);
            begin
               Append (Result,
                       (if Part'Length > 4
                          and then Part (Part'Last - 3 .. Part'Last) = ".sbd"
                        then Part (Part'First .. Part'Last - 4) else Part));
               if I <= Place'Last then
                  Append (Result, Delimiter);
               end if;
               Start := I + 1;
            end;
         end if;
      end loop;
      return To_String (Result);
   end Server_Name;

   function Subscribed_Names (S : System.Address) return Name_Sets.Set is
      Why    : aliased char_array (1 .. Why_Size) := [others => nul];
      Names  : constant chars_ptr := C_Lsub (S, Why'Address, Why_Size);
      Result : Name_Sets.Set;
   begin
      if Names /= Null_Ptr then
         declare
            Text : constant String := Value (Names);
            P    : Natural := Text'First;
         begin
            C_Free_Text (Names);
            while P <= Text'Last loop
               declare
                  Stop : constant Natural := Ada.Strings.Fixed.Index
                    (Text (P .. Text'Last), [1 => LF]);
               begin
                  Result.Include (Text (P .. Stop - 1));
                  P := Stop + 1;
               end;
            end loop;
         end;
      end if;
      return Result;
   end Subscribed_Names;

   --  What the Mailboxes menu asks of the server, then the same here. A server
   --  with no subscriptions at all keeps none: only one that uses them gets
   --  the new names.
   procedure Server_Op (S : System.Address; Base : String; List : String) is
      Current : constant Name_Sets.Set := Subscribed_Names (S);

      procedure Subscribe (Mailbox : String; On : Boolean) is
         Box : chars_ptr := New_String (Mailbox);
         Why : aliased char_array (1 .. Why_Size) := [others => nul];
         Ignored : constant int :=
           C_Subscribe (S, Box, (if On then 1 else 0), Why'Address, Why_Size);
         pragma Unreferenced (Ignored);
      begin
         Free (Box);
      end Subscribe;

      Delimiter : constant Character :=
        (if List'Length > 0 then List (List'First) else '/');
      Op    : constant String := To_String (Make_Op);
      Place : constant String := To_String (Make_Place);
      Arg   : constant String := To_String (Make_Name);
      Why   : aliased char_array (1 .. Why_Size) := [others => nul];

      function Parent return String is
         Slash : constant Natural :=
           Ada.Strings.Fixed.Index (Place, "/", Ada.Strings.Backward);
      begin
         return (if Slash = 0 then "" else Place (Place'First .. Slash - 1));
      end Parent;

      function Leaf return String is
        (Place (Ada.Strings.Fixed.Index (Place, "/", Ada.Strings.Backward) + 1
                .. Place'Last));

      function Under (P, Part : String) return String is
        (if P = "" then Part else Server_Name (P, Delimiter) & Delimiter & Part);

      Name : constant String := (if Place = "" then "" else Server_Name (Place, Delimiter));
      Dir  : constant String := Local_Path (Base, Name, Delimiter);

      procedure Refuse (Text : String) is
      begin
         Channel.Put ("!" & Tab & Clean (Text));
      end Refuse;

      procedure Check (Done : int; What : String) is
      begin
         if Done = 0 then
            Refuse (What & ": " & To_Ada (Why));
         end if;
      end Check;

      procedure Make_Dir (Path : String) is
      begin
         Ada.Directories.Create_Path (Path & "/tmp");
         Ada.Directories.Create_Path (Path & "/new");
         Ada.Directories.Create_Path (Path & "/cur");
      end Make_Dir;

      procedure Rename_To (New_Name : String) is
         Goal : constant String := Local_Path (Base, New_Name, Delimiter);
         From : chars_ptr := New_String (Name);
         To   : chars_ptr := New_String (New_Name);
         Done : int;
      begin
         if Goal = "" then
            Refuse ("that name cannot be used: " & New_Name);
         else
            Done := C_Rename (S, From, To, Why'Address, Why_Size);
            Check (Done, Name);
            if Done /= 0 then
               Ada.Directories.Create_Path
                 (Ada.Directories.Containing_Directory (Goal));
               if Ada.Directories.Exists (Dir) then
                  Ada.Directories.Rename (Dir, Goal);
               end if;
               if Ada.Directories.Exists (Dir & ".sbd") then
                  Ada.Directories.Rename (Dir & ".sbd", Goal & ".sbd");
               end if;
               if Current.Contains (Name) then
                  Subscribe (New_Name, True);
                  Subscribe (Name, False);
               end if;
               Channel.Put ("*" & Tab & Clean (New_Name));
            end if;
         end if;
         Free (From);
         Free (To);
      end Rename_To;
   begin
      if Op = "CREATE" then
         declare
            New_Name : constant String :=
              (if Place = "" then Spelled (Arg)
               else Name & Delimiter & Spelled (Arg));
            Goal : constant String := Local_Path (Base, New_Name, Delimiter);
            Box  : chars_ptr := New_String (New_Name);
            Done : int := 0;
         begin
            if Goal = ""
              or else (for some C of Arg => C = Delimiter or else C = '/')
            then
               Refuse ("that name cannot be used: " & Arg);
            else
               Done := C_Create (S, Box, Why'Address, Why_Size);
               Check (Done, Arg);
               if Done /= 0 then
                  Make_Dir (Goal);
                  if not Current.Is_Empty then
                     Subscribe (New_Name, True);
                  end if;
                  Channel.Put ("*" & Tab & Clean (New_Name));
               end if;
            end if;
            Free (Box);
         end;
      elsif Dir = "" or else Place = "" then
         Refuse ("that cannot be done to this folder");
      elsif Op = "RENAME" then
         if (for some C of Arg => C = Delimiter or else C = '/') then
            Refuse ("that name cannot be used: " & Arg);
         else
            Rename_To (Under (Parent, Spelled (Arg)));
         end if;
      elsif Op = "MOVE" then
         Rename_To (Under (Arg, Leaf));
      elsif Op = "DELETE" then
         declare
            Box  : chars_ptr := New_String (Name);
            Done : constant int := C_Delete (S, Box, Why'Address, Why_Size);
         begin
            Check (Done, Name);
            if Done /= 0 and then Ada.Directories.Exists (Dir) then
               Ada.Directories.Delete_Tree (Dir);
            end if;
            Free (Box);
         end;
      elsif Op = "DELETE-EMPTY" then
         --  The reorganization's: only a mailbox the server says is empty,
         --  with nothing of ours still to send it. Otherwise it stays, and
         --  what it holds with it.
         declare
            Box   : chars_ptr := New_String (Name);
            Count : aliased unsigned := 0;
            Known : constant int :=
              (if Jmap then 0 else I_Count (S, Box, Count'Access, Why'Address, Why_Size));
            Done  : int := 0;
         begin
            if Jmap then
               Refuse (Name & ": not deleted, a JMAP mailbox cannot be counted here");
            elsif Known = 0 then
               Refuse (Name & ": not deleted, " & To_Ada (Why));
            elsif Count > 0 then
               Refuse (Name & ": not deleted, the server still holds"
                       & Count'Image & " messages in it");
            elsif Ada.Directories.Exists (Dir)
              and then not Pending_Files (Dir).Is_Empty
            then
               Refuse (Name & ": not deleted, changes to it still wait for the server");
            else
               Done := C_Delete (S, Box, Why'Address, Why_Size);
               Check (Done, Name);
               if Done /= 0 and then Ada.Directories.Exists (Dir) then
                  Ada.Directories.Delete_Tree (Dir);
               end if;
            end if;
            Free (Box);
         end;
      elsif Op = "SUBSCRIBE" or else Op = "UNSUBSCRIBE" then
         --  No subscriptions means all: to leave one out, the others go in.
         if Op = "UNSUBSCRIBE" and then Current.Is_Empty then
            declare
               J : Natural := List'First;
            begin
               while J <= List'Last loop
                  declare
                     Stop : constant Natural := Ada.Strings.Fixed.Index
                       (List (J .. List'Last), [1 => LF]);
                     Each : constant String := List (J + 4 .. Stop - 1);
                  begin
                     if Each /= Name and then List (J + 2) = '0' then
                        Subscribe (Each, True);
                     end if;
                     J := Stop + 1;
                  end;
               end loop;
            end;
         end if;
         declare
            Box  : chars_ptr := New_String (Name);
            Done : constant int :=
              C_Subscribe (S, Box, (if Op = "SUBSCRIBE" then 1 else 0),
                           Why'Address, Why_Size);
         begin
            Check (Done, Name);
            Free (Box);
         end;
      end if;
   end Server_Op;

   --  The first of a list of usual names among the server's mailboxes.
   function Named_Like (List : String; A, B, C, D, E : String; F : String := "")
      return String
   is
      I : Natural := List'First;
   begin
      while I <= List'Last loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (List (I .. List'Last), [1 => LF]);
            Name : constant String := List (I + 4 .. Stop - 1);
            Cut  : constant Natural :=
              Ada.Strings.Fixed.Index (Name, [1 => List (I)], Ada.Strings.Backward);
            Tail : constant String :=
              Ada.Characters.Handling.To_Lower
                (Name ((if Cut = 0 then Name'First else Cut + 1) .. Name'Last));
         begin
            if Tail = A or else Tail = B or else Tail = C or else Tail = D
              or else Tail = E or else (F /= "" and then Tail = F)
            then
               return Name;
            end if;
            I := Stop + 1;
         end;
      end loop;
      return "";
   end Named_Like;

   --  Marks the copy here of the mailbox with a role, and no other, for the
   --  windows to know it by: Mail_Folders.Role_Of.
   procedure Mark_Role (Base, List, Role, Mailbox : String) is
      use GNAT.OS_Lib;
      I    : Natural := List'First;
      Fd   : File_Descriptor;
      Done : Boolean;
   begin
      while I <= List'Last loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (List (I .. List'Last), [1 => LF]);
            Name : constant String := List (I + 4 .. Stop - 1);
            Dir  : constant String := Local_Path (Base, Name, List (I));
            Mark : constant String := Dir & Mail_Folders.Role_File (Role);
         begin
            if Dir = "" or else not Ada.Directories.Exists (Dir & "/cur") then
               null;
            elsif Name /= Mailbox then
               if Ada.Directories.Exists (Mark) then
                  Delete_File (Mark, Done);
               end if;
            elsif not Ada.Directories.Exists (Mark) then
               Fd := Create_File (Mark, Binary);
               if Fd /= Invalid_FD then
                  Close (Fd);
               end if;
            end if;
            I := Stop + 1;
         end;
      end loop;
   end Mark_Role;

   --  Sent messages waiting in the account's own pending directory.
   procedure Flush_Sent (S : System.Address; Base, Sent : String) is
      use GNAT.OS_Lib;
      Why : aliased char_array (1 .. Why_Size) := [others => nul];
      Box : chars_ptr := New_String (Sent);
      Done : Boolean;
   begin
      for File of Pending_Files (Base) loop
         declare
            Path : constant String := Base & Pending & "/" & File;
            Data : Text_Access :=
              (if Sent = "" then null else Whole_File (Path));
         begin
            if Sent = "" then
               Channel.Put ("!" & Tab & "no Sent mailbox on the server");
            elsif Data = null then
               Channel.Put ("!" & Tab & "Sent: cannot read " & Clean (Path)
                            & ", it waits for the next check");
            elsif C_Append (S, Box, 1, Data.all'Address, size_t (Data'Length),
                            Why'Address, Why_Size) /= 0
            then
               Delete_File (Path, Done);
            else
               Channel.Put ("!" & Tab & "Sent: " & To_Ada (Why));
            end if;
            Free (Data);
         end;
      end loop;
      Free (Box);
   end Flush_Sent;

   Skip_Mailbox : exception;

   --  Out of the check: its messages leave this disk, never the server's.
   procedure Mark_Unsubscribed (Dir : String) is
      use Ada.Directories;
      use GNAT.OS_Lib;
      Fd     : File_Descriptor;
      Search : Search_Type;
      Item   : Directory_Entry_Type;
   begin
      Create_Path (Dir & "/cur");
      Create_Path (Dir & "/new");
      Create_Path (Dir & "/tmp");
      if not Exists (Dir & Unsubscribed) then
         Fd := Create_File (Dir & Unsubscribed, Binary);
         Close (Fd);
      end if;
      for Kind in 1 .. 2 loop
         Start_Search (Search, Dir & "/cur", (if Kind = 1 then "imap.*" else "jmap.*"));
         while More_Entries (Search) loop
            Get_Next_Entry (Search, Item);
            Delete_File (Full_Name (Item));
         end loop;
         End_Search (Search);
      end loop;
   end Mark_Unsubscribed;

   procedure Clear_Mark (Dir : String) is
   begin
      if Ada.Directories.Exists (Dir & Unsubscribed) then
         Ada.Directories.Delete_File (Dir & Unsubscribed);
      end if;
   end Clear_Mark;

   --  The local copy of a mailbox no longer on the server goes, unless it
   --  holds messages of ours never sent to the server; one that only holds
   --  mailboxes that stay, as a name the server cannot select, keeps those
   --  and loses its own messages. Only after a LIST that names INBOX: a
   --  broken answer removes nothing.
   procedure Prune (Shown, Base, List : String; Unselectable : Name_Sets.Set) is
      use Ada.Directories;
      Known : Name_Sets.Set;
      Inbox : Boolean := False;
      I     : Natural := List'First;

      --  As in Flush: an append whose message has left the mailbox is none.
      function Unsent (Path : String) return Boolean is
      begin
         for F of Pending_Files (Path) loop
            if F'Length > 7 and then F (F'Last - 6 .. F'Last) = ".append"
              and then Message_Now (Path, F (F'First .. F'Last - 7)) /= ""
            then
               return True;
            end if;
         end loop;
         return False;
      end Unsent;

      --  How many mailboxes stay in the container Dir.
      function Sweep (Dir : String) return Natural is
         Search : Search_Type;
         Item   : Directory_Entry_Type;
         Boxes  : Name_Sets.Set;
         Left   : Natural := 0;
      begin
         Start_Search (Search, Dir, "", [Directory => True, others => False]);
         while More_Entries (Search) loop
            Get_Next_Entry (Search, Item);
            declare
               N : constant String := Simple_Name (Item);
            begin
               if N'Length > 0 and then N (N'First) /= '.' then
                  Boxes.Include
                    (if N'Length > 4 and then N (N'Last - 3 .. N'Last) = ".sbd"
                     then N (N'First .. N'Last - 4) else N);
               end if;
            end;
         end loop;
         End_Search (Search);
         for M of Boxes loop
            declare
               Path : constant String := Dir & "/" & M;
               Sub  : constant String := Path & ".sbd";
               Kids : constant Natural := (if Exists (Sub) then Sweep (Sub) else 0);
            begin
               if Known.Contains (Path) then
                  Left := Left + 1;
               elsif Exists (Path) and then Unsent (Path) then
                  Channel.Put ("!" & Tab & Shown & ": "
                               & Clean (Path (Base'Length + 2 .. Path'Last))
                               & " is gone from the server; kept here for the"
                               & " messages never sent to it: move them away");
                  Left := Left + 1;
               elsif Kids > 0 then
                  if Exists (Path) then
                     Delete_Tree (Path);
                     Channel.Put ("-" & Tab & Shown & Tab
                                  & Clean (Path (Base'Length + 2 .. Path'Last)));
                  end if;
                  Left := Left + 1;
               else
                  if Exists (Path) then
                     Delete_Tree (Path);
                     Channel.Put ("-" & Tab & Shown & Tab
                                  & Clean (Path (Base'Length + 2 .. Path'Last)));
                  end if;
                  if Exists (Sub) then
                     Delete_Tree (Sub);
                  end if;
               end if;
            end;
         end loop;
         return Left;
      end Sweep;
   begin
      while I <= List'Last loop
         declare
            Stop : constant Natural :=
              Ada.Strings.Fixed.Index (List (I .. List'Last), [1 => LF]);
            Name : constant String := List (I + 4 .. Stop - 1);
            Dir  : constant String := Local_Path (Base, Name, List (I));
         begin
            if Ada.Characters.Handling.To_Upper (Name) = "INBOX" then
               Inbox := True;
            end if;
            if Dir /= "" and then List (I + 2) = '0'
              and then not Unselectable.Contains (Name)
            then
               Known.Include (Dir);
            end if;
            I := Stop + 1;
         end;
      end loop;
      if Inbox and then Exists (Base) then
         declare
            Left : constant Natural := Sweep (Base);
         begin
            pragma Unreferenced (Left);
         end;
      end if;
   exception
      when Error : others =>
         Channel.Put ("!" & Tab & Shown & ": "
                      & Clean (Ada.Exceptions.Exception_Message (Error)));
   end Prune;

   procedure Check_Account (Line : String) is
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
      if Count not in 6 .. 7 then
         Channel.Put ("!" & Tab & "an account of the wrong shape");
         return;
      end if;
      Stops (Count + 1) := Line'Last + 1;

      declare
         function Cell (K : Natural) return String is
           (Line (Stops (K) + 1 .. Stops (K + 1) - 1));
         Shown   : constant String := Cell (0);
         Persona : constant String :=
           (if Shown = "<Dominant>" then "Dominant" else Shown);
         C_Host  : chars_ptr := New_String (Cell (1));
         C_User  : chars_ptr := New_String (Cell (5));
         C_Pass  : chars_ptr := New_String (Cell (6));
         Limit   : constant unsigned := unsigned'Value (Cell (4));
         Cutoff  : constant Natural :=
           (if Count = 7 then Natural'Value (Cell (7)) else 0);
         Why     : aliased char_array (1 .. Why_Size) := [others => nul];
         --  Security 3: the host is a JMAP server or its session URL.
         Is_Jmap : constant Boolean := Cell (3) = "3";
         S       : System.Address;
         T_Start : constant Ada.Calendar.Time := Ada.Calendar.Clock;
         T_Tmp   : Ada.Calendar.Time;
         D_Open, D_List, D_Flush, D_Status, D_Boxes, D_Prune, D_Close :
           Long_Long_Integer := 0;
         use type System.Address;
      begin
         T_Tmp := Ada.Calendar.Clock;
         S := (if Is_Jmap
               then J_Open (C_Host, C_User, C_Pass, Why'Address, Why_Size)
               else I_Open (C_Host, int'Value (Cell (2)), int'Value (Cell (3)),
                            C_User, C_Pass, Why'Address, Why_Size));
         D_Open := Us (Ada.Calendar.Clock - T_Tmp);
         Free (C_Host);
         Free (C_User);
         Free (C_Pass);
         if S = System.Null_Address then
            Trace ("account " & Clean (Shown) & " open failed after "
                   & Img (Us (Ada.Calendar.Clock - T_Start)) & " us");
            Channel.Put ("!" & Tab & Clean (Shown) & ": " & To_Ada (Why));
            return;
         end if;
         Jmap := Is_Jmap;
         if not Safe (Persona) or else Persona = "Local" then
            Channel.Put ("!" & Tab & "personality name refused: "
                         & Clean (Shown));
            C_Close (S);
            return;
         end if;
         declare
            Listed : chars_ptr;
            T_List : constant Ada.Calendar.Time := Ada.Calendar.Clock;
         begin
            Listed := C_List (S, Why'Address, Why_Size);
            D_List := Us (Ada.Calendar.Clock - T_List);
            if Listed = Null_Ptr then
               Trace ("account " & Clean (Shown) & " list failed after "
                      & Img (Us (Ada.Calendar.Clock - T_Start)) & " us");
               Channel.Put ("!" & Tab & Clean (Shown) & ": " & To_Ada (Why));
               C_Close (S);
               return;
            end if;
            declare
               List : constant String := Value (Listed);
               Base : constant String :=
                 Mail_Folders.Root & "/" & Persona;
               I    : Positive := List'First;
               --  The server says which is which (JMAP, or SPECIAL-USE in
               --  IMAP); an IMAP one that does not, by the usual names.
               function Known (Role, By_Name : String) return String is
                 (if Jmap or else Mail_Imap.Role (S, Role) /= ""
                  then Mail_Imap.Role (S, Role) else By_Name);
               Trash : constant String :=
                 Known ("trash", Named_Like
                    (List, "trash", "gel&apy-scht", "deleted items",
                     "deleted messages", "papierkorb"));
               Sent : constant String :=
                 Known ("sent", Named_Like
                    (List, "sent", "gesendet", "sent items", "sent messages",
                     "posta inviata"));
               --  The same names as junkFolder in qt_shim.cpp.
               Junk : constant String :=
                 Known ("junk", Named_Like
                    (List, "junk", "spam", "spamverdacht", "junk email",
                     "junk e-mail", "junk mail"));
               Subscribed   : Name_Sets.Set;
               Unselectable : Name_Sets.Set;
            begin
               C_Free_Text (Listed);
               if Length (Make_Op) > 0 then
                  Server_Op (S, Base, List);
                  Marks.Clear;
                  I := List'Last + 1;
               else
                  T_Tmp := Ada.Calendar.Clock;
                  if not Jmap then
                     Flush_Sent (S, Base, Sent);  -- JMAP files it as it sends
                  end if;
                  Subscribed := Subscribed_Names (S);
                  --  Every change of ours first, in all mailboxes, so that a
                  --  message moved between two is found in its new place.
                  declare
                     J : Natural := List'First;
                  begin
                     while J <= List'Last and then not Channel.Stopped loop
                        declare
                           Stop : constant Natural := Ada.Strings.Fixed.Index
                             (List (J .. List'Last), [1 => LF]);
                           Name : constant String := List (J + 4 .. Stop - 1);
                           Dir  : constant String :=
                             Local_Path (Base, Name, List (J));
                           V, Next : aliased unsigned := 0;
                           Box  : chars_ptr := New_String (Name);
                        begin
                           if List (J + 2) = '0' and then Dir /= ""
                             and then not Pending_Files (Dir).Is_Empty
                             and then C_Select (S, Box, V'Access, Next'Access,
                                                Why'Address, Why_Size) > 0
                           then
                              Flush (S, Dir, Base, Name, List (J), V, Trash);
                              Marks.Exclude (Base & Tab & Name);
                           end if;
                           Free (Box);
                           J := Stop + 1;
                        end;
                     end loop;
                  end;
                  D_Flush := Us (Ada.Calendar.Clock - T_Tmp);
               end if;
               Fresh_Marks.Clear;
               if not Jmap and then not Channel.Stopped
                 and then Has_Marks (Base)
               then
                  T_Tmp := Ada.Calendar.Clock;
                  Load_Statuses (S, Base);
                  D_Status := Us (Ada.Calendar.Clock - T_Tmp);
               end if;
               T_Tmp := Ada.Calendar.Clock;
               --  INBOX first: the mailbox the user is waiting for shows up
               --  after one mailbox, not after the whole list.
               for Pass in 0 .. 1 loop
                  I := List'First;
                  while I <= List'Last and then not Channel.Stopped loop
                     declare
                        Stop : constant Natural :=
                          Ada.Strings.Fixed.Index
                            (List (I .. List'Last), [1 => LF]);
                        Name : constant String := List (I + 4 .. Stop - 1);
                        Want : constant Boolean := Name = "INBOX";
                     begin
                        if (Pass = 0) = Want and then List (I + 2) = '0' then
                           begin
                              declare
                                 Dir : constant String := Local_Path (Base, Name, List (I));
                                 Out_Of : constant Boolean :=
                                   not Subscribed.Is_Empty
                                   and then Name /= "INBOX"
                                   and then not Subscribed.Contains (Name);
                              begin
                                 if Out_Of and then Dir /= "" then
                                    Mark_Unsubscribed (Dir);
                                    raise Skip_Mailbox;
                                 elsif Dir /= "" then
                                    Clear_Mark (Dir);
                                 end if;
                              end;
                              Copy_Mailbox
                                (S, Clean (Shown), Base, Name, List (I), Limit,
                                 Parent => Ada.Strings.Fixed.Index
                                   (List, Tab & Name & List (I)) > 0,
                                 Unselectable => Unselectable,
                                 Cutoff => (if Name = "INBOX" or else Name = Junk
                                            then Cutoff else 0));
                           exception
                              when Skip_Mailbox =>
                                 null;
                              when Error : others =>
                                 Channel.Put
                                   ("!" & Tab & Clean (Name) & ": "
                                    & Clean (Ada.Exceptions.Exception_Message
                                               (Error)));
                           end;
                        end if;
                        I := Stop + 1;
                     end;
                  end loop;
               end loop;
               Mark_Role (Base, List, "trash", Trash);
               Mark_Role (Base, List, "sent", Sent);
               Mark_Role (Base, List, "junk", Junk);
               for Role of Mail_Folders.Roles_Apart loop
                  Mark_Role (Base, List, To_String (Role),
                             Mail_Imap.Role (S, To_String (Role)));
               end loop;
               D_Boxes := Us (Ada.Calendar.Clock - T_Tmp);
               if Length (Make_Op) = 0 and then not Channel.Stopped then
                  T_Tmp := Ada.Calendar.Clock;
                  Prune (Clean (Shown), Base, List, Unselectable);
                  D_Prune := Us (Ada.Calendar.Clock - T_Tmp);
               end if;
            end;
         end;
         T_Tmp := Ada.Calendar.Clock;
         C_Close (S);
         D_Close := Us (Ada.Calendar.Clock - T_Tmp);
         Trace ("account " & Clean (Shown)
                & " total_us=" & Img (Us (Ada.Calendar.Clock - T_Start))
                & " open_us=" & Img (D_Open)
                & " list_us=" & Img (D_List)
                & " flush_us=" & Img (D_Flush)
                & " status_us=" & Img (D_Status)
                & " boxes_us=" & Img (D_Boxes)
                & " prune_us=" & Img (D_Prune)
                & " close_us=" & Img (D_Close));
      end;
   end Check_Account;

   task Worker with Storage_Size => 16 * 1024 * 1024 is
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
         begin
            declare
               Work : constant String := To_String (Current);
               I    : Positive := Work'First;
               T_Check : constant Ada.Calendar.Time := Ada.Calendar.Clock;
            begin
               Current := Null_Unbounded_String;
               Make_Op := Null_Unbounded_String;
               if Work'Length > 1 and then Work (I) = '@' then
                  declare
                     Stop : constant Natural := Ada.Strings.Fixed.Index
                       (Work (I .. Work'Last), [1 => LF]);
                     One  : constant Natural := Ada.Strings.Fixed.Index
                       (Work (I .. Stop), [1 => Tab]);
                     Two  : constant Natural := Ada.Strings.Fixed.Index
                       (Work (One + 1 .. Stop), [1 => Tab]);
                  begin
                     Make_Op := To_Unbounded_String (Work (I + 1 .. One - 1));
                     Make_Place := To_Unbounded_String (Work (One + 1 .. Two - 1));
                     Make_Name := To_Unbounded_String (Work (Two + 1 .. Stop - 1));
                     I := Stop + 1;
                  end;
               end if;
               while I <= Work'Last and then not Channel.Stopped loop
                  declare
                     Stop : constant Natural :=
                       Ada.Strings.Fixed.Index
                         (Work (I .. Work'Last), [1 => LF]);
                     Last : constant Natural :=
                       (if Stop = 0 then Work'Last else Stop - 1);
                  begin
                     Check_Account (Work (I .. Last));
                     I := Last + 2;
                  end;
               end loop;
               Trace ("check total_us="
                      & Img (Us (Ada.Calendar.Clock - T_Check)));
            end;
         exception
            when Error : others =>
               Channel.Put
                 ("!" & Tab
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
         Channel.Put ("!" & Tab & "the check could not start");
   end Start;

   procedure Create (Config : System.Address; Len : int) renames Start;

   procedure Queue_Sent (Persona, Wire_Text, Name : String) is
   begin
      Mail_Pending.Write_Record
        (Mail_Folders.Root & "/" & Persona, Name & ".append", Wire_Text);
   end Queue_Sent;

   function Poll (Buf : System.Address; Cap : int; Running : out int) return int
   is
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
      Channel.Stop;
   end Cancel;

end Mail_Imap;
