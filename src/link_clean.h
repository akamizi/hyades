// Link hygiene: unwrap common redirect wrappers and drop tracking query
// parameters before a link is confirmed and opened. Header-only so the
// program and the standalone test use the same code.

#ifndef LINK_CLEAN_H
#define LINK_CLEAN_H

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QUrlQuery>

struct CleanLink {
  QString url;
  QString original;
  bool changed = false;
};

namespace link_clean_detail {

inline bool isWeb(const QUrl &u) {
  const QString scheme = u.scheme().toLower();
  return u.isValid() && !u.host().isEmpty() &&
         (scheme == "http" || scheme == "https");
}

inline bool queryValue(const QUrl &u, const QString &key, QString *out) {
  const QUrlQuery q(u);
  if (!q.hasQueryItem(key)) return false;
  const QString value = q.queryItemValue(key, QUrl::FullyDecoded);
  if (value.isEmpty()) return false;
  *out = value;
  return true;
}

inline bool acceptedTarget(const QString &text, QUrl *out, QString *raw) {
  const QUrl candidate(text);
  if (!isWeb(candidate)) return false;
  *out = candidate;
  *raw = text;
  return true;
}

inline bool unwrapOnce(const QUrl &current, QUrl *next, QString *next_raw) {
  const QString host = current.host().toLower();
  const QString path = current.path();
  QString value;

  // Outlook SafeLinks.
  if ((host == "safelinks.protection.outlook.com" ||
       host.endsWith(".safelinks.protection.outlook.com")) &&
      queryValue(current, "url", &value) && acceptedTarget(value, next, next_raw))
    return true;

  // Trend Micro Email Security click-time protection.
  if (host == "smex-ctp.trendmicro.com" &&
      path == "/wis/clicktime/v1/query" &&
      queryValue(current, "url", &value) && acceptedTarget(value, next, next_raw))
    return true;

  // Google redirect links.
  if (host.startsWith("www.google.") && queryValue(current, "url", &value) &&
      acceptedTarget(value, next, next_raw))
    return true;

  // Proofpoint URL Defense v3: /v3/__<url>__;!!...
  if (host == "urldefense.com") {
    const QString raw = current.toString(QUrl::FullyEncoded);
    const int begin = raw.indexOf("/v3/__");
    if (begin >= 0) {
      const int from = begin + 6;
      const int end = raw.indexOf("__;", from);
      if (end > from) {
        const QString decoded =
            QUrl::fromPercentEncoding(raw.mid(from, end - from).toUtf8());
        if (acceptedTarget(decoded, next, next_raw)) return true;
      }
    }
  }

  // Generic redirect query parameters, only when they hold a web address.
  if (queryValue(current, "redirect", &value) && acceptedTarget(value, next, next_raw))
    return true;
  if (queryValue(current, "redirectUrl", &value)) {
    if (acceptedTarget(value, next, next_raw)) return true;
    const QByteArray bytes = QByteArray::fromBase64(
        value.toLatin1(), QByteArray::Base64UrlEncoding |
                              QByteArray::OmitTrailingEquals);
    if (!bytes.isEmpty()) {
      const QString decoded = QUrl::fromPercentEncoding(bytes);
      if (acceptedTarget(decoded, next, next_raw)) return true;
    }
  }
  return false;
}

inline bool isTrackingParam(const QString &rawKey) {
  const QString key = QUrl::fromPercentEncoding(rawKey.toUtf8()).toLower();
  if (key.startsWith("utm_") || key.startsWith("elq")) return true;
  static const QStringList names = {
      "fbclid",       "gclid",        "gclsrc",      "dclid",
      "msclkid",      "mc_cid",       "mc_eid",      "_ga",
      "igshid",       "yclid",        "twclid",      "_hsenc",
      "__hssc",       "__hstc",       "__hsfp",      "hsctatracking",
      "mkt_tok",      "vero_id",      "s_cid",       "wickedid",
      "_openstat",
  };
  return names.contains(key);
}

}  // namespace link_clean_detail

inline CleanLink cleanLink(const QString &url) {
  CleanLink result{url, url, false};
  const QString input = url.trimmed();
  QUrl current(input);
  QString raw = input;
  const QString scheme = current.scheme().toLower();
  if (scheme == "mailto" || (scheme != "http" && scheme != "https")) return result;

  for (int pass = 0; pass < 3; ++pass) {
    QUrl next;
    QString next_raw;
    if (!link_clean_detail::unwrapOnce(current, &next, &next_raw)) break;
    if (next == current) break;
    current = next;
    raw = next_raw;
    result.changed = true;
  }

  // Work on the query text itself so kept parameters keep their exact
  // percent-encoding, order and fragment.
  const int hash = raw.indexOf('#');
  const int question = raw.indexOf('?');
  if (question >= 0 && (hash < 0 || question < hash)) {
    const int query_end = hash < 0 ? raw.size() : hash;
    const QString query = raw.mid(question + 1, query_end - question - 1);
    QStringList kept;
    bool removed = false;
    for (const QString &part : query.split('&', Qt::KeepEmptyParts)) {
      const int eq = part.indexOf('=');
      const QString rawKey = eq < 0 ? part : part.left(eq);
      if (link_clean_detail::isTrackingParam(rawKey)) {
        removed = true;
        continue;
      }
      kept << part;
    }
    if (removed) {
      const QString base = raw.left(question);
      const QString fragment = hash < 0 ? QString() : raw.mid(hash);
      raw = kept.isEmpty() ? base + fragment
                           : base + '?' + kept.join('&') + fragment;
      result.changed = true;
    }
  }

  if (result.changed) result.url = raw;
  return result;
}

#endif
