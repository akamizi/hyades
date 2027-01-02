/* A thin bridge over libetpan. libetpan parses IMAP; TLS is ours, because its
   GnuTLS build cannot verify a certificate chain: this driver can, and a
   connection that fails the check ends before LOGIN.
 *
 * SPDX-License-Identifier: EUPL-1.2
 */

#include "imap_shim.h"

#include <gnutls/gnutls.h>
#include <libetpan/libetpan.h>
#include <limits.h>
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

/* The SPECIAL-USE attributes (RFC 6154) that Hyades has a use for: the first
   NEEDED are worth asking for, the others only say what to leave alone. */
enum { ROLES = 8, NEEDED = 3 };
static const char *const role_names[ROLES] = {
  "trash", "sent", "junk", "drafts", "archive", "all", "flagged", "important"};

struct gd_imap {
  mailimap *imap;
  int caps_checked;
  int condstore;
  int list_status;
  int special_use;
  char *roles[ROLES]; /* the mailbox with each, NULL for none */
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

/* HYADES_CA_FILE replaces the system's authorities, for a private server. */
static mailstream_low *tls_start(int fd, const char *host, char *why,
                                 size_t cap) {
  struct tls_data *t = calloc(1, sizeof *t);
  const char *authority = getenv("HYADES_CA_FILE");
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
  static int extensions = 0;
  gd_imap *s = NULL;
  int result, try;

  /* libetpan parses [HIGHESTMODSEQ n] only with its extension registered. */
  if (!extensions) {
    mailimap_extension_register(&mailimap_extension_condstore);
    extensions = 1;
  }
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

static void forget_roles(gd_imap *s) {
  int i;

  for (i = 0; i < ROLES; i++) {
    free(s->roles[i]);
    s->roles[i] = NULL;
  }
}

void gd_imap_close(gd_imap *s) {
  if (s == NULL) return;
  if (s->imap != NULL) {
    if (s->imap->imap_stream != NULL) mailimap_logout(s->imap);
    mailimap_free(s->imap);
  }
  forget_roles(s);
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

static int ensure_capabilities(gd_imap *s, char *why, size_t cap);

static int is_oflag(const struct mailimap_mbx_list_oflag *o, const char *name) {
  return o->of_type == MAILIMAP_MBX_LIST_OFLAG_FLAG_EXT &&
         o->of_flag_ext != NULL && strcasecmp(o->of_flag_ext, name) == 0;
}

static int is_noselect(const struct mailimap_mailbox_list *box) {
  clistiter *f;

  if (box->mb_flag == NULL) return 0;
  if (box->mb_flag->mbf_type == MAILIMAP_MBX_LIST_FLAGS_SFLAG &&
      box->mb_flag->mbf_sflag == MAILIMAP_MBX_LIST_SFLAG_NOSELECT)
    return 1;
  /* A parent deleted while its children stay is \NonExistent (RFC 5258). */
  if (box->mb_flag->mbf_oflags != NULL)
    for (f = clist_begin(box->mb_flag->mbf_oflags); f != NULL; f = clist_next(f))
      if (is_oflag(clist_content(f), "NonExistent") ||
          is_oflag(clist_content(f), "Noselect"))
        return 1;
  return 0;
}

/* The first mailbox with an attribute has the role. */
static void note_roles(gd_imap *s, const struct mailimap_mailbox_list *box) {
  clistiter *f;
  int i;

  if (box->mb_flag == NULL || box->mb_flag->mbf_oflags == NULL ||
      is_noselect(box))
    return;
  for (f = clist_begin(box->mb_flag->mbf_oflags); f != NULL; f = clist_next(f))
    for (i = 0; i < ROLES; i++)
      if (s->roles[i] == NULL && is_oflag(clist_content(f), role_names[i]))
        s->roles[i] = strdup(box->mb_name);
}

/* A server may keep the attributes out of a plain LIST until it is asked for
   them. A refusal is no error: the usual names do then. */
static void ask_roles(gd_imap *s) {
  static const char command[] = "LIST \"\" \"*\" RETURN (SPECIAL-USE)\r\n";
  mailstream *stream = s->imap->imap_stream;
  struct mailimap_response *response = NULL;
  clistiter *at;

  if (!ensure_capabilities(s, NULL, 0) || !s->special_use) return;
  if (mailimap_send_current_tag(s->imap) != MAILIMAP_NO_ERROR ||
      mailstream_write(stream, command, sizeof command - 1) !=
        (ssize_t)(sizeof command - 1) ||
      mailstream_flush(stream) < 0 || mailimap_read_line(s->imap) == NULL ||
      mailimap_parse_response(s->imap, &response) != MAILIMAP_NO_ERROR)
    return;
  mailimap_response_free(response);
  if (s->imap->imap_response_info == NULL ||
      s->imap->imap_response_info->rsp_mailbox_list == NULL)
    return;
  for (at = clist_begin(s->imap->imap_response_info->rsp_mailbox_list);
       at != NULL; at = clist_next(at))
    note_roles(s, clist_content(at));
}

char *gd_imap_role(gd_imap *s, const char *role) {
  int i;

  for (i = 0; i < ROLES; i++)
    if (strcmp(role, role_names[i]) == 0 && s->roles[i] != NULL)
      return strdup(s->roles[i]);
  return strdup("");
}

char *gd_imap_list(gd_imap *s, char *why, size_t cap) {
  clist *found = NULL;
  clistiter *at;
  size_t used = 0, room = 4096;
  char *text = malloc(room);
  int result, i, known = 0;

  if (text == NULL) return NULL;
  text[0] = '\0';
  forget_roles(s);
  result = mailimap_list(s->imap, "", "*", &found);
  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "LIST", result, why, cap);
    free(text);
    return NULL;
  }
  for (at = clist_begin(found); at != NULL; at = clist_next(at)) {
    struct mailimap_mailbox_list *box = clist_content(at);

    note_roles(s, box);
    append(&text, &used, &room, "%c\t%d\t%s\n",
           box->mb_delimiter ? box->mb_delimiter : '/', is_noselect(box),
           box->mb_name);
  }
  mailimap_list_result_free(found);
  for (i = 0; i < NEEDED; i++) known += s->roles[i] != NULL;
  if (known == 0) ask_roles(s);
  return text;
}

int gd_imap_select(gd_imap *s, const char *mailbox, unsigned *validity,
                   unsigned *next, char *why, size_t cap) {
  int result = mailimap_select(s->imap, mailbox);

  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "SELECT", result, why, cap);
    return result == MAILIMAP_ERROR_SELECT ? 0 : -1;
  }
  *validity = s->imap->imap_selection_info->sel_uidvalidity;
  *next = s->imap->imap_selection_info->sel_uidnext;
  return 1;
}

