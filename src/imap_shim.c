/* A thin bridge over libetpan. libetpan parses IMAP; TLS is ours, because its
   GnuTLS build cannot verify a certificate chain: this driver can, and a
   connection that fails the check ends before LOGIN.
 *
 * SPDX-License-Identifier: EUPL-1.2
 */

#include "imap_shim.h"

#include <gnutls/gnutls.h>
#include <libetpan/libetpan.h>
#include <netdb.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

/* A healthy server greets within a second; one that has not done so in
   HELLO_SECONDS is given up and tried again, at most TRIES times, as other
   clients do: a balancer may send a connection to a backend that is gone. */
enum { NETWORK_SECONDS = 60, HELLO_SECONDS = 15, TRIES = 3 };

struct gd_imap {
  mailimap *imap;
};

struct tls_data {
  int fd;
  int seconds; /* how long a read waits */
  gnutls_session_t session;
  gnutls_certificate_credentials_t credentials;
};

static void say(char *why, size_t cap, const char *format, ...) {
  va_list arguments;
  size_t i;

  if (why == NULL || cap == 0) return;
  va_start(arguments, format);
  vsnprintf(why, cap, format, arguments);
  va_end(arguments);
  for (i = 0; why[i] != '\0'; i++)
    if ((unsigned char)why[i] < 32 || why[i] == 127) why[i] = ' ';
}

static void say_imap(gd_imap *s, const char *what, int code, char *why,
                     size_t cap) {
  say(why, cap, "%s failed (%d): %s", what, code,
      s->imap->imap_response ? s->imap->imap_response : "no answer");
}

/* GNUTLS_E_AGAIN can mean a TLS record that held no data for us, such as a
   session ticket, so it is not an error by itself: only a silent socket is. */
static ssize_t tls_read(mailstream_low *low, void *buffer, size_t size) {
  struct tls_data *t = low->data;
  ssize_t got;

  for (;;) {
    struct pollfd wanted = {t->fd, POLLIN, 0};

    got = gnutls_record_recv(t->session, buffer, size);
    if (got == GNUTLS_E_INTERRUPTED) continue;
    if (got != GNUTLS_E_AGAIN) break;
    if (poll(&wanted, 1, t->seconds * 1000) <= 0) return -1;
  }
  return got < 0 ? -1 : got;
}

static ssize_t tls_write(mailstream_low *low, const void *buffer, size_t size) {
  struct tls_data *t = low->data;
  ssize_t put;

  do {
    put = gnutls_record_send(t->session, buffer, size);
  } while (put == GNUTLS_E_INTERRUPTED);
  return put < 0 ? -1 : put;
}

static int tls_close(mailstream_low *low) {
  struct tls_data *t = low->data;

  gnutls_bye(t->session, GNUTLS_SHUT_WR);
  return close(t->fd);
}

static int tls_fd(mailstream_low *low) {
  return ((struct tls_data *)low->data)->fd;
}

static void tls_free(mailstream_low *low) {
  struct tls_data *t = low->data;

  gnutls_deinit(t->session);
  gnutls_certificate_free_credentials(t->credentials);
  free(t);
}

static void tls_cancel(mailstream_low *low) { (void)low; }

static mailstream_low_driver tls_driver = {tls_read, tls_write, tls_close,
                                           tls_fd,   tls_free,  tls_cancel,
                                           NULL,     NULL,      NULL,
                                           NULL,     NULL};

