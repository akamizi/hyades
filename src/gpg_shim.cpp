// A thin layer over GPGME: no cryptography here, and no error is fatal.

#include "gpg_shim.h"

#include <gpgme.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

// OpenPGP armored, or S/MIME (CMS through gpgsm) in binary DER, which the
// MIME layer puts in base64.
struct Context {
  gpgme_ctx_t ctx = nullptr;
  gpgme_error_t error;

  explicit Context(bool cms = false) {
    gpgme_check_version(nullptr);
    error = gpgme_new(&ctx);
    if (!error && cms) error = gpgme_set_protocol(ctx, GPGME_PROTOCOL_CMS);
    if (!error) gpgme_set_armor(ctx, cms ? 0 : 1);
  }
  ~Context() {
    if (ctx) gpgme_release(ctx);
  }
};

struct Data {
  gpgme_data_t data = nullptr;
  ~Data() {
    if (data) gpgme_data_release(data);
  }
};

std::string message(gpgme_error_t error) {
  return std::string(gpgme_strsource(error)) + ": " + gpgme_strerror(error);
}

int put(const std::string &text, char *status, int cap) {
  const int n = text.size() < size_t(cap) ? int(text.size()) : cap;
  std::memcpy(status, text.data(), n);
  return n;
}

// An address as gpgsm gives it, "<me@x.org>", as OpenPGP does: me@x.org.
std::string bare(const char *email) {
  std::string e = email ? email : "";
  if (e.size() >= 2 && e.front() == '<' && e.back() == '>') e = e.substr(1, e.size() - 2);
  return e;
}

// Who a key is: its first user id; for a certificate, whose subject is an
// X.500 name, the first address it carries.
std::string name_of(gpgme_ctx_t ctx, const char *fingerprint) {
  gpgme_key_t key = nullptr;
  std::string name;
  if (!gpgme_get_key(ctx, fingerprint, &key, 0) && key) {
    if (key->uids && key->uids->uid) name = key->uids->uid;
    if (key->protocol == GPGME_PROTOCOL_CMS)
      for (gpgme_user_id_t uid = key->uids; uid; uid = uid->next)
        if (uid->email && *uid->email) {
          name = bare(uid->email);
          break;
        }
    gpgme_key_unref(key);
  }
  return name;
}

std::string lower(std::string s) {
  for (char &c : s)
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  return s;
}

// Whether the key names this address: anyone's good signature is good, and
// the message window must not let it pass for the sender's.
bool is_key_of(gpgme_ctx_t ctx, const char *fingerprint, const std::string &address) {
  gpgme_key_t key = nullptr;
  bool found = false;
  if (!gpgme_get_key(ctx, fingerprint, &key, 0) && key) {
    for (gpgme_user_id_t uid = key->uids; uid && !found; uid = uid->next)
      found = !uid->revoked && !uid->invalid &&
              (lower(bare(uid->email)) == lower(address) ||
               lower(bare(uid->address)) == lower(address));
    gpgme_key_unref(key);
  }
  return found;
}

std::string describe(gpgme_ctx_t ctx, gpgme_verify_result_t result,
                     const char *sender) {
  if (!result || !result->signatures) return "No signature found";
  gpgme_signature_t sig = result->signatures;
  const std::string print = sig->fpr ? sig->fpr : "?";
  const std::string name = sig->fpr ? name_of(ctx, sig->fpr) : "";
  const std::string who = name.empty() ? print : name + " (" + print + ")";
  const std::string other =
      sender && *sender && sig->fpr && !is_key_of(ctx, sig->fpr, sender)
          ? std::string(", who is NOT the sender ") + sender
          : "";
  switch (gpg_err_code(sig->status)) {
    case GPG_ERR_NO_ERROR:
      return "Good signature from " + who + other;
    case GPG_ERR_BAD_SIGNATURE:
      return "BAD SIGNATURE, claimed by " + who;
    case GPG_ERR_NO_PUBKEY:
      return "Unknown key " + print;
    case GPG_ERR_KEY_EXPIRED:
      return "Good signature from " + who + other + ", but the key has expired";
    case GPG_ERR_SIG_EXPIRED:
      return "Good signature from " + who + other + ", but the signature has expired";
    case GPG_ERR_CERT_REVOKED:
      return "Signature from " + who + ", whose KEY IS REVOKED";
    default:
      return "Signature not checked: " + message(sig->status);
  }
}