static int ensure_capabilities(gd_imap *s, char *why, size_t cap) {
  struct mailimap_capability_data *data = NULL;
  int result;

  if (s->caps_checked) return 1;
  result = mailimap_capability(s->imap, &data);
  if (data != NULL) mailimap_capability_data_free(data);
  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "CAPABILITY", result, why, cap);
    return 0;
  }
  s->condstore = mailimap_has_extension(s->imap, "CONDSTORE") ? 1 : 0;
  s->list_status = mailimap_has_extension(s->imap, "LIST-STATUS") ? 1 : 0;
  s->special_use = mailimap_has_extension(s->imap, "SPECIAL-USE") ? 1 : 0;
  s->caps_checked = 1;
  return 1;
}

int gd_imap_select_mark(gd_imap *s, const char *mailbox, unsigned *validity,
                        unsigned *next, unsigned long long *modseq,
                        char *why, size_t cap) {
  int result;

  *modseq = 0;
  if (!ensure_capabilities(s, why, cap)) return -1;
  if (s->condstore) {
    uint64_t value = 0;

    result = mailimap_select_condstore(s->imap, mailbox, &value);
    if (result != MAILIMAP_NO_ERROR) {
      say_imap(s, "SELECT", result, why, cap);
      return result == MAILIMAP_ERROR_SELECT ? 0 : -1;
    }
    *modseq = (unsigned long long)value;
  } else {
    result = mailimap_select(s->imap, mailbox);
    if (result != MAILIMAP_NO_ERROR) {
      say_imap(s, "SELECT", result, why, cap);
      return result == MAILIMAP_ERROR_SELECT ? 0 : -1;
    }
  }
  *validity = s->imap->imap_selection_info->sel_uidvalidity;
  *next = s->imap->imap_selection_info->sel_uidnext;
  return 1;
}

static const char *skip_spaces(const char *p) {
  while (*p == ' ') p++;
  return p;
}