/* GRUMPYDOVE_CA_FILE replaces the system's authorities, for a private server. */
static mailstream_low *tls_start(int fd, const char *host, char *why,
                                 size_t cap) {
  struct tls_data *t = calloc(1, sizeof *t);
  const char *authority = getenv("GRUMPYDOVE_CA_FILE");
  mailstream_low *low;
  int result;

  if (t == NULL) {
    say(why, cap, "out of memory");
    return NULL;
  }
  t->fd = fd;
  t->seconds = HELLO_SECONDS;
  gnutls_certificate_allocate_credentials(&t->credentials);
  result = authority
               ? gnutls_certificate_set_x509_trust_file(
                     t->credentials, authority, GNUTLS_X509_FMT_PEM)
               : gnutls_certificate_set_x509_system_trust(t->credentials);
  if (result <= 0) {
    say(why, cap, "no certificate authorities to trust");
    gnutls_certificate_free_credentials(t->credentials);
    free(t);
    return NULL;
  }
  gnutls_init(&t->session, GNUTLS_CLIENT);
  gnutls_set_default_priority(t->session);
  gnutls_credentials_set(t->session, GNUTLS_CRD_CERTIFICATE, t->credentials);
  gnutls_server_name_set(t->session, GNUTLS_NAME_DNS, host, strlen(host));
  gnutls_session_set_verify_cert(t->session, host, 0);
  gnutls_transport_set_int(t->session, fd);
  gnutls_handshake_set_timeout(t->session, HELLO_SECONDS * 1000);
  do {
    result = gnutls_handshake(t->session);
  } while (result < 0 && !gnutls_error_is_fatal(result));
  if (result < 0) {
    say(why, cap, "TLS refused: %s", gnutls_strerror(result));
    gnutls_deinit(t->session);
    gnutls_certificate_free_credentials(t->credentials);
    free(t);
    return NULL;
  }
  low = mailstream_low_new(t, &tls_driver);
  if (low == NULL) {
    say(why, cap, "out of memory");
    gnutls_deinit(t->session);
    gnutls_certificate_free_credentials(t->credentials);
    free(t);
  }
  return low;
}

static void set_wait(int fd, int seconds) {
  struct timeval timeout = {seconds, 0};

  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
}

/* On Linux SO_SNDTIMEO also limits connect. */
static int tcp_connect(const char *host, int port) {
  struct addrinfo hints, *found = NULL, *at;
  char service[16];
  int fd = -1;

  memset(&hints, 0, sizeof hints);
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  snprintf(service, sizeof service, "%d", port);
  if (getaddrinfo(host, service, &hints, &found) != 0) return -1;
  for (at = found; at != NULL; at = at->ai_next) {
    fd = socket(at->ai_family, at->ai_socktype, at->ai_protocol);
    if (fd < 0) continue;
    set_wait(fd, HELLO_SECONDS);
    if (connect(fd, at->ai_addr, at->ai_addrlen) == 0) break;
    close(fd);
    fd = -1;
  }
  freeaddrinfo(found);
  return fd;
}

/* A connection that never got as far as a greeting: closed without LOGOUT,
   which a silent server would make us wait for too. */
static void drop(gd_imap *s) {
  if (s == NULL) return;
  if (s->imap != NULL) mailimap_free(s->imap);
  free(s);
}

/* From now on reads wait NETWORK_SECONDS: a big mailbox may take a while. */
static void settle(gd_imap *s) {
  mailstream_low *low = mailstream_get_low(s->imap->imap_stream);

  set_wait(mailstream_low_get_fd(low), NETWORK_SECONDS);
  if (low->driver == &tls_driver) ((struct tls_data *)low->data)->seconds = NETWORK_SECONDS;
  mailimap_set_timeout(s->imap, NETWORK_SECONDS);
}

/* Connected, in TLS and greeted, or NULL with Why. */
static gd_imap *greet(const char *host, int port, int security, char *why, size_t cap) {
  gd_imap *s;
  mailstream_low *low;
  mailstream *stream;
  int fd, result;

  fd = tcp_connect(host, port);
  if (fd < 0) {
    say(why, cap, "cannot connect to %s", host);
    return NULL;
  }

  low = security == 2 ? tls_start(fd, host, why, cap)
                      : mailstream_low_socket_open(fd);
  if (low == NULL) {
    close(fd);
    return NULL;
  }
  stream = mailstream_new(low, 8192);
  s = calloc(1, sizeof *s);
  if (stream == NULL || s == NULL || (s->imap = mailimap_new(0, NULL)) == NULL) {
    say(why, cap, "out of memory");
    close(fd);
    free(s);
    return NULL;
  }
  mailimap_set_timeout(s->imap, HELLO_SECONDS);
  result = mailimap_connect(s->imap, stream);
  if (result != MAILIMAP_NO_ERROR && result != MAILIMAP_NO_ERROR_NON_AUTHENTICATED &&
      result != MAILIMAP_NO_ERROR_AUTHENTICATED) {
    say(why, cap, "the server did not greet us (%d)", result);
    drop(s);
    return NULL;
  }

  if (security == 1) {
    mailstream_low *secure;

    result = mailimap_starttls(s->imap);
    if (result != MAILIMAP_NO_ERROR) {
      say_imap(s, "STARTTLS", result, why, cap);
      drop(s);
      return NULL;
    }
    /* Anything already buffered came before TLS: an injected answer. */
    if (s->imap->imap_stream->read_buffer_len != 0) {
      say(why, cap, "TLS refused: data sent before the handshake");
      drop(s);
      return NULL;
    }
    secure = tls_start(fd, host, why, cap);
    if (secure == NULL) {
      drop(s);
      return NULL;
    }
    mailstream_low_free(mailstream_get_low(s->imap->imap_stream));
    mailstream_set_low(s->imap->imap_stream, secure);
  }
  settle(s);
  return s;
}

