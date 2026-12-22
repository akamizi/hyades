/* JMAP for Mail_Imap: HTTP through libcurl, JSON through jansson. Nothing
   here decides what a check does; it only says what the server has and asks
   it for changes, in the shape of imap_shim.c.
 *
 * SPDX-License-Identifier: EUPL-1.2
 */

#include "jmap_shim.h"

#include <curl/curl.h>
#include <jansson.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <strings.h>

/* As the IMAP side: a server that has not answered in CONNECT_SECONDS is
   given up; a call may take CALL_SECONDS, a message's download longer. */
enum { CONNECT_SECONDS = 15, CALL_SECONDS = 120, BODY_SECONDS = 600 };
#define GD_JMAP_MAX ((size_t)256 * 1024 * 1024)

static const char *const Core = "urn:ietf:params:jmap:core";
static const char *const Mail = "urn:ietf:params:jmap:mail";
static const char *const Submission = "urn:ietf:params:jmap:submission";

struct box {
  char *id, *parent, *name, *role, *path; /* path NULL: no name for a folder */
  int subscribed;
};

struct blob {
  char *id, *blob;
};

struct gd_jmap {
  char *user, *secret;
  char *api, *download, *upload, *account;
  int submission;
  size_t max_get;
  struct box *boxes;
  size_t count;
  char *current; /* the selected mailbox's id */
  struct blob *blobs;
  size_t blob_count;
  int unsure; /* the last call failed, but the server may have carried it out */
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

static char *copy(const char *text) {
  return text == NULL ? NULL : strdup(text);
}

void gd_jmap_free(char *text) { free(text); }

struct buffer {
  char *data;
  size_t used;
};

static size_t collect(char *p, size_t size, size_t count, void *opaque) {
  struct buffer *b = opaque;
  size_t n = size * count;
  char *more;

  if (b->used + n > GD_JMAP_MAX) return 0;
  more = realloc(b->data, b->used + n + 1);
  if (more == NULL) return 0;
  b->data = more;
  memcpy(b->data + b->used, p, n);
  b->used += n;
  b->data[b->used] = '\0';
  return n;
}

/* The HTTP status, or 0 with why filled in. https only, also after a
   redirect, so the secret never goes in clear. */
static long http(gd_jmap *s, const char *user, const char *secret,
                 const char *url, const char *type, const char *body,
                 size_t length, long seconds, struct buffer *got, char *why,
                 size_t cap) {
  CURL *curl = curl_easy_init();
  struct curl_slist *list = NULL;
  char line[600];
  long status = 0;
  CURLcode code;
  const char *ca = getenv("HYADES_CA_FILE");

  got->data = NULL;
  got->used = 0;
  if (curl == NULL) {
    say(why, cap, "cannot start libcurl");
    return 0;
  }
  list = curl_slist_append(list, "Accept: application/json");
  list = curl_slist_append(list, "Expect:");
  if (type != NULL) {
    snprintf(line, sizeof line, "Content-Type: %s", type);
    list = curl_slist_append(list, line);
  }
  if (user[0] == '\0') {
    if (strlen(secret) > 500) {
      say(why, cap, "the token is too long");
      curl_slist_free_all(list);
      curl_easy_cleanup(curl);
      return 0;
    }
    snprintf(line, sizeof line, "Authorization: Bearer %s", secret);
    list = curl_slist_append(list, line);
  } else {
    curl_easy_setopt(curl, CURLOPT_USERNAME, user);
    curl_easy_setopt(curl, CURLOPT_PASSWORD, secret);
    curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_BASIC);
  }
  curl_easy_setopt(curl, CURLOPT_URL, url);
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, (long)CONNECT_SECONDS);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, seconds);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, got);
  if (ca != NULL && ca[0] != '\0') curl_easy_setopt(curl, CURLOPT_CAINFO, ca);
  if (body != NULL) {
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)length);
  }
  code = curl_easy_perform(curl);
  if (code != CURLE_OK) {
    /* 0 while the request could not start: no address, no TLS. */
    curl_off_t ready = 0;
    curl_easy_getinfo(curl, CURLINFO_PRETRANSFER_TIME_T, &ready);
    s->unsure = ready > 0;
  }
  if (code == CURLE_UNSUPPORTED_PROTOCOL) {
    say(why, cap, "only https is accepted");
  } else if (code != CURLE_OK) {
    say(why, cap, "%s", curl_easy_strerror(code));
  } else {
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if (status == 401 || status == 403)
      say(why, cap, "the server refused the login (%ld)", status);
    else if (status < 200 || status > 299)
      say(why, cap, "the server answered %ld", status);
    /* A gateway says 502 or 504 when it lost the server behind it. */
    s->unsure = status >= 500;
  }
  curl_slist_free_all(list);
  curl_easy_cleanup(curl);
  if (code != CURLE_OK || status < 200 || status > 299) {
    free(got->data);
    got->data = NULL;
    got->used = 0;
    return 0;
  }
  if (got->data == NULL) got->data = calloc(1, 1);
  return status;
}

/* A URL template of the session (RFC 6570 level 1) with its variables. */
static char *expand(const char *template, const char *account,
                    const char *blob) {
  size_t room = strlen(template) + 1;
  const char *p;
  char *out, *o;

  room += strlen(account) * 4 + (blob ? strlen(blob) * 4 : 0) + 64;
  out = malloc(room);
  if (out == NULL) return NULL;
  o = out;
  for (p = template; *p != '\0';) {
    const char *value = NULL;
    size_t skip = 0;

    if (strncmp(p, "{accountId}", 11) == 0) value = account, skip = 11;
    else if (strncmp(p, "{blobId}", 8) == 0) value = blob ? blob : "", skip = 8;
    else if (strncmp(p, "{type}", 6) == 0) value = "message%2Frfc822", skip = 6;
    else if (strncmp(p, "{name}", 6) == 0) value = "message.eml", skip = 6;
    if (value != NULL) {
      size_t n = strlen(value);
      if ((size_t)(o - out) + n + 1 >= room) break;
      memcpy(o, value, n);
      o += n;
      p += skip;
    } else {
      if ((size_t)(o - out) + 2 >= room) break;
      *o++ = *p++;
    }
  }
  *o = '\0';
  return out;
}

