--  The names the reorganization gives its mailboxes, whose words are UTF-8:
--  a letter outside ASCII is more than one byte, never to be changed or cut
--  on its own.

package Mail_Names is

   --  Whether S can be read as UTF-8.
   function Readable (S : String) return Boolean;

   --  Lower case, in any alphabet; what is not UTF-8 has its ASCII letters
   --  lowered and nothing else touched.
   function Lower (S : String) return String;

   --  A name fit for a mailbox: letters, digits, spaces, dashes and low
   --  lines, the first letter capital, at most 40 bytes of whole letters;
   --  "" when nothing of Words is left.
   function Box_Name (Words : String) return String;

end Mail_Names;
