/* One remote image of an HTML message, fetched only when the user asks.
   https only, redirects too; no cookie, no referrer; at most `limit` bytes. */

#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct got {
  char *data;
  size_t used, limit;
};

static size_t take(char *chunk, size_t size, size_t count, void *user) {
  struct got *g = user;
  const size_t n = size * count;
  char *more;

  if (g->used + n > g->limit) return 0; /* too large: abort the transfer */
  more = realloc(g->data, g->used + n + 1);
  if (more == NULL) return 0;
  g->data = more;
  memcpy(g->data + g->used, chunk, n);
  g->used += n;
  return n;
}

/* 1 and the bytes in *out (free with gd_fetch_free), or 0 and why. */
int gd_fetch_https(const char *url, size_t limit, char **out, size_t *out_length,
                   char *why, size_t why_cap) {
  CURL *curl = curl_easy_init();
  struct got g = {NULL, 0, limit};
  const char *ca = getenv("GRUMPYDOVE_CA_FILE");
  long status = 0;
  CURLcode code;

  *out = NULL;
  *out_length = 0;
  if (curl == NULL) {
    snprintf(why, why_cap, "cannot start libcurl");
    return 0;
  }
  curl_easy_setopt(curl, CURLOPT_URL, url);
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)limit);
  curl_easy_setopt(curl, CURLOPT_USERAGENT, "GrumpyDove");
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, take);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &g);
  if (ca != NULL && ca[0] != '\0') curl_easy_setopt(curl, CURLOPT_CAINFO, ca);
  code = curl_easy_perform(curl);
  if (code == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  curl_easy_cleanup(curl);
  if (code != CURLE_OK || status != 200) {
    if (code != CURLE_OK)
      snprintf(why, why_cap, "%s", curl_easy_strerror(code));
    else
      snprintf(why, why_cap, "the server answered %ld", status);
    free(g.data);
    return 0;
  }
  *out = g.data;
  *out_length = g.used;
  return 1;
}

void gd_fetch_free(char *p) { free(p); }