/* Every method call's answer, in order, or NULL with why: a request the
   server refused or a method that answered "error". Answers beyond the calls
   made are of what onSuccess... adds, and undo nothing if they are errors. */
static json_t *call(gd_jmap *s, json_t *calls, char *why, size_t cap) {
  json_t *request = json_object(), *using = json_array(), *answer, *responses;
  struct buffer got;
  char *text;
  json_error_t error;
  size_t i, asked = json_array_size(calls);

  s->unsure = 0;
  json_array_append_new(using, json_string(Core));
  json_array_append_new(using, json_string(Mail));
  if (s->submission) json_array_append_new(using, json_string(Submission));
  json_object_set_new(request, "using", using);
  json_object_set_new(request, "methodCalls", calls);
  text = json_dumps(request, JSON_COMPACT);
  json_decref(request);
  if (text == NULL) {
    say(why, cap, "cannot write the request");
    return NULL;
  }
  if (http(s, s->user, s->secret, s->api, "application/json", text,
           strlen(text), CALL_SECONDS, &got, why, cap) == 0) {
    free(text);
    return NULL;
  }
  free(text);
  answer = json_loadb(got.data, got.used, 0, &error);
  free(got.data);
  responses = answer ? json_object_get(answer, "methodResponses") : NULL;
  if (!json_is_array(responses)) {
    s->unsure = 1;
    say(why, cap, "the server's answer is not JMAP");
    json_decref(answer);
    return NULL;
  }
  json_incref(responses);
  json_decref(answer);
  for (i = 0; i < json_array_size(responses); i++) {
    json_t *one = json_array_get(responses, i);
    const char *name = json_string_value(json_array_get(one, 0));
    json_t *arguments = json_array_get(one, 1);

    if (name == NULL || !json_is_object(arguments)) {
      s->unsure = 1;
      say(why, cap, "the server's answer is not JMAP");
      json_decref(responses);
      return NULL;
    }
    if (strcmp(name, "error") == 0 && i < asked) {
      const char *type = json_string_value(json_object_get(arguments, "type"));
      s->unsure = type != NULL && strcmp(type, "serverPartialFail") == 0;
      const char *text2 =
          json_string_value(json_object_get(arguments, "description"));
      say(why, cap, "%s%s%s", type ? type : "error", text2 ? ": " : "",
          text2 ? text2 : "");
      json_decref(responses);
      return NULL;
    }
  }
  return responses;
}

/* The arguments of the answer at index, borrowed from responses. */
static json_t *arguments(json_t *responses, size_t index) {
  return json_array_get(json_array_get(responses, index), 1);
}

static json_t *one_call(const char *method, json_t *arguments_, const char *tag) {
  json_t *calls = json_array(), *one = json_array();

  json_array_append_new(one, json_string(method));
  json_array_append_new(one, arguments_);
  json_array_append_new(one, json_string(tag));
  json_array_append_new(calls, one);
  return calls;
}

/* A /set answer's refusal of key, said in why; 1 if it was done. */
static int set_done(json_t *answer, const char *field, const char *key,
                    char *why, size_t cap) {
  json_t *refused = json_object_get(json_object_get(answer, field), key);
  const char *type, *text;

  if (refused == NULL) return 1;
  type = json_string_value(json_object_get(refused, "type"));
  text = json_string_value(json_object_get(refused, "description"));
  say(why, cap, "%s%s%s", type ? type : "refused", text ? ": " : "",
      text ? text : "");
  return 0;
}

/* JMAP ids are [A-Za-z0-9_-], at most 255 long (RFC 8620 1.2): only such a one
   becomes part of a file's name. */
static int good_id(const char *id) {
  size_t n = 0;

  if (id == NULL) return 0;
  for (; id[n] != '\0'; n++)
    if (!((id[n] >= 'a' && id[n] <= 'z') || (id[n] >= 'A' && id[n] <= 'Z') ||
          (id[n] >= '0' && id[n] <= '9') || id[n] == '-' || id[n] == '_'))
      return 0;
  return n > 0 && n <= 255;
}

static void drop_boxes(gd_jmap *s) {
  size_t i;

  for (i = 0; i < s->count; i++) {
    free(s->boxes[i].id);
    free(s->boxes[i].parent);
    free(s->boxes[i].name);
    free(s->boxes[i].role);
    free(s->boxes[i].path);
  }
  free(s->boxes);
  s->boxes = NULL;
  s->count = 0;
}

static struct box *box_by_id(gd_jmap *s, const char *id) {
  size_t i;

  for (i = 0; id != NULL && i < s->count; i++)
    if (strcmp(s->boxes[i].id, id) == 0) return &s->boxes[i];
  return NULL;
}

static struct box *box_by_path(gd_jmap *s, const char *path) {
  size_t i;

  for (i = 0; i < s->count; i++)
    if (s->boxes[i].path != NULL && strcmp(s->boxes[i].path, path) == 0)
      return &s->boxes[i];
  return NULL;
}

/* A mailbox's path from its parents; NULL if a name holds '/' or the chain
   does not end. */
