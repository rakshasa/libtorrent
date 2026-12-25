#ifndef LIBTORRENT_UTILS_SHA256_H
#define LIBTORRENT_UTILS_SHA256_H

#include <array>
#include <memory>
#include <openssl/evp.h>

#include "torrent/exceptions.h"

namespace torrent {

using Sha256Digest = std::array<char, 32>;

class Sha256 {
public:
  void         init();
  void         update(const void* data, unsigned int length);
  Sha256Digest final();

private:
  struct deleter {
    void operator()(EVP_MD_CTX* ctx) const { EVP_MD_CTX_free(ctx); }
  };

  std::unique_ptr<EVP_MD_CTX, deleter> m_ctx;
};

inline void
Sha256::init() {
#ifdef LIBRESSL_VERSION_NUMBER
  // LibreSSL reads the digest passed to it, also when the context has one already.
  const EVP_MD* type = EVP_sha256();
#else
  // The digest is looked up only once, as merkle trees start a new hash for each 64 byte node.
  const EVP_MD* type = m_ctx == nullptr ? EVP_sha256() : nullptr;
#endif

  if (m_ctx == nullptr)
    m_ctx.reset(EVP_MD_CTX_new());

  if (EVP_DigestInit_ex(m_ctx.get(), type, nullptr) == 0)
    throw internal_error("Sha256::init() failed to initialize SHA-256 context.");
}

inline void
Sha256::update(const void* data, unsigned int length) {
  if (EVP_DigestUpdate(m_ctx.get(), data, length) == 0)
    throw internal_error("Sha256::update() failed to update SHA-256 context.");
}

inline Sha256Digest
Sha256::final() {
  Sha256Digest digest;

  if (EVP_DigestFinal_ex(m_ctx.get(), reinterpret_cast<unsigned char*>(digest.data()), nullptr) == 0)
    throw internal_error("Sha256::final() failed to finalize SHA-256 context.");

  return digest;
}

} // namespace torrent

#endif
