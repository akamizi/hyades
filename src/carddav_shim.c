/*  HTTP for CardDAV through libcurl, and the XML of its answers through
 *  libxml2.  Nothing here decides anything: Mail_Carddav does.
 *
 *  SPDX-License-Identifier: EUPL-1.2
 */

#include <curl/curl.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GD_DAV_MAX (16u * 1024u * 1024u)

static volatile int gd_dav_stop = 0;

void gd_dav_cancel(int stop) { gd_dav_stop = stop; }

static int progress(void *o, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d) {
  (void)o; (void)a; (void)b; (void)c; (void)d;
  return gd_dav_stop;
}

struct buffer { char *data; size_t used; };

static size_t collect(char *p, size_t size, size_t count, void *opaque) {
  struct buffer *b = opaque;
  size_t n = size * count;
  char *more;

  if (b->used + n > GD_DAV_MAX) return 0;
  more = realloc(b->data, b->used + n + 1);
  if (more == NULL) return 0;
  b->data = more;
  memcpy(b->data + b->used, p, n);
  b->used += n;
  b->data[b->used] = '\0';
  return n;
}

struct upload { const char *start, *data; size_t length, left; };

/* libcurl sends the body again after the server asks for a login. */
static int rewind_upload(void *opaque, curl_off_t offset, int origin) {
  struct upload *u = opaque;

  if (origin != SEEK_SET || offset < 0 || (size_t)offset > u->length)
    return CURL_SEEKFUNC_CANTSEEK;
  u->data = u->start + offset;
  u->left = u->length - (size_t)offset;
  return CURL_SEEKFUNC_OK;
}

static size_t give(char *p, size_t size, size_t count, void *opaque) {
  struct upload *u = opaque;
  size_t n = size * count;

  if (n > u->left) n = u->left;
  memcpy(p, u->data, n);
  u->data += n;
  u->left -= n;
  return n;
}

struct tag { char *etag; size_t cap; };

static size_t header(char *p, size_t size, size_t count, void *opaque) {
  struct tag *t = opaque;
  size_t n = size * count, i = 5, end = n;

  if (n > 5 && strncasecmp(p, "etag:", 5) == 0 && t->cap > 0) {
    while (i < n && (p[i] == ' ' || p[i] == '\t')) ++i;
    while (end > i && (p[end - 1] == '\r' || p[end - 1] == '\n' || p[end - 1] == ' ')) --end;
    if (end - i < t->cap) {
      memcpy(t->etag, p + i, end - i);
      t->etag[end - i] = '\0';
    }
  }
  return n;
}

/* The HTTP status, or 0 with why filled in. https only, also after a redirect:
   the password is never carried in clear. */
int gd_dav_request(const char *method, const char *url, const char *user,
                   const char *password, int depth, const char *content_type,
                   const char *if_match, int if_none_match, const char *body,
                   size_t body_length, char **out, size_t *out_length,
                   char *etag, size_t etag_cap, char *why, size_t why_cap) {
  CURL *curl = curl_easy_init();
  struct curl_slist *list = NULL;
  struct buffer got = {NULL, 0};
  struct upload up = {body, body, body_length, body_length};
  struct tag seen = {etag, etag_cap};
  char line[512];
  long status = 0;
  CURLcode code;
  const char *ca = getenv("GRUMPYDOVE_CA_FILE");

  *out = NULL;
  *out_length = 0;
  if (etag_cap > 0) etag[0] = '\0';
  if (curl == NULL) {
    snprintf(why, why_cap, "cannot start libcurl");
    return 0;
  }
  if (depth >= 0) {
    snprintf(line, sizeof line, "Depth: %d", depth);
    list = curl_slist_append(list, line);
  }
  if (content_type[0] != '\0') {
    snprintf(line, sizeof line, "Content-Type: %s", content_type);
    list = curl_slist_append(list, line);
  }
  if (if_match[0] != '\0') {
    snprintf(line, sizeof line, "If-Match: %s", if_match);
    list = curl_slist_append(list, line);
  }
  if (if_none_match) list = curl_slist_append(list, "If-None-Match: *");
  list = curl_slist_append(list, "Expect:");
  curl_easy_setopt(curl, CURLOPT_URL, url);
  curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method);
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
  curl_easy_setopt(curl, CURLOPT_USERNAME, user);
  curl_easy_setopt(curl, CURLOPT_PASSWORD, password);
  curl_easy_setopt(curl, CURLOPT_HTTPAUTH, CURLAUTH_BASIC | CURLAUTH_DIGEST);
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 120L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &got);
  curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header);
  curl_easy_setopt(curl, CURLOPT_HEADERDATA, &seen);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress);
  if (ca != NULL && ca[0] != '\0') curl_easy_setopt(curl, CURLOPT_CAINFO, ca);
  if (body_length > 0) {
    curl_easy_setopt(curl, CURLOPT_UPLOAD, 1L);
    curl_easy_setopt(curl, CURLOPT_READFUNCTION, give);
    curl_easy_setopt(curl, CURLOPT_READDATA, &up);
    curl_easy_setopt(curl, CURLOPT_SEEKFUNCTION, rewind_upload);
    curl_easy_setopt(curl, CURLOPT_SEEKDATA, &up);
    curl_easy_setopt(curl, CURLOPT_INFILESIZE_LARGE, (curl_off_t)body_length);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method);
  }
  code = curl_easy_perform(curl);
  if (code != CURLE_OK) {
    snprintf(why, why_cap, "%s", curl_easy_strerror(code));
    free(got.data);
  } else {
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    *out = got.data;
    *out_length = got.used;
  }
  curl_slist_free_all(list);
  curl_easy_cleanup(curl);
  return (int)status;
}

