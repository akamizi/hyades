with Ada.Characters.Handling; use Ada.Characters.Handling;
with Ada.Strings.Fixed;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;
with Ada.Unchecked_Deallocation;

with Mail_Decode;
with Mail_Header;
with Mail_Text;

package body Mail_Mime is

   Max_Depth : constant := 8;
   LF        : constant Character := Character'Val (10);

   --  A part can be many megabytes and the stack is 8 in all: what is as large
   --  as a part is on the heap, or a view of the message and not a copy.
   type Text_Access is access String;
   procedure Free is new Ada.Unchecked_Deallocation (String, Text_Access);

   --  A parameter of a header value, or "". Names are lower case.
   function Param (Value, Name : String) return String is
      First : Positive;
      Last  : Natural;
   begin
      Mail_Text.Param (Value, Name, First, Last);
      return (if Last = 0 then "" else Value (First .. Last));
   end Param;

   function Decoded_Content (Text, Encoding : String) return String is
      Result : Text_Access;
      Last   : Natural;
   begin
      if Encoding /= "base64" and then Encoding /= "quoted-printable" then
         return Text;
      end if;
      Result := new String (1 .. Text'Length);
      if Encoding = "base64" then
         Mail_Decode.From_Base64 (Text, Result.all, Last);
      else
         Mail_Decode.From_Quoted (Text, False, Result.all, Last);
      end if;
      return R : constant String := Result (1 .. Last) do
         Free (Result);
      end return;
   end Decoded_Content;

   function Without_Tags (Html : String) return String is
      Result : Text_Access := new String (1 .. Html'Length);
      Last   : Natural;
   begin
      Mail_Text.Strip_Tags (Html, Result.all, Last);
      return R : constant String := Result (1 .. Last) do
         Free (Result);
      end return;
   end Without_Tags;

   procedure Walk
     (Part  : String; Depth : Natural;
      Plain, Html, Source, Names, Key : in out Unbounded_String)
   is
      use Ada.Strings.Fixed;
      use Mail_Header;
      Kind_Raw : constant String := Field (Part, "content-type");
      Kind     : constant String :=
        (if Kind_Raw = "" then "text/plain" else To_Lower (Kind_Raw));
      Place    : constant String := Field (Part, "content-disposition");
      File     : constant String :=
        Decode_Words
          ((if Param (Place, "filename") /= "" then Param (Place, "filename")
            else Param (Kind_Raw, "name")));
      Encoding : constant String :=
        To_Lower (Field (Part, "content-transfer-encoding"));
      Start    : constant Positive := Body_Start (Part);
      Content  : String renames Part (Start .. Part'Last);
   begin
      if Depth < Max_Depth and then Index (Kind, "multipart/") = Kind'First
      then
         declare
            Mark   : constant String := "--" & Param (Kind_Raw, "boundary");
            Pos    : Positive := Content'First;
            Opened : Natural := 0;
            Start, Next : Positive;
            Found, Closing : Boolean;
         begin
            if Mark'Length = 2 or else Mark'Length > 200 then
               return;
            end if;
            loop
               Mail_Text.Next_Mark
                 (Content, Mark, Pos, Start, Next, Found, Closing);
               exit when not Found;
               if Opened /= 0 then
                  Walk (Content (Opened .. Start - 1), Depth + 1,
                        Plain, Html, Source, Names, Key);
               end if;
               exit when Closing or else Next > Content'Last;
               Opened := Next;
               Pos := Next;
            end loop;
         end;
      elsif Index (Kind, "application/pgp-keys") = Kind'First then
         if Length (Key) = 0 then
            Key := To_Unbounded_String (Decoded_Content (Content, Encoding));
         end if;
         Append (Names, "Attachment: "
                 & (if File = "" then "(public key)" else To_UTF_8 (File)) & LF);
      elsif File /= "" or else Index (To_Lower (Place), "attachment") /= 0
      then
         Append (Names, "Attachment: "
                 & (if File = "" then "(no name)" else To_UTF_8 (File)) & LF);
      elsif Index (Kind, "text/plain") = Kind'First then
         if Length (Plain) = 0 then
            Plain := To_Unbounded_String
              (To_UTF_8 (Decoded_Content (Content, Encoding)));
         end if;
      elsif Index (Kind, "text/html") = Kind'First then
         if Length (Html) = 0 then
            Html := To_Unbounded_String
              (Without_Tags (To_UTF_8 (Decoded_Content (Content, Encoding))));
            Source := To_Unbounded_String
              (To_UTF_8 (Decoded_Content (Content, Encoding)));
         end if;
      end if;
   end Walk;

   function Readable (Raw : String) return String is
      Plain, Html, Source, Names, Key : Unbounded_String;
   begin
      Walk (Raw, 0, Plain, Html, Source, Names, Key);
      if Length (Plain) = 0 then
         Plain := Html;
      end if;
      if Length (Names) > 0 then
         Append (Plain, LF);
         Append (Plain, Names);
      end if;
      return To_String (Plain);
   end Readable;

   function Plain_Text (Raw : String) return String is
      Plain, Html, Source, Names, Key : Unbounded_String;
   begin
      Walk (Raw, 0, Plain, Html, Source, Names, Key);
      return To_String ((if Length (Plain) > 0 then Plain else Html));
   end Plain_Text;

   function Html_Text (Raw : String) return String is
      Plain, Html, Source, Names, Key : Unbounded_String;
   begin
      Walk (Raw, 0, Plain, Html, Source, Names, Key);
      return To_String (Source);
   end Html_Text;

   procedure Collect
     (Part : String; Depth : Natural; Result : in out Unbounded_String;
      Count : in out Natural)
   is
      use Ada.Strings.Fixed;
      use Mail_Header;
      Limit    : constant := 16 * 1024 * 1024;
      NUL      : constant Character := Character'Val (0);
      Kind_Raw : constant String := Field (Part, "content-type");
      Kind     : constant String := To_Lower (Kind_Raw);
      Start    : constant Positive := Body_Start (Part);
      Content  : String renames Part (Start .. Part'Last);
   begin
      if Count >= 50 then
         return;
      elsif Depth < Max_Depth and then Index (Kind, "multipart/") = Kind'First
      then
         declare
            Mark   : constant String := "--" & Param (Kind_Raw, "boundary");
            Pos    : Positive := Content'First;
            Opened : Natural := 0;
            First, Next : Positive;
            Found, Closing : Boolean;
         begin
            if Mark'Length = 2 or else Mark'Length > 200 then
               return;
            end if;
            loop
               Mail_Text.Next_Mark
                 (Content, Mark, Pos, First, Next, Found, Closing);
               exit when not Found;
               if Opened /= 0 then
                  Collect (Content (Opened .. First - 1), Depth + 1, Result, Count);
               end if;
               exit when Closing or else Next > Content'Last;
               Opened := Next;
               Pos := Next;
            end loop;
         end;
      elsif Index (Kind, "image/") = Kind'First then
         declare
            Raw_Id : constant String :=
              Trim (Field (Part, "content-id"), Ada.Strings.Both);
            Id     : constant String :=
              (if Raw_Id'Length >= 2 and then Raw_Id (Raw_Id'First) = '<'
                 and then Raw_Id (Raw_Id'Last) = '>'
               then Raw_Id (Raw_Id'First + 1 .. Raw_Id'Last - 1) else Raw_Id);
         begin
            if Id /= "" and then Index (Id, [1 => NUL]) = 0 then
               declare
                  Data : constant String := Decoded_Content
                    (Content, To_Lower (Field (Part, "content-transfer-encoding")));
               begin
                  if Length (Result) + Data'Length + Id'Length + 16 <= Limit then
                     Append (Result, Id & NUL
                             & Trim (Natural'Image (Data'Length), Ada.Strings.Left)
                             & NUL);
                     Append (Result, Data);
                     Count := Count + 1;
                  end if;
               end;
            end if;
         end;
      end if;
   end Collect;

   --  Every attached file: name, its content decoded.
   procedure Gather
     (Part : String; Depth : Natural; Result : in out Unbounded_String;
      Count : in out Natural)
   is
      use Ada.Strings.Fixed;
      use Mail_Header;
      NUL      : constant Character := Character'Val (0);
      Kind_Raw : constant String := Field (Part, "content-type");
      Kind     : constant String := To_Lower (Kind_Raw);
      Place    : constant String := Field (Part, "content-disposition");
      File     : constant String :=
        Decode_Words
          ((if Param (Place, "filename") /= "" then Param (Place, "filename")
            else Param (Kind_Raw, "name")));
      Start    : constant Positive := Body_Start (Part);
      Content  : String renames Part (Start .. Part'Last);
   begin
      if Count >= 200 then
         return;
      elsif Depth < Max_Depth and then Index (Kind, "multipart/") = Kind'First
      then
         declare
            Mark   : constant String := "--" & Param (Kind_Raw, "boundary");
            Pos    : Positive := Content'First;
            Opened : Natural := 0;
            First, Next : Positive;
            Found, Closing : Boolean;
         begin
            if Mark'Length = 2 or else Mark'Length > 200 then
               return;
            end if;
            loop
               Mail_Text.Next_Mark
                 (Content, Mark, Pos, First, Next, Found, Closing);
               exit when not Found;
               if Opened /= 0 then
                  Gather (Content (Opened .. First - 1), Depth + 1, Result, Count);
               end if;
               exit when Closing or else Next > Content'Last;
               Opened := Next;
               Pos := Next;
            end loop;
         end;
      elsif File /= "" or else Index (To_Lower (Place), "attachment") /= 0
        or else Index (Kind, "application/pgp-keys") = Kind'First
      then
         declare
            Name : constant String := To_UTF_8 (File);
            Data : constant String := Decoded_Content
              (Content, To_Lower (Field (Part, "content-transfer-encoding")));
         begin
            Count := Count + 1;
            Append (Result, (if Name = "" then "attachment" & Natural'Image (Count)
                             else Name)
                    & NUL & Trim (Natural'Image (Data'Length), Ada.Strings.Left)
                    & NUL);
            Append (Result, Data);
         end;
      end if;
   end Gather;

   function Attachments (Raw : String) return String is
      Result : Unbounded_String;
      Count  : Natural := 0;
   begin
      Gather (Raw, 0, Result, Count);
      return To_String (Result);
   end Attachments;

   function Inline_Images (Raw : String) return String is
      Result : Unbounded_String;
      Count  : Natural := 0;
   begin
      Collect (Raw, 0, Result, Count);
      return To_String (Result);
   end Inline_Images;

   function Part_Body (Part : String) return String is
     (Decoded_Content
        (Part (Mail_Header.Body_Start (Part) .. Part'Last),
         To_Lower (Mail_Header.Field (Part, "content-transfer-encoding"))));

   function Attached_Key (Raw : String) return String is
      Plain, Html, Source, Names, Key : Unbounded_String;
   begin
      Walk (Raw, 0, Plain, Html, Source, Names, Key);
      return To_String (Key);
   end Attached_Key;

   function From_Base64 (S : String) return String is
     (Decoded_Content (S, "base64"));

end Mail_Mime;
