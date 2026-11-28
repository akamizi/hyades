/*  Sending one mail through libcurl.
 *
 *  The caller hands over a message that is already complete, headers and
 *  all, and this only carries it to the relay.  Nothing here parses or
 *  builds anything: a bridge that stays dumb cannot be talked into
 *  addressing a mail somewhere the Ada side did not intend.
 *
 *  SPDX-License-Identifier: EUPL-1.2
 */

#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static volatile int gd_smtp_stop = 0;

void gd_smtp_cancel(int stop) { gd_smtp_stop = stop; }

static int gd_smtp_progress(void *opaque, curl_off_t a, curl_off_t b,
                            curl_off_t c, curl_off_t d) {
  (void)opaque; (void)a; (void)b; (void)c; (void)d;
  return gd_smtp_stop;
}

struct gd_smtp_body {
  const char *data;
  size_t remaining;
};

static size_t gd_smtp_read(char *buffer, size_t size, size_t count,
                                 void *opaque) {
  struct gd_smtp_body *body = (struct gd_smtp_body *)opaque;
  size_t room = size * count;

  if (room == 0 || body->remaining == 0) {
    return 0;
  }
  if (room > body->remaining) {
    room = body->remaining;
  }
  memcpy(buffer, body->data, room);
  body->data += room;
  body->remaining -= room;
  return room;
}

/*  security: 0 plain, 1 STARTTLS required, 2 implicit TLS (smtps).
 *  Returns 0 on success, otherwise the CURLcode, so the caller can log a
 *  number that means something to whoever reads the manual.
 *
 *  A CURLcode on its own says which of libcurl's states gave up, not what
 *  the relay said -- and several states answer with the same number.  So
 *  two more things come back out: smtp_code, the last reply code the relay
 *  sent, which is the refusal itself (535 when the login is rejected, 550
 *  when the body is taken and then refused, 421 when the greeting already
 *  turns us away); and detail, libcurl's own sentence about it.
 *
 *  detail never carries the credentials: it is libcurl's error text, not a
 *  protocol trace, which is why CURLOPT_VERBOSE stays off -- that one would
 *  put the AUTH exchange, username and password included, into the log.
 */
int gd_smtp_send(const char *host, int port, const char *username,
                       const char *password, int security, const char *from,
                       const char *recipients, const char *message,
                       size_t message_length, long timeout_seconds, long *smtp_code, char *detail,
                       size_t detail_size) {
  CURL *handle;
  CURLcode result;
  struct curl_slist *rcpt = NULL;
  struct gd_smtp_body body;
  char url[512];
  char error[CURL_ERROR_SIZE];
  long last_code = 0;

  /*  Set before any early return, so a caller that logs them unconditionally
   *  never reads whatever was on its stack.
   */
  if (smtp_code != NULL) {
    *smtp_code = 0;
  }
  if (detail != NULL && detail_size > 0) {
    detail[0] = '\0';
  }

  if (host == NULL || from == NULL || recipients == NULL || message == NULL) {
    return CURLE_BAD_FUNCTION_ARGUMENT;
  }

  /*  No encryption only to this machine: nothing, a password least of
      all, goes in the clear over a network. */
  if (security == 0 && strcmp(host, "127.0.0.1") != 0 && strcmp(host, "::1") != 0 &&
      strcmp(host, "[::1]") != 0 && strcasecmp(host, "localhost") != 0) {
    if (detail != NULL && detail_size > 0) {
      snprintf(detail, detail_size,
               "no encryption is only for a server on this machine (127.0.0.1, ::1, localhost)");
    }
    return CURLE_UNSUPPORTED_PROTOCOL;
  }

  handle = curl_easy_init();
  if (handle == NULL) {
    return CURLE_FAILED_INIT;
  }

  /*  An IPv6 address goes in brackets in the URL. */
  if (strchr(host, ':') != NULL && host[0] != '[')
    snprintf(url, sizeof url, "%s://[%s]:%d", security == 2 ? "smtps" : "smtp", host, port);
  else
    snprintf(url, sizeof url, "%s://%s:%d", security == 2 ? "smtps" : "smtp", host, port);

  body.data = message;
  body.remaining = message_length;

  curl_easy_setopt(handle, CURLOPT_URL, url);
  if (security == 1) {
    curl_easy_setopt(handle, CURLOPT_USE_SSL, (long)CURLUSESSL_ALL);
  }
  if (username != NULL && username[0] != '\0') {
    curl_easy_setopt(handle, CURLOPT_USERNAME, username);
    curl_easy_setopt(handle, CURLOPT_PASSWORD, password ? password : "");
  }
  curl_easy_setopt(handle, CURLOPT_MAIL_FROM, from);
  /*  One address per line: every one of To, Cc and Bcc goes in the envelope. */
  {
    const char *line = recipients;
    while (*line != '\0') {
      const char *end = strchr(line, '\n');
      size_t size = end ? (size_t)(end - line) : strlen(line);
      char *one = malloc(size + 1);
      struct curl_slist *grown;

      if (one == NULL) {
        curl_slist_free_all(rcpt);
        curl_easy_cleanup(handle);
        return CURLE_OUT_OF_MEMORY;
      }
      memcpy(one, line, size);
      one[size] = '\0';
      grown = curl_slist_append(rcpt, one);
      free(one);
      if (grown == NULL) {
        curl_slist_free_all(rcpt);
        curl_easy_cleanup(handle);
        return CURLE_OUT_OF_MEMORY;
      }
      rcpt = grown;
      line += size + (end ? 1 : 0);
    }
  }
  curl_easy_setopt(handle, CURLOPT_MAIL_RCPT, rcpt);
  curl_easy_setopt(handle, CURLOPT_READFUNCTION, gd_smtp_read);
  curl_easy_setopt(handle, CURLOPT_READDATA, &body);
  curl_easy_setopt(handle, CURLOPT_UPLOAD, 1L);
  curl_easy_setopt(handle, CURLOPT_TIMEOUT, timeout_seconds);
  curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION, gd_smtp_progress);

  error[0] = '\0';
  curl_easy_setopt(handle, CURLOPT_ERRORBUFFER, error);

  result = curl_easy_perform(handle);

  /*  For SMTP this is the last reply code the relay sent, which is the
   *  part a CURLcode leaves out.
   */
  if (curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &last_code) !=
      CURLE_OK) {
    last_code = 0;
  }
  if (smtp_code != NULL) {
    *smtp_code = last_code;
  }

  if (detail != NULL && detail_size > 0) {
    size_t index;

    /*  libcurl leaves the buffer untouched when it has nothing to add, in
     *  which case its own description of the code is all there is.
     */
    const char *text = error[0] != '\0' ? error : curl_easy_strerror(result);

    for (index = 0; index + 1 < detail_size && text[index] != '\0'; index++) {
      unsigned char ch = (unsigned char)text[index];

      /*  One line, printable: this goes into the log, and into a line of the
       *  Task Status window.
       */
      detail[index] = (ch < 32 || ch == 127) ? ' ' : (char)ch;
    }
    detail[index] = '\0';
  }

  curl_slist_free_all(rcpt);
  curl_easy_cleanup(handle);
  return (int)result;
}
