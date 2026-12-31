#ifndef LIBTORRENT_TORRENT_TYPES_SHA1_HASH_H
#define LIBTORRENT_TORRENT_TYPES_SHA1_HASH_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

namespace torrent {

class sha1_hash {
public:
  using value_type             = char;
  using reference              = value_type&;
  using const_reference        = const value_type&;
  using iterator               = value_type*;
  using const_iterator         = const value_type*;
  using size_type              = std::size_t;
  using difference_type        = std::ptrdiff_t;
  using reverse_iterator       = std::reverse_iterator<iterator>;
  using const_reverse_iterator = std::reverse_iterator<const_iterator>;

  static constexpr size_type size_data = 20;

  static size_type    size();

  auto                begin();
  auto                begin() const;

  auto                end();
  auto                end() const;

  auto                rbegin();
  auto                rbegin() const;

  auto                rend();
  auto                rend() const;

  reference           operator [] (size_type n);
  const_reference     operator [] (size_type n) const;

  unsigned char       at_uchar(size_type n) const;

  value_type*         data();
  const value_type*   data() const;

  const value_type*   c_str() const;

  std::string         str() const;

  void                clear(int v = 0);

  void                assign(const value_type* src);

  bool                equal_to(const char* hash) const;
  bool                not_equal_to(const char* hash) const;

  static sha1_hash    new_zero();

  static auto         cast_from_view_or_throw(std::string_view src);
  static auto         cast_from_view_no_check(std::string_view src);

  static auto         cast_from_data_or_throw(const char* src, size_type size);
  static auto         cast_from_data_or_throw(char* src, size_type size);
  static auto         cast_from_data_no_check(const char* src);
  static auto         cast_from_data_no_check(char* src);
  static auto         cast_from_data_no_check(const uint8_t* src);

private:
  char                m_data[size_data];
};

inline sha1_hash::size_type
sha1_hash::size() {
  return size_data;
}

inline auto
sha1_hash::begin() {
  return m_data;
}

inline auto
sha1_hash::begin() const {
  return m_data;
}

inline auto
sha1_hash::end() {
  return m_data + size();
}

inline auto
sha1_hash::end() const {
  return m_data + size();
}

inline auto
sha1_hash::rbegin() {
  return reverse_iterator(end());
}

inline auto
sha1_hash::rbegin() const {
  return const_reverse_iterator(end());
}

inline auto
sha1_hash::rend() {
  return reverse_iterator(begin());
}

inline auto
sha1_hash::rend() const {
  return const_reverse_iterator(begin());
}

inline sha1_hash::reference
sha1_hash::operator [] (size_type n) {
  return *(m_data + n);
}

inline sha1_hash::const_reference
sha1_hash::operator [] (size_type n) const {
  return *(m_data + n);
}

inline unsigned char
sha1_hash::at_uchar(size_type n) const {
  return static_cast<unsigned char>(*(m_data + n));
}

inline sha1_hash::value_type*
sha1_hash::data() {
  return m_data;
}

inline const sha1_hash::value_type*
sha1_hash::data() const {
  return m_data;
}

inline const sha1_hash::value_type*
sha1_hash::c_str() const {
  return m_data;
}

inline std::string
sha1_hash::str() const {
  return std::string(m_data, size_data);
}

inline void
sha1_hash::clear(int v) {
  std::memset(data(), v, size());
}

inline void
sha1_hash::assign(const value_type* src) {
  std::memcpy(data(), src, size());
}

inline bool
sha1_hash::equal_to(const char* hash) const {
  return std::memcmp(m_data, hash, size()) == 0;
}

inline bool
sha1_hash::not_equal_to(const char* hash) const {
  return std::memcmp(m_data, hash, size()) != 0;
}

inline sha1_hash
sha1_hash::new_zero() {
  sha1_hash hash;
  hash.clear();
  return hash;
}

inline auto
sha1_hash::cast_from_data_no_check(const char* src) {
  return reinterpret_cast<const sha1_hash*>(src);
}

inline auto
sha1_hash::cast_from_data_no_check(char* src) {
  return reinterpret_cast<sha1_hash*>(src);
}

inline auto
sha1_hash::cast_from_data_no_check(const uint8_t* src) {
  return reinterpret_cast<const sha1_hash*>(src);
}

inline auto
sha1_hash::cast_from_data_or_throw(const char* src, size_type size) {
  if (src == nullptr || size != size_data)
    throw std::invalid_argument("Invalid SHA-1 digest.");

  return cast_from_data_no_check(src);
}

inline auto
sha1_hash::cast_from_data_or_throw(char* src, size_type size) {
  return const_cast<sha1_hash*>(cast_from_data_or_throw(static_cast<const char*>(src), size));
}

inline auto
sha1_hash::cast_from_view_no_check(std::string_view src) {
  return cast_from_data_no_check(src.data());
}

inline auto
sha1_hash::cast_from_view_or_throw(std::string_view src) {
  return cast_from_data_or_throw(src.data(), src.size());
}

inline bool
operator == (const sha1_hash& one, const sha1_hash& two) {
  return std::memcmp(one.begin(), two.begin(), sha1_hash::size_data) == 0;
}

inline bool
operator != (const sha1_hash& one, const sha1_hash& two) {
  return std::memcmp(one.begin(), two.begin(), sha1_hash::size_data) != 0;
}

inline bool
operator < (const sha1_hash& one, const sha1_hash& two) {
  return std::memcmp(one.begin(), two.begin(), sha1_hash::size_data) < 0;
}

inline bool
operator <= (const sha1_hash& one, const sha1_hash& two) {
  return std::memcmp(one.begin(), two.begin(), sha1_hash::size_data) <= 0;
}

} // namespace torrent

#endif