/* An IMAP quoted string at p, unescaped into out; the pointer after it, or
   NULL if the quote does not end within max bytes. */
static const char *parse_quoted(const char *p, char *out, size_t max,
                                 size_t *length) {
  size_t n = 0;

  if (*p != '"') return NULL;
  p++;
  while (*p != '\0' && *p != '"') {
    char c = *p++;
    if (c == '\\') {
      if (*p == '\0') return NULL;
      c = *p++;
    }
    if (n + 1 >= max) return NULL;
    out[n++] = c;
  }
  if (*p != '"') return NULL;
  out[n] = '\0';
  *length = n;
  return p + 1;
}

static int parse_number(const char *p, size_t len, unsigned long long *out) {
  unsigned long long value = 0;
  size_t i;

  if (len == 0) return 0;
  for (i = 0; i < len; i++) {
    unsigned digit;

    if (p[i] < '0' || p[i] > '9') return 0;
    digit = (unsigned)(p[i] - '0');
    if (value > (ULLONG_MAX - digit) / 10) return 0;
    value = value * 10 + digit;
  }
  *out = value;
  return 1;
}

/* One LIST-STATUS answer into a result line "name<TAB>uidvalidity<TAB>
   uidnext<TAB>highestmodseq": the combined "* LIST ... (STATUS (...))" of the
   RFC, or the separate "* STATUS name (...)" lines some servers send. */
static void parse_list_status(const char *line, char **text, size_t *used,
                              size_t *room, int *failed) {
  const char *p = line, *close, *found, *s;
  const char *key, *value;
  char name[1024], delimiter[64];
  size_t name_len = 0, delimiter_len = 0, key_len, value_len;
  unsigned long long validity = 0, next = 0, modseq = 0, number;
  int have_validity = 0, have_next = 0, have_modseq = 0, separate;

  if (strncasecmp(line, "* STATUS ", 9) == 0) {
    separate = 1;
    p = skip_spaces(line + 9);
  } else if (strncasecmp(line, "* LIST ", 7) == 0) {
    separate = 0;
    p = skip_spaces(line + 7);
    if (*p != '(') return;
    close = strchr(p, ')');
    if (close == NULL) return;
    p = skip_spaces(close + 1);
    if (*p == '"') {
      p = parse_quoted(p, delimiter, sizeof delimiter, &delimiter_len);
      if (p == NULL) return;
    } else {
      while (*p != '\0' && *p != ' ') p++;
    }
    p = skip_spaces(p);
  } else {
    return;
  }
  if (*p == '"') {
    p = parse_quoted(p, name, sizeof name, &name_len);
    if (p == NULL) return;
  } else {
    s = p;
    while (*p != '\0' && *p != ' ' && *p != '(') p++;
    name_len = (size_t)(p - s);
    if (name_len == 0 || name_len >= sizeof name) return;
    memcpy(name, s, name_len);
    name[name_len] = '\0';
  }
  if (strpbrk(name, "\t\r\n") != NULL) return;
  p = skip_spaces(p);
  if (separate) {
    if (*p != '(') return;
  } else {
    if (*p != '(') return;
    found = NULL;
    for (s = p; *s != '\0'; s++)
      if (strncasecmp(s, "STATUS", 6) == 0 &&
          (s[6] == ' ' || s[6] == '(')) {
        found = s + 6;
        break;
      }
    if (found == NULL) return;
    p = skip_spaces(found);
    if (*p != '(') return;
  }
  p++;
  for (;;) {
    p = skip_spaces(p);
    if (*p == ')') break;
    if (*p == '\0') return;
    key = p;
    while (*p != '\0' && *p != ' ' && *p != ')') p++;
    key_len = (size_t)(p - key);
    p = skip_spaces(p);
    value = p;
    while (*p != '\0' && *p != ' ' && *p != ')') p++;
    value_len = (size_t)(p - value);
    if (!parse_number(value, value_len, &number)) return;
    if (key_len == 11 && strncasecmp(key, "UIDVALIDITY", 11) == 0) {
      validity = number;
      have_validity = 1;
    } else if (key_len == 7 && strncasecmp(key, "UIDNEXT", 7) == 0) {
      next = number;
      have_next = 1;
    } else if (key_len == 13 && strncasecmp(key, "HIGHESTMODSEQ", 13) == 0) {
      modseq = number;
      have_modseq = 1;
    } else {
      return;
    }
  }
  if (!have_validity || !have_next || !have_modseq) return;
  if (validity > UINT_MAX || next > UINT_MAX) return;
  if (!append(text, used, room, "%s\t%u\t%u\t%llu\n", name,
              (unsigned)validity, (unsigned)next, modseq))
    *failed = 1;
}

