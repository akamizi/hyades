--  Address books over CardDAV, in a task of its own. A book is a directory of
--  vCards here, each file named <resource>=<etag>.vcf: no other state. Every
--  write on the server goes with the etag of the copy it starts from, so that
--  a contact changed elsewhere meanwhile is refused and not overwritten.

with Ada.Strings.Unbounded;
with Interfaces.C; use Interfaces.C;
with System;

package Mail_Carddav is

   --  One operation per line, tab-separated: op (S sync, P put, D delete),
   --  book, url, user, resource ("" for a new one), name, address, password.
   procedure Start (Config : System.Address; Len : int)
   with Convention => C;

   --  Whole lines: "+ book count" after a sync, "! text" for a problem.
   function Poll (Buf : System.Address; Cap : int; Running : out int) return int
   with Convention => C;

   procedure Cancel
   with Convention => C;

   --  "book<TAB>resource<TAB>name<TAB>address" lines for every address in the
   --  books kept here. Folder is ignored. Returns the length written.
   function List (Folder : int; Buf : System.Address; Cap : int) return int
   with Convention => C;

   --  A vCard's name and addresses, for List. Addresses come LF-separated.
   procedure Read_Card (Raw : String; Name, Addresses : out Ada.Strings.Unbounded.Unbounded_String);

   --  The card for a new contact, or Raw with its name and first address changed.
   function Edited (Raw, Uid, Name, Address, Old : String) return String;

end Mail_Carddav;