gd_imap *gd_imap_open(const char *host, int port, int security,
                      const char *user, const char *password, char *why,
                      size_t cap) {
  gd_imap *s = NULL;
  int result, try;

  if (security != 1 && security != 2) {
    say(why, cap, "IMAP needs TLS");
    return NULL;
  }
  /* A certificate that fails the check fails again: no second try then. */
  for (try = 1; try <= TRIES && s == NULL; try++) {
    s = greet(host, port, security, why, cap);
    if (s == NULL && why != NULL && strstr(why, "certificate") != NULL) break;
  }
  if (s == NULL) return NULL;

  result = mailimap_login(s->imap, user, password);
  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "login", result, why, cap);
    gd_imap_close(s);
    return NULL;
  }
  return s;
}

void gd_imap_close(gd_imap *s) {
  if (s == NULL) return;
  if (s->imap != NULL) {
    if (s->imap->imap_stream != NULL) mailimap_logout(s->imap);
    mailimap_free(s->imap);
  }
  free(s);
}

void gd_imap_free(char *text) { free(text); }

static int append(char **text, size_t *used, size_t *room, const char *format,
                  ...) {
  va_list arguments;
  int size;

  for (;;) {
    size_t left = *room - *used;

    va_start(arguments, format);
    size = vsnprintf(*text + *used, left, format, arguments);
    va_end(arguments);
    if (size < 0) return 0;
    if ((size_t)size < left) {
      *used += (size_t)size;
      return 1;
    }
    {
      char *bigger = realloc(*text, *room * 2 + (size_t)size);

      if (bigger == NULL) return 0;
      *room = *room * 2 + (size_t)size;
      *text = bigger;
    }
  }
}

char *gd_imap_list(gd_imap *s, char *why, size_t cap) {
  clist *found = NULL;
  clistiter *at;
  size_t used = 0, room = 4096;
  char *text = malloc(room);
  int result;

  if (text == NULL) return NULL;
  text[0] = '\0';
  result = mailimap_list(s->imap, "", "*", &found);
  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "LIST", result, why, cap);
    free(text);
    return NULL;
  }
  for (at = clist_begin(found); at != NULL; at = clist_next(at)) {
    struct mailimap_mailbox_list *box = clist_content(at);
    int noselect = box->mb_flag != NULL &&
                   box->mb_flag->mbf_type == MAILIMAP_MBX_LIST_FLAGS_SFLAG &&
                   box->mb_flag->mbf_sflag == MAILIMAP_MBX_LIST_SFLAG_NOSELECT;
    clistiter *f;

    /* A parent deleted while its children stay is \NonExistent (RFC 5258). */
    if (box->mb_flag != NULL && box->mb_flag->mbf_oflags != NULL)
      for (f = clist_begin(box->mb_flag->mbf_oflags); f != NULL; f = clist_next(f)) {
        const struct mailimap_mbx_list_oflag *o = clist_content(f);
        if (o->of_type == MAILIMAP_MBX_LIST_OFLAG_FLAG_EXT && o->of_flag_ext != NULL &&
            (strcasecmp(o->of_flag_ext, "NonExistent") == 0 ||
             strcasecmp(o->of_flag_ext, "Noselect") == 0))
          noselect = 1;
      }

    append(&text, &used, &room, "%c\t%d\t%s\n",
           box->mb_delimiter ? box->mb_delimiter : '/', noselect, box->mb_name);
  }
  mailimap_list_result_free(found);
  return text;
}

