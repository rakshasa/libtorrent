#ifndef LIBTORRENT_TORRENT_TYPES_HASH_VIEW_H
#define LIBTORRENT_TORRENT_TYPES_HASH_VIEW_H

#include <string_view>
#include <torrent/exceptions.h>
#include <torrent/types/sha1_hash.h>

namespace torrent {

// Borrows a SHA-1 or SHA-256 digest for the duration of a call. An empty view signals cancellation.
class hash_view {
public:
  hash_view() = default;
  explicit hash_view(const sha1_hash& hash);

  static hash_view    from_view_or_throw(std::string_view hash);
  static hash_view    from_view_no_check(std::string_view hash);
  static hash_view    from_data_or_throw(const char* data, std::size_t size);
  static hash_view    from_data_no_check(const char* data, std::size_t size);

  bool                empty() const;
  std::string_view    view() const;

  bool                is_sha1() const;
  bool                is_sha1_or_throw() const;
  const sha1_hash*    cast_to_sha1_or_throw() const;
  const sha1_hash*    cast_to_sha1_no_check() const;

private:
  explicit hash_view(std::string_view hash);

  std::string_view    m_hash;
};

inline
hash_view::hash_view(const sha1_hash& hash) : m_hash(hash.data(), hash.size()) {}

inline
hash_view::hash_view(std::string_view hash) : m_hash(hash) {}

inline hash_view
hash_view::from_view_or_throw(std::string_view hash) {
  if (hash.size() != sha1_hash::size_data && hash.size() != 32)
    throw input_error("Invalid hash size.");

  return from_view_no_check(hash);
}

inline hash_view
hash_view::from_view_no_check(std::string_view hash) {
  return hash_view(hash);
}

inline hash_view
hash_view::from_data_or_throw(const char* data, std::size_t size) {
  if (data == nullptr)
    throw input_error("Missing hash data.");

  return from_view_or_throw({data, size});
}

inline hash_view
hash_view::from_data_no_check(const char* data, std::size_t size) {
  return from_view_no_check({data, size});
}

inline bool
hash_view::empty() const {
  return m_hash.empty();
}

inline std::string_view
hash_view::view() const {
  return m_hash;
}

inline bool
hash_view::is_sha1() const {
  return m_hash.size() == sha1_hash::size_data;
}

inline bool
hash_view::is_sha1_or_throw() const {
  if (!is_sha1())
    throw input_error("Expected a SHA-1 digest.");

  return true;
}

inline const sha1_hash*
hash_view::cast_to_sha1_or_throw() const {
  is_sha1_or_throw();
  return cast_to_sha1_no_check();
}

inline const sha1_hash*
hash_view::cast_to_sha1_no_check() const {
  return sha1_hash::cast_from_view_no_check(m_hash);
}

inline bool
operator == (const hash_view& one, const hash_view& two) {
  return one.view() == two.view();
}

inline bool
operator == (const hash_view& one, const sha1_hash& two) {
  return one.is_sha1() && *one.cast_to_sha1_no_check() == two;
}

} // namespace torrent

#endif
