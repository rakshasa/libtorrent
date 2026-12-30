#ifndef LIBTORRENT_DOWNLOAD_LAYER_REQUESTS_H
#define LIBTORRENT_DOWNLOAD_LAYER_REQUESTS_H

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "download/piece_layers.h"
#include "protocol/hash_request.h"
#include "torrent/system/common.h"

namespace torrent {

class Bitfield;

namespace download {

// Gets the missing piece layers of a BEP 52 torrent from its peers, as a magnet link only leads to the info dictionary. A layer
// is requested in runs of up to 512 hashes. Each run has a proof up to the root of the file, so it is verified by itself.
class LayerRequests {
public:
  using slot_layer_done = std::function<void(const PieceLayers::File&)>;

  // Another peer is asked when there is no answer within this time.
  static constexpr std::chrono::seconds request_timeout = 30s;

  LayerRequests(PieceLayers* piece_layers, slot_layer_done slot);

  bool                empty() const;

  // The next hashes to request from a peer that has the given chunks.
  std::optional<HashRequest> next(const Bitfield& chunks);

  // Throws a communication error if the hashes don't lead to the root of the file.
  void                received(const HashRequest& request, const std::vector<sha256_hash>& hashes);

  // The peer won't answer, so others can be asked at once.
  void                cancel(const HashRequest& request);

  // The number of hashes in the answer, including the proof.
  static uint32_t     answer_size(const HashRequest& request);

private:
  LayerRequests(const LayerRequests&) = delete;
  LayerRequests& operator=(const LayerRequests&) = delete;

  struct Run {
    HashRequest               request;
    size_t                    file_index;
    std::chrono::microseconds time_requested;
  };

  struct Layer {
    std::string hashes;
    uint32_t    missing_runs{};
  };

  std::vector<Run>::iterator find(const HashRequest& request);

  PieceLayers*        m_piece_layers;
  slot_layer_done     m_slot_layer_done;

  std::vector<Run>             m_runs;
  std::map<sha256_hash, Layer> m_layers;
};

inline bool LayerRequests::empty() const { return m_runs.empty(); }

} // namespace download
} // namespace torrent

#endif