int gd_imap_select(gd_imap *s, const char *mailbox, unsigned *validity,
                   unsigned *next, char *why, size_t cap) {
  int result = mailimap_select(s->imap, mailbox);

  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "SELECT", result, why, cap);
    return 0;
  }
  *validity = s->imap->imap_selection_info->sel_uidvalidity;
  *next = s->imap->imap_selection_info->sel_uidnext;
  return 1;
}

static void flag_letters(struct mailimap_msg_att_dynamic *dynamic, char *out) {
  int seen = 0, answered = 0, flagged = 0, deleted = 0, draft = 0;
  clistiter *at;
  size_t n = 0;

  if (dynamic != NULL && dynamic->att_list != NULL)
    for (at = clist_begin(dynamic->att_list); at != NULL; at = clist_next(at)) {
      struct mailimap_flag_fetch *fetched = clist_content(at);

      if (fetched->fl_type != MAILIMAP_FLAG_FETCH_OTHER) continue;
      switch (fetched->fl_flag->fl_type) {
        case MAILIMAP_FLAG_SEEN: seen = 1; break;
        case MAILIMAP_FLAG_ANSWERED: answered = 1; break;
        case MAILIMAP_FLAG_FLAGGED: flagged = 1; break;
        case MAILIMAP_FLAG_DELETED: deleted = 1; break;
        case MAILIMAP_FLAG_DRAFT: draft = 1; break;
        default: break;
      }
    }
  /* Maildir wants them in ASCII order. */
  if (draft) out[n++] = 'D';
  if (flagged) out[n++] = 'F';
  if (answered) out[n++] = 'R';
  if (seen) out[n++] = 'S';
  if (deleted) out[n++] = 'T';
  out[n] = '\0';
}

static int has_capability(gd_imap *s, const char *name) {
  struct mailimap_capability_data *data = NULL;

  if (mailimap_capability(s->imap, &data) == MAILIMAP_NO_ERROR && data != NULL)
    mailimap_capability_data_free(data);
  return mailimap_has_extension(s->imap, (char *)name);
}

static int store_flag(gd_imap *s, unsigned uid, struct mailimap_flag *flag,
                      int add, char *why, size_t cap) {
  struct mailimap_flag_list *flags = mailimap_flag_list_new_empty();
  struct mailimap_store_att_flags *att;
  struct mailimap_set *set = mailimap_set_new_single(uid);
  int result;

  mailimap_flag_list_add(flags, flag);
  att = add ? mailimap_store_att_flags_new_add_flags_silent(flags)
            : mailimap_store_att_flags_new_remove_flags_silent(flags);
  result = mailimap_uid_store(s->imap, set, att);
  mailimap_store_att_flags_free(att);
  mailimap_set_free(set);
  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "STORE", result, why, cap);
    return 0;
  }
  return 1;
}

int gd_imap_store(gd_imap *s, unsigned uid, int add_seen, char *why, size_t cap) {
  return store_flag(s, uid, mailimap_flag_new_seen(), add_seen, why, cap);
}

/* MOVE if the server has it. Otherwise COPY, then \\Deleted, then an expunge
   of that one message only: never of what someone else marked. */
int gd_imap_move(gd_imap *s, unsigned uid, const char *mailbox, char *why,
                 size_t cap) {
  struct mailimap_set *set = mailimap_set_new_single(uid);
  int result;

  if (has_capability(s, "MOVE")) {
    result = mailimap_uid_move(s->imap, set, mailbox);
    mailimap_set_free(set);
    if (result != MAILIMAP_NO_ERROR) {
      say_imap(s, "MOVE", result, why, cap);
      return 0;
    }
    return 1;
  }
  result = mailimap_uid_copy(s->imap, set, mailbox);
  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "COPY", result, why, cap);
    mailimap_set_free(set);
    return 0;
  }
  if (!store_flag(s, uid, mailimap_flag_new_deleted(), 1, why, cap)) {
    mailimap_set_free(set);
    return 0;
  }
  if (has_capability(s, "UIDPLUS")) (void)mailimap_uid_expunge(s->imap, set);
  mailimap_set_free(set);
  return 1;
}