const char *validity(gpgme_validity_t value) {
  switch (value) {
    case GPGME_VALIDITY_NEVER: return "never";
    case GPGME_VALIDITY_MARGINAL: return "marginal";
    case GPGME_VALIDITY_FULL: return "full";
    case GPGME_VALIDITY_ULTIMATE: return "ultimate";
    default: return "unknown";
  }
}

}  // namespace

extern "C" int gd_smime_verify_detached(const char *data, int len, const char *sig,
                                        int sig_len, char *status, int cap, const char *sender);

extern "C" int gd_pgp_verify_detached(const char *data, int len, const char *sig,
                                      int sig_len, char *status, int cap, const char *sender) {
  Context c;
  Data signed_part, signature;
  if (c.error) return put(message(c.error), status, cap);
  gpgme_error_t error =
      gpgme_data_new_from_mem(&signed_part.data, data, len, 0);
  if (!error) error = gpgme_data_new_from_mem(&signature.data, sig, sig_len, 0);
  if (!error) error = gpgme_op_verify(c.ctx, signature.data, signed_part.data, nullptr);
  if (error) return put("Signature not checked: " + message(error), status, cap);
  return put(describe(c.ctx, gpgme_op_verify_result(c.ctx), sender), status, cap);
}

extern "C" int gd_pgp_verify_clear(const char *data, int len, char *status,
                                   int cap, const char *sender) {
  Context c;
  Data input, output;
  if (c.error) return put(message(c.error), status, cap);
  gpgme_error_t error = gpgme_data_new_from_mem(&input.data, data, len, 0);
  if (!error) error = gpgme_data_new(&output.data);
  if (!error) error = gpgme_op_verify(c.ctx, input.data, nullptr, output.data);
  if (error) return put("Signature not checked: " + message(error), status, cap);
  return put(describe(c.ctx, gpgme_op_verify_result(c.ctx), sender), status, cap);
}

namespace {

int verify_detached(bool cms, const char *data, int len, const char *sig, int sig_len,
                    char *status, int cap, const char *sender) {
  Context c(cms);
  Data signed_part, signature;
  if (c.error) return put(message(c.error), status, cap);
  gpgme_error_t error = gpgme_data_new_from_mem(&signed_part.data, data, len, 0);
  if (!error) error = gpgme_data_new_from_mem(&signature.data, sig, sig_len, 0);
  if (!error) error = gpgme_op_verify(c.ctx, signature.data, signed_part.data, nullptr);
  if (error) return put("Signature not checked: " + message(error), status, cap);
  return put(describe(c.ctx, gpgme_op_verify_result(c.ctx), sender), status, cap);
}

// Decrypts, and verifies what was signed inside, or (signed_only) only
// verifies an opaque S/MIME signed-data, giving back what it holds.
int unwrap(bool cms, bool signed_only, const char *data, int len, char **plain,
           int *plain_len, char *status, int cap, const char *sender) {
  *plain = nullptr;
  *plain_len = 0;
  Context c(cms);
  Data input;
  gpgme_data_t output = nullptr;
  if (c.error) return put(message(c.error), status, cap);
  gpgme_error_t error = gpgme_data_new_from_mem(&input.data, data, len, 0);
  if (!error) error = gpgme_data_new(&output);
  if (!error)
    error = signed_only ? gpgme_op_verify(c.ctx, input.data, nullptr, output)
            : cms       ? gpgme_op_decrypt(c.ctx, input.data, output)
                        : gpgme_op_decrypt_verify(c.ctx, input.data, output);
  if (error) {
    if (output) gpgme_data_release(output);
    return put((signed_only ? "Signature not checked: " : "Not decrypted: ") +
                   message(error),
               status, cap);
  }
  gpgme_verify_result_t result = gpgme_op_verify_result(c.ctx);
  const std::string outcome =
      signed_only ? describe(c.ctx, result, sender)
      : result && result->signatures ? "Decrypted. " + describe(c.ctx, result, sender)
                                     : "Decrypted, not signed";
  size_t size = 0;
  char *memory = gpgme_data_release_and_get_mem(output, &size);
  *plain = memory;
  *plain_len = int(size);
  return put(outcome, status, cap);
}

}  // namespace