static char *path_of(gd_jmap *s, struct box *b, int depth) {
  struct box *up;
  char *above, *result;
  const char *own;

  if (depth > 64) return NULL;
  own = b->role != NULL && strcmp(b->role, "inbox") == 0 ? "INBOX" : b->name;
  if (own == NULL || own[0] == '\0' || strchr(own, '/') != NULL) return NULL;
  if (b->parent == NULL) return copy(own);
  up = box_by_id(s, b->parent);
  if (up == NULL) return NULL;
  above = path_of(s, up, depth + 1);
  if (above == NULL) return NULL;
  result = malloc(strlen(above) + strlen(own) + 2);
  if (result != NULL) sprintf(result, "%s/%s", above, own);
  free(above);
  return result;
}

static int load_boxes(gd_jmap *s, char *why, size_t cap) {
  json_t *args = json_object(), *responses, *list;
  size_t i;

  json_object_set_new(args, "accountId", json_string(s->account));
  json_object_set_new(args, "ids", json_null());
  responses = call(s, one_call("Mailbox/get", args, "m"), why, cap);
  if (responses == NULL) return 0;
  list = json_object_get(arguments(responses, 0), "list");
  drop_boxes(s);
  s->boxes = calloc(json_array_size(list) + 1, sizeof *s->boxes);
  if (s->boxes == NULL) {
    json_decref(responses);
    say(why, cap, "out of memory");
    return 0;
  }
  for (i = 0; i < json_array_size(list); i++) {
    json_t *m = json_array_get(list, i);
    const char *id = json_string_value(json_object_get(m, "id"));

    if (!good_id(id)) continue;
    s->boxes[s->count].id = copy(id);
    s->boxes[s->count].parent =
        copy(json_string_value(json_object_get(m, "parentId")));
    s->boxes[s->count].name = copy(json_string_value(json_object_get(m, "name")));
    s->boxes[s->count].role = copy(json_string_value(json_object_get(m, "role")));
    s->boxes[s->count].subscribed =
        json_is_true(json_object_get(m, "isSubscribed"));
    s->count++;
  }
  json_decref(responses);
  for (i = 0; i < s->count; i++) s->boxes[i].path = path_of(s, &s->boxes[i], 0);
  return 1;
}

static void drop_blobs(gd_jmap *s) {
  size_t i;

  for (i = 0; i < s->blob_count; i++) {
    free(s->blobs[i].id);
    free(s->blobs[i].blob);
  }
  free(s->blobs);
  s->blobs = NULL;
  s->blob_count = 0;
}

void gd_jmap_close(gd_jmap *s) {
  if (s == NULL) return;
  drop_boxes(s);
  drop_blobs(s);
  free(s->current);
  free(s->api);
  free(s->download);
  free(s->upload);
  free(s->account);
  if (s->secret != NULL) memset(s->secret, 0, strlen(s->secret));
  free(s->secret);
  free(s->user);
  free(s);
}

gd_jmap *gd_jmap_open(const char *where, const char *user, const char *secret,
                      char *why, size_t cap) {
  gd_jmap *s = calloc(1, sizeof *s);
  struct buffer got;
  char *url;
  json_t *session;
  json_error_t error;
  const char *account;
  json_t *core;

  if (s == NULL) {
    say(why, cap, "out of memory");
    return NULL;
  }
  s->user = copy(user);
  s->secret = copy(secret);
  if (strstr(where, "://") != NULL) {
    url = copy(where);
  } else {
    url = malloc(strlen(where) + 32);
    if (url != NULL) sprintf(url, "https://%s/.well-known/jmap", where);
  }
  if (url == NULL || s->user == NULL || s->secret == NULL) {
    free(url);
    gd_jmap_close(s);
    say(why, cap, "out of memory");
    return NULL;
  }
  if (http(s, user, secret, url, NULL, NULL, 0, CALL_SECONDS, &got, why, cap) == 0) {
    free(url);
    gd_jmap_close(s);
    return NULL;
  }
  free(url);
  session = json_loadb(got.data, got.used, 0, &error);
  free(got.data);
  account = json_string_value(
      json_object_get(json_object_get(session, "primaryAccounts"), Mail));
  s->api = copy(json_string_value(json_object_get(session, "apiUrl")));
  s->download = copy(json_string_value(json_object_get(session, "downloadUrl")));
  s->upload = copy(json_string_value(json_object_get(session, "uploadUrl")));
  s->account = copy(account);
  s->submission =
      json_object_get(json_object_get(session, "capabilities"), Submission) != NULL;
  core = json_object_get(json_object_get(session, "capabilities"), Core);
  s->max_get = (size_t)json_integer_value(json_object_get(core, "maxObjectsInGet"));
  if (s->max_get == 0 || s->max_get > 500) s->max_get = 500;
  json_decref(session);
  if (s->api == NULL || s->download == NULL || s->upload == NULL ||
      s->account == NULL) {
    say(why, cap, "the server's session has no mail account");
    gd_jmap_close(s);
    return NULL;
  }
  if (strncmp(s->api, "https://", 8) != 0) {
    say(why, cap, "the server's API is not on https");
    gd_jmap_close(s);
    return NULL;
  }
  return s;
}

static int append(char **text, size_t *used, size_t *room, const char *a,
                  const char *b, const char *c) {
  size_t n = strlen(a) + strlen(b) + strlen(c);

  if (*used + n + 1 > *room) {
    size_t bigger = (*room + n + 1) * 2;
    char *more = realloc(*text, bigger);
    if (more == NULL) return 0;
    *text = more;
    *room = bigger;
  }
  memcpy(*text + *used, a, strlen(a));
  *used += strlen(a);
  memcpy(*text + *used, b, strlen(b));
  *used += strlen(b);
  memcpy(*text + *used, c, strlen(c));
  *used += strlen(c);
  (*text)[*used] = '\0';
  return 1;
}

