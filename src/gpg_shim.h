/* All that Hyades asks of GPGME. Passphrases are gpg-agent's business. */
#ifndef GPG_SHIM_H
#define GPG_SHIM_H

#ifdef __cplusplus
#include <string>
#include <vector>

struct PgpKey {
  std::string name, email, fingerprint, validity, expires;
  bool secret = false;
  bool x509 = false;  // an S/MIME certificate of gpgsm's
};

std::vector<PgpKey> pgp_keys(std::string *error);
/* Imports armored or binary key data; the fingerprint of the first key. */
std::string pgp_import(const std::string &data, std::string *fingerprint);
std::string pgp_export(const std::string &fingerprint, std::string *armored);
std::string pgp_generate(const std::string &user_id);
/* WKD and whatever the user's gpg is configured to try. Network. */
/* Keyserver: "" for gpg's own choice, else an hkps:// address tried after WKD. */
std::string pgp_locate(const std::string &email, std::string *fingerprint,
                       const std::string &keyserver = "");
/* Secret material only with allow_secret, and gpg-agent then asks too. */
std::string pgp_delete(const std::string &fingerprint, bool allow_secret);
bool pgp_key_names(const std::string &fingerprint, const std::string &email);

extern "C" {
#endif

/* Each writes a one-line outcome in status, at most cap bytes, and returns its
   length. sender: the address the message says it is from; a good signature
   by a key without that address says so. Null or empty: not looked at. */
int gd_pgp_verify_detached(const char *data, int len, const char *sig, int sig_len,
                           char *status, int cap, const char *sender);
int gd_pgp_verify_clear(const char *data, int len, char *status, int cap, const char *sender);
/* *plain is for gd_pgp_free, and null when decryption failed. */
int gd_pgp_decrypt(const char *data, int len, char **plain, int *plain_len,
                   char *status, int cap, const char *sender);
/* mode: 1 sign (detached), 2 encrypt, 3 both; 8 added: only keys whose secret
   part is in the keyring, for what the user alone reads back. recipients: one
   address per line. *output is for gd_pgp_free, null on failure, with status saying why. */
int gd_pgp_protect(const char *data, int len, int mode, const char *recipients,
                   const char *signer, char **output, int *output_len,
                   char *micalg, int micalg_cap, char *status, int cap);
void gd_pgp_free(char *plain);

/* The same for S/MIME, through gpgsm: data and signatures in binary DER. */
int gd_smime_verify_detached(const char *data, int len, const char *sig, int sig_len,
                             char *status, int cap, const char *sender);
int gd_smime_decrypt(const char *data, int len, char **plain, int *plain_len,
                     char *status, int cap, const char *sender);
/* An opaque signed-data: verified, and what it holds in *plain. */
int gd_smime_open_signed(const char *data, int len, char **plain, int *plain_len,
                         char *status, int cap, const char *sender);

#ifdef __cplusplus
}
#endif

#endif