extern "C" int gd_smime_verify_detached(const char *data, int len, const char *sig,
                                        int sig_len, char *status, int cap, const char *sender) {
  return verify_detached(true, data, len, sig, sig_len, status, cap, sender);
}

extern "C" int gd_smime_decrypt(const char *data, int len, char **plain,
                                int *plain_len, char *status, int cap, const char *sender) {
  return unwrap(true, false, data, len, plain, plain_len, status, cap, sender);
}

extern "C" int gd_smime_open_signed(const char *data, int len, char **plain,
                                    int *plain_len, char *status, int cap, const char *sender) {
  return unwrap(true, true, data, len, plain, plain_len, status, cap, sender);
}

extern "C" int gd_pgp_decrypt(const char *data, int len, char **plain,
                              int *plain_len, char *status, int cap, const char *sender) {
  *plain = nullptr;
  *plain_len = 0;
  Context c;
  Data input;
  gpgme_data_t output = nullptr;
  if (c.error) return put(message(c.error), status, cap);
  gpgme_error_t error = gpgme_data_new_from_mem(&input.data, data, len, 0);
  if (!error) error = gpgme_data_new(&output);
  if (!error) error = gpgme_op_decrypt_verify(c.ctx, input.data, output);
  if (error) {
    if (output) gpgme_data_release(output);
    // Which keys it was for, so a missing secret key can be told apart.
    std::string to;
    gpgme_decrypt_result_t result = gpgme_op_decrypt_result(c.ctx);
    for (gpgme_recipient_t r = result ? result->recipients : nullptr; r; r = r->next)
      if (r->keyid) to += std::string(to.empty() ? "" : ", ") + r->keyid;
    // "no secret key" in English whatever GnuPG's language: the caller looks for it.
    const bool no_key = gpgme_err_code(error) == GPG_ERR_NO_SECKEY;
    return put(std::string(no_key ? "Not decrypted, no secret key: "
                                  : "Not decrypted: ") +
                   message(error) +
                   (to.empty() ? "" : " (encrypted to " + to + ")"),
               status, cap);
  }
  gpgme_verify_result_t result = gpgme_op_verify_result(c.ctx);
  const std::string outcome =
      result && result->signatures
          ? "Decrypted. " + describe(c.ctx, result, sender)
          : "Decrypted, not signed";
  size_t size = 0;
  char *memory = gpgme_data_release_and_get_mem(output, &size);
  *plain = memory;
  *plain_len = int(size);
  return put(outcome, status, cap);
}

extern "C" void gd_pgp_free(char *plain) {
  if (plain) gpgme_free(plain);
}