char *gd_jmap_list(gd_jmap *s, char *why, size_t cap) {
  size_t used = 0, room = 1024, i;
  char *text;

  if (!load_boxes(s, why, cap)) return NULL;
  text = calloc(1, room);
  for (i = 0; text != NULL && i < s->count; i++)
    if (s->boxes[i].path != NULL &&
        !append(&text, &used, &room, "/\t0\t", s->boxes[i].path, "\n")) {
      free(text);
      text = NULL;
    }
  if (text == NULL) say(why, cap, "out of memory");
  return text;
}

char *gd_jmap_lsub(gd_jmap *s, char *why, size_t cap) {
  size_t used = 0, room = 1024, i;
  char *text = calloc(1, room);

  for (i = 0; text != NULL && i < s->count; i++)
    if (s->boxes[i].path != NULL && s->boxes[i].subscribed &&
        !append(&text, &used, &room, "", s->boxes[i].path, "\n")) {
      free(text);
      text = NULL;
    }
  if (text == NULL) say(why, cap, "out of memory");
  return text;
}

char *gd_jmap_role(gd_jmap *s, const char *role) {
  size_t i;

  for (i = 0; i < s->count; i++)
    if (s->boxes[i].path != NULL && s->boxes[i].role != NULL &&
        strcmp(s->boxes[i].role, role) == 0)
      return copy(s->boxes[i].path);
  return copy("");
}

int gd_jmap_select(gd_jmap *s, const char *mailbox, char *why, size_t cap) {
  struct box *b = box_by_path(s, mailbox);

  if (b == NULL) {
    say(why, cap, "no mailbox %s on the server", mailbox);
    return 0;
  }
  free(s->current);
  s->current = copy(b->id);
  drop_blobs(s);
  return s->current != NULL;
}

static void letters(json_t *keywords, char *out) {
  size_t n = 0;

  /* Maildir wants them in ASCII order. */
  if (json_is_true(json_object_get(keywords, "$draft"))) out[n++] = 'D';
  if (json_is_true(json_object_get(keywords, "$flagged"))) out[n++] = 'F';
  if (json_is_true(json_object_get(keywords, "$answered"))) out[n++] = 'R';
  if (json_is_true(json_object_get(keywords, "$seen"))) out[n++] = 'S';
  out[n] = '\0';
}

static int by_id(const void *a, const void *b) {
  return strcmp(((const struct blob *)a)->id, ((const struct blob *)b)->id);
}

char *gd_jmap_ids(gd_jmap *s, unsigned limit, char *why, size_t cap) {
  size_t used = 0, room = 4096, position = 0;
  char *text = calloc(1, room);

  if (text == NULL || s->current == NULL) {
    free(text);
    say(why, cap, s->current == NULL ? "no mailbox selected" : "out of memory");
    return NULL;
  }
  drop_blobs(s);
  for (;;) {
    size_t want = s->max_get, got, i;
    json_t *calls = json_array(), *query = json_object(), *get = json_object(),
           *filter = json_object(), *sort = json_array(), *order = json_object(),
           *ref = json_object(), *properties = json_array(), *one, *responses,
           *list;
    struct blob *more;

    if (limit > 0 && limit - position < want) want = limit - position;
    json_object_set_new(filter, "inMailbox", json_string(s->current));
    json_object_set_new(order, "property", json_string("receivedAt"));
    json_object_set_new(order, "isAscending", json_false());
    json_array_append_new(sort, order);
    json_object_set_new(query, "accountId", json_string(s->account));
    json_object_set_new(query, "filter", filter);
    json_object_set_new(query, "sort", sort);
    json_object_set_new(query, "position", json_integer((json_int_t)position));
    json_object_set_new(query, "limit", json_integer((json_int_t)want));
    json_object_set_new(ref, "resultOf", json_string("q"));
    json_object_set_new(ref, "name", json_string("Email/query"));
    json_object_set_new(ref, "path", json_string("/ids"));
    json_array_append_new(properties, json_string("id"));
    json_array_append_new(properties, json_string("blobId"));
    json_array_append_new(properties, json_string("keywords"));
    json_object_set_new(get, "accountId", json_string(s->account));
    json_object_set_new(get, "#ids", ref);
    json_object_set_new(get, "properties", properties);
    one = json_array();
    json_array_append_new(one, json_string("Email/query"));
    json_array_append_new(one, query);
    json_array_append_new(one, json_string("q"));
    json_array_append_new(calls, one);
    one = json_array();
    json_array_append_new(one, json_string("Email/get"));
    json_array_append_new(one, get);
    json_array_append_new(one, json_string("g"));
    json_array_append_new(calls, one);
    responses = call(s, calls, why, cap);
    if (responses == NULL) {
      free(text);
      return NULL;
    }
    got = json_array_size(json_object_get(arguments(responses, 0), "ids"));
    list = json_object_get(arguments(responses, 1), "list");
    more = realloc(s->blobs, (s->blob_count + json_array_size(list) + 1) *
                                 sizeof *s->blobs);
    if (more == NULL) {
      json_decref(responses);
      free(text);
      say(why, cap, "out of memory");
      return NULL;
    }
    s->blobs = more;
    for (i = 0; i < json_array_size(list); i++) {
      json_t *m = json_array_get(list, i);
      const char *id = json_string_value(json_object_get(m, "id"));
      const char *blob = json_string_value(json_object_get(m, "blobId"));
      char flags[8];

      if (!good_id(id) || blob == NULL) continue;
      letters(json_object_get(m, "keywords"), flags);
      if (!append(&text, &used, &room, id, "\t", flags) ||
          !append(&text, &used, &room, "", "", "\n")) {
        json_decref(responses);
        free(text);
        say(why, cap, "out of memory");
        return NULL;
      }
      s->blobs[s->blob_count].id = copy(id);
      s->blobs[s->blob_count].blob = copy(blob);
      s->blob_count++;
    }
    json_decref(responses);
    position += got;
    if (got < want || got == 0 || (limit > 0 && position >= limit)) break;
  }
  qsort(s->blobs, s->blob_count, sizeof *s->blobs, by_id);
  return text;
}

