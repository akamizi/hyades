// A thin layer over GPGME: no cryptography here, and no error is fatal.

#include "gpg_shim.h"

#include <gpgme.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace {

struct Context {
  gpgme_ctx_t ctx = nullptr;
  gpgme_error_t error;

  Context() {
    gpgme_check_version(nullptr);
    error = gpgme_new(&ctx);
    if (!error) gpgme_set_armor(ctx, 1);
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

std::string name_of(gpgme_ctx_t ctx, const char *fingerprint) {
  gpgme_key_t key = nullptr;
  std::string name;
  if (!gpgme_get_key(ctx, fingerprint, &key, 0) && key) {
    if (key->uids && key->uids->uid) name = key->uids->uid;
    gpgme_key_unref(key);
  }
  return name;
}

std::string describe(gpgme_ctx_t ctx, gpgme_verify_result_t result) {
  if (!result || !result->signatures) return "No signature found";
  gpgme_signature_t sig = result->signatures;
  const std::string print = sig->fpr ? sig->fpr : "?";
  const std::string name = sig->fpr ? name_of(ctx, sig->fpr) : "";
  const std::string who = name.empty() ? print : name + " (" + print + ")";
  switch (gpg_err_code(sig->status)) {
    case GPG_ERR_NO_ERROR:
      return "Good signature from " + who;
    case GPG_ERR_BAD_SIGNATURE:
      return "BAD SIGNATURE, claimed by " + who;
    case GPG_ERR_NO_PUBKEY:
      return "Unknown key " + print;
    case GPG_ERR_KEY_EXPIRED:
      return "Good signature from " + who + ", but the key has expired";
    case GPG_ERR_SIG_EXPIRED:
      return "Good signature from " + who + ", but the signature has expired";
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

extern "C" int gd_pgp_verify_detached(const char *data, int len, const char *sig,
                                      int sig_len, char *status, int cap) {
  Context c;
  Data signed_part, signature;
  if (c.error) return put(message(c.error), status, cap);
  gpgme_error_t error =
      gpgme_data_new_from_mem(&signed_part.data, data, len, 0);
  if (!error) error = gpgme_data_new_from_mem(&signature.data, sig, sig_len, 0);
  if (!error) error = gpgme_op_verify(c.ctx, signature.data, signed_part.data, nullptr);
  if (error) return put("Signature not checked: " + message(error), status, cap);
  return put(describe(c.ctx, gpgme_op_verify_result(c.ctx)), status, cap);
}

extern "C" int gd_pgp_verify_clear(const char *data, int len, char *status,
                                   int cap) {
  Context c;
  Data input, output;
  if (c.error) return put(message(c.error), status, cap);
  gpgme_error_t error = gpgme_data_new_from_mem(&input.data, data, len, 0);
  if (!error) error = gpgme_data_new(&output.data);
  if (!error) error = gpgme_op_verify(c.ctx, input.data, nullptr, output.data);
  if (error) return put("Signature not checked: " + message(error), status, cap);
  return put(describe(c.ctx, gpgme_op_verify_result(c.ctx)), status, cap);
}

extern "C" int gd_pgp_decrypt(const char *data, int len, char **plain,
                              int *plain_len, char *status, int cap) {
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
    return put("Not decrypted: " + message(error), status, cap);
  }
  gpgme_verify_result_t result = gpgme_op_verify_result(c.ctx);
  const std::string outcome =
      result && result->signatures
          ? "Decrypted. " + describe(c.ctx, result)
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

// The first key naming address that can do the job: no guessing among expired,
// revoked or disabled ones.
gpgme_key_t usable_key(gpgme_ctx_t ctx, const std::string &address, bool secret,
                       bool for_signing) {
  gpgme_key_t found = nullptr;
  gpgme_key_t key = nullptr;
  gpgme_error_t error = gpgme_op_keylist_start(ctx, address.c_str(), secret);
  while (!error && !(error = gpgme_op_keylist_next(ctx, &key))) {
    bool names = false;
    for (gpgme_user_id_t uid = key->uids; uid; uid = uid->next)
      if (uid->email && strcasecmp(uid->email, address.c_str()) == 0 &&
          !uid->revoked)
        names = true;
    const bool able = for_signing ? key->can_sign : key->can_encrypt;
    if (!found && names && able && !key->expired && !key->revoked &&
        !key->disabled && !key->invalid) {
      found = key;
    } else {
      gpgme_key_unref(key);
    }
  }
  gpgme_op_keylist_end(ctx);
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
  Context c;
  if (c.error) return put(message(c.error), status, cap);

  const bool sign = mode & 1;
  const bool encrypt = mode & 2;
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
      gpgme_key_t key = usable_key(c.ctx, address, false, false);
      if (!key) {
        release();
        return put("No usable key for " + address + ": not sent in clear",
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
      std::string value = "pgp-";
      for (const char *p = name ? name : "sha256"; *p; ++p)
        value += char(tolower(*p));
      put(value, micalg, micalg_cap);
    }
  }
  size_t size = 0;
  *output = gpgme_data_release_and_get_mem(out, &size);
  *output_len = int(size);
  return 0;
}

std::vector<PgpKey> pgp_keys(std::string *error_text) {
  std::vector<PgpKey> keys;
  Context c;
  if (c.error) {
    *error_text = message(c.error);
    return keys;
  }
  for (int secret = 0; secret <= 1; ++secret) {
    gpgme_error_t error = gpgme_op_keylist_start(c.ctx, nullptr, secret);
    gpgme_key_t key;
    while (!error && !(error = gpgme_op_keylist_next(c.ctx, &key))) {
      PgpKey row;
      if (key->fpr) row.fingerprint = key->fpr;
      if (key->uids) {
        if (key->uids->name) row.name = key->uids->name;
        if (key->uids->email) row.email = key->uids->email;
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
        for (PgpKey &known : keys)
          if (known.fingerprint == row.fingerprint) known.secret = true;
      } else {
        keys.push_back(row);
      }
    }
    if (gpg_err_code(error) != GPG_ERR_EOF) *error_text = message(error);
    gpgme_op_keylist_end(c.ctx);
  }
  return keys;
}

std::string pgp_import(const std::string &bytes, std::string *fingerprint) {
  Context c;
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

std::string pgp_export(const std::string &fingerprint, std::string *armored) {
  Context c;
  gpgme_data_t output = nullptr;
  if (c.error) return message(c.error);
  gpgme_error_t error = gpgme_data_new(&output);
  if (!error) error = gpgme_op_export(c.ctx, fingerprint.c_str(), 0, output);
  if (error) {
    if (output) gpgme_data_release(output);
    return message(error);
  }
  size_t size = 0;
  char *memory = gpgme_data_release_and_get_mem(output, &size);
  armored->assign(memory ? memory : "", size);
  gpgme_free(memory);
  return armored->empty() ? "No such key" : "";
}

std::string pgp_generate(const std::string &user_id) {
  Context c;
  if (c.error) return message(c.error);
  const gpgme_error_t error =
      gpgme_op_createkey(c.ctx, user_id.c_str(), "default", 0, 0, nullptr, 0);
  return error ? message(error) : "";
}

std::string pgp_locate(const std::string &email, std::string *fingerprint) {
  Context c;
  if (c.error) return message(c.error);
  gpgme_set_keylist_mode(c.ctx, GPGME_KEYLIST_MODE_LOCATE);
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
    if (uid->email && strcasecmp(uid->email, email.c_str()) == 0) found = true;
  gpgme_key_unref(key);
  return found;
}