namespace {

// Whether the secret part of a key's encryption subkey is in the keyring, so
// that what is encrypted to it can be read here. Not during a key listing.
bool can_decrypt(gpgme_ctx_t ctx, gpgme_key_t key) {
  gpgme_key_t mine = nullptr;
  if (!key->fpr || gpgme_get_key(ctx, key->fpr, &mine, 1) || !mine) return false;
  bool able = false;
  for (gpgme_subkey_t sub = mine->subkeys; sub; sub = sub->next)
    if (sub->can_encrypt && sub->secret && !sub->expired && !sub->revoked &&
        !sub->disabled && !sub->invalid)
      able = true;
  gpgme_key_unref(mine);
  return able;
}

// The key naming address that can do the job: no guessing among expired,
// revoked or disabled ones. To encrypt, of several such keys the one whose
// secret part is here comes first: a keyring may hold an old key of one's own
// address with only its public part, and what is encrypted to it is lost.
// Own: only such a key will do, for what only this user must read back.
gpgme_key_t usable_key(gpgme_ctx_t ctx, const std::string &address, bool secret,
                       bool for_signing, bool own = false) {
  // A fingerprint chosen in Options > PGP: that key itself.
  if (address.size() >= 40 && address.find('@') == std::string::npos) {
    gpgme_key_t key = nullptr;
    if (!gpgme_get_key(ctx, address.c_str(), &key, secret) && key) {
      if ((for_signing ? key->can_sign : key->can_encrypt) && !key->expired &&
          !key->revoked && !key->disabled && !key->invalid &&
          (!own || can_decrypt(ctx, key)))
        return key;
      gpgme_key_unref(key);
    }
    return nullptr;
  }
  std::vector<gpgme_key_t> fit;
  gpgme_key_t key = nullptr;
  gpgme_error_t error = gpgme_op_keylist_start(ctx, address.c_str(), secret);
  while (!error && !(error = gpgme_op_keylist_next(ctx, &key))) {
    bool names = false;
    for (gpgme_user_id_t uid = key->uids; uid; uid = uid->next)
      if (uid->email && strcasecmp(bare(uid->email).c_str(), address.c_str()) == 0 &&
          !uid->revoked)
        names = true;
    const bool able = for_signing ? key->can_sign : key->can_encrypt;
    if (names && able && !key->expired && !key->revoked && !key->disabled &&
        !key->invalid)
      fit.push_back(key);
    else
      gpgme_key_unref(key);
  }
  gpgme_op_keylist_end(ctx);
  gpgme_key_t found = nullptr;
  if (!for_signing && !secret)
    for (gpgme_key_t k : fit)
      if (!found && can_decrypt(ctx, k)) found = k;
  if (!found && !own && !fit.empty()) found = fit.front();
  for (gpgme_key_t k : fit)
    if (k != found) gpgme_key_unref(k);
  return found;
}

}  // namespace

extern "C" int gd_pgp_protect(const char *data, int len, int mode,
                              const char *recipients, const char *signer,
                              char **output, int *output_len, char *micalg,
                              int micalg_cap, char *status, int cap) {
  *output = nullptr;
  *output_len = 0;
  if (micalg_cap > 0) std::memset(micalg, ' ', micalg_cap);
  Context c(mode & 4);
  if (c.error) return put(message(c.error), status, cap);

  const bool sign = mode & 1;
  const bool encrypt = mode & 2;
  const bool cms = mode & 4;  // S/MIME: one of sign or encrypt at a time
  std::vector<gpgme_key_t> keys;
  auto release = [&keys] {
    for (gpgme_key_t key : keys)
      if (key) gpgme_key_unref(key);
  };

  if (sign) {
    gpgme_key_t key = usable_key(c.ctx, signer, true, true);
    if (!key)
      return put(std::string("No secret key to sign as ") + signer, status, cap);
    gpgme_signers_add(c.ctx, key);
    gpgme_key_unref(key);
  }
  if (encrypt) {
    std::string list(recipients);
    size_t at = 0;
    while (at < list.size()) {
      size_t end = list.find('\n', at);
      if (end == std::string::npos) end = list.size();
      const std::string address = list.substr(at, end - at);
      at = end + 1;
      if (address.empty()) continue;
      gpgme_key_t key = usable_key(c.ctx, address, false, false, mode & 8);
      if (!key) {
        release();
        return put(mode & 8 ? "No key of " + address +
                                  " with its secret part in the keyring: not written"
                            : "No usable key for " + address + ": not sent in clear",
                   status, cap);
      }
      keys.push_back(key);
    }
    keys.push_back(nullptr);
  }

  Data input;
  gpgme_data_t out = nullptr;
  gpgme_error_t error = gpgme_data_new_from_mem(&input.data, data, len, 0);
  if (!error) error = gpgme_data_new(&out);
  if (!error) {
    // Which keys may be used is decided above and in the Address Book.
    if (encrypt && sign)
      error = gpgme_op_encrypt_sign(c.ctx, keys.data(), GPGME_ENCRYPT_ALWAYS_TRUST,
                                    input.data, out);
    else if (encrypt)
      error = gpgme_op_encrypt(c.ctx, keys.data(), GPGME_ENCRYPT_ALWAYS_TRUST,
                               input.data, out);
    else
      error = gpgme_op_sign(c.ctx, input.data, out, GPGME_SIG_MODE_DETACH);
  }
  release();
  if (error) {
    if (out) gpgme_data_release(out);
    return put("Not protected: " + message(error), status, cap);
  }
  if (sign && !encrypt) {
    gpgme_sign_result_t result = gpgme_op_sign_result(c.ctx);
    if (result && result->signatures) {
      const char *name = gpgme_hash_algo_name(result->signatures->hash_algo);
      std::string value = cms ? "" : "pgp-";
      // S/MIME writes sha-256 where OpenPGP writes pgp-sha256 (RFC 8551).
      bool letters = true;
      for (const char *p = name ? name : "sha256"; *p; ++p) {
        if (cms && letters && isdigit(static_cast<unsigned char>(*p))) value += '-';
        letters = !isdigit(static_cast<unsigned char>(*p));
        value += char(tolower(*p));
      }
      put(value, micalg, micalg_cap);
    }
  }
  size_t size = 0;
  *output = gpgme_data_release_and_get_mem(out, &size);
  *output_len = int(size);
  return 0;
}

