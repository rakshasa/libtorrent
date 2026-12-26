#include "config.h"

#include "torrent/utils/magnet_uri.h"

#include <cstring>
#include <torrent/exceptions.h>
#include <torrent/object_raw_bencode.h>
#include <torrent/utils/string_manip.h>

namespace torrent::utils {

namespace {

// Decodes a base32 encoded SHA1 as found in BEP 0009 magnets, stopping at
// the end of the attribute. Sets 'next' to the character after the hash when
// the whole attribute decoded to a SHA1.
bool
parse_base32_sha1(const char* pos, const char* end, HashString& hash, const char** next) {
  auto          hash_itr   = hash.begin();
  constexpr int base_shift = 8 + 8 - 5;
  int           shift      = base_shift;
  uint16_t      decoded    = 0;

  while (pos != end) {
    char c = *pos++;
    uint16_t value;

    if (c >= 'A' && c <= 'Z')
      value = c - 'A';
    else if (c >= 'a' && c <= 'z')
      value = c - 'a';
    else if (c >= '2' && c <= '7')
      value = 26 + c - '2';
    else if (c == '&')
      break;
    else
      return false;

    decoded |= (value << shift);

    if (shift <= 8) {
      // Too many characters for a base32 SHA1.
      if (hash_itr == hash.end())
        return false;

      *hash_itr++ = (decoded >> 8);
      decoded <<= 8;
      shift += 3;

    } else {
      shift -= 5;
    }
  }

  if (hash_itr != hash.end() || shift != base_shift)
    return false;

  *next = pos;
  return true;
}

}

magnet_uri
parse_magnet_uri(const std::string& uri) {
  if (uri.compare(0, 8, "magnet:?") != 0)
    throw input_error("Invalid magnet URI.");

  const char* pos = uri.c_str() + 8;
  const char* end = uri.c_str() + uri.size();

  magnet_uri result;
  bool hash_valid = false;

  while (pos != end) {
    const char* tag_start = pos;

    while (pos != end && *pos != '=')
      pos++;

    if (pos == end)
      throw input_error("Invalid magnet URI.");

    raw_string tag(tag_start, pos - tag_start);
    pos++;

    // Skip exact topics other than urn:btih, such as the urn:btmh a hybrid
    // torrent adds.
    bool is_btih = raw_bencode_equal_c_str(tag, "xt") &&
                   end - pos >= 9 && std::memcmp(pos, "urn:btih:", 9) == 0;

    // The hash may be base32 encoded (optional in BEP 0009 and common
    // practice).
    if (is_btih) {
      pos += 9;

      const char* next = nullptr;

      if (parse_base32_sha1(pos, end, result.hash, &next)) {
        pos        = next;
        hash_valid = true;
        continue;
      }
    }

    // Everything else, including sometimes the hash, is url encoded.
    std::string decoded;

    while (pos != end) {
      char c = *pos++;

      if (c == '%') {
        if (end - pos < 2)
          throw input_error("Invalid magnet URI.");

        char high = hex_to_value_or_error(pos[0]);
        char low  = hex_to_value_or_error(pos[1]);

        if (high == static_cast<char>(-1) || low == static_cast<char>(-1))
          throw input_error("Invalid magnet URI.");

        c = (high << 4) | low;
        pos += 2;

      } else if (c == '&') {
        break;
      }

      decoded.push_back(c);
    }

    if (is_btih) {
      if (decoded.length() == HashString::size_data) {
        // URL-encoded hash as per magnet URN specs.
        result.hash.assign(decoded.data());
        hash_valid = true;

      } else if (decoded.length() == HashString::size_data * 2) {
        // Hex-encoded hash as per BEP 0009.
        if (transform_from_hex(decoded, result.hash) != result.hash.end())
          throw input_error("Invalid magnet URI.");

        hash_valid = true;

      } else {
        throw input_error("Invalid magnet URI.");
      }

    } else if (raw_bencode_equal_c_str(tag, "tr")) {
      result.trackers.push_back(std::move(decoded));
    }
  }

  if (!hash_valid)
    throw input_error("Invalid magnet URI.");

  return result;
}

} // namespace torrent::utils
