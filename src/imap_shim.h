/* All that GrumpyDove asks of libetpan. Answers come as malloc'ed text, freed
   with gd_imap_free. On failure why says so; it never carries the password. */
#ifndef IMAP_SHIM_H
#define IMAP_SHIM_H

#include <stddef.h>

typedef struct gd_imap gd_imap;

/* security: 1 STARTTLS required, 2 implicit TLS. There is no plain mode, and no
   LOGIN is sent unless the certificate's chain and host name verified. */
gd_imap *gd_imap_open(const char *host, int port, int security,
                      const char *user, const char *password, char *why,
                      size_t cap);
void gd_imap_close(gd_imap *session);

/* "delimiter<TAB>noselect<TAB>name" lines. Names as the server spells them. */
char *gd_imap_list(gd_imap *session, char *why, size_t cap);
int gd_imap_select(gd_imap *session, const char *mailbox, unsigned *validity,
                   unsigned *next, char *why, size_t cap);
/* "uid<TAB>flags" lines for uids from first on; flags as Maildir letters. */
int gd_imap_store(gd_imap *session, unsigned uid, int add_seen, char *why, size_t cap);
int gd_imap_move(gd_imap *session, unsigned uid, const char *mailbox, char *why, size_t cap);
int gd_imap_append(gd_imap *session, const char *mailbox, int seen, const char *data, size_t length, char *why, size_t cap);
int gd_imap_rename(gd_imap *session, const char *from, const char *to, char *why, size_t cap);
int gd_imap_delete(gd_imap *session, const char *mailbox, char *why, size_t cap);
int gd_imap_subscribe(gd_imap *session, const char *mailbox, int on, char *why, size_t cap);
char *gd_imap_lsub(gd_imap *session, char *why, size_t cap);
int gd_imap_create(gd_imap *session, const char *mailbox, char *why, size_t cap);
int gd_imap_count(gd_imap *session, const char *mailbox, unsigned *count, char *why, size_t cap);
char *gd_imap_uids(gd_imap *session, unsigned limit, char *why, size_t cap);
/* The whole message; does not set \Seen. */
char *gd_imap_body(gd_imap *session, unsigned uid, size_t *length, char *why,
                   size_t cap);
void gd_imap_free(char *text);

#endif