int gd_imap_append(gd_imap *s, const char *mailbox, int seen, const char *data,
                   size_t length, char *why, size_t cap) {
  struct mailimap_flag_list *flags = mailimap_flag_list_new_empty();
  int result;

  if (seen) mailimap_flag_list_add(flags, mailimap_flag_new_seen());
  result = mailimap_append(s->imap, mailbox, flags, NULL, data, length);
  mailimap_flag_list_free(flags);
  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "APPEND", result, why, cap);
    return 0;
  }
  return 1;
}

int gd_imap_rename(gd_imap *s, const char *from, const char *to, char *why,
                   size_t cap) {
  int result = mailimap_rename(s->imap, from, to);

  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "RENAME", result, why, cap);
    return 0;
  }
  return 1;
}

int gd_imap_delete(gd_imap *s, const char *mailbox, char *why, size_t cap) {
  int result = mailimap_delete(s->imap, mailbox);

  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "DELETE", result, why, cap);
    return 0;
  }
  (void)mailimap_unsubscribe(s->imap, mailbox);
  return 1;
}

int gd_imap_subscribe(gd_imap *s, const char *mailbox, int on, char *why,
                      size_t cap) {
  int result = on ? mailimap_subscribe(s->imap, mailbox)
                  : mailimap_unsubscribe(s->imap, mailbox);

  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, on ? "SUBSCRIBE" : "UNSUBSCRIBE", result, why, cap);
    return 0;
  }
  return 1;
}

/* The subscribed names, one per line. */
char *gd_imap_lsub(gd_imap *s, char *why, size_t cap) {
  clist *boxes = NULL;
  clistiter *at;
  size_t used = 0, room = 65536;
  char *text = malloc(room);
  int result;

  if (text == NULL) return NULL;
  text[0] = '\0';
  result = mailimap_lsub(s->imap, "", "*", &boxes);
  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "LSUB", result, why, cap);
    free(text);
    return NULL;
  }
  for (at = clist_begin(boxes); at != NULL; at = clist_next(at)) {
    struct mailimap_mailbox_list *box = clist_content(at);
    append(&text, &used, &room, "%s\n", box->mb_name);
  }
  mailimap_list_result_free(boxes);
  return text;
}

/* How many messages a mailbox holds on the server, by STATUS: it is not
   selected, so that it can be deleted next. Returns 1, or 0. */
int gd_imap_count(gd_imap *s, const char *mailbox, unsigned *count, char *why,
                  size_t cap) {
  struct mailimap_status_att_list *wanted = mailimap_status_att_list_new_empty();
  struct mailimap_mailbox_data_status *status = NULL;
  clistiter *at;
  int result, found = 0;

  if (wanted == NULL) return 0;
  mailimap_status_att_list_add(wanted, MAILIMAP_STATUS_ATT_MESSAGES);
  result = mailimap_status(s->imap, mailbox, wanted, &status);
  mailimap_status_att_list_free(wanted);
  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "STATUS", result, why, cap);
    return 0;
  }
  if (status != NULL && status->st_info_list != NULL)
    for (at = clist_begin(status->st_info_list); at != NULL; at = clist_next(at)) {
      struct mailimap_status_info *info = clist_content(at);

      if (info->st_att == MAILIMAP_STATUS_ATT_MESSAGES) {
        *count = info->st_value;
        found = 1;
      }
    }
  if (status != NULL) mailimap_mailbox_data_status_free(status);
  if (!found) {
    snprintf(why, cap, "STATUS: no message count for %s", mailbox);
    return 0;
  }
  return 1;
}

/* Makes a mailbox on the server. Returns 1, or 0. */
int gd_imap_create(gd_imap *s, const char *mailbox, char *why, size_t cap) {
  int result = mailimap_create(s->imap, mailbox);

  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "CREATE", result, why, cap);
    return 0;
  }
  return 1;
}