namespace {

// OpenPGP keys, or (cms) the X.509 certificates gpgsm holds.
void list_keys(bool cms, std::vector<PgpKey> &keys, std::string *error_text) {
  Context c(cms);
  if (c.error) {
    if (!cms) *error_text = message(c.error);
    return;
  }
  const size_t first = keys.size();
  for (int secret = 0; secret <= 1; ++secret) {
    gpgme_error_t error = gpgme_op_keylist_start(c.ctx, nullptr, secret);
    gpgme_key_t key;
    while (!error && !(error = gpgme_op_keylist_next(c.ctx, &key))) {
      PgpKey row;
      row.x509 = cms;
      if (key->fpr) row.fingerprint = key->fpr;
      if (key->uids) {
        if (key->uids->name) row.name = key->uids->name;
        if (cms && key->uids->uid) row.name = key->uids->uid;  // the subject's DN
        for (gpgme_user_id_t uid = key->uids; uid && row.email.empty(); uid = uid->next)
          if (uid->email && *uid->email) row.email = bare(uid->email);
        row.validity = validity(key->uids->validity);
      }
      if (key->revoked) row.validity = "revoked";
      else if (key->expired) row.validity = "expired";
      if (key->subkeys && key->subkeys->expires > 0) {
        char date[16];
        const time_t when = key->subkeys->expires;
        std::strftime(date, sizeof date, "%Y-%m-%d", std::gmtime(&when));
        row.expires = date;
      }
      gpgme_key_unref(key);
      if (secret) {
        for (size_t k = first; k < keys.size(); ++k)
          if (keys[k].fingerprint == row.fingerprint) keys[k].secret = true;
      } else {
        keys.push_back(row);
      }
    }
    if (gpg_err_code(error) != GPG_ERR_EOF && !cms) *error_text = message(error);
    gpgme_op_keylist_end(c.ctx);
  }
}

}  // namespace

// Both kinds: S/MIME's only where gpgsm is installed.
std::vector<PgpKey> pgp_keys(std::string *error_text) {
  std::vector<PgpKey> keys;
  list_keys(false, keys, error_text);
  list_keys(true, keys, error_text);
  return keys;
}

namespace {
std::string import_as(bool cms, const std::string &bytes, std::string *fingerprint);
}

// OpenPGP first; what it does not take, gpgsm may: certificates in PEM or
// DER, and PKCS#12 bundles, whose passphrase pinentry asks.
std::string pgp_import(const std::string &bytes, std::string *fingerprint) {
  const std::string openpgp = import_as(false, bytes, fingerprint);
  if (openpgp.empty()) return "";
  const std::string smime = import_as(true, bytes, fingerprint);
  return smime.empty() ? "" : openpgp;
}

