--  What this program creates is private to the user running it: with the
--  umask set to 077 every file comes out 0600 and every directory 0700,
--  whichever package, C shim or subprocess creates them. One call at
--  start, before anything creates a file.

package Mail_Mode is

   --  Set the process umask to 077 and leave it there: the workers are
   --  threads of this same process and the subprocesses (bogofilter,
   --  gpg) inherit it. Not undone until the program exits.
   procedure Owner_Only;

end Mail_Mode;