/* UID and flags of the last limit messages of the selected mailbox, all of
   them if limit is 0. Sequence numbers run in the order of the UIDs. */
char *gd_imap_uids(gd_imap *s, unsigned limit, char *why, size_t cap) {
  const unsigned exists = s->imap->imap_selection_info->sel_exists;
  struct mailimap_set *set = mailimap_set_new_interval(
      limit > 0 && exists > limit ? exists - limit + 1 : 1, 0);
  struct mailimap_fetch_type *type = mailimap_fetch_type_new_fetch_att_list_empty();
  clist *result_list = NULL;
  clistiter *at;
  size_t used = 0, room = 65536;
  char *text = malloc(room);
  int result;

  if (text == NULL || set == NULL || type == NULL) {
    say(why, cap, "out of memory");
    free(text);
    return NULL;
  }
  text[0] = '\0';
  if (exists == 0) {
    mailimap_set_free(set);
    mailimap_fetch_type_free(type);
    return text;
  }
  mailimap_fetch_type_new_fetch_att_list_add(type, mailimap_fetch_att_new_uid());
  mailimap_fetch_type_new_fetch_att_list_add(type, mailimap_fetch_att_new_flags());
  result = mailimap_fetch(s->imap, set, type, &result_list);
  mailimap_set_free(set);
  mailimap_fetch_type_free(type);
  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "FETCH", result, why, cap);
    free(text);
    return NULL;
  }
  for (at = clist_begin(result_list); at != NULL; at = clist_next(at)) {
    struct mailimap_msg_att *message = clist_content(at);
    clistiter *item;
    unsigned uid = 0;
    char letters[8] = "";

    for (item = clist_begin(message->att_list); item != NULL;
         item = clist_next(item)) {
      struct mailimap_msg_att_item *part = clist_content(item);

      if (part->att_type == MAILIMAP_MSG_ATT_ITEM_DYNAMIC)
        flag_letters(part->att_data.att_dyn, letters);
      else if (part->att_data.att_static->att_type == MAILIMAP_MSG_ATT_UID)
        uid = part->att_data.att_static->att_data.att_uid;
    }
    if (uid != 0)
      append(&text, &used, &room, "%u\t%s\n", uid, letters);
  }
  mailimap_fetch_list_free(result_list);
  return text;
}

char *gd_imap_body(gd_imap *s, unsigned uid, size_t *length, char *why,
                   size_t cap) {
  struct mailimap_set *set = mailimap_set_new_single(uid);
  struct mailimap_section *section = mailimap_section_new(NULL);
  struct mailimap_fetch_att *att = mailimap_fetch_att_new_body_peek_section(section);
  struct mailimap_fetch_type *type = mailimap_fetch_type_new_fetch_att(att);
  clist *result_list = NULL;
  clistiter *at;
  char *copy = NULL;
  int result = mailimap_uid_fetch(s->imap, set, type, &result_list);

  mailimap_set_free(set);
  mailimap_fetch_type_free(type);
  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "FETCH", result, why, cap);
    return NULL;
  }
  for (at = clist_begin(result_list); at != NULL && copy == NULL;
       at = clist_next(at)) {
    struct mailimap_msg_att *message = clist_content(at);
    clistiter *item;

    for (item = clist_begin(message->att_list); item != NULL;
         item = clist_next(item)) {
      struct mailimap_msg_att_item *part = clist_content(item);

      if (part->att_type == MAILIMAP_MSG_ATT_ITEM_STATIC &&
          part->att_data.att_static->att_type == MAILIMAP_MSG_ATT_BODY_SECTION) {
        struct mailimap_msg_att_body_section *body =
            part->att_data.att_static->att_data.att_body_section;

        copy = malloc(body->sec_length + 1);
        if (copy != NULL) {
          memcpy(copy, body->sec_body_part, body->sec_length);
          copy[body->sec_length] = '\0';
          *length = body->sec_length;
        }
        break;
      }
    }
  }
  mailimap_fetch_list_free(result_list);
  if (copy == NULL) say(why, cap, "the server sent no body for uid %u", uid);
  return copy;
}