static const char *blob_of(gd_jmap *s, const char *id) {
  struct blob key = {(char *)id, NULL}, *found;

  if (s->blob_count == 0) return NULL;
  found = bsearch(&key, s->blobs, s->blob_count, sizeof *s->blobs, by_id);
  return found ? found->blob : NULL;
}

char *gd_jmap_body(gd_jmap *s, const char *id, size_t *length, char *why,
                   size_t cap) {
  const char *blob = blob_of(s, id);
  struct buffer got;
  char *url;

  *length = 0;
  if (blob == NULL) {
    say(why, cap, "no such message on the server");
    return NULL;
  }
  url = expand(s->download, s->account, blob);
  if (url == NULL) {
    say(why, cap, "out of memory");
    return NULL;
  }
  if (http(s, s->user, s->secret, url, NULL, NULL, 0, BODY_SECONDS, &got, why,
           cap) == 0) {
    free(url);
    return NULL;
  }
  free(url);
  *length = got.used;
  return got.data;
}

/* One Email/set update of id; 1 if done. */
static int update_email(gd_jmap *s, const char *id, json_t *patch, char *why,
                        size_t cap) {
  json_t *args = json_object(), *update = json_object(), *responses;
  int done;

  json_object_set_new(update, id, patch);
  json_object_set_new(args, "accountId", json_string(s->account));
  json_object_set_new(args, "update", update);
  responses = call(s, one_call("Email/set", args, "u"), why, cap);
  if (responses == NULL) return 0;
  done = set_done(arguments(responses, 0), "notUpdated", id, why, cap);
  json_decref(responses);
  return done;
}

int gd_jmap_store(gd_jmap *s, const char *id, int add_seen, char *why,
                  size_t cap) {
  json_t *patch = json_object();

  json_object_set_new(patch, "keywords/$seen", add_seen ? json_true() : json_null());
  return update_email(s, id, patch, why, cap);
}

int gd_jmap_store_flagged(gd_jmap *s, const char *id, int add, char *why,
                          size_t cap) {
  json_t *patch = json_object();

  json_object_set_new(patch, "keywords/$flagged", add ? json_true() : json_null());
  return update_email(s, id, patch, why, cap);
}

int gd_jmap_move(gd_jmap *s, const char *id, const char *mailbox, char *why,
                 size_t cap) {
  struct box *goal = box_by_path(s, mailbox);
  json_t *patch;
  char key[300];

  if (goal == NULL || s->current == NULL) {
    say(why, cap, "no mailbox %s on the server", mailbox);
    return 0;
  }
  if (strcmp(goal->id, s->current) == 0) return 1;
  patch = json_object();
  snprintf(key, sizeof key, "mailboxIds/%s", s->current);
  json_object_set_new(patch, key, json_null());
  snprintf(key, sizeof key, "mailboxIds/%s", goal->id);
  json_object_set_new(patch, key, json_true());
  return update_email(s, id, patch, why, cap);
}

/* The blob id of data uploaded, or NULL. */
static char *upload(gd_jmap *s, const char *data, size_t length, char *why,
                    size_t cap) {
  char *url = expand(s->upload, s->account, NULL), *blob;
  struct buffer got;
  json_t *answer;
  json_error_t error;

  if (url == NULL) {
    say(why, cap, "out of memory");
    return NULL;
  }
  if (http(s, s->user, s->secret, url, "message/rfc822", data, length,
           BODY_SECONDS, &got, why, cap) == 0) {
    free(url);
    return NULL;
  }
  free(url);
  answer = json_loadb(got.data, got.used, 0, &error);
  free(got.data);
  blob = copy(json_string_value(json_object_get(answer, "blobId")));
  json_decref(answer);
  if (blob == NULL) say(why, cap, "the server did not take the message");
  return blob;
}

/* Email/import of data into the mailbox with that id; the new email's id or
   NULL. */
static char *import(gd_jmap *s, const char *box, int seen, int draft,
                    const char *data, size_t length, char *why, size_t cap) {
  char *blob = upload(s, data, length, why, cap), *id = NULL;
  json_t *args, *emails, *email, *boxes, *responses, *made;

  if (blob == NULL) return NULL;
  args = json_object();
  emails = json_object();
  email = json_object();
  boxes = json_object();
  json_object_set_new(boxes, box, json_true());
  json_object_set_new(email, "blobId", json_string(blob));
  json_object_set_new(email, "mailboxIds", boxes);
  if (seen || draft) {
    json_t *keywords = json_object();
    if (seen) json_object_set_new(keywords, "$seen", json_true());
    if (draft) json_object_set_new(keywords, "$draft", json_true());
    json_object_set_new(email, "keywords", keywords);
  }
  json_object_set_new(emails, "m", email);
  json_object_set_new(args, "accountId", json_string(s->account));
  json_object_set_new(args, "emails", emails);
  free(blob);
  responses = call(s, one_call("Email/import", args, "i"), why, cap);
  if (responses == NULL) return NULL;
  if (set_done(arguments(responses, 0), "notCreated", "m", why, cap)) {
    made = json_object_get(json_object_get(arguments(responses, 0), "created"), "m");
    id = copy(json_string_value(json_object_get(made, "id")));
    if (id == NULL) say(why, cap, "the server did not say what it made");
  }
  json_decref(responses);
  return id;
}

