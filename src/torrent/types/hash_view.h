#ifndef LIBTORRENT_TORRENT_TYPES_HASH_VIEW_H
#define LIBTORRENT_TORRENT_TYPES_HASH_VIEW_H

#include <string_view>
#include <torrent/exceptions.h>
#include <torrent/types/sha1_hash.h>

namespace torrent {

// Borrows a SHA-1 or SHA-256 digest for the duration of a call. An empty view signals cancellation.
class LIBTORRENT_EXPORT hash_view {
public:
  hash_view() = default;
  explicit hash_view(const sha1_hash& hash);
  explicit hash_view(std::string_view hash);

  bool                empty() const;
  std::string_view    view() const;

private:
  std::string_view    m_hash;
};

inline hash_view::hash_view(const sha1_hash& hash) : m_hash(hash.data(), hash.size()) {}

inline
hash_view::hash_view(std::string_view hash) : m_hash(hash) {
  if (hash.size() != sha1_hash::size_data && hash.size() != 32)
    throw input_error("Invalid hash size.");
}

inline bool             hash_view::empty() const { return m_hash.empty(); }
inline std::string_view hash_view::view() const  { return m_hash; }

} // namespace torrent

#endif