void gd_dav_free(void *p) { free(p); }

static int named(const xmlNode *n, const char *name) {
  return n->type == XML_ELEMENT_NODE && xmlStrcmp(n->name, BAD_CAST name) == 0;
}

static const xmlNode *child(const xmlNode *n, const char *name) {
  const xmlNode *c;

  for (c = n->children; c != NULL; c = c->next)
    if (named(c, name)) return c;
  return NULL;
}

/* The trimmed text of an element, if it has no control characters. */
static void text_of(const xmlNode *n, char *to, size_t cap) {
  xmlChar *value = n == NULL ? NULL : xmlNodeGetContent(n);
  const char *s = (const char *)value;
  size_t len;

  to[0] = '\0';
  if (s == NULL) return;
  while (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t') ++s;
  len = strlen(s);
  while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == '\t')) --len;
  if (len < cap) {
    size_t i;
    int clean = 1;
    for (i = 0; i < len; ++i)
      if ((unsigned char)s[i] < 32 || s[i] == 127) clean = 0;
    if (clean) {
      memcpy(to, s, len);
      to[len] = '\0';
    }
  }
  xmlFree(value);
}

/* One line per <response>: href, etag, addressbook 0/1, collection 0/1,
   principal, addressbook home. No DTD is loaded, no entity substituted, no
   network used. NULL if it is not XML. */
char *gd_dav_parse(const char *xml, size_t length) {
  xmlDoc *doc;
  const xmlNode *root, *r;
  size_t used = 0, room = 65536;
  char *text;

  if (length > GD_DAV_MAX) return NULL;
  doc = xmlReadMemory(xml, (int)length, "dav.xml", NULL,
                      XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
  if (doc == NULL) return NULL;
  root = xmlDocGetRootElement(doc);
  text = malloc(room);
  if (root == NULL || text == NULL) {
    xmlFreeDoc(doc);
    free(text);
    return NULL;
  }
  text[0] = '\0';
  for (r = root->children; r != NULL; r = r->next) {
    const xmlNode *p;
    char href[2048], etag[512] = "", principal[2048] = "", home[2048] = "";
    int book = 0, collection = 0;

    if (!named(r, "response")) continue;
    text_of(child(r, "href"), href, sizeof href);
    if (href[0] == '\0') continue;
    for (p = r->children; p != NULL; p = p->next) {
      const xmlNode *prop;
      char line[512];

      if (!named(p, "propstat") || (prop = child(p, "prop")) == NULL) continue;
      text_of(child(p, "status"), line, sizeof line);
      if (strstr(line, " 200") == NULL) continue;
      if (child(prop, "getetag")) text_of(child(prop, "getetag"), etag, sizeof etag);
      if (child(prop, "resourcetype")) {
        const xmlNode *kind = child(prop, "resourcetype");
        book = child(kind, "addressbook") != NULL;
        collection = child(kind, "collection") != NULL;
      }
      if (child(prop, "current-user-principal"))
        text_of(child(child(prop, "current-user-principal"), "href"), principal, sizeof principal);
      if (child(prop, "addressbook-home-set"))
        text_of(child(child(prop, "addressbook-home-set"), "href"), home, sizeof home);
    }
    {
      size_t need = strlen(href) + strlen(etag) + strlen(principal) + strlen(home) + 16;
      if (used + need >= room) {
        char *more;
        room = (room + need) * 2;
        more = realloc(text, room);
        if (more == NULL) {
          free(text);
          xmlFreeDoc(doc);
          return NULL;
        }
        text = more;
      }
      used += (size_t)sprintf(text + used, "%s\t%s\t%d\t%d\t%s\t%s\n", href, etag,
                              book, collection, principal, home);
    }
  }
  xmlFreeDoc(doc);
  return text;
}