int gd_jmap_append(gd_jmap *s, const char *mailbox, int seen, const char *data,
                   size_t length, char *why, size_t cap) {
  struct box *goal = box_by_path(s, mailbox);
  char *id;

  if (goal == NULL) {
    say(why, cap, "no mailbox %s on the server", mailbox);
    return 0;
  }
  id = import(s, goal->id, seen, 0, data, length, why, cap);
  free(id);
  return id != NULL;
}

/* One Mailbox/set with field ("create", "update" or "destroy") set to value;
   key names the one change in the answer. Reloads the mailboxes. */
static int set_box(gd_jmap *s, const char *field, json_t *value, const char *key,
                   int remove_emails, char *why, size_t cap) {
  json_t *args = json_object(), *responses;
  const char *refusal = strcmp(field, "create") == 0   ? "notCreated"
                        : strcmp(field, "update") == 0 ? "notUpdated"
                                                       : "notDestroyed";
  int done;

  json_object_set_new(args, "accountId", json_string(s->account));
  json_object_set_new(args, field, value);
  if (remove_emails) json_object_set_new(args, "onDestroyRemoveEmails", json_true());
  responses = call(s, one_call("Mailbox/set", args, "b"), why, cap);
  if (responses == NULL) return 0;
  done = set_done(arguments(responses, 0), refusal, key, why, cap);
  json_decref(responses);
  if (done) {
    char ignored[64];
    load_boxes(s, ignored, sizeof ignored);
  }
  return done;
}

/* The id of the mailbox a path goes under, through *parent: NULL at the top.
   0 if that mailbox is not there; *leaf points into path. */
static int split(gd_jmap *s, const char *path, const char **parent_id,
                 const char **leaf, char *why, size_t cap) {
  const char *slash = strrchr(path, '/');
  struct box *up;
  char *head;

  *parent_id = NULL;
  *leaf = slash ? slash + 1 : path;
  if (slash == NULL) return 1;
  head = strndup(path, (size_t)(slash - path));
  up = head ? box_by_path(s, head) : NULL;
  free(head);
  if (up == NULL) {
    say(why, cap, "no mailbox above %s on the server", path);
    return 0;
  }
  *parent_id = up->id;
  return 1;
}

int gd_jmap_create(gd_jmap *s, const char *mailbox, char *why, size_t cap) {
  const char *parent, *leaf;
  json_t *create, *box;

  if (!split(s, mailbox, &parent, &leaf, why, cap)) return 0;
  box = json_object();
  json_object_set_new(box, "name", json_string(leaf));
  json_object_set_new(box, "parentId", parent ? json_string(parent) : json_null());
  create = json_object();
  json_object_set_new(create, "n", box);
  return set_box(s, "create", create, "n", 0, why, cap);
}

int gd_jmap_rename(gd_jmap *s, const char *from, const char *to, char *why,
                   size_t cap) {
  struct box *b = box_by_path(s, from);
  const char *parent, *leaf;
  json_t *update, *patch;
  char id[256];

  if (b == NULL) {
    say(why, cap, "no mailbox %s on the server", from);
    return 0;
  }
  if (!split(s, to, &parent, &leaf, why, cap)) return 0;
  snprintf(id, sizeof id, "%s", b->id);
  patch = json_object();
  json_object_set_new(patch, "name", json_string(leaf));
  json_object_set_new(patch, "parentId", parent ? json_string(parent) : json_null());
  update = json_object();
  json_object_set_new(update, id, patch);
  return set_box(s, "update", update, id, 0, why, cap);
}

int gd_jmap_delete(gd_jmap *s, const char *mailbox, char *why, size_t cap) {
  struct box *b = box_by_path(s, mailbox);
  json_t *destroy;
  char id[256];

  if (b == NULL) {
    say(why, cap, "no mailbox %s on the server", mailbox);
    return 0;
  }
  snprintf(id, sizeof id, "%s", b->id);
  destroy = json_array();
  json_array_append_new(destroy, json_string(id));
  return set_box(s, "destroy", destroy, id, 1, why, cap);
}

int gd_jmap_subscribe(gd_jmap *s, const char *mailbox, int on, char *why,
                      size_t cap) {
  struct box *b = box_by_path(s, mailbox);
  json_t *update, *patch;
  char id[256];

  if (b == NULL) {
    say(why, cap, "no mailbox %s on the server", mailbox);
    return 0;
  }
  snprintf(id, sizeof id, "%s", b->id);
  patch = json_object();
  json_object_set_new(patch, "isSubscribed", on ? json_true() : json_false());
  update = json_object();
  json_object_set_new(update, id, patch);
  return set_box(s, "update", update, id, 0, why, cap);
}

/* The identity sending as from: the one with that address, else one for
   its whole domain ("*@domain"), else none. */