namespace {
std::string import_as(bool cms, const std::string &bytes, std::string *fingerprint) {
  Context c(cms);
  Data data;
  if (c.error) return message(c.error);
  gpgme_error_t error =
      gpgme_data_new_from_mem(&data.data, bytes.data(), bytes.size(), 0);
  if (!error) error = gpgme_op_import(c.ctx, data.data);
  if (error) return message(error);
  gpgme_import_result_t result = gpgme_op_import_result(c.ctx);
  if (!result || !result->imports || !result->imports->fpr)
    return "No key found in that data";
  if (result->imports->result) return message(result->imports->result);
  *fingerprint = result->imports->fpr;
  return "";
}
}  // namespace

std::string pgp_export(const std::string &fingerprint, std::string *armored) {
  for (const bool cms : {false, true}) {
    Context c(cms);
    gpgme_data_t output = nullptr;
    if (c.error) continue;
    gpgme_set_armor(c.ctx, 1);  // a certificate as PEM
    if (gpgme_data_new(&output)) continue;
    if (gpgme_op_export(c.ctx, fingerprint.c_str(), 0, output)) {
      gpgme_data_release(output);
      continue;
    }
    size_t size = 0;
    char *memory = gpgme_data_release_and_get_mem(output, &size);
    armored->assign(memory ? memory : "", size);
    gpgme_free(memory);
    if (!armored->empty()) return "";
  }
  return "No such key";
}

std::string pgp_generate(const std::string &user_id) {
  Context c;
  if (c.error) return message(c.error);
  const gpgme_error_t error =
      gpgme_op_createkey(c.ctx, user_id.c_str(), "default", 0, 0, nullptr, 0);
  return error ? message(error) : "";
}

std::string pgp_locate(const std::string &email, std::string *fingerprint,
                       const std::string &keyserver) {
  Context c;
  if (c.error) return message(c.error);
  gpgme_set_keylist_mode(c.ctx, GPGME_KEYLIST_MODE_LOCATE);
  if (!keyserver.empty()) {
    // For this lookup only: the keyring, the sender's domain, then the server.
    const std::string order = "clear,local,wkd," + keyserver;
    const gpgme_error_t flag = gpgme_set_ctx_flag(c.ctx, "auto-key-locate", order.c_str());
    if (flag) return message(flag);
  }
  gpgme_key_t key = nullptr;
  gpgme_error_t error = gpgme_op_keylist_start(c.ctx, email.c_str(), 0);
  if (!error) error = gpgme_op_keylist_next(c.ctx, &key);
  gpgme_op_keylist_end(c.ctx);
  if (error) return message(error);
  if (key->fpr) *fingerprint = key->fpr;
  gpgme_key_unref(key);
  return "";
}

std::string pgp_delete(const std::string &fingerprint, bool allow_secret) {
  Context c;
  gpgme_key_t key = nullptr;
  if (c.error) return message(c.error);
  gpgme_error_t error = gpgme_get_key(c.ctx, fingerprint.c_str(), &key, 0);
  if (error) {  // not an OpenPGP key: a certificate of gpgsm's, perhaps
    Context x(true);
    if (!x.error && !gpgme_get_key(x.ctx, fingerprint.c_str(), &key, 0) && key) {
      error = gpgme_op_delete_ext(x.ctx, key, allow_secret ? GPGME_DELETE_ALLOW_SECRET : 0);
      gpgme_key_unref(key);
      return error ? message(error) : "";
    }
  }
  if (!error) {
    error = gpgme_op_delete_ext(c.ctx, key,
                                allow_secret ? GPGME_DELETE_ALLOW_SECRET : 0);
    gpgme_key_unref(key);
  }
  return error ? message(error) : "";
}

bool pgp_key_names(const std::string &fingerprint, const std::string &email) {
  Context c;
  gpgme_key_t key = nullptr;
  if (c.error || gpgme_get_key(c.ctx, fingerprint.c_str(), &key, 0) || !key)
    return false;
  bool found = false;
  for (gpgme_user_id_t uid = key->uids; uid; uid = uid->next)
    if (uid->email && strcasecmp(bare(uid->email).c_str(), email.c_str()) == 0) found = true;
  gpgme_key_unref(key);
  return found;
}
