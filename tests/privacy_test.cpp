#include <QString>
#include <cstdio>
#include "link_clean.h"

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static void plain_and_mailto_unchanged() {
  auto a = cleanLink("https://example.com/a?id=7#top");
  CHECK(!a.changed);
  CHECK(a.url == "https://example.com/a?id=7#top");
  CHECK(a.original == "https://example.com/a?id=7#top");
  auto b = cleanLink("mailto:user@example.com?subject=hi");
  CHECK(!b.changed && b.url == "mailto:user@example.com?subject=hi");
  auto c = cleanLink("javascript:alert(1)");
  CHECK(!c.changed && c.url == "javascript:alert(1)");
}

static void tracking_parameters_removed() {
  auto a = cleanLink("https://example.com/page?utm_source=news&id=7&fbclid=abc#top");
  CHECK(a.changed);
  CHECK(a.url == "https://example.com/page?id=7#top");
  CHECK(a.original == "https://example.com/page?utm_source=news&id=7&fbclid=abc#top");
  auto b = cleanLink("https://example.com/page?UTM_Medium=x&gclid=1&mc_cid=2");
  CHECK(b.changed && b.url == "https://example.com/page");
  auto c = cleanLink("https://example.com/page?elqTrackId=1&keep=1");
  CHECK(c.changed && c.url == "https://example.com/page?keep=1");
}

static void safe_links_and_redirects_unwrapped() {
  auto a = cleanLink("https://nam10.safelinks.protection.outlook.com/?url=https%3A%2F%2Fexample.com%2Fpage%3Futm_source%3Dmail%26id%3D7&data=x");
  CHECK(a.changed && a.url == "https://example.com/page?id=7");
  auto b = cleanLink("https://www.google.com/url?url=https%3A%2F%2Fexample.com%2F&sa=D");
  CHECK(b.changed && b.url == "https://example.com/");
  auto c = cleanLink("https://smex-ctp.trendmicro.com/wis/clicktime/v1/query?url=https%3A%2F%2Fexample.com%2Ftarget&x=1");
  CHECK(c.changed && c.url == "https://example.com/target");
  auto d = cleanLink("https://urldefense.com/v3/__https://example.com/a?b=1__;!!ABC!xyz$");
  CHECK(d.changed && d.url == "https://example.com/a?b=1");
  auto e = cleanLink("https://tracker.example/r?redirect=https%3A%2F%2Fexample.com%2Ftarget%3Futm_campaign%3Dx");
  CHECK(e.changed && e.url == "https://example.com/target");
  auto f = cleanLink("https://tracker.example/r?redirectUrl=aHR0cHM6Ly9leGFtcGxlLmNvbS9wYXRoP3V0bV9zb3VyY2U9eCZpZD05");
  CHECK(f.changed && f.url == "https://example.com/path?id=9");
}

static void bad_redirect_falls_back() {
  auto a = cleanLink("https://tracker.example/r?redirect=not-a-url&utm_source=x");
  CHECK(a.changed && a.url == "https://tracker.example/r?redirect=not-a-url");
  auto b = cleanLink("https://tracker.example/r?redirect=javascript%3Aalert(1)");
  CHECK(!b.changed && b.url == "https://tracker.example/r?redirect=javascript%3Aalert(1)");
}

static void kept_parameters_stay_intact() {
  auto a = cleanLink("https://example.com/p?q=a%20b&utm_source=x#f");
  CHECK(a.changed && a.url == "https://example.com/p?q=a%20b#f");
  auto b = cleanLink("https://example.com/p?keep=%C3%A9&id=1&utm_source=x");
  CHECK(b.changed && b.url == "https://example.com/p?keep=%C3%A9&id=1");
  auto c = cleanLink("https://example.com/p?key=%7Efoo&utm_source=x");
  CHECK(c.changed && c.url == "https://example.com/p?key=%7Efoo");
}

static QString wrap(const QString &url) {
  return "https://tracker.example/r?redirect=" +
         QString::fromLatin1(QUrl::toPercentEncoding(url));
}

static void redirect_chain_stops_after_three() {
  const QString final = "https://final.example/";
  auto three = cleanLink(wrap(wrap(wrap(final))));
  CHECK(three.changed && three.url == final);
  auto four = cleanLink(wrap(wrap(wrap(wrap(final)))));
  CHECK(four.changed && four.url == wrap(final));
}

static void invalid_target_in_named_wrapper() {
  const QString safe =
      "https://nam10.safelinks.protection.outlook.com/?url=javascript%3Aalert(1)&data=x";
  auto a = cleanLink(safe);
  CHECK(!a.changed && a.url == safe);
  auto b = cleanLink("https://www.google.com/url?url=ftp%3A%2F%2Fexample.com%2F&sa=D");
  CHECK(!b.changed);
  auto c = cleanLink(
      "https://smex-ctp.trendmicro.com/wis/clicktime/v1/query?url=javascript%3Aalert(1)");
  CHECK(!c.changed);
  const QString proof = "https://urldefense.com/v3/__javascript:alert(1)__;!!ABC!xyz$";
  auto d = cleanLink(proof);
  CHECK(!d.changed && d.url == proof);
}

int main() {
  plain_and_mailto_unchanged();
  tracking_parameters_removed();
  safe_links_and_redirects_unwrapped();
  bad_redirect_falls_back();
  kept_parameters_stay_intact();
  redirect_chain_stops_after_three();
  invalid_target_in_named_wrapper();
  if (failures) { std::fprintf(stderr, "privacy_test: %d failed\n", failures); return 1; }
  std::printf("privacy_test: all passed\n");
  return 0;
}
