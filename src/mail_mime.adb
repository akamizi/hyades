with Ada.Characters.Handling; use Ada.Characters.Handling;
with Ada.Strings.Fixed;
with Ada.Strings.Unbounded; use Ada.Strings.Unbounded;

with Mail_Decode;
with Mail_Header;

package body Mail_Mime is

   Max_Depth : constant := 8;
   LF        : constant Character := Character'Val (10);
   CR        : constant Character := Character'Val (13);

   function Trim (S : String) return String is
     (Ada.Strings.Fixed.Trim (S, Ada.Strings.Both));

   --  A parameter of a header value, or "". Names are lower case.
   function Param (Value, Name : String) return String is
      use Ada.Strings.Fixed;
      Low : constant String (Value'Range) := To_Lower (Value);
      At_Name : constant Natural := Index (Low, Name & "=");
   begin
      if At_Name = 0 then
         return "";
      end if;
      declare
         Start : constant Positive := At_Name + Name'Length + 1;
         Tail  : constant String := Value (Start .. Value'Last);
      begin
         if Tail'Length > 0 and then Tail (Tail'First) = '"' then
            declare
               Close : constant Natural :=
                 Index (Tail (Tail'First + 1 .. Tail'Last), """");
            begin
               return (if Close = 0 then Tail (Tail'First + 1 .. Tail'Last)
                       else Tail (Tail'First + 1 .. Close - 1));
            end;
         end if;
         declare
            Semi : constant Natural := Index (Tail, ";");
         begin
            return Trim
              (if Semi = 0 then Tail else Tail (Tail'First .. Semi - 1));
         end;
      end;
   end Param;

   function Decoded_Content (Text, Encoding : String) return String is
      Result : String (1 .. Text'Length);
      Last   : Natural;
   begin
      if Encoding = "base64" then
         Mail_Decode.From_Base64 (Text, Result, Last);
         return Result (1 .. Last);
      elsif Encoding = "quoted-printable" then
         Mail_Decode.From_Quoted (Text, False, Result, Last);
         return Result (1 .. Last);
      end if;
      return Text;
   end Decoded_Content;

   function Without_Tags (Html : String) return String is
      use Ada.Strings.Fixed;
      Low    : constant String (Html'Range) := To_Lower (Html);
      Result : Unbounded_String;
      I      : Natural := Html'First;

      function Skip_Block (Tag : String) return Boolean is
      begin
         if I + Tag'Length - 1 <= Html'Last
           and then Low (I .. I + Tag'Length - 1) = Tag
         then
            declare
               Close : constant Natural :=
                 Index (Low (I .. Low'Last), "</" & Tag (Tag'First + 1 .. Tag'Last));
            begin
               I := (if Close = 0 then Html'Last + 1 else Close + 2);
            end;
            return True;
         end if;
         return False;
      end Skip_Block;

      function Entity_At (Name : String; Text : String) return Boolean is
      begin
         if I + Name'Length - 1 <= Html'Last
           and then Low (I .. I + Name'Length - 1) = Name
         then
            Append (Result, Text);
            I := I + Name'Length;
            return True;
         end if;
         return False;
      end Entity_At;
   begin
      while I <= Html'Last loop
         if Html (I) = '<' then
            if not Skip_Block ("<style") and then not Skip_Block ("<script")
            then
               declare
                  Is_Break : constant Boolean :=
                    I + 2 <= Html'Last
                    and then (Low (I + 1 .. I + 2) = "br"
                              or else Low (I + 1 .. I + 2) = "p>"
                              or else Low (I + 1 .. I + 2) = "/p"
                              or else Low (I + 1 .. I + 2) = "tr");
                  Close    : constant Natural := Index (Html (I .. Html'Last), ">");
               begin
                  if Is_Break then
                     Append (Result, LF);
                  end if;
                  I := (if Close = 0 then Html'Last + 1 else Close + 1);
               end;
            end if;
         elsif Html (I) = '&'
           and then (Entity_At ("&nbsp;", " ") or else Entity_At ("&amp;", "&")
                     or else Entity_At ("&lt;", "<")
                     or else Entity_At ("&gt;", ">")
                     or else Entity_At ("&quot;", """"))
         then
            null;
         elsif Html (I) in LF | CR then
            I := I + 1;
         else
            Append (Result, Html (I));
            I := I + 1;
         end if;
      end loop;
      return To_String (Result);
   end Without_Tags;

   procedure Walk
     (Part  : String; Depth : Natural;
      Plain, Html, Names : in out Unbounded_String)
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
      Content  : constant String := Part (Start .. Part'Last);
   begin
      if Depth < Max_Depth and then Index (Kind, "multipart/") = Kind'First
      then
         declare
            Mark    : constant String := "--" & Param (Kind_Raw, "boundary");
            I       : Positive := Content'First;
            Opened  : Natural := 0;
         begin
            if Mark'Length = 2 then
               return;
            end if;
            while I <= Content'Last loop
               declare
                  J    : constant Natural := Line_End (Content, I);
                  Line : constant String :=
                    Trim (Content
                          (I .. (if J > I and then Content (J - 1) = CR
                                 then J - 2 else J - 1)));
                  Is_Mark : constant Boolean :=
                    Line'Length >= Mark'Length
                    and then Line (Line'First .. Line'First + Mark'Length - 1)
                             = Mark;
               begin
                  if Is_Mark then
                     if Opened /= 0 then
                        Walk (Content (Opened .. I - 1), Depth + 1,
                              Plain, Html, Names);
                     end if;
                     exit when Line = Mark & "--";
                     Opened := Natural'Min (J + 1, Content'Last + 1);
                  end if;
                  exit when J >= Content'Last;
                  I := J + 1;
               end;
            end loop;
         end;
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
              (To_UTF_8 (Without_Tags (Decoded_Content (Content, Encoding))));
         end if;
      end if;
   end Walk;

   function Readable (Raw : String) return String is
      Plain, Html, Names : Unbounded_String;
   begin
      Walk (Raw, 0, Plain, Html, Names);
      return To_String
        ((if Length (Plain) > 0 then Plain else Html))
        & (if Length (Names) > 0 then LF & To_String (Names) else "");
   end Readable;

end Mail_Mime;
