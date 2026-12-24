#ifndef LIBTORRENT_PROTOCOL_HASH_REQUEST_H
#define LIBTORRENT_PROTOCOL_HASH_REQUEST_H

#include <cstdint>

#include "utils/sha256.h"

namespace torrent {

// The part shared by the 'hash request', 'hashes' and 'hash reject' messages of BEP 52.
struct HashRequest {
  static constexpr uint32_t max_length = 512;

  // The merkle root of the file.
  Sha256Digest        root{};

  // Asks for 'length' nodes from 'index' in the layer that is 'base_layer' layers above the 16 KiB blocks, and for the
  // siblings that connect them to the layer 'proof_layers' above it.
  uint32_t            base_layer{};
  uint32_t            index{};
  uint32_t            length{};
  uint32_t            proof_layers{};

  bool operator==(const HashRequest&) const = default;
};

} // namespace torrent

#endif