static char *identity(gd_jmap *s, const char *from, char *why, size_t cap) {
  json_t *args = json_object(), *responses, *list;
  const char *at = strchr(from, '@');
  char *found = NULL, *wild = NULL;
  size_t i;

  json_object_set_new(args, "accountId", json_string(s->account));
  json_object_set_new(args, "ids", json_null());
  responses = call(s, one_call("Identity/get", args, "d"), why, cap);
  if (responses == NULL) return NULL;
  list = json_object_get(arguments(responses, 0), "list");
  for (i = 0; i < json_array_size(list) && found == NULL; i++) {
    json_t *one = json_array_get(list, i);
    const char *email = json_string_value(json_object_get(one, "email"));
    const char *id = json_string_value(json_object_get(one, "id"));

    if (email == NULL || id == NULL) continue;
    if (strcasecmp(email, from) == 0) found = copy(id);
    else if (wild == NULL && at != NULL && email[0] == '*' && email[1] == '@' &&
             strcasecmp(email + 1, at) == 0)
      wild = copy(id);
  }
  json_decref(responses);
  if (found == NULL) found = wild;
  else free(wild);
  if (found == NULL) say(why, cap, "the server has no identity for %s", from);
  return found;
}

static void forget(gd_jmap *s, const char *id) {
  json_t *args = json_object(), *destroy = json_array(), *responses;
  char ignored[64];

  json_array_append_new(destroy, json_string(id));
  json_object_set_new(args, "accountId", json_string(s->account));
  json_object_set_new(args, "destroy", destroy);
  responses = call(s, one_call("Email/set", args, "f"), ignored, sizeof ignored);
  json_decref(responses);
}

/* {"keywords/$draft": null}: no draft any more, but sent. */
static json_t *no_draft(void) {
  json_t *patch = json_object();
  json_object_set_new(patch, "keywords/$draft", json_null());
  return patch;
}

/* Whether the copy id, imported as a draft, was sent: 1, 0, or -1 with why
   when the server does not tell. The server ends the draft when it takes the
   submission, and may forget the submission itself at any time. */
static int was_sent(gd_jmap *s, const char *id, char *why, size_t cap) {
  json_t *args = json_object(), *ids = json_array(), *wanted = json_array();
  json_t *responses, *email, *filter;
  int sent;

  json_array_append_new(ids, json_string(id));
  json_array_append_new(wanted, json_string("keywords"));
  json_object_set_new(args, "accountId", json_string(s->account));
  json_object_set_new(args, "ids", ids);
  json_object_set_new(args, "properties", wanted);
  responses = call(s, one_call("Email/get", args, "k"), why, cap);
  if (responses == NULL) return -1;
  email = json_array_get(json_object_get(arguments(responses, 0), "list"), 0);
  if (email == NULL) {
    json_decref(responses);
    say(why, cap, "the copy in Sent is gone");
    return -1;
  }
  sent = !json_is_true(json_object_get(json_object_get(email, "keywords"), "$draft"));
  json_decref(responses);
  if (sent) return 1;

  ids = json_array();
  json_array_append_new(ids, json_string(id));
  filter = json_object();
  json_object_set_new(filter, "emailIds", ids);
  args = json_object();
  json_object_set_new(args, "accountId", json_string(s->account));
  json_object_set_new(args, "filter", filter);
  responses = call(s, one_call("EmailSubmission/query", args, "q"), why, cap);
  /* A server that cannot be asked ends the draft, or did not send. */
  if (responses == NULL) return strncmp(why, "unknownMethod", 13) == 0 ? 0 : -1;
  sent = json_array_size(json_object_get(arguments(responses, 0), "ids")) > 0;
  json_decref(responses);
  return sent;
}

static void end_draft(gd_jmap *s, const char *id) {
  json_t *args = json_object(), *update = json_object(), *responses;
  char ignored[64];

  json_object_set_new(update, id, no_draft());
  json_object_set_new(args, "accountId", json_string(s->account));
  json_object_set_new(args, "update", update);
  responses = call(s, one_call("Email/set", args, "e"), ignored, sizeof ignored);
  json_decref(responses);
}

/* The Message-ID of data without its "<>", or NULL. */
static char *message_id(const char *data, size_t length) {
  static const char name[] = "message-id:";
  size_t i = 0;

  while (i < length && data[i] != '\r' && data[i] != '\n') {
    size_t end = i;
    /* A header is its line and the indented ones after it. */
    while (end < length &&
           (data[end] != '\n' || (end + 1 < length && (data[end + 1] == ' ' ||
                                                      data[end + 1] == '\t'))))
      end++;
    if (end - i > sizeof name && strncasecmp(data + i, name, sizeof name - 1) == 0) {
      const char *open = memchr(data + i, '<', end - i);
      const char *shut = open ? memchr(open, '>', (size_t)(data + end - open)) : NULL;
      return shut ? strndup(open + 1, (size_t)(shut - open - 1)) : NULL;
    }
    i = end + 1;
  }
  return NULL;
}

/* The copy of this very message an earlier try left among the newest of the
   mailbox: 1 with *id, 0 if there is none, -1 with why. */