/* How many literal bytes a response line ends with, 0 for none, -1 if absurd. */
static int literal_length(const char *line, size_t *length) {
  size_t n = strlen(line), i;
  unsigned long long value = 0;

  if (n < 3 || line[n - 1] != '}') return 0;
  i = n - 1;
  while (i > 0 && line[i - 1] >= '0' && line[i - 1] <= '9') i--;
  if (i == n - 1 || i == 0 || line[i - 1] != '{') return 0;
  for (; line + i < line + n - 1; i++) {
    value = value * 10 + (unsigned)(line[i] - '0');
    if (value > 1024 * 1024) return -1;
  }
  *length = (size_t)value;
  return 1;
}

static int skip_bytes(mailstream *stream, size_t count) {
  char junk[512];

  while (count > 0) {
    size_t take = count < sizeof junk ? count : sizeof junk;
    ssize_t got = mailstream_read(stream, junk, take);

    if (got <= 0) return 0;
    count -= (size_t)got;
  }
  return 1;
}

/* One LIST-STATUS for the whole mailbox list: the status the server reports
   for each, before ever selecting it. NULL if the server has no LIST-STATUS
   or does not answer. */
char *gd_imap_list_status(gd_imap *s, char *why, size_t cap) {
  static const char command[] =
    "LIST \"\" \"*\" RETURN (STATUS (UIDVALIDITY UIDNEXT HIGHESTMODSEQ))\r\n";
  mailstream *stream = s->imap->imap_stream;
  MMAPString *line = NULL;
  char *text = NULL, tag[32];
  size_t used = 0, room = 4096;
  int tag_len, done = 0, good = 0, failed = 0;

  if (!ensure_capabilities(s, why, cap)) return NULL;
  if (!s->list_status) return NULL;
  if (mailimap_send_current_tag(s->imap) != MAILIMAP_NO_ERROR) {
    say(why, cap, "LIST-STATUS could not be sent");
    return NULL;
  }
  tag_len = snprintf(tag, sizeof tag, "%d", s->imap->imap_tag);
  if (tag_len <= 0 || (size_t)tag_len >= sizeof tag ||
      mailstream_write(stream, command, sizeof command - 1) !=
        (ssize_t)(sizeof command - 1) ||
      mailstream_flush(stream) < 0) {
    say(why, cap, "LIST-STATUS could not be sent");
    return NULL;
  }
  text = malloc(room);
  line = mmap_string_new("");
  if (text == NULL || line == NULL) {
    free(text);
    mmap_string_free(line);
    say(why, cap, "out of memory");
    return NULL;
  }
  text[0] = '\0';
  while (!done) {
    char *got = mailstream_read_line_remove_eol(stream, line);
    size_t literal = 0;
    int kind;

    if (got == NULL) {
      say(why, cap, "LIST-STATUS: no answer");
      failed = 1;
      break;
    }
    if (strncmp(got, tag, (size_t)tag_len) == 0 &&
        (got[tag_len] == ' ' || got[tag_len] == '\0')) {
      const char *status = skip_spaces(got + tag_len);
      good = strncasecmp(status, "OK", 2) == 0 &&
             (status[2] == ' ' || status[2] == '\0');
      done = 1;
      break;
    }
    kind = literal_length(got, &literal);
    if (kind < 0) {
      say(why, cap, "LIST-STATUS: literal too long");
      failed = 1;
      break;
    }
    if (kind == 0) {
      parse_list_status(got, &text, &used, &room, &failed);
    } else if (!skip_bytes(stream, literal)) {
      say(why, cap, "LIST-STATUS: no answer");
      failed = 1;
      break;
    }
    if (failed) break;
  }
  mmap_string_free(line);
  if (!done || !good || failed) {
    if (done && !good) say(why, cap, "LIST-STATUS refused");
    free(text);
    return NULL;
  }
  return text;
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

int gd_imap_store_flagged(gd_imap *s, unsigned uid, int add, char *why,
                          size_t cap) {
  return store_flag(s, uid, mailimap_flag_new_flagged(), add, why, cap);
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

struct gd_body_item {
  unsigned uid;
  char *data;
  size_t length;
};

struct gd_bodies {
  size_t count;
  struct gd_body_item *items;
};

gd_bodies *gd_imap_bodies(gd_imap *s, const unsigned *uids, size_t count,
                          char *why, size_t cap) {
  struct mailimap_set *set = mailimap_set_new_empty();
  struct mailimap_section *section = mailimap_section_new(NULL);
  struct mailimap_fetch_att *att = mailimap_fetch_att_new_body_peek_section(section);
  struct mailimap_fetch_type *type = mailimap_fetch_type_new_fetch_att(att);
  clist *result_list = NULL;
  clistiter *at;
  gd_bodies *bodies = calloc(1, sizeof *bodies);
  size_t i;
  int result;

  if (set == NULL || section == NULL || att == NULL || type == NULL ||
      bodies == NULL) {
    say(why, cap, "out of memory");
    mailimap_set_free(set);
    mailimap_fetch_type_free(type);
    free(bodies);
    return NULL;
  }
  bodies->count = count;
  bodies->items = calloc(count, sizeof *bodies->items);
  if (bodies->items == NULL) {
    say(why, cap, "out of memory");
    mailimap_set_free(set);
    mailimap_fetch_type_free(type);
    free(bodies);
    return NULL;
  }
  for (i = 0; i < count; i++) {
    bodies->items[i].uid = uids[i];
    if (mailimap_set_add_single(set, uids[i]) != MAILIMAP_NO_ERROR) {
      say(why, cap, "out of memory");
      gd_bodies_free(bodies);
      mailimap_set_free(set);
      mailimap_fetch_type_free(type);
      return NULL;
    }
  }
  result = mailimap_uid_fetch(s->imap, set, type, &result_list);
  mailimap_set_free(set);
  mailimap_fetch_type_free(type);
  if (result == MAILIMAP_ERROR_UID_FETCH && count > 1) {
    /* Refused for one of them, maybe: the others are had one at a time. */
    for (i = 0; i < count; i++)
      bodies->items[i].data =
          gd_imap_body(s, uids[i], &bodies->items[i].length, why, cap);
    return bodies;
  }
  if (result != MAILIMAP_NO_ERROR) {
    say_imap(s, "FETCH", result, why, cap);
    gd_bodies_free(bodies);
    return NULL;
  }
  for (at = clist_begin(result_list); at != NULL; at = clist_next(at)) {
    struct mailimap_msg_att *message = clist_content(at);
    clistiter *item;
    unsigned uid = 0;
    char *copy = NULL;
    size_t length = 0;

    for (item = clist_begin(message->att_list); item != NULL;
         item = clist_next(item)) {
      struct mailimap_msg_att_item *part = clist_content(item);

      if (part->att_type != MAILIMAP_MSG_ATT_ITEM_STATIC) continue;
      if (part->att_data.att_static->att_type == MAILIMAP_MSG_ATT_UID) {
        uid = part->att_data.att_static->att_data.att_uid;
      } else if (part->att_data.att_static->att_type ==
                 MAILIMAP_MSG_ATT_BODY_SECTION) {
        struct mailimap_msg_att_body_section *body =
            part->att_data.att_static->att_data.att_body_section;

        copy = malloc(body->sec_length + 1);
        if (copy == NULL) {
          say(why, cap, "out of memory");
          break;
        }
        memcpy(copy, body->sec_body_part, body->sec_length);
        copy[body->sec_length] = '\0';
        length = body->sec_length;
      }
    }
    if (copy != NULL) {
      for (i = 0; i < count; i++) {
        if (bodies->items[i].uid == uid && bodies->items[i].data == NULL) {
          bodies->items[i].data = copy;
          bodies->items[i].length = length;
          copy = NULL;
          break;
        }
      }
      free(copy);
    }
  }
  mailimap_fetch_list_free(result_list);
  return bodies;
}

const char *gd_bodies_data(gd_bodies *bodies, size_t index, size_t *length) {
  if (bodies == NULL || index >= bodies->count) return NULL;
  if (bodies->items[index].data == NULL) return NULL;
  *length = bodies->items[index].length;
  return bodies->items[index].data;
}

void gd_bodies_free(gd_bodies *bodies) {
  size_t i;

  if (bodies == NULL) return;
  for (i = 0; i < bodies->count; i++) free(bodies->items[i].data);
  free(bodies->items);
  free(bodies);
}
