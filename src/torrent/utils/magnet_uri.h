#ifndef LIBTORRENT_UTILS_MAGNET_URI_H
#define LIBTORRENT_UTILS_MAGNET_URI_H

#include <string>
#include <vector>
#include <torrent/common.h>
#include <torrent/hash_string.h>

namespace torrent::utils {

// The parts of a magnet URI libtorrent uses: the xt=urn:btih info hash and
// the tr tracker URLs.
struct magnet_uri {
  HashString               hash;
  std::vector<std::string> trackers;
};

// Parses a magnet URI. Throws torrent::input_error if the URI is not a
// magnet or does not carry a valid urn:btih info hash. Tracker URLs are
// returned decoded, in URI order.
magnet_uri parse_magnet_uri(const std::string& uri) LIBTORRENT_EXPORT;

} // namespace torrent::utils

#endif