static int earlier(gd_jmap *s, const char *box, const char *data, size_t length,
                   char **id, char *why, size_t cap) {
  char *mine = message_id(data, length);
  json_t *calls, *one, *args, *filter, *sort, *by, *back, *wanted, *responses, *list;
  size_t i, most = s->max_get > 0 && s->max_get < 256 ? s->max_get : 256;

  *id = NULL;
  if (mine == NULL) return 0;
  filter = json_object();
  json_object_set_new(filter, "inMailbox", json_string(box));
  by = json_object();
  json_object_set_new(by, "property", json_string("receivedAt"));
  json_object_set_new(by, "isAscending", json_false());
  sort = json_array();
  json_array_append_new(sort, by);
  args = json_object();
  json_object_set_new(args, "accountId", json_string(s->account));
  json_object_set_new(args, "filter", filter);
  json_object_set_new(args, "sort", sort);
  json_object_set_new(args, "limit", json_integer((json_int_t)most));
  calls = one_call("Email/query", args, "q");
  back = json_object();
  json_object_set_new(back, "resultOf", json_string("q"));
  json_object_set_new(back, "name", json_string("Email/query"));
  json_object_set_new(back, "path", json_string("/ids"));
  wanted = json_array();
  json_array_append_new(wanted, json_string("id"));
  json_array_append_new(wanted, json_string("size"));
  json_array_append_new(wanted, json_string("messageId"));
  args = json_object();
  json_object_set_new(args, "accountId", json_string(s->account));
  json_object_set_new(args, "#ids", back);
  json_object_set_new(args, "properties", wanted);
  one = json_array();
  json_array_append_new(one, json_string("Email/get"));
  json_array_append_new(one, args);
  json_array_append_new(one, json_string("g"));
  json_array_append_new(calls, one);
  responses = call(s, calls, why, cap);
  if (responses == NULL) {
    free(mine);
    return -1;
  }
  list = json_object_get(arguments(responses, 1), "list");
  for (i = 0; i < json_array_size(list) && *id == NULL; i++) {
    json_t *email = json_array_get(list, i);
    const char *theirs = json_string_value(
        json_array_get(json_object_get(email, "messageId"), 0));
    /* The size too: one redirected has the Message-ID of its original. */
    if (theirs != NULL && strcmp(theirs, mine) == 0 &&
        json_integer_value(json_object_get(email, "size")) == (json_int_t)length)
      *id = copy(json_string_value(json_object_get(email, "id")));
  }
  json_decref(responses);
  free(mine);
  return *id != NULL;
}

int gd_jmap_submit(gd_jmap *s, const char *from, const char *recipients,
                   const char *data, size_t length, int again, char *why,
                   size_t cap) {
  char ignored[64];
  char *who, *email;
  struct box *sent = NULL;
  size_t i;
  json_t *args, *create, *submission, *envelope, *mail_from, *rcpt, *responses;
  const char *p;
  int done, tries;

  if (!s->submission) {
    say(why, cap, "the server does not send mail through JMAP");
    return again ? -1 : 0;
  }
  if (s->count == 0) load_boxes(s, ignored, sizeof ignored);
  for (i = 0; i < s->count && sent == NULL; i++)
    if (s->boxes[i].role != NULL && strcmp(s->boxes[i].role, "sent") == 0)
      sent = &s->boxes[i];
  for (i = 0; i < s->count && sent == NULL; i++)
    if (s->boxes[i].role != NULL && strcmp(s->boxes[i].role, "drafts") == 0)
      sent = &s->boxes[i];
  if (sent == NULL) {
    say(why, cap, "no Sent mailbox on the server");
    return again ? -1 : 0;
  }
  if (again) {
    done = earlier(s, sent->id, data, length, &email, why, cap);
    if (done > 0) {
      done = was_sent(s, email, why, cap);
      if (done > 0) end_draft(s, email);
      else if (done == 0) forget(s, email);
      free(email);
    }
    if (done != 0) return done;
  }
  who = identity(s, from, why, cap);
  if (who == NULL) return 0;
  email = import(s, sent->id, 1, 1, data, length, why, cap);
  if (email == NULL) {
    free(who);
    return s->unsure ? -1 : 0; /* a copy may be there for the next try to find */
  }
  rcpt = json_array();
  for (p = recipients; *p != '\0';) {
    const char *end = strchr(p, '\n');
    size_t n = end ? (size_t)(end - p) : strlen(p);
    const char *a = p;

    if (n > 0 && a[n - 1] == '\r') n--;
    if (n > 1 && a[0] == '<' && a[n - 1] == '>') a++, n -= 2; /* SMTP's form */
    if (n > 0) {
      json_t *one = json_object();
      json_object_set_new(one, "email", json_stringn(a, n));
      json_array_append_new(rcpt, one);
    }
    p = end ? end + 1 : p + strlen(p);
  }
  mail_from = json_object();
  json_object_set_new(mail_from, "email", json_string(from));
  envelope = json_object();
  json_object_set_new(envelope, "mailFrom", mail_from);
  json_object_set_new(envelope, "rcptTo", rcpt);
  submission = json_object();
  json_object_set_new(submission, "identityId", json_string(who));
  json_object_set_new(submission, "emailId", json_string(email));
  json_object_set_new(submission, "envelope", envelope);
  create = json_object();
  json_object_set_new(create, "s", submission);
  args = json_object();
  json_object_set_new(args, "accountId", json_string(s->account));
  json_object_set_new(args, "create", create);
  create = json_object();
  json_object_set_new(create, "#s", no_draft());
  json_object_set_new(args, "onSuccessUpdateEmail", create);
  free(who);
  responses = call(s, one_call("EmailSubmission/set", args, "s"), why, cap);
  done = responses != NULL &&
         set_done(arguments(responses, 0), "notCreated", "s", why, cap);
  if (done && !json_object_get(
                  json_object_get(arguments(responses, 1), "updated"), email))
    end_draft(s, email);
  if (responses == NULL && s->unsure) {
    char lost[128];
    /* The answer was lost, not surely the message: the server knows. Asked
       again also if it says no, for it may still be at it. */
    done = -1;
    for (tries = 0; tries < 3 && done <= 0; tries++) {
      if (tries > 0) sleep(2);
      done = was_sent(s, email, lost, sizeof lost);
    }
    if (done > 0) end_draft(s, email);
    if (done < 0) {
      snprintf(lost, sizeof lost, "%s", why);
      say(why, cap,
          "%.80s. It MAY HAVE BEEN SENT: the next try asks the server first",
          lost);
    }
  }
  json_decref(responses);
  if (done == 0) forget(s, email); /* not sent: no copy in Sent either */
  free(email);
  return done;
}
