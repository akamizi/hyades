/* All that Hyades asks of a JMAP server (RFC 8620, 8621), in the shape of
   imap_shim.h: Mail_Imap drives both. Mailboxes are named by their path, the
   parts joined by '/', the one whose role is inbox being "INBOX"; messages by
   their JMAP id. Answers come as malloc'ed text, freed with gd_jmap_free. On
   failure why says so; it never carries the password or the token. */
#ifndef JMAP_SHIM_H
#define JMAP_SHIM_H
#include <stddef.h>

typedef struct gd_jmap gd_jmap;

/* where: a host, whose https://host/.well-known/jmap is asked, or the session
   resource's https URL. An empty user sends secret as a Bearer token, else
   both go as Basic. https only, the certificate verified. */
gd_jmap *gd_jmap_open(const char *where, const char *user, const char *secret,
                      char *why, size_t cap);
void gd_jmap_close(gd_jmap *session);
/* "/<TAB>0<TAB>path" lines, as gd_imap_list. */
char *gd_jmap_list(gd_jmap *session, char *why, size_t cap);
/* The paths of the subscribed mailboxes, one per line. */
char *gd_jmap_lsub(gd_jmap *session, char *why, size_t cap);
/* The path of the mailbox with this role (RFC 8621 2.1: "trash", "sent",
   "junk", ...), or an empty text. */
char *gd_jmap_role(gd_jmap *session, const char *role);
int gd_jmap_select(gd_jmap *session, const char *mailbox, char *why, size_t cap);
/* "id<TAB>flags" lines of the newest limit messages of the selected mailbox
   (0 all), flags as Maildir letters. */
char *gd_jmap_ids(gd_jmap *session, unsigned limit, char *why, size_t cap);
/* The whole message as the server keeps it. */
char *gd_jmap_body(gd_jmap *session, const char *id, size_t *length, char *why,
                   size_t cap);
int gd_jmap_store(gd_jmap *session, const char *id, int add_seen, char *why,
                  size_t cap);
int gd_jmap_store_flagged(gd_jmap *session, const char *id, int add, char *why,
                          size_t cap);
/* From the selected mailbox to another. */
int gd_jmap_move(gd_jmap *session, const char *id, const char *mailbox,
                 char *why, size_t cap);
int gd_jmap_append(gd_jmap *session, const char *mailbox, int seen,
                   const char *data, size_t length, char *why, size_t cap);
int gd_jmap_create(gd_jmap *session, const char *mailbox, char *why, size_t cap);
int gd_jmap_rename(gd_jmap *session, const char *from, const char *to,
                   char *why, size_t cap);
int gd_jmap_delete(gd_jmap *session, const char *mailbox, char *why, size_t cap);
int gd_jmap_subscribe(gd_jmap *session, const char *mailbox, int on, char *why,
                      size_t cap);
/* Sends a finished message (CRLF, no Bcc) from the identity of from to the
   recipients, one per line; the server keeps it in its Sent mailbox.
   -1: the answer was lost, and it may have been sent. The next try has again
   set, and first looks whether the server has it, and has sent it. */
int gd_jmap_submit(gd_jmap *session, const char *from, const char *recipients,
                   const char *data, size_t length, int again, char *why,
                   size_t cap);
void gd_jmap_free(char *text);
#endif
